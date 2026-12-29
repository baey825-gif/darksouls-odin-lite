// SPDX-License-Identifier: GPL-3.0-only
// odin-lite: libds1pc.so 안의 빈 FMOD 자리에 소리 부품(osnd)을 끼우는 연결 코드.
//
// 하는 일
//   1. 실행부의 가져오기 함수 배열(rt+0xD0)에서 FMOD 55개를 이름으로 찾아 우리 함수로 바꾼다. 명령어는 고치지 않는다.
//   2. EventSystem, EventProject, EventGroup, EventCategory 는 게임이 가상 함수표로 부르므로 게스트 메모리에 우리 표를 만든다.
//   3. 게임 쪽 콜백(파일 열기/읽기, 이벤트 콜백)은 FMOD 를 부른 바로 그 게스트 스레드에서, 그 스레드의 레지스터 틀로 부른다.
//   4. 소리는 AAudio 로 48kHz 스테레오 float. AAudio 스레드에서는 osnd_mix 만 부르고 게스트 코드는 절대 부르지 않는다.
#define _GNU_SOURCE
#include "fast.h"
#include "osnd.h"
#include <aaudio/AAudio.h>
#include <link.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// ---- 아직 osnd.h 에 없는 것. 부품에 같은 이름이 생기면 저절로 쓰이고, 없으면 0 이라 건너뛴다.
#define MAYBE __attribute__((weak))
typedef osnd_bank_info fh_bank;                                       // type 0 스트림, 1 메모리, 2 메모리에 풀어서
MAYBE osnd_result osnd_event_get_banks(osnd_system*, osnd_event, fh_bank* out, int max, int* n);     // 이벤트가 쓰는 fsb 목록
MAYBE osnd_result osnd_group_get_property(osnd_system*, osnd_group, const char* name, void* value);  // 그룹에 붙은 사용자 속성. 이 게임 자료에는 하나도 없어서 없어도 된다
MAYBE osnd_result osnd_unregister_bank_memory(osnd_system*, const char* bank);                       // register 의 반대. 돌아온 뒤에는 메모리를 안 본다
MAYBE osnd_result osnd_get_reverb_preset(osnd_system*, const char* name, int index, void* props120, int* out_index); // name 이 0 이면 index 로
MAYBE osnd_result osnd_set_reverb(osnd_system*, const void* props120);                               // FMOD_REVERB_PROPERTIES 0x78 바이트

enum { GETRT = 0x54b0e18, CALLRT = 0x54b296c, KERNEL = 0x54b4554, GALLOC = 0x54b00a8, MAKEVT = 0x6f5de0, TEXTEND = 0x550a220 }; // libds1pc.so 안의 위치
enum { MGR = 0x1362bac, SOUNDOFF = 0x1378533 };                                                      // 게임 변수: 소리 관리자, 소리 끔 표시
enum { E_BAD = 19, E_EOF = 22, E_NOFILE = 23, E_HANDLE = 36, E_PARAM = 37, E_MEMORY = 44, E_UNSUPPORTED = 82, E_NOTFOUND = 91 };
enum { T_SYS = 1, T_PROJ, T_GROUP, T_CAT };

static void (*g_say)(const char*); static u8 *g_so, *g_run; static osnd_system* g_s; static int g_trace, g_dbg;
static u32 g_vt[5], g_esys, g_fake; static u32 g_open, g_close, g_read, g_seek; static char g_media[260];
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static __thread X86* t_R; static __thread u8* t_m; static __thread int t_deep;                       // 지금 FMOD 를 부르고 있는 게스트 스레드
static void note(const char* f, ...) { char b[600]; va_list a; va_start(a,f); vsnprintf(b,sizeof b,f,a); va_end(a); if(g_say) g_say(b); }
#define ONCE(...) do{ static int s_; if(!__atomic_exchange_n(&s_,1,__ATOMIC_RELAXED)) note(__VA_ARGS__); }while(0)

// ---- 게스트 메모리
static inline u32 rd(const u8* m, u32 a) { u32 v; memcpy(&v,m+a,4); return v; }
static inline void wr(u8* m, u32 a, u32 v) { if(a) memcpy(m+a,&v,4); }
static inline void wrf(u8* m, u32 a, float v) { if(a) memcpy(m+a,&v,4); }
static inline const char* str(const u8* m, u32 a) { return a?(const char*)m+a:0; }
static inline const osnd_vec3* vec(const u8* m, u32 a) { return a?(const osnd_vec3*)(m+a):0; }
static u8* kernel(void) { return ((u8*(*)(void))(g_so+KERNEL))(); }
static u8* guest_base(void) { u8** heap=*(u8***)(kernel()+8); return heap?*heap:0; }
static u32 galloc(u8* m, u32 n) { u32 a=((u32(*)(void*,u32,int))(g_so+GALLOC))(kernel()+8,n,0); if(a) memset(m+a,0,n); else ONCE("[SND] guest memory is full"); return a; }
static u32 small(u8* m, u32 n) { static u32 at, left; n=(n+7)&~7u; if(n>4096) return galloc(m,n); if(left<n){ at=galloc(m,65536); left=at?65536:0; if(!at) return 0; } u32 a=at; at+=n; left-=n; return a; } // g_mx 안에서

// osnd 의 글자열(64비트 주소)을 게스트 글자열로. 같은 글자는 한 번만 만든다.
static u32 gstr(u8* m, const char* s) {
  static u32 *tab, cap, used; if(!s) return 0; u32 h=2166136261u; for(const char* p=s;*p;p++) h=(h^(u8)*p)*16777619u;
  pthread_mutex_lock(&g_mx);
  if(used*2>=cap){ u32 nc=cap?cap*2:4096; u32* t=calloc(nc,4); for(u32 i=0;i<cap;i++) if(tab[i]){ u32 q=2166136261u; for(const u8* p=m+tab[i];*p;p++) q=(q^*p)*16777619u; q&=nc-1; while(t[q]) q=(q+1)&(nc-1); t[q]=tab[i]; } free(tab); tab=t; cap=nc; }
  u32 i=h&(cap-1), a; while((a=tab[i])&&strcmp((char*)m+a,s)) i=(i+1)&(cap-1);
  if(!a){ size_t n=strlen(s)+1; a=small(m,(u32)n); if(a){ memcpy(m+a,s,n); tab[i]=a; used++; } }
  pthread_mutex_unlock(&g_mx); return a;
}

