// SPDX-License-Identifier: GPL-3.0-only
// odin-lite: puts the recompiled functions in front of the ones in libds1pc.so, at run time and without touching the file.
#define _GNU_SOURCE
#include "fast.h"
#include <android/log.h>
#include <android/fdsan.h>
#include <errno.h>
#include <link.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
_Static_assert(offsetof(X86,fsbase)==0x2c&&offsetof(X86,st)==0x30&&offsetof(X86,tag)==0x70&&offsetof(X86,cw)==0x78&&offsetof(X86,top)==0x7e&&offsetof(X86,x)==0x80,"layout");
enum { MaxRoot = 600, GETRT = 0x54b0e18, CALLRT = 0x54b296c, TEXTEND = 0x550a220 };
static void (*g_log)(const char*); static volatile int g_mode = 0; static u8* g_lib; static u8* g_rt;
static Guest g_orig[MaxRoot]; static int g_n; static volatile u64 g_calls[MaxRoot], g_bad[MaxRoot], g_skip[MaxRoot]; static int g_said[MaxRoot]; static Guest g_ext[8192]; static volatile u64 g_miss[MaxRoot]; static volatile int g_top; static volatile u32 g_soft[MaxRoot]; static volatile u64 g_softn[MaxRoot]; static u64 g_sx[MaxRoot][2]; static volatile u64 g_eax[MaxRoot]; static volatile u32 g_seen[MaxRoot]; static void* g_slot[MaxRoot];
static void say(const char* f, ...) { char b[700]; va_list a; va_start(a,f); vsnprintf(b,sizeof b,f,a); va_end(a); if(g_log) g_log(b); }

static Guest lookup(u32 va) { // the runtime's own table: index by guest address, then function pointers
  u32 lo=*(u32*)(g_rt+0x30), n=*(u32*)(g_rt+0x34); if(va-lo>=n) return 0;
  u32 i=(*(u32**)(g_rt+0x38))[va-lo]; return i?(*(Guest**)(g_rt+0x50))[i]:0;
}

static inline void load(C* c, X86* R, int need) {
  c->eax=R->r[0];c->ecx=R->r[1];c->edx=R->r[2];c->ebx=R->r[3];c->esp=R->r[4];c->ebp=R->r[5];c->esi=R->r[6];c->edi=R->r[7];
  c->fs=R->fsbase; c->cw=R->cw; c->rt=R; for(int i=0;i<8;i++){c->xl[i]=R->x[2*i];c->xh[i]=R->x[2*i+1];}
  for(int i=0;i<need;i++) c->f[i]=R->st[(R->top+i)&7];
}
static inline void store(X86* R, const C* c, int net, int need) {
  R->r[0]=c->eax;R->r[1]=c->ecx;R->r[2]=c->edx;R->r[3]=c->ebx;R->r[4]=c->esp;R->r[5]=c->ebp;R->r[6]=c->esi;R->r[7]=c->edi; R->cw=(u16)c->cw;
  for(int i=0;i<8;i++){R->x[2*i]=c->xl[i];R->x[2*i+1]=c->xh[i];}
  for(int i=0;i<-net;i++) R->tag[(R->top+i)&7]=3;
  R->top=(u8)((R->top-net)&7); for(int i=0;i<net+need;i++){R->st[(R->top+i)&7]=c->f[i];R->tag[(R->top+i)&7]=0;}
}
void odin_ext(C* c, u8* m, u32 va, int slot, int net, int need, u32 site) {
  X86* R=c->rt; Guest f=g_ext[slot]; if(!f) f=g_ext[slot]=lookup(va);
  if(!f){say("[ODIN-FAST] missing %x",va);abort();}
  const u8 top=R->top; // give the callee its x87 arguments, then take the result back
  store(R,c,need,0); for(int i=0;i<need;i++) R->st[(R->top+i)&7]=c->f[i]; R->eip=site; f(R,m);
  if(R->top!=((top-net-need)&7)&&g_top++<40) say("[ODIN-FAST] stack %x: top %d now %d expected %d",va,top,R->top,(top-net-need)&7);
  load(c,R,net+need); for(int i=0;i<net+need;i++) R->tag[(R->top+i)&7]=3; R->top=top;
}