// ---- 가상 함수표로 불리는 물건: {표, osnd 손잡이}. 같은 손잡이는 늘 같은 주소가 된다.
typedef struct Obj { u32 va,h; int cls,next; } Obj; enum { MaxObj = 16384 };
static Obj g_obj[MaxObj]; static int g_nobj=1, g_hash[2048], g_freeq[MaxObj], g_fh, g_ft;           // 빈자리는 오래된 것부터 다시 쓴다
static u32 bucket(int cls, u32 h) { return ((h^(u32)cls<<29)*2654435761u)>>21; }
static u32 wrap(u8* m, int cls, u32 h) {
  if(!h) return 0; pthread_mutex_lock(&g_mx); u32 b=bucket(cls,h), va=0; int i=g_hash[b];
  while(i&&(g_obj[i].h!=h||g_obj[i].cls!=cls)) i=g_obj[i].next;
  if(!i){ const int freed=(g_ft-g_fh+MaxObj)%MaxObj;
    if(freed>1024||(g_nobj==MaxObj&&freed)){ i=g_freeq[g_fh]; g_fh=(g_fh+1)%MaxObj; } else if(g_nobj<MaxObj){ i=g_nobj++; g_obj[i].va=small(m,16); }
    if(i&&g_obj[i].va){ g_obj[i].h=h; g_obj[i].cls=cls; g_obj[i].next=g_hash[b]; g_hash[b]=i; wr(m,g_obj[i].va,g_vt[cls]); wr(m,g_obj[i].va+4,h); } }
  va=i?g_obj[i].va:0; pthread_mutex_unlock(&g_mx); if(!va) ONCE("[SND] object table is full"); return va;
}
static void sweep(u8* m) { // 프로젝트를 내린 뒤: 죽은 손잡이를 가진 물건을 거둔다. 손잡이를 0 으로 두면 옛 주소로 불러도 36 이 돌아간다
  pthread_mutex_lock(&g_mx);
  for(int b=0;b<2048;b++) for(int* p=&g_hash[b];*p;){ Obj* o=&g_obj[*p]; int k; const char* n; int dead=o->cls==T_PROJ?osnd_project_get_info(g_s,o->h,&k,&n):o->cls==T_GROUP?osnd_group_get_info(g_s,o->h,&k,&n):o->cls==T_CAT?osnd_category_get_info(g_s,o->h,&k,&n):0;
    if(dead!=E_HANDLE){ p=&o->next; continue; } const int i=*p; *p=o->next; o->h=0; wr(m,o->va+4,0); g_freeq[g_ft]=i; g_ft=(g_ft+1)%MaxObj; }
  pthread_mutex_unlock(&g_mx);
}
// 가져오기 함수로만 다루는 것(System, ChannelGroup, DSP, DSPConnection, Channel, Sound)은 구별되는 숫자면 된다. 만일을 위해 0 으로 찬 진짜 메모리를 가리키게 둔다.
#define F_SYSTEM  (g_fake)
#define F_MASTER  (g_fake+0x100)
#define F_GROUP   (g_fake+0x200)
#define F_DSP     (g_fake+0x300)
#define F_CONN    (g_fake+0x400)
#define F_CHANNEL (g_fake+0x500)
#define F_SOUND   (g_fake+0x1000)
#define F_GROUPS  (g_fake+0x3000)
// 채널 묶음은 누가 누구에게 꽂혔는지만 기억한다. 게임은 이벤트마다 제 묶음(_DummyGroup)을 만들고, mixerID 가 있는 이벤트면 그 묶음을
// 믹서 이벤트(frpg_multimix.mix 에 하나뿐: frpg_mixer/mixer/frpg_rev = 울림)의 DSP 에 꽂은 다음, 이벤트의 DSP 를 제 묶음에 꽂는다.
typedef struct Grp { u8 used, wet; u32 ev; } Grp; enum { MaxGrp = 2048 }; static Grp g_grp[MaxGrp];         // ev 가 있으면 이벤트의 묶음, 없으면 게임이 만든 묶음. wet = 믹서에 꽂힘
static Grp* grp_of(u32 va) { const u32 i=(va-F_GROUPS)/16; return va>=F_GROUPS&&i<MaxGrp&&g_grp[i].used?&g_grp[i]:0; } // 묶음 주소 = 16*i, 그 DSP 머리 = 16*i+8
static u32 grp_new(u32 ev) {
  pthread_mutex_lock(&g_mx); int k=-1; for(int i=0;i<MaxGrp;i++){ if(g_grp[i].used&&ev&&g_grp[i].ev==ev){ k=i; break; } if(k<0&&!g_grp[i].used) k=i; }
  if(k<0) for(int i=0;i<MaxGrp;i++){ uint32_t st; if(g_grp[i].ev&&osnd_event_get_state(g_s,g_grp[i].ev,&st)==E_HANDLE){ g_grp[i].used=0; k=i; } } // 이미 끝난 이벤트의 자리를 거둔다
  if(k>=0&&!(g_grp[k].used&&g_grp[k].ev==ev&&ev)) g_grp[k]=(Grp){1,0,ev};
  pthread_mutex_unlock(&g_mx); if(k<0) ONCE("[SND] channel group table is full"); return k<0?F_GROUP:F_GROUPS+16*(u32)k; }
static void grp_end(u32 ev) { for(int i=0;i<MaxGrp;i++) if(g_grp[i].used&&g_grp[i].ev==ev) g_grp[i].used=0; }

// ---- 게스트 함수 부르기. 부르는 스레드의 틀을 그대로 쓰고 끝나면 되돌린다. 게스트 스레드 안에서만 된다.
static Guest find_guest(u32 va) { u32 lo=*(u32*)(g_run+0x30), n=*(u32*)(g_run+0x34); if(va-lo>=n) return 0; u32 i=(*(u32**)(g_run+0x38))[va-lo]; return i?(*(Guest**)(g_run+0x50))[i]:0; }
static u32 gcall(u32 va, int n, const u32* a) {
  X86* R=t_R; u8* m=t_m; const X86 keep=*R; u32 sp=(R->r[4]-256)&~15u; sp-=4*n; for(int i=0;i<n;i++) wr(m,sp+4*i,a[i]); sp-=4; wr(m,sp,0xDEAD0001u); R->r[4]=sp;
  Guest f=find_guest(va); if(f) f(R,m); else ((void(*)(u8*,X86*,u8*,u32))(g_so+CALLRT))(g_run,R,m,va);
  const u32 v=R->r[0]; if(R->r[4]!=sp+4+4*n) ONCE("[SND] guest %x left the stack at %d",va,(int)(R->r[4]-sp)); *R=keep; return v;
}
#define GCALL(va,...) ({ const u32 a_[]={__VA_ARGS__}; gcall(va,sizeof a_/4,a_); })
static u32 push_bytes(const void* p, u32 n) { t_R->r[4]=(t_R->r[4]-n-256)&~15u; if(p) memcpy(t_m+t_R->r[4],p,n); else memset(t_m+t_R->r[4],0,n); return t_R->r[4]; } // 되돌리는 것은 부른 쪽

// ---- 뱅크(fsb). 메모리로 온 것은 베껴 둔다: 게임은 내려 달라고 한 직후 제 버퍼를 없앤다.
typedef struct Snd { int used; void* mem; u32 bytes; char file[200], bank[64]; int listed; } Snd; enum { MaxSnd = 512 };
static Snd g_snd[MaxSnd]; typedef struct Kept { char bank[64]; void* mem; u32 bytes; } Kept; static Kept g_kept[MaxSnd]; static int g_nkept;
static Snd* snd_of(u32 va) { u32 i=(va-F_SOUND)/16; return va>=F_SOUND&&i<MaxSnd&&g_snd[i].used?&g_snd[i]:0; }
static Snd* bank_of(const char* n) { for(int i=0;i<MaxSnd;i++) if(g_snd[i].used&&g_snd[i].bank[0]&&!strcasecmp(g_snd[i].bank,n)) return &g_snd[i]; return 0; }
static const char* bank_name(char* o, const char* n) { snprintf(o,64,"%s",n); char* d=strrchr(o,'.'); if(d&&!strcasecmp(d,".fsb")) *d=0; return o; } // 게임은 "frpg_main.fsb" 로 올리고, 이벤트 자료(fev)는 "frpg_main" 으로 찾는다
static u32 bank_on(Snd* s, const char* name) {
  snprintf(s->bank,sizeof s->bank,"%s",name); if(!s->mem) return 0;
  for(int i=0;i<g_nkept;i++) if(!strcasecmp(g_kept[i].bank,name)&&g_kept[i].bytes==s->bytes&&!memcmp(g_kept[i].mem,s->mem,s->bytes)){ free(s->mem); s->mem=0; return 0; } // 아직 osnd 가 들고 있는 같은 내용
  const u32 r=osnd_register_bank_memory(g_s,name,s->mem,s->bytes); s->listed=!r; return r;
}
static void bank_off(Snd* s) {
  if(s->listed){ s->listed=0;
    if(osnd_unregister_bank_memory) osnd_unregister_bank_memory(g_s,s->bank);
    else { ONCE("[SND] osnd cannot drop a bank yet: keeping it"); if(g_nkept<MaxSnd){ Kept* k=&g_kept[g_nkept++]; memcpy(k->bank,s->bank,64); k->mem=s->mem; k->bytes=s->bytes; } s->mem=0; } }
  s->bank[0]=0;
}