// Calls through a register or a virtual table. The runtime's table is 50 MB wide, so two of its reads miss the cache on almost every call, and calls
// into the Direct3D objects also took a lock. g_ic remembers what an address leads to; this never changes while the game runs, and one 64-bit word per
// entry keeps it consistent between threads. Only used in mode 1, so that the other modes still go through g_slot.
//   low half: guest address   high half: 0x80000000|root, or offset in libds1pc.so, or for 0x7e...... (offset/4)<<7|method
enum { MaxIc = 8192, RDLOCK = 0x54c5374, RDUNLOCK = 0x54c53a0, APITAB = 0x55ce108, APILOCK = 0x55ce138 };
static u64 g_ic[MaxIc]; static volatile int g_direct; static u64 g_icmiss; static int g_plain; static int held(u32 va);
typedef struct ApiRow { void (*fn)(X86*,u8*,u32); u32 slot, pad; } ApiRow;
static inline u32 ichash(u32 va) { return ((va>>2)^(va>>13))&(MaxIc-1); }
static __attribute__((noinline)) u64 resolve(u32 va) {
  u32 x=0; g_icmiss++;
  if(va>>24==0x7e) {
    ((void(*)(void*))(g_lib+RDLOCK))(g_lib+APILOCK); ApiRow *b=((ApiRow**)(g_lib+APITAB))[0], *e=((ApiRow**)(g_lib+APITAB))[1], w={0}; const u32 i=(va-0x7e000000u)>>2; if(i<(u64)(e-b)) w=b[i];
    ((void(*)(void*))(g_lib+RDUNLOCK))(g_lib+APILOCK); const u64 o=(u64)((u8*)w.fn-g_lib); if(!w.fn||o>=TEXTEND||o&3||w.slot>127) return 0; x=(u32)(o>>2)<<7|w.slot;
  } else {
    int r=-1; for(int i=0;i<g_n;i++) if(odin_fast_roots[i].va==va&&g_orig[i]&&!held(va)&&!odin_fast_roots[i].need){ r=i; break; }
    if(r>=0) x=0x80000000u|(u32)r; else { const u64 o=(u64)((u8*)lookup(va)-g_lib); if(o>=TEXTEND) return 0; x=(u32)o; }
  }
  const u64 v=va|(u64)x<<32; __atomic_store_n(&g_ic[ichash(va)],v,__ATOMIC_RELAXED); return v;
}
void odin_exti(C* c, u8* m, u32 va, int net, u32 site) {
  X86* R=c->rt; Guest f=0; const u32 kind=va>>24;
  if(g_direct&&kind!=0x7f) {
    u64 e=__atomic_load_n(&g_ic[ichash(va)],__ATOMIC_RELAXED); if((u32)e!=va) e=resolve(va); const u32 x=(u32)(e>>32);
    if(e&&kind==0x7e) { // a method of a host object: takes its arguments from the stack, uses no xmm or x87 register
      R->r[0]=c->eax;R->r[1]=c->ecx;R->r[2]=c->edx;R->r[3]=c->ebx;R->r[4]=c->esp;R->r[5]=c->ebp;R->r[6]=c->esi;R->r[7]=c->edi;R->cw=(u16)c->cw;R->eip=site;
      ((void(*)(X86*,u8*,u32))(g_lib+((u64)(x>>7)<<2)))(R,m,x&127);
      c->eax=R->r[0];c->ecx=R->r[1];c->edx=R->r[2];c->ebx=R->r[3];c->esp=R->r[4];c->ebp=R->r[5];c->esi=R->r[6];c->edi=R->r[7]; return;
    }
    if(e&&x>>31) { const Root* q=&odin_fast_roots[x&0xffff]; if(q->net==net){ q->fn(c,m); return; } f=q->entry; }
    else if(e) f=(Guest)(g_lib+x);
  } else if(kind==0x7f) { // import table of the game
    Guest *b=*(Guest**)(g_rt+0xd0), *t=*(Guest**)(g_rt+0xd8); const u32 i=(va-0x7f000000u)>>2; if(i<(u64)(t-b)) f=b[i];
  } else f=lookup(va);
  const u8 top=R->top; store(R,c,0,0); R->eip=site; if(f) f(R,m); else ((void(*)(u8*,X86*,u8*,u32))(g_lib+CALLRT))(g_rt,R,m,va); /* system functions */
  if(R->top!=((top-net)&7)&&g_top++<40) say("[ODIN-FAST] stack indirect %x from %x: gives %d, expected %d",va,site,(top-R->top)&7,net); load(c,R,net); for(int i=0;i<net;i++) R->tag[(R->top+i)&7]=3; R->top=top;
}

// ---- comparison: the new code runs first on a shadow copy, then the original runs for real
typedef struct Page { u32 at; u8 data[4096]; u8 set[512]; } Page;
typedef struct Shadow { u8* m; int n; short hash[1024]; Page* p; jmp_buf out; } Shadow;
static volatile int g_dense; static __thread Shadow* t_s; static __thread Shadow* t_all[12]; static __thread int t_depth; enum { MaxPage = 300 };
void odin_skip(void) { longjmp(t_s->out,1); }
static Page* page(u32 a, int make) {
  Shadow* s=t_s; u32 k=a>>12, h=(k*2654435761u)>>22;
  for(;;h=(h+1)&1023){ int i=s->hash[h]; if(i<0) break; if(s->p[i].at==k) return &s->p[i]; }
  if(!make) return 0; if(s->n==MaxPage) longjmp(s->out,2);
  Page* p=&s->p[s->n]; p->at=k; memcpy(p->data,s->m+((u64)k<<12),4096); memset(p->set,0,512); s->hash[h]=(short)s->n++; return p;
}
u64 sh_load(u32 a, int n) { u64 v=0; for(int i=0;i<n;){ Page* p=page(a+i,g_dense); u32 o=(a+i)&4095; int k=n-i; if(k>(int)(4096-o))k=4096-o; memcpy((u8*)&v+i,p?p->data+o:t_s->m+(u32)(a+i),k); i+=k; } return v; }
void sh_store(u32 a, u64 v, int n) { for(int i=0;i<n;i++){ Page* p=page(a+i,1); u32 o=(a+i)&4095; p->data[o]=((u8*)&v)[i]; p->set[o>>3]|=1<<(o&7); } }
void sh_fill(u32 d, u32 v, u32 n) { for(u32 i=0;i<n;i++) sh_store(d+4*i,v,4); } // n words
void sh_move(u32 d, u32 s, u32 n) { if(d-s>=n) for(u32 i=0;i<n;i++) sh_store(d+i,sh_load(s+i,1),1); else for(u32 i=n;i-->0;) sh_store(d+i,sh_load(s+i,1),1); }
void odin_noexti(void) { say("[ODIN-FAST] a call that must not happen"); abort(); }
void odin_badsp(u32 a) { static int n; if(n++<40) say("[ODIN-FAST] stack pointer is not what was computed at %x",a); }
typedef struct Rule { volatile int seen; int esp, top; u8 keep[8]; } Rule; static Rule g_rule[MaxRoot]; static volatile u64 g_guard[MaxRoot], g_broke[MaxRoot];
static void guard(int r, X86* R, u8* m) {
  Rule* q=&g_rule[r]; u32 a[8]; memcpy(a,R->r,32); const int top=R->top, learn=q->seen<8; if(learn) g_orig[r](R,m); else odin_fast_roots[r].entry(R,m);
  const int de=(int)(R->r[4]-a[4]), dt=(R->top-top)&7;
  if(learn){ if(!q->seen){ q->esp=de; q->top=dt; memset(q->keep,1,8); } for(int i=0;i<8;i++) if(R->r[i]!=a[i]) q->keep[i]=0; q->seen++; return; }
  int bad=de!=q->esp||dt!=q->top; for(int i=3;i<8;i++) if(i!=4&&q->keep[i]&&R->r[i]!=a[i]) bad|=2<<i; g_guard[r]++;
  if(bad){ g_broke[r]++; if(g_said[r]++<3) say("[ODIN-FAST] broke %x: %x esp %d/%d top %d/%d",odin_fast_roots[r].va,bad,de,q->esp,dt,q->top); } }