// ---- 파일: 게임이 setFileSystem 으로 준 콜백을 거친다(묶음 파일 dvdbnd 안에 있어서 직접 열 수 없다)
typedef struct File { int used; u32 h,ud,size,pos,gpos,buf,at,have; } File; enum { MaxFile = 64, Chunk = 0x8000 }; static File g_file[MaxFile];
static int f_open(void* u, const char* name, void** out, uint32_t* size) {
  if(!t_R||!g_open){ ONCE("[SND] file asked for outside a game thread: %s",name); return E_BAD; }
  char bank[64], path[520]; Snd* s=bank_of(bank_name(bank,name));
  if(s&&s->file[0]) snprintf(path,sizeof path,"%s",s->file); else snprintf(path,sizeof path,"%s%s",g_media,name);
  File* f=0; pthread_mutex_lock(&g_mx); for(int i=0;i<MaxFile&&!f;i++) if(!g_file[i].used){ f=&g_file[i]; f->used=1; } pthread_mutex_unlock(&g_mx); if(!f) return E_MEMORY;
  if(!f->buf) f->buf=galloc(t_m,Chunk); if(!f->buf){ f->used=0; return E_MEMORY; }
  const X86 keep=*t_R; const u32 o=push_bytes(0,12), p=push_bytes(path,(u32)strlen(path)+1); const u32 r=GCALL(g_open,p,0,o,o+4,o+8);
  f->size=rd(t_m,o); f->h=rd(t_m,o+4); f->ud=rd(t_m,o+8); *t_R=keep; if(r){ f->used=0; note("[SND] open %s = %u",path,r); return (int)r; }
  f->pos=f->gpos=f->at=f->have=0; *out=f; *size=f->size; note("[SND] open %s, %u bytes",path,f->size); return 0;
}
static int64_t f_read(void* u, void* h, void* dst, uint32_t n) {
  File* f=h; u32 got=0; int bad=0; if(!t_R) return -1;
  while(n&&f->pos<f->size){
    if(f->pos-f->at<f->have){ u32 k=f->at+f->have-f->pos; if(k>n) k=n; memcpy((u8*)dst+got,t_m+f->buf+(f->pos-f->at),k); f->pos+=k; got+=k; n-=k; continue; }
    const u32 a=f->pos&~0x7ffu; u32 k=f->size-a; if(k>Chunk) k=Chunk; // 0x800 = 게임이 준 맞춤 단위. 끝을 넘겨 달라고 하면 콜백이 읽은 양을 안 적으므로 넘기지 않는다
    f->have=0; if(f->gpos!=a&&GCALL(g_seek,f->h,a,f->ud)){ f->gpos=~0u; bad=1; break; } f->gpos=a;
    const X86 keep=*t_R; const u32 o=push_bytes(0,4); const u32 r=GCALL(g_read,f->h,f->buf,k,o,f->ud); const u32 c=rd(t_m,o); *t_R=keep;
    if(r){ f->gpos=~0u; bad=1; break; } f->at=a; f->have=c; f->gpos=a+c; if(f->pos-f->at>=f->have){ bad=1; break; } }
  return bad&&!got?(int64_t)-1:(int64_t)got; // 파일 끝이면 0
}
static int f_seek(void* u, void* h, uint32_t pos) { File* f=h; if(pos>f->size) return 1; f->pos=pos; return 0; }
static void f_close(void* u, void* h) { File* f=h; if(t_R&&g_close) GCALL(g_close,f->h,f->ud); else note("[SND] a file was closed outside a game thread"); f->used=0; }

// ---- 이벤트 콜백: osnd 안에서는 적어만 두고, 게임이 부른 FMOD 함수가 돌아가기 직전에 부른다(osnd 의 잠금을 쥔 채 게임 코드로 들어가지 않으려고)
typedef struct Call { u32 ev,type,p1,cb,user; } Call; enum { MaxCall = 1024 }; static Call g_call[MaxCall]; static int g_ch, g_cn;
static osnd_result on_event(osnd_system* s, osnd_event e, osnd_cbtype t, void* p1, void* p2, void* user) {
  if(t!=0&&t!=4&&t!=9) return 0; // 게임은 SYNCPOINT, EVENTFINISHED, EVENTSTARTED 만 본다
  Call c={e,t,t==0&&t_m?gstr(t_m,p1):0,(u32)((u64)user>>32),(u32)(u64)user}; pthread_mutex_lock(&g_mx); if(g_cn<MaxCall) g_call[(g_ch+g_cn++)%MaxCall]=c; else ONCE("[SND] callback queue is full"); pthread_mutex_unlock(&g_mx); return 0;
}
static void forget(u32 ev) { pthread_mutex_lock(&g_mx); for(int i=0;i<g_cn;i++){ Call* c=&g_call[(g_ch+i)%MaxCall]; if(c->ev==ev) c->cb=0; } pthread_mutex_unlock(&g_mx); }
static void deliver(void) {
  for(;;){ pthread_mutex_lock(&g_mx); Call c={0}; const int any=g_cn>0; if(any){ c=g_call[g_ch]; g_ch=(g_ch+1)%MaxCall; g_cn--; } pthread_mutex_unlock(&g_mx); if(!any) return; if(c.cb) GCALL(c.cb,c.ev,c.type,c.p1,0,c.user); }
}