void odin_check(int r, X86* R, u8* m) {
  if(g_mode==4){ guard(r,R,m); return; }
  const u32 seen=g_seen[r]++; if(t_depth>=12||!g_dense&&(seen>200&&(seen&255)||(seen>4000&&(seen&8191)))){ g_orig[r](R,m); return; }
  if(!t_all[t_depth]){ t_all[t_depth]=calloc(1,sizeof(Shadow)); t_all[t_depth]->p=malloc(sizeof(Page)*MaxPage); }
  Shadow* s=t_s=t_all[t_depth]; s->m=m; s->n=0; memset(s->hash,-1,sizeof s->hash); C c; load(&c,R,odin_check_roots[r].need); const u32 sp=R->r[4];
  if(setjmp(s->out)){ g_skip[r]++; t_depth++; g_orig[r](R,m); t_depth--; return; }
  odin_check_roots[r].fn(&c,m); t_depth++; g_orig[r](R,m); t_depth--; g_calls[r]++;
  int bad=0; char b[400]; int o=0; static const char* N[]={"eax","ecx","edx","ebx","esp","ebp","esi","edi"}; const u32 G[]={c.eax,c.ecx,c.edx,c.ebx,c.esp,c.ebp,c.esi,c.edi};
  for(int i=0;i<8;i++) if(i!=1&&i!=2&&G[i]!=R->r[i]){ if(i==0) g_eax[r]++; else bad++; if(o<300) o+=snprintf(b+o,sizeof b-o," %s %x/%x",N[i],G[i],R->r[i]); }
  if(odin_check_roots[r].net+odin_check_roots[r].need>0&&memcmp(&c.f[0],&R->st[R->top&7],8)){ bad++; o+=snprintf(b+o,sizeof b-o," st0 %g/%g",c.f[0],R->st[R->top&7]); }
  int diff=0,total=0; for(int i=0;i<s->n;i++){ Page* p=&s->p[i]; const u8* q=m+((u64)p->at<<12); for(u32 k=0;k<4096;k++) if(p->set[k>>3]>>(k&7)&1){ const u32 a=(p->at<<12)+k; if(a<sp&&a>sp-0x40000) continue; total++;
    if(p->data[k]!=q[k]){ u32 ui,uj; memcpy(&ui,p->data+(k&~3u),4); memcpy(&uj,q+(k&~3u),4); if((ui&0x7fffffff)>0x7f800000&&(uj&0x7fffffff)>0x7f800000) continue; if(!diff++&&o<300){ float x,y; memcpy(&x,p->data+(k&~3u),4); memcpy(&y,q+(k&~3u),4); o+=snprintf(b+o,sizeof b-o," mem %x %g/%g",a&~3u,x,y); } } } }
  if(g_dense) for(int i=0;i<s->n;i++){ Page* p=&s->p[i]; const u8* q=m+((u64)p->at<<12); if(memcmp(p->data,q,4096)) for(u32 k=0;k<4096;k+=4) if(!(p->set[k>>3]>>(k&7)&15)&&*(u32*)(p->data+k)!=*(u32*)(q+k)){ // written by the original only
    const u32 a=(p->at<<12)+k; if(a<sp&&a>sp-0x40000) continue; if(g_said[r]++<6) say("[ODIN-FAST] missed %x: %x was %x is %x eax %x",odin_check_roots[r].va,a,*(u32*)(p->data+k),*(u32*)(q+k),R->r[0]); g_miss[r]++; break; } }
  u32 soft=0; if(G[0]!=R->r[0]) soft|=1; if(G[1]!=R->r[1]) soft|=2; if(G[2]!=R->r[2]) soft|=4; // caller-saved registers: may be garbage, reported apart
  for(int i=0;i<8;i++){ if(c.xl[i]!=R->x[2*i]) soft|=0x100<<i; if(c.xh[i]!=R->x[2*i+1]) soft|=0x10000<<i; }
  if(soft){ g_soft[r]|=soft; g_softn[r]++; for(int i=0;i<8;i++) if(soft>>(8+i)&1&&!g_sx[r][0]){ g_sx[r][0]=c.xl[i]; g_sx[r][1]=R->x[2*i]; } }
  if(bad||diff){ g_bad[r]++; if(g_said[r]++<4) say("[ODIN-FAST] differs %x:%s bytes %d/%d",odin_check_roots[r].va,b,diff,total); }
}
static void select_list(void) { // test aid: only the listed functions
  static u8 on[MaxRoot]; memset(on,0,sizeof on); FILE* f=fopen("/sdcard/Android/data/com.odinlite.darksouls/files/odin_fastlist.txt","r"); u32 a; int n=0; if(f){ while(fscanf(f,"%x",&a)==1) for(int i=0;i<g_n;i++) if(odin_fast_roots[i].va==a){ on[i]=1; n++; } fclose(f); }
  for(int i=0;i<g_n;i++) if(g_orig[i]) __atomic_store_n(&g_slot[i],(void*)(on[i]?(g_mode==5?odin_check_roots:odin_fast_roots)[i].entry:g_orig[i]),__ATOMIC_RELEASE); say("[ODIN-FAST] list %d",n); }
static const u32 g_hold[]={
#include "hold.inc"
0}; static int held(u32 va){ for(int i=0;g_hold[i];i++) if(g_hold[i]==va) return 1; return 0; } // kept on the original code
__attribute__((constructor)) static void early(void){ android_fdsan_set_error_level(ANDROID_FDSAN_ERROR_LEVEL_DISABLED); } // the game reopens stderr, which Android 11 may abort on
static void select_all(int mode) { if(mode==3||mode==5){ select_list(); return; } for(int i=0;i<g_n;i++) if(g_orig[i]) __atomic_store_n(&g_slot[i],(void*)(mode==1&&!held(odin_fast_roots[i].va)?odin_fast_roots[i].entry:mode==2||mode==4?odin_check_roots[i].entry:g_orig[i]),__ATOMIC_RELEASE); }
__attribute__((visibility("default"))) void odin_fast_mode(int mode) {
  if(mode==6||mode==7){ g_plain=mode==6; g_direct=g_mode==1&&!g_plain; say("[ODIN-FAST] direct %d, misses %llu",g_direct,(unsigned long long)g_icmiss); return; } // test aid: 6 the slow way for calls, 7 back
  if(mode==9){ FILE* f=fopen("/sdcard/Android/data/com.odinlite.darksouls/files/odin_fastcheck.txt","w"); if(!f) return; int n=0; // address, compared, different, skipped, different eax only
    for(int i=0;i<g_n;i++) if(g_calls[i]||g_skip[i]||g_guard[i]){ n++; fprintf(f,"%x %llu %llu %llu %llu %llu %llu %x %llu %llx %llx\n",odin_fast_roots[i].va,(unsigned long long)g_calls[i],(unsigned long long)g_bad[i],(unsigned long long)g_skip[i],(unsigned long long)g_eax[i],(unsigned long long)g_guard[i],(unsigned long long)g_broke[i],g_soft[i],(unsigned long long)g_softn[i],(unsigned long long)g_sx[i][0],(unsigned long long)g_sx[i][1]); } fclose(f); say("[ODIN-FAST] report %d",n); return; }
  if(mode==8){ FILE* f=fopen("/sdcard/Android/data/com.odinlite.darksouls/files/odin_fastmap.bin","wb"); if(!f) return; const u32 lo=*(u32*)(g_rt+0x30), n=*(u32*)(g_rt+0x34); int k=0;
    for(u32 i=0;i<n;i++){ u8* p=(u8*)lookup(lo+i); if(p){ u32 e[2]={lo+i,(u32)(p-g_lib)}; fwrite(e,8,1,f); k++; } } fclose(f); say("[ODIN-FAST] map %d",k); return; }
  g_direct=0; g_mode=mode; g_dense=mode==5; if(mode==5) memset(g_said,0,sizeof g_said); select_all(mode); g_direct=mode==1&&!g_plain; say("[ODIN-FAST] mode %d, direct %d, misses %llu",mode,g_direct,(unsigned long long)g_icmiss);
}

static int found(struct dl_phdr_info* i, size_t n, void* p) { (void)n; (void)p;
  const char* s=strrchr(i->dlpi_name,'/'); if(strcmp(s?s+1:i->dlpi_name,"libds1pc.so")) return 0;
  for(int k=0;k<i->dlpi_phnum;k++) if(i->dlpi_phdr[k].p_type==PT_LOAD&&(i->dlpi_phdr[k].p_flags&PF_X)&&i->dlpi_phdr[k].p_memsz==TEXTEND) g_lib=(u8*)i->dlpi_addr;
  return 1; }