// ---- 재생: AAudio 콜백이 osnd_mix 를 부르고, 지켜보는 스레드가 열기, 끊김 뒤 다시 열기, 버퍼 늘리기를 맡는다
static struct { pthread_t th; volatile int run, lost, paused; volatile u64 frames; } g_out;
// 시험용: 앱 폴더에 odin_snddebug 가 있으면, odin_snddump 에 적힌 초만큼 나가는 소리를 odin_snd.pcm(16비트 스테레오 48kHz)으로 남긴다
#define APPDIR "/sdcard/Android/data/com.odinlite.darksouls/files/"
static struct { int16_t* p; int want, on; volatile int left; volatile u64 ns, mixed, worst; } g_dump;
static u64 nsnow(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000000000ull+t.tv_nsec; }
static void dump_poll(void) {
  if(g_dump.want&&!__atomic_load_n(&g_dump.left,__ATOMIC_ACQUIRE)){ FILE* f=fopen(APPDIR "odin_snd.tmp","wb"); if(f){ fwrite(g_dump.p,4,g_dump.want,f); fclose(f); rename(APPDIR "odin_snd.tmp",APPDIR "odin_snd.pcm"); }
    osnd_stats q; memset(&q,0,sizeof q); osnd_get_stats(g_s,&q); note("[SND] dumped %d frames, mixing %.2f%% of one core, worst %.2f ms",g_dump.want,g_dump.mixed?g_dump.ns*4.8e-3/g_dump.mixed:0.0,g_dump.worst*1e-6); g_dump.ns=g_dump.mixed=g_dump.worst=0; free(g_dump.p); g_dump.p=0; g_dump.want=0; }
  if(!g_dump.want){ FILE* f=fopen(APPDIR "odin_snddump","r"); int n=0; if(f){ if(fscanf(f,"%d",&n)!=1) n=0; fclose(f); remove(APPDIR "odin_snddump"); if(n>0&&n<=120&&(g_dump.p=malloc((size_t)n*48000*4))){ g_dump.want=n*48000; __atomic_store_n(&g_dump.left,n*48000,__ATOMIC_RELEASE); } } }
}
static aaudio_data_callback_result_t fill(AAudioStream* st, void* u, void* out, int32_t n) {
  if(g_out.paused) memset(out,0,(size_t)n*8);
  else { const u64 t=nsnow(); osnd_mix(g_s,out,n); const u64 d=nsnow()-t; g_dump.ns+=d; g_dump.mixed+=n; if(d>g_dump.worst) g_dump.worst=d; }
  if(g_dump.left>0){ const int k=n<g_dump.left?n:g_dump.left; const float* f=out; int16_t* w=g_dump.p+2*(g_dump.want-g_dump.left); for(int i=0;i<2*k;i++){ float v=f[i]*32767; w[i]=(int16_t)(v>32767?32767:v<-32768?-32768:v); } __atomic_store_n(&g_dump.left,g_dump.left-k,__ATOMIC_RELEASE); }
  g_out.frames+=n; return AAUDIO_CALLBACK_RESULT_CONTINUE; }