// The linker reserves the 12 KB between the code and the data segment of the library and leaves them unused.
static u8* room(size_t size) { u8* p=g_lib+((TEXTEND+4095)&~4095); if(size>0x3000) return 0;
  p=mmap(p,0x3000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0); return p==MAP_FAILED?0:p; }
static u32 branch(const u8* from, const u8* to) { return 0x14000000u|((u32)((to-from)>>2)&0x3ffffffu); }
static int fast_install(void (*log)(const char*), int mode) {
  g_log=log; dl_iterate_phdr(found,0); if(!g_lib){ say("[ODIN-FAST] libds1pc.so is not the known build"); return 0; }
  g_rt=((u8*(*)(void))(g_lib+GETRT))(); while(odin_fast_roots[g_n].va) g_n++; if(g_n>MaxRoot) return 0;
  const size_t sz=(g_n*20+4095)&~4095ull; u8* t=room(sz); if(!t){ say("[ODIN-FAST] no room near the game code"); return 0; }
  u8* at[MaxRoot]; int ok=0; memset(at,0,sizeof at);
  for(int i=0;i<g_n;i++){ u8* a=(u8*)lookup(odin_fast_roots[i].va); if(a<g_lib||a>=g_lib+TEXTEND){ say("[ODIN-FAST] %x is not in the table",odin_fast_roots[i].va); continue; }
    const u32 w=*(u32*)a; if((w&0x1f000000)==0x10000000||(w&0x7c000000)==0x14000000||(w&0x7e000000)==0x34000000||(w&0x7e000000)==0x36000000||(w&0xff000010)==0x54000000||(w&0x3b000000)==0x18000000) continue;
    u32* q=(u32*)(t+i*20); // new entry: jump through g_slot; old entry: first instruction, then the rest of the original
    const u64 sl=(u64)&g_slot[i]; const i64 pg=(i64)(sl>>12)-(i64)((u64)q>>12); if(pg<-(1<<20)||pg>=(1<<20)){ say("[ODIN-FAST] too far"); return 0; }
    q[0]=0x90000010u|((u32)(pg&3)<<29)|((u32)((pg>>2)&0x7ffff)<<5); q[1]=0xf9400210u|((u32)((sl&4095)>>3)<<10); q[2]=0xd61f0200u; q[3]=w; q[4]=branch((u8*)&q[4],a+4);
    g_orig[i]=(Guest)&q[3]; at[i]=a; }
  select_all(mode); __builtin___clear_cache((char*)t,(char*)t+sz); if(mprotect(t,sz,PROT_READ|PROT_EXEC)){ say("[ODIN-FAST] mprotect %d",errno); return 0; }
  for(int i=0;i<g_n;i++) if(at[i]){ u8* pg=(u8*)((u64)at[i]&~4095ull); u8* c=mmap(0,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0); if(c==MAP_FAILED) break; memcpy(c,pg,4096);
    for(int k=i;k<g_n;k++) if(at[k]&&(u8*)((u64)at[k]&~4095ull)==pg){ *(u32*)(c+(at[k]-pg))=branch(at[k],t+k*20); at[k]=0; ok++; }
    __builtin___clear_cache((char*)c,(char*)c+4096); if(mprotect(c,4096,PROT_READ|PROT_EXEC)||mremap(c,4096,4096,MREMAP_MAYMOVE|MREMAP_FIXED,pg)==MAP_FAILED){ say("[ODIN-FAST] page %d",errno); break; }
    __builtin___clear_cache((char*)pg,(char*)pg+4096); }
  g_mode=mode; g_direct=mode==1; say("[ODIN-FAST] %d of %d functions, mode %d",ok,g_n,mode); return ok;
}
int odin_fmod_install(void (*log)(const char*), int trace);
// Also brings up the sound (fmodhost.c). A file named odin_nosound in the app folder keeps the silent stub.
__attribute__((visibility("default"))) int odin_fast_install(void (*log)(const char*), int mode) {
  const int r=mode?fast_install(log,mode):0;
  if(access("/sdcard/Android/data/com.odinlite.darksouls/files/odin_nosound",F_OK)) { int n=0; FILE* f=fopen("/sdcard/Android/data/com.odinlite.darksouls/files/odin_snddebug","r"); if(f){ if(fscanf(f,"%d",&n)!=1) n=300; fclose(f); } odin_fmod_install(log,n); } else if(log) log("[SND] off by file");
  return r;
}