static void broke(AAudioStream* st, void* u, aaudio_result_t e) { g_out.lost=1; } // 여기서 닫으면 멈춘다. 지켜보는 스레드가 닫는다
static AAudioStream* open_out(void) {
  AAudioStreamBuilder* b=0; AAudioStream* st=0; if(AAudio_createStreamBuilder(&b)) return 0;
  AAudioStreamBuilder_setDirection(b,AAUDIO_DIRECTION_OUTPUT); AAudioStreamBuilder_setSharingMode(b,AAUDIO_SHARING_MODE_SHARED); AAudioStreamBuilder_setPerformanceMode(b,AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
  AAudioStreamBuilder_setSampleRate(b,48000); AAudioStreamBuilder_setChannelCount(b,2); AAudioStreamBuilder_setFormat(b,AAUDIO_FORMAT_PCM_FLOAT); AAudioStreamBuilder_setUsage(b,AAUDIO_USAGE_GAME); AAudioStreamBuilder_setContentType(b,AAUDIO_CONTENT_TYPE_SONIFICATION);
  AAudioStreamBuilder_setDataCallback(b,fill,0); AAudioStreamBuilder_setErrorCallback(b,broke,0); aaudio_result_t r=AAudioStreamBuilder_openStream(b,&st); AAudioStreamBuilder_delete(b);
  if(r){ note("[SND] AAudio open: %s",AAudio_convertResultToText(r)); return 0; }
  const int burst=AAudioStream_getFramesPerBurst(st); AAudioStream_setBufferSizeInFrames(st,burst*4); g_out.lost=0; r=AAudioStream_requestStart(st);
  note("[SND] AAudio %d Hz, burst %d, buffer %d of %d, start %s",AAudioStream_getSampleRate(st),burst,AAudioStream_getBufferSizeInFrames(st),AAudioStream_getBufferCapacityInFrames(st),AAudio_convertResultToText(r));
  if(r){ AAudioStream_close(st); return 0; } return st;
}
static void* watch(void* u) {
  AAudioStream* st=0; int gaps=0, still=0, quiet=0; u64 last=0; pthread_setname_np(pthread_self(),"odin-sound"); g_dump.on=!access(APPDIR "odin_snddebug",F_OK);
  while(g_out.run){
    if(g_out.paused){ if(st&&++quiet>3){ AAudioStream_requestStop(st); AAudioStream_close(st); st=0; } usleep(100000); if(!st) continue; } else quiet=0; // 앱이 뒤로 가 있으면 출력도 닫는다
    if(g_dump.on) dump_poll();
    if(!st){ st=open_out(); gaps=still=0; last=g_out.frames; if(!st){ sleep(1); continue; } }
    usleep(200000); const int x=AAudioStream_getXRunCount(st); // 끊겼으면 버퍼를 한 묶음씩 늘린다
    if(x>gaps){ gaps=x; const int b=AAudioStream_getFramesPerBurst(st), n=AAudioStream_getBufferSizeInFrames(st)+b; if(n<=AAudioStream_getBufferCapacityInFrames(st)&&n<=48000/8) note("[SND] gaps %d, buffer %d",x,AAudioStream_setBufferSizeInFrames(st,n)); }
    still=g_out.frames==last?still+1:0; last=g_out.frames; if(g_out.lost||still>10){ note("[SND] output lost, opening again"); AAudioStream_close(st); st=0; } }
  if(st){ AAudioStream_requestStop(st); AAudioStream_close(st); } return 0;
}
static void out_start(void) { if(g_out.run) return; g_out.run=1; if(pthread_create(&g_out.th,0,watch,0)){ g_out.run=0; note("[SND] no thread for sound"); } }
static void out_stop(void) { if(!g_out.run) return; g_out.run=0; pthread_join(g_out.th,0); }

// ---- 게임이 부르는 함수. A(i) = i 번째 인자(0 은 this), 돌려주는 값은 FMOD_RESULT
#define A(i)  rd(m,R->r[4]+4+4*(i))
#define AF(i) ({ float f_; memcpy(&f_,m+R->r[4]+4+4*(i),4); f_; })
typedef struct Frame { X86* R; u8* m; } Frame;
static Frame enter(X86* R, u8* m) { Frame f={t_R,t_m}; t_R=R; t_m=m; t_deep++; return f; }
static void leave(X86* R, Frame f, const char* name, u32 v, int n) {
  if(t_deep==1&&g_cn) deliver();
  if(g_trace>0||v){ static int said; if(g_trace>0||said<200){ said++; if(g_trace>0) g_trace--; note("[SND] %s(%x %x %x %x) = %u",name,rd(t_m,R->r[4]+4),n>1?rd(t_m,R->r[4]+8):0,n>2?rd(t_m,R->r[4]+12):0,n>3?rd(t_m,R->r[4]+16):0,v); } }
  t_deep--; t_R=f.R; t_m=f.m; R->r[0]=v; R->r[4]+=4+4*n;
}
#define API(name,n) static u32 name##_in(X86* R, u8* m); static void name(X86* R, u8* m) { Frame f=enter(R,m); leave(R,f,#name,name##_in(R,m),n); } static u32 name##_in(X86* R, u8* m)
#define OUTH(i,call) ({ u32 h_=0; const u32 r_=(call); wr(m,A(i),r_?0:h_); r_; })                       /* 손잡이를 그대로 준다. 실패하면 0 을 적는다 */
#define OUTO(i,cls,call) ({ u32 h_=0; const u32 r_=(call); wr(m,A(i),r_?0:wrap(m,cls,h_)); r_; })       /* 가상 함수표가 있는 물건으로 감싸서 */
#define OUTI(i,call) ({ int h_=0; const u32 r_=(call); wr(m,A(i),r_?0:(u32)h_); r_; })
#define OUTN(i,j,call) ({ int x_=0; const char* s_=0; const u32 r_=(call); if(!r_){ wr(m,A(i),(u32)x_); if(A(j)) wr(m,A(j),gstr(m,s_)); } r_; }) /* 번호와 이름 */
#define MODE(x) ((x)&7)                                                                                /* 8 = USERDSP 는 osnd 가 모른다 */

// Event
API(ev_start,1)     { if(g_dbg){ const char* q_=0; int i_; osnd_event_get_info(g_s,A(0),&i_,&q_,0); struct timespec t_; clock_gettime(CLOCK_BOOTTIME,&t_); note("[SND] play %.2f %s",t_.tv_sec+t_.tv_nsec/1e9,q_?q_:"?"); } return osnd_event_start(g_s,A(0)); }
API(ev_stop,2)      { return osnd_event_stop(g_s,A(0),A(1)&0xff?1:0); }
API(ev_state,2)     { uint32_t s=0; const u32 r=osnd_event_get_state(g_s,A(0),&s); wr(m,A(1),r?0:s); return r; }           // 끝나서 없어진 이벤트면 36: 게임이 이걸 보고 정리한다
API(ev_paused,2)    { return osnd_event_set_paused(g_s,A(0),A(1)&0xff?1:0); }
API(ev_getpaused,2) { int p=0; const u32 r=osnd_event_get_paused(g_s,A(0),&p); if(A(1)) m[A(1)]=!r&&p; return r; }         // bool 은 1바이트
API(ev_mute,2)      { return osnd_event_set_mute(g_s,A(0),A(1)&0xff?1:0); }
API(ev_volume,2)    { return osnd_event_set_volume(g_s,A(0),AF(1)); }
API(ev_pitch,3)     { return osnd_event_set_pitch(g_s,A(0),AF(1),(int)A(2)); }
API(ev_3d,4)        { return osnd_event_set_3d_attributes(g_s,A(0),vec(m,A(1)),vec(m,A(2)),vec(m,A(3))); }
API(ev_category,2)  { return OUTO(1,T_CAT,osnd_event_get_category(g_s,A(0),&h_)); }
API(ev_group,2)     { return OUTO(1,T_GROUP,osnd_event_get_parent_group(g_s,A(0),&h_)); }
API(ev_nparam,2)    { return OUTI(1,osnd_event_get_num_parameters(g_s,A(0),&h_)); }
API(ev_paramat,3)   { return OUTH(2,osnd_event_get_parameter_by_index(g_s,A(0),(int)A(1),&h_)); }
API(ev_param,3)     { return OUTH(2,osnd_event_get_parameter(g_s,A(0),str(m,A(1)),&h_)); }
API(pa_info,3)      { return OUTN(1,2,osnd_param_get_info(g_s,A(0),&x_,&s_)); }
API(pa_set,2)       { return osnd_param_set_value(g_s,A(0),AF(1)); }
API(pa_get,2)       { float v=0; const u32 r=osnd_param_get_value(g_s,A(0),&v); wrf(m,A(1),v); return r; }
API(ev_callback,3)  { const u32 e=A(0), cb=A(1); if(!cb) forget(e); return osnd_event_set_callback(g_s,e,cb?on_event:0,cb?(void*)((u64)cb<<32|A(2)):0); }
API(ev_propat,4)    { u64 v[4]={0}; if(!A(2)) return E_PARAM; const u32 r=osnd_event_get_property_by_index(g_s,A(0),(int)A(1),v,A(3)&0xff?1:0); if(!r) wr(m,A(2),A(1)==OSND_PROP_NAME?gstr(m,*(char**)v):(u32)v[0]); return r; }
API(ev_prop,4)      { u64 v[4]={0}; char n[64]; if(!A(1)||!A(2)) return E_PARAM; snprintf(n,sizeof n,"%s",str(m,A(1))); u32 r=osnd_event_get_property(g_s,A(0),n,v,A(3)&0xff?1:0);
  if(r&&n[0]>='A'&&n[0]<='Z'){ n[0]+=32; r=osnd_event_get_property(g_s,A(0),n,v,A(3)&0xff?1:0); } // 게임은 StopDistance, 자료는 stopDistance. 진짜 FMOD 는 대소문자를 안 가린다
  if(!r) wr(m,A(2),(u32)v[0]); return r; } // 게임이 묻는 것은 전부 숫자
API(ev_setpropat,4) { u32 v[2]={A(2)?rd(m,A(2)):0,0}; return osnd_event_set_property_by_index(g_s,A(0),(int)A(1),v,A(3)&0xff?1:0); }
API(ev_info,4) {
  osnd_event_info q; memset(&q,0,sizeof q); int ix=0; const char* nm=0; const u32 e=A(0), o=A(3), r=osnd_event_get_info(g_s,e,&ix,&nm,&q); if(r) return r;
  wr(m,A(1),(u32)ix); if(A(2)) wr(m,A(2),gstr(m,nm)); if(!o) return 0;
  const int max=(int)rd(m,o+0x14); const u32 list=rd(m,o+0x18), inst=rd(m,o+0x2c), guid=rd(m,o+0x30); int n=0;
  if(osnd_event_get_banks){ fh_bank b[32]; int k=max<0?0:max>32?32:max; memset(b,0,sizeof b); if(!osnd_event_get_banks(g_s,e,b,k,&n)&&list) for(int i=0;i<n&&i<k;i++){ u8* w=m+list+0x120*i; memset(w,0,0x120); memcpy(w,b[i].name,255); wr(m,list+0x120*i+0x11c,(u32)b[i].type); } if(n>k) n=k; }
  else ONCE("[SND] osnd has no wave bank list");
  wr(m,o,0); wr(m,o+4,(u32)q.position_ms); wr(m,o+8,(u32)q.length_ms); wr(m,o+0xc,(u32)q.channels_playing); wr(m,o+0x10,(u32)q.instances_active); wr(m,o+0x14,(u32)n);
  wr(m,o+0x1c,q.project_id); wr(m,o+0x20,q.system_id); wrf(m,o+0x24,q.audibility); wr(m,o+0x28,inst?0:(u32)q.instances_active); if(guid) memcpy(m+guid,q.guid,16); return 0;
}
// 게임은 이벤트마다 DSP 줄을 떼어 제 묶음에 다시 꽂는다. osnd 에는 DSP 줄이 없으므로 받아 주고, 울림으로 가는 줄만 알아본다. setMix(0) 은 소리를 끄라는 뜻이 아니다.
API(ev_chgroup,2)   { uint32_t st=0; const u32 r=osnd_event_get_state(g_s,A(0),&st); wr(m,A(1),r||st&OSND_STATE_INFOONLY?0:grp_new(A(0))); return r; } // 정보용 손잡이에는 진짜 FMOD 도 빈 값을 준다
API(cg_dsphead,2)   { wr(m,A(1),grp_of(A(0))||A(0)==F_MASTER?A(0)+8:F_DSP); return 0; }
API(cg_nch,2)       { wr(m,A(1),0); return 0; }
API(cg_channel,3)   { wr(m,A(2),0); return E_PARAM; }
API(cg_ngroup,2)    { wr(m,A(1),0); return 0; }
API(cg_volume,2)    { return A(0)==F_MASTER?osnd_set_master_volume(g_s,AF(1)):0; }
API(cg_add,2)       { return 0; }
API(cg_release,1)   { Grp* g=grp_of(A(0)); if(g) g->used=0; return 0; }
API(dsp_output,4)   { wr(m,A(2),F_DSP); wr(m,A(3),F_CONN); return 0; }
API(dsp_input,4)    { wr(m,A(2),F_DSP); wr(m,A(3),F_CONN); return 0; }
API(dsp_ninput,2)   { wr(m,A(1),0); return 0; }
API(dsp_add,3)      { Grp *to=grp_of(A(0)), *from=grp_of(A(1)); wr(m,A(2),F_CONN);
  if(to&&from){ if(to->ev&&!from->ev) from->wet=1; else if(!to->ev&&from->ev) return osnd_event_set_reverb_send(g_s,from->ev,to->wet?1.f:0.f),0; } return 0; } // 묶음 → 믹서 이벤트, 이벤트 → 묶음
API(dsp_cut,2)      { return 0; }
API(dsp_cutall,3)   { Grp* g=grp_of(A(0)); if(g&&A(2)&0xff) g->wet=0; return 0; }
API(dsp_info,6)     { if(A(1)) m[A(1)]=0; for(int i=2;i<6;i++) wr(m,A(i),0); return 0; }
API(con_mix,2)      { return 0; }
API(con_levels,4)   { static int said; const int n=(int)A(3); const u32 p=A(2); float v[8]={0}; for(int i=0;p&&i<n&&i<8;i++) memcpy(&v[i],m+p+4*i,4); // 스피커 하나에 들어갈 입력별 크기. 믹서 설정은 전부 단위 행렬이다. 아닌 것이 오면 적어 둔다
  for(int i=0;i<n&&i<8;i++) if(v[i]!=((u32)i==A(1)?1.f:0.f)&&said<40){ said++; note("[SND] setLevels %u: %g %g %g %g %g %g",A(1),v[0],v[1],v[2],v[3],v[4],v[5]); break; } return 0; }
API(ch_levels,4)    { return 0; }
// System
API(sy_create_cg,3) { wr(m,A(2),grp_new(0)); return 0; }
API(sy_master,2)    { wr(m,A(1),F_MASTER); return 0; }
API(sy_softfmt,7)   { wr(m,A(1),48000); wr(m,A(2),2); wr(m,A(3),2); wr(m,A(4),8); wr(m,A(5),1); wr(m,A(6),16); return 0; }  // 48kHz, 16비트, 출력 2, 입력 최대 8, 직선 보간
API(sy_caps,6)      { wr(m,A(2),0); wr(m,A(3),48000); wr(m,A(4),48000); wr(m,A(5),2); return 0; }                          // 2 = 스테레오
API(sy_output,2)    { wr(m,A(1),0); return 0; }
API(sy_ok2,2)       { return 0; }
API(sy_ok3,3)       { return 0; }
API(sy_files,6)     { g_open=A(1); g_close=A(2); g_read=A(3); g_seek=A(4); note("[SND] file callbacks %x %x %x %x, block %u",g_open,g_close,g_read,g_seek,A(5)); return 0; }
API(sy_sound,5) {
  const u32 src=A(1), mode=A(2), ex=A(3), out=A(4); Snd* s=0; pthread_mutex_lock(&g_mx); for(int i=0;i<MaxSnd&&!s;i++) if(!g_snd[i].used){ s=&g_snd[i]; memset(s,0,sizeof *s); s->used=1; } pthread_mutex_unlock(&g_mx);
  wr(m,out,0); if(!s||!src) return E_MEMORY;
  if(mode&0x800){ s->bytes=ex?rd(m,ex+4):0; s->mem=s->bytes?malloc(s->bytes):0; if(!s->mem){ s->used=0; return E_MEMORY; } memcpy(s->mem,m+src,s->bytes); } else snprintf(s->file,sizeof s->file,"%s",(char*)m+src); // 0x800 = OPENMEMORY
  wr(m,out,F_SOUND+(u32)(s-g_snd)*16); return 0; }
API(so_release,1)   { Snd* s=snd_of(A(0)); if(!s) return E_HANDLE; bank_off(s); free(s->mem); memset(s,0,sizeof *s); return 0; }
API(fm_memory,6)    { return 0; } // 게임 힙을 안 쓴다. osnd 는 malloc
API(fm_debug,1)     { return 0; }
API(fm_create,1) {
  if(!g_s){ osnd_config c; memset(&c,0,sizeof c); c.size=sizeof c; c.io.open=f_open; c.io.read=f_read; c.io.seek=f_seek; c.io.close=f_close; c.sample_rate=48000; c.log=g_say; // 파일은 osnd_update 안에서 읽는다: 그래야 게스트 스레드다
    const u32 r=osnd_create(&c,&g_s); if(r){ note("[SND] osnd_create = %u",r); g_s=0; return r; } }
  wr(m,A(0),g_esys); return 0; }

// ---- 가상 함수표. 인자 수는 진짜 fmod_event.dll 에서 뽑았다(this 포함)
static const u8 N_SYS[41]={5,1,1,2,2,2,2,2,2,4,1,3,3,2,3,3,2,2,4,4,4,4,4,2,2,2,4,4,2,2,2,2,2,2,6,6,2,2,4,3,5}, N_PROJ[13]={1,3,4,4,2,4,4,2,6,2,2,2,5}, N_GROUP[18]={3,3,3,4,4,2,2,2,4,4,2,3,3,2,2,2,2,5}, N_CAT[20]={3,3,3,2,4,2,2,1,2,2,3,3,2,2,2,2,2,2,2,5};
static const u8* const N_OF[5]={0,N_SYS,N_PROJ,N_GROUP,N_CAT}; static const int N_CNT[5]={0,41,13,18,20};
static u32 sys_call(X86* R, u8* m, int k) {
  switch(k){
    case 0: out_start(); note("[SND] init: %u voices, flags %x",A(1),A(2)); return 0;
    case 1: out_stop(); { osnd_system* s=g_s; g_s=0; const u32 r=osnd_release(s); return r; }
    case 2: return osnd_update(g_s);
    case 3: snprintf(g_media,sizeof g_media,"%s",A(1)?(char*)m+A(1):""); note("[SND] media path '%s'",g_media); return 0;
    case 4: return 0;
    case 5: wr(m,A(1),0x00042807); return 0;
    case 7: wr(m,A(1),F_SYSTEM); return 0;
    case 9: { const u32 li=A(2), n=li&&rd(m,li)>=16?rd(m,li+12):0; if(!A(1)) return E_PARAM; if(!n){ note("[SND] load by name: %s",(char*)m+A(1)); return E_NOFILE; } return OUTO(3,T_PROJ,osnd_load_project_memory(g_s,m+A(1),n,&h_)); } // 게임은 늘 메모리로 준다
    case 10: { const u32 r=osnd_unload_all(g_s); sweep(m); return r; }
    case 11: return OUTO(2,T_PROJ,osnd_get_project(g_s,str(m,A(1)),&h_));
    case 12: return OUTO(2,T_PROJ,osnd_get_project_by_index(g_s,(int)A(1),&h_));
    case 13: return OUTI(1,osnd_get_num_projects(g_s,&h_));
    case 14: return OUTO(2,T_CAT,osnd_get_category(g_s,str(m,A(1)),&h_));
    case 15: return OUTO(2,T_CAT,osnd_get_category_by_index(g_s,(int)A(1),&h_)); // 끝을 넘으면 0 을 적어야 게임이 멈춘다
    case 17: return OUTI(1,osnd_get_num_categories(g_s,&h_));
    case 18: { char p[300]; snprintf(p,sizeof p,"%s",A(1)?(char*)m+A(1):""); char* q=strchr(p,'/'); wr(m,A(3),0); if(!q) return E_NOTFOUND; *q++=0; osnd_project j=0; const u32 r=osnd_get_project(g_s,p,&j); return r?r:OUTO(3,T_GROUP,osnd_project_get_group(g_s,j,q,&h_)); } // "프로젝트/그룹"
    case 19: return OUTH(3,osnd_get_event(g_s,str(m,A(1)),MODE(A(2)),&h_));
    case 20: return OUTH(3,osnd_event_get(g_s,A(1),MODE(A(2)),&h_));
    case 23: return OUTI(1,osnd_get_num_events(g_s,&h_));
    case 24: return osnd_set_reverb&&A(1)?osnd_set_reverb(g_s,m+A(1)):0;
    case 26: case 27: { const u32 props=A(2), out=A(3); int ix=0; if(!osnd_get_reverb_preset||!props) return E_NOTFOUND; const u32 r=k==26?osnd_get_reverb_preset(g_s,str(m,A(1)),0,m+props,&ix):osnd_get_reverb_preset(g_s,0,(int)A(1),m+props,&ix); if(!r){ if(k==26) wr(m,out,(u32)ix); } return r; }
    case 28: wr(m,A(1),0); return 0;
    case 32: return 0;
    case 33: wr(m,A(1),1); return 0;
    case 34: return A(1)?0:osnd_set_listener(g_s,vec(m,A(2)),vec(m,A(3)),vec(m,A(4)),vec(m,A(5)));
    case 35: { osnd_vec3 v[4]; memset(v,0,sizeof v); const u32 r=osnd_get_listener(g_s,&v[0],&v[1],&v[2],&v[3]); for(int i=0;i<4;i++) if(A(2+i)) memcpy(m+A(2+i),&v[i],12); return r; }
    case 38: { Snd* s=snd_of(A(3)); if(!s||!A(1)) return E_PARAM; char bn[64]; const u32 r=bank_on(s,bank_name(bn,(char*)m+A(1))); note("[SND] bank %s, %s %u = %u",s->bank,s->file[0]?s->file:"memory",s->bytes,r); return r; }
    case 39: { char bn[64]; Snd* s=A(1)?bank_of(bank_name(bn,(char*)m+A(1))):0; if(!s) return E_NOTFOUND; bank_off(s); return 0; }
  } return E_UNSUPPORTED;
}
static u32 proj_call(X86* R, u8* m, int k) { const u32 p=rd(m,A(0)+4);
  switch(k){
    case 0: { const u32 r=osnd_release_project(g_s,p); sweep(m); return r; }
    case 1: return OUTN(1,2,osnd_project_get_info(g_s,p,&x_,&s_));
    case 2: return OUTO(3,T_GROUP,osnd_project_get_group(g_s,p,str(m,A(1)),&h_));
    case 3: return OUTO(3,T_GROUP,osnd_project_get_group_by_index(g_s,p,(int)A(1),&h_));
    case 4: return OUTI(1,osnd_project_get_num_groups(g_s,p,&h_));
    case 5: return OUTH(3,osnd_project_get_event(g_s,p,str(m,A(1)),MODE(A(2)),&h_));
    case 6: return OUTH(3,osnd_project_get_event_by_project_id(g_s,p,A(1),MODE(A(2)),&h_));
    case 7: return OUTI(1,osnd_project_get_num_events(g_s,p,&h_));
    case 11: return osnd_project_stop_all(g_s,p,A(1)&0xff?1:0);
  } return E_UNSUPPORTED;
}
static u32 group_call(X86* R, u8* m, int k) { const u32 g=rd(m,A(0)+4);
  switch(k){
    case 0: return OUTN(1,2,osnd_group_get_info(g_s,g,&x_,&s_));
    case 1: return osnd_group_load_event_data(g_s,g);
    case 2: if(A(1)){ forget(A(1)); grp_end(A(1)); return osnd_event_release(g_s,A(1)); } return osnd_group_free_event_data(g_s,g); // 이벤트를 주면 그 재생 하나만 없앤다
    case 3: return OUTO(3,T_GROUP,osnd_group_get_group(g_s,g,str(m,A(1)),&h_));
    case 4: return OUTO(3,T_GROUP,osnd_group_get_group_by_index(g_s,g,(int)A(1),&h_));
    case 5: return OUTO(1,T_GROUP,osnd_group_get_parent_group(g_s,g,&h_));                      // 맨 위에서는 0: 게임이 이걸로 올라가기를 멈춘다
    case 6: return OUTO(1,T_PROJ,osnd_group_get_parent_project(g_s,g,&h_));
    case 7: return OUTI(1,osnd_group_get_num_groups(g_s,g,&h_));
    case 8: return OUTH(3,osnd_group_get_event(g_s,g,str(m,A(1)),MODE(A(2)),&h_));
    case 9: return OUTH(3,osnd_group_get_event_by_index(g_s,g,(int)A(1),MODE(A(2)),&h_));
    case 10: return OUTI(1,osnd_group_get_num_events(g_s,g,&h_));
    case 11: { u64 v[4]={0}; if(!osnd_group_get_property) return E_PARAM; const u32 r=osnd_group_get_property(g_s,g,str(m,A(1)),v); if(!r) wr(m,A(2),(u32)v[0]); return r; } // 진짜도 없으면 37
  } return E_UNSUPPORTED;
}
static u32 cat_call(X86* R, u8* m, int k) { const u32 c=rd(m,A(0)+4);
  switch(k){
    case 0: return OUTN(1,2,osnd_category_get_info(g_s,c,&x_,&s_));
    case 2: return OUTO(2,T_CAT,osnd_category_get_category_by_index(g_s,c,(int)A(1),&h_));
    case 3: return OUTI(1,osnd_category_get_num_categories(g_s,c,&h_));
    case 5: return OUTI(1,osnd_category_get_num_events(g_s,c,&h_));
    case 7: return osnd_category_stop_all(g_s,c);
    case 8: return osnd_category_set_volume(g_s,c,AF(1));
    case 9: { float v=1; const u32 r=osnd_category_get_volume(g_s,c,&v); wrf(m,A(1),v); return r; }
    case 10: return osnd_category_set_pitch(g_s,c,AF(1));
    case 12: return osnd_category_set_paused(g_s,c,A(1)&0xff?1:0);
    case 14: return osnd_category_set_mute(g_s,c,A(1)&0xff?1:0);
    case 16: wr(m,A(1),F_GROUP); return 0;
  } return E_UNSUPPORTED;
}
static void virtual_call(X86* R, u8* m, u32 id) {
  static const char* const C[5]={0,"EventSystem","EventProject","EventGroup","EventCategory"}; const int cls=(int)(id>>8), k=(int)(id&255), n=N_OF[cls][k]; char b[40]; snprintf(b,sizeof b,"%s.%d",C[cls],k);
  Frame f=enter(R,m); u32 v=E_HANDLE; if(g_s) v=cls==T_SYS?sys_call(R,m,k):cls==T_PROJ?proj_call(R,m,k):cls==T_GROUP?group_call(R,m,k):cat_call(R,m,k); leave(R,f,b,v,n);
}

// ---- 끼우기
static const struct { const char* name; Guest fn; } TABLE[]={
  {"?set3DAttributes@Event@",ev_3d},{"?getInfo@EventParameter@",pa_info},{"?getParameterByIndex@Event@",ev_paramat},{"?getNumParameters@Event@",ev_nparam},{"?setCallback@Event@",ev_callback},
  {"?getCategory@Event@",ev_category},{"?getPropertyByIndex@Event@",ev_propat},{"?getProperty@Event@",ev_prop},{"?getChannelGroup@Event@",ev_chgroup},{"?setVolume@Event@",ev_volume},{"?setPropertyByIndex@Event@",ev_setpropat},
  {"?setPitch@Event@",ev_pitch},{"?getParameter@Event@",ev_param},{"?setValue@EventParameter@",pa_set},{"?getValue@EventParameter@",pa_get},{"?getInfo@Event@",ev_info},{"?start@Event@",ev_start},{"_FMOD_EventSystem_Create@4",fm_create},
  {"?getPaused@Event@",ev_getpaused},{"?stop@Event@",ev_stop},{"?setPaused@Event@",ev_paused},{"?setMute@Event@",ev_mute},{"?getState@Event@",ev_state},{"?getParentGroup@Event@",ev_group},
  {"?getNumChannels@ChannelGroup@",cg_nch},{"?getChannel@ChannelGroup@",cg_channel},{"?getSoftwareFormat@System@",sy_softfmt},{"?setSpeakerLevels@Channel@",ch_levels},{"?release@Sound@",so_release},{"?getNumGroups@ChannelGroup@",cg_ngroup},
  {"?getInfo@DSP@",dsp_info},{"?setLevels@DSPConnection@",con_levels},{"?createSound@System@",sy_sound},{"?setVolume@ChannelGroup@",cg_volume},{"?setFileSystem@System@",sy_files},{"?getDSPHead@ChannelGroup@",cg_dsphead},
  {"?getOutput@DSP@",dsp_output},{"?setMix@DSPConnection@",con_mix},{"?addInput@DSP@",dsp_add},{"?getNumInputs@DSP@",dsp_ninput},{"?getInput@DSP@",dsp_input},{"?setAdvancedSettings@System@",sy_ok2},{"?getDriverCaps@System@",sy_caps},
  {"?setDSPBufferSize@System@",sy_ok3},{"?getMasterChannelGroup@System@",sy_master},{"?createChannelGroup@System@",sy_create_cg},{"?addGroup@ChannelGroup@",cg_add},{"?release@ChannelGroup@",cg_release},{"_FMOD_Debug_SetLevel@4",fm_debug},
  {"_FMOD_Memory_Initialize@24",fm_memory},{"?getOutputHandle@System@",sy_output},{"?setSpeakerMode@System@",sy_ok2},{"?disconnectAll@DSP@",dsp_cutall},{"?disconnectFrom@DSP@",dsp_cut},{"?setStreamBufferSize@System@",sy_ok3} };
enum { NTABLE = sizeof TABLE/sizeof *TABLE }; _Static_assert(0x1000+16*MaxSnd<=0x3000,"sounds overlap groups"); _Static_assert(NTABLE==55,"55 imports");
typedef struct Import { u64 a; const char* dll; const char* name; u16 ord; u8 by_ord; u8 pad[5]; } Import; _Static_assert(sizeof(Import)==32&&offsetof(Import,dll)==8&&offsetof(Import,name)==16&&offsetof(Import,ord)==24,"import record");
static int seek_lib(struct dl_phdr_info* i, size_t n, void* p) {
  const char* s=strrchr(i->dlpi_name,'/'); if(strcmp(s?s+1:i->dlpi_name,"libds1pc.so")) return 0;
  for(int k=0;k<i->dlpi_phnum;k++) if(i->dlpi_phdr[k].p_type==PT_LOAD&&(i->dlpi_phdr[k].p_flags&PF_X)&&i->dlpi_phdr[k].p_memsz==TEXTEND) g_so=(u8*)i->dlpi_addr; return 1; }

// 게임이 소리를 처음 켜기 전에(첫 Direct3DCreate9 때면 된다) 한 번 부른다. trace = 앞의 몇 번을 기록할지. 성공 1.
__attribute__((visibility("default"))) int odin_fmod_install(void (*log)(const char*), int trace) {
  if(g_esys) return 1; g_say=log; g_trace=trace; g_dbg=trace>0; dl_iterate_phdr(seek_lib,0); if(!g_so){ note("[SND] libds1pc.so is not the known build"); return 0; }
  g_run=((u8*(*)(void))(g_so+GETRT))(); u8* m=guest_base(); if(!g_run||!m){ note("[SND] the game is not loaded yet"); return 0; }
  if(rd(m,MGR)||m[SOUNDOFF]){ note("[SND] too late: manager %x, sound off %d",rd(m,MGR),m[SOUNDOFF]); return 0; }
  const Import* im=*(Import**)(g_run+0xb8); const size_t n=*(Import**)(g_run+0xc0)-im; Guest* h=*(Guest**)(g_run+0xd0); const size_t nh=*(Guest**)(g_run+0xd8)-h; int id[NTABLE], ok=0;
  for(int t=0;t<NTABLE;t++){ id[t]=-1; for(size_t i=0;i<n&&i<nh;i++) if(!im[i].by_ord&&im[i].dll&&im[i].name&&!strncasecmp(im[i].dll,"fmod",4)&&!strncmp(im[i].name,TABLE[t].name,strlen(TABLE[t].name))){ id[t]=(int)i; ok++; break; } if(id[t]<0) note("[SND] import not found: %s",TABLE[t].name); }
  if(ok!=NTABLE){ note("[SND] only %d of %d imports, nothing changed",ok,(int)NTABLE); return 0; }
  g_fake=galloc(m,0x3000+16*MaxGrp); for(int c=T_SYS;c<=T_CAT;c++) g_vt[c]=((u32(*)(u8*,u32,void(*)(X86*,u8*,u32),u32))(g_so+MAKEVT))(m,(u32)N_CNT[c],virtual_call,(u32)c<<8);
  const u32 e=galloc(m,64); if(!g_fake||!e||!g_vt[1]||!g_vt[2]||!g_vt[3]||!g_vt[4]) return 0; wr(m,e,g_vt[T_SYS]); g_esys=e;
  for(int t=0;t<NTABLE;t++) __atomic_store_n(&h[id[t]],TABLE[t].fn,__ATOMIC_RELEASE);
  note("[SND] %d imports replaced, event system at %x",ok,e); return 1;
}
__attribute__((visibility("default"))) void odin_fmod_pause(int on) { g_out.paused=on; } // 앱이 뒤로 가면 1, 돌아오면 0
// 앱(PcGameActivity.odinSoundPause)이 부른다
__attribute__((visibility("default"))) void Java_com_dfdx047_bonfire_game_PcGameActivity_odinSoundPause(void* env, void* self, unsigned char on) { odin_fmod_pause(on); }
