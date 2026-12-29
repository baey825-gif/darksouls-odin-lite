// SPDX-License-Identifier: GPL-3.0-only
// odin-lite: hot Dark Souls functions recompiled from the original x86 code. Built twice: normal and with -DCHECK
// (stores go to a shadow copy so that the result can be compared with the original function).
#include "fast.h"
typedef u16 __attribute__((aligned(1),may_alias)) u16u; typedef u32 __attribute__((aligned(1),may_alias)) u32u; typedef u64 __attribute__((aligned(1),may_alias)) u64u;
#define INL inline __attribute__((always_inline))
#define NOINL __attribute__((noinline))
static INL u32 FB(float f){u32 u;__builtin_memcpy(&u,&f,4);return u;} static INL float BF(u32 u){float f;__builtin_memcpy(&f,&u,4);return f;}
static INL u64 DB(double f){u64 u;__builtin_memcpy(&u,&f,8);return u;} static INL double BD(u64 u){double f;__builtin_memcpy(&f,&u,8);return f;}
#define A(e) ((u32)(e))
#ifdef CHECK
#define L8(a) sh_load(A(a),1)
#define L16(a) sh_load(A(a),2)
#define L32(a) ((u32)sh_load(A(a),4))
#define L64(a) sh_load(A(a),8)
#define S8(a,v) sh_store(A(a),(v),1)
#define S16(a,v) sh_store(A(a),(v),2)
#define S32(a,v) sh_store(A(a),(v),4)
#define S64(a,v) sh_store(A(a),(v),8)
#else
#define L8(a) (*(u8*)(m+A(a)))
#define L16(a) (*(u16u*)(m+A(a)))
#define L32(a) (*(u32u*)(m+A(a)))
#define L64(a) (*(u64u*)(m+A(a)))
#define S8(a,v) (*(u8*)(m+A(a))=(u8)(v))
#define S16(a,v) (*(u16u*)(m+A(a))=(u16)(v))
#define S32(a,v) (*(u32u*)(m+A(a))=(u32)(v))
#define S64(a,v) (*(u64u*)(m+A(a))=(u64)(v))
#endif
#define LF(a) ((double)BF((u32)L32(a)))
#define LD(a) BD(L64(a))
#define SF32(a,v) S32(a,FB((float)(v)))
#define SD(a,v) S64(a,DB(v))
#define PAR(r) ((0x9669u>>((((u32)(r))^(((u32)(r))>>4))&15))&1)
#define FLG(a,b) do{double _x=(a),_y=(b);u32 _u=__builtin_isunordered(_x,_y);ZF=(_x==_y)|_u;PF=_u;CF=(_x<_y)|_u;SF=OF=LT=0;}while(0)
static INL u32 FC(double a,double b){return __builtin_isunordered(a,b)?0x4500u:a<b?0x100u:a==b?0x4000u:0u;}
static INL double RND(double x,u32 cw){switch((cw>>10)&3){case 0:return __builtin_rint(x);case 1:return __builtin_floor(x);case 2:return __builtin_ceil(x);default:return __builtin_trunc(x);}}
static INL i64 FI64(double x,u32 cw){x=RND(x,cw);return x>=-9223372036854775808.0&&x<9223372036854775808.0?(i64)x:(i64)0x8000000000000000ull;}
static INL i32 FI32(double x,u32 cw){x=RND(x,cw);return x>=-2147483648.0&&x<2147483648.0?(i32)x:(i32)0x80000000u;}
static INL i32 FI16(double x,u32 cw){x=RND(x,cw);return x>=-32768.0&&x<32768.0?(i32)x:-32768;}
static INL u32 TI(double x){return x>-2147483649.0&&x<2147483648.0?(u32)(i32)x:0x80000000u;}
#define PS(a,b,op) ((u64)FB(BF((u32)(a)) op BF((u32)(b)))|((u64)FB(BF((u32)((a)>>32)) op BF((u32)((b)>>32)))<<32))
#ifdef CHECK
#define STOSD(d,v,n) for(u32 _i=0;_i<(n);_i++)S32((d)+_i*4,v)
#define CCFILL(d,n) STOSD(d,0xccccccccu,n)
#define MEMMOVE(d,s,n) do{if((d)-(s)>=(n))for(u32 _i=0;_i<(n);_i++)S8((d)+_i,L8((s)+_i));else for(u32 _i=(n);_i-->0;)S8((d)+_i,L8((s)+_i));}while(0)
#define MEMSET(d,v,n) for(u32 _i=0;_i<(n);_i++)S8((d)+_i,v)
#define MOVSD(d,s,n) for(u32 _i=0;_i<(n);_i++)S32((d)+_i*4,L32((s)+_i*4))
#define MOVSB(d,s,n) for(u32 _i=0;_i<(n);_i++)S8((d)+_i,L8((s)+_i))
#else
#define STOSD(d,v,n) for(u32 _i=0;_i<(n);_i++)S32((d)+_i*4,v)
#define CCFILL(d,n) __builtin_memset(m+(d),0xcc,(n)*4)
#define MEMMOVE(d,s,n) __builtin_memmove(m+(d),m+(s),n)
#define MEMSET(d,v,n) __builtin_memset(m+(d),v,n)
static INL void movs(u8*m,u32 d,u32 s,u32 n){if(d-s>=n)__builtin_memmove(m+d,m+s,n);else for(u32 i=0;i<n;i++)m[A(d+i)]=m[A(s+i)];}
#define MOVSD(d,s,n) movs(m,d,s,(n)*4)
#define MOVSB(d,s,n) movs(m,d,s,n)
#endif
#if defined PRIV&&defined CHECK
#undef STOSD
#undef CCFILL
#undef MEMMOVE
#undef MEMSET
#undef MOVSD
#undef MOVSB
#define STOSD(d,v,n) sh_fill(A(d),v,n)
#define CCFILL(d,n) sh_fill(A(d),0xccccccccu,n)
#define MEMMOVE(d,s,n) sh_move(A(d),A(s),n)
#define MEMSET(d,v,n) do{const u32 _d=A(d),_v=(u8)(v)*0x01010101u,_n=(n);sh_fill(_d,_v,_n/4);for(u32 _i=_n&~3u;_i<_n;_i++)S8(_d+_i,_v);}while(0)
#define MOVSD(d,s,n) sh_move(A(d),A(s),(n)*4)
#define MOVSB(d,s,n) sh_move(A(d),A(s),n)
#endif
#ifdef CHECK
#define EXT(T,m,e,n,k,s) odin_skip()
#ifndef PRIV
#define EXTI(T,m,v,n,s) odin_skip()
#else
#define EXTI(T,m,v,n,s) odin_noexti()
#define PEXTI(T,m,v,n,s) odin_skip()
#endif
#elif defined PRIV
#define EXT(T,m,e,n,k,s) odin_ext(T,m,g_extva[e],e,n,k,s)
#define EXTI(T,m,v,n,s) odin_noexti()
#define PEXTI(T,m,v,n,s) odin_exti(T,m,v,n,s)
#else
#define EXT(T,m,e,n,k,s) odin_ext(T,m,g_extva[e],e,n,k,s)
#define EXTI(T,m,v,n,s) odin_exti(T,m,v,n,s)
#endif
static INL u64 TSC(void){u64 v;__asm__ volatile("mrs %0,cntvct_el0":"=r"(v));return v*100;}
#define HID __attribute__((visibility("hidden")))
#include "sel.inc"
#define GN(x) SEL_##x
// Private stack frame (see priv/privopt.cpp): inside a P_ function the stack pointer is the constant VTOP; c->d is what to add to get the real address.
// na = argument slots to copy, rn = bytes the callee removes, kp = registers it does not look at (1 ebx, 2 ebp, 4 esi, 8 edi, 16 eax, 32 ecx, 64 edx), and << 8 the ones that come back unchanged
#ifdef PRIV
void odin_noexti(void); void sh_fill(u32 d,u32 v,u32 n); void sh_move(u32 d,u32 s,u32 n);
#define VTOP 0xE7F0000Cu
#define TD T.d=c->d;
#define PS0 const u32 esp0=c->esp;
#define PSP(r,v,a) r=(v);
#define PZ(b,r) if((kp_)&(b))T.r=0;
#define PCALL(na,rn,kp,call) do{ enum{kp_=(kp)}; if((na)<0){odin_noexti();break;} const u32 _v=T.esp,_d=c->d,_kb=T.ebx,_kp=T.ebp,_ks=T.esi,_ki=T.edi,_ka=T.eax,_kc=T.ecx,_ke=T.edx; PZ(1,ebx) PZ(2,ebp) PZ(4,esi) PZ(8,edi) PZ(16,eax) PZ(32,ecx) PZ(64,edx) \
 T.esp=_v+_d; for(int _k=0;_k<=(na);_k++)S32(_v+_d+4u*_k,L32(_v+4u*_k)); call; T.esp=_v+4+(rn); if(kp_&0x100)T.ebx=_kb; if(kp_&0x200)T.ebp=_kp; if(kp_&0x400)T.esi=_ks; if(kp_&0x800)T.edi=_ki; \
 if(kp_&0x1000)KEPT(T.eax=_ka); if(kp_&0x2000)KEPT(T.ecx=_kc); if(kp_&0x4000)KEPT(T.edx=_ke); }while(0)
#ifdef PTEST // the PC test replaces every call by random results
#define KEPT(x)
#else
#define KEPT(x) x
#endif
#define CALLN(x,na,rn,kp) PCALL(na,rn,kp,GN(x)(&T,m))
#define CALLB(x,na,rn,kp) BN(x)(&T,m)
#define EXTI2(na,rn,kp,Tp,m,v,n,s) PCALL(na,rn,kp,PEXTI(Tp,m,v,n,s))
#define EXT2(na,rn,kp,Tp,m,e,n,k,s) PCALL(na,rn,kp,EXT(Tp,m,e,n,k,s))
#define FT(x) odin_nofn
static INL void odin_nofn(C*c,u8*m){odin_noexti();}
#ifdef CHECK
#define PNAME(g) PK_##g
#else
#define PNAME(g) P_##g
#endif
#define BN(x) B_##x
#define PRIVFN(g,B) HID NOINL void PNAME(g)(C*restrict c0,u8*m){C T=*c0; const u32 E=c0->esp; T.d=E-VTOP; T.esp=VTOP; _Pragma("clang loop unroll(full)") for(u32 j=0;j<60;j++)S32(VTOP+4*j,L32(E+4*j)); B(g)(&T,m); const u32 x=T.esp-VTOP+E; *c0=T; c0->esp=x;}
#else
#define TD
#ifdef CHECK
void odin_badsp(u32 a);
#define PS0 const u32 esp0=c->esp;
#define PSP(r,v,a) if((r)!=(u32)(v))odin_badsp(a);
#else
#define PS0
#define PSP(r,v,a)
#endif
#define CALLN(x,na,rn,kp) GN(x)(&T,m)
#define CALLB(x,na,rn,kp) GN(x)(&T,m)
#define EXTI2(na,rn,kp,Tp,m,v,n,s) EXTI(Tp,m,v,n,s)
#define EXT2(na,rn,kp,Tp,m,e,n,k,s) EXT(Tp,m,e,n,k,s)
#define FT(x) GN(x)
#endif
#ifdef CHECK
#define FN(x) FK_##x
#define ROOTTAB odin_check_roots
#define ROOTDECL(x) void K_##x(X86*restrict,u8*);
#define ROOT(x,n,k) {0x##x,n,k,SEL_##x,K_##x},
#define WRAP(n,va,net,need,ld,sv) HID void K_##va(X86*restrict R,u8*m){odin_check(n,R,m);}
#else
#define FN(x) F_##x
#define ROOTTAB odin_fast_roots
#define ROOTDECL(x) void W_##x(X86*restrict,u8*);
#define ROOT(x,n,k) {0x##x,n,k,SEL_##x,W_##x},
#define WRAP(n,va,net,need,ld,sv) HID void W_##va(X86*restrict R,u8*m){C c;const u32 ret=L32(R->r[4]),top=R->top;c.fs=R->fsbase;c.cw=R->cw;c.rt=R;ld \
 for(int i=0;i<need;i++)c.f[i]=R->st[(top+i)&7]; SEL_##va(&c,m); sv R->eip=ret; if(net||need){const u32 t=(top-(net))&7;for(int i=0;i<-(net);i++)R->tag[(top+i)&7]=3;R->top=(u8)t; \
 for(int i=0;i<(net)+(need);i++){R->st[(t+i)&7]=c.f[i];R->tag[(t+i)&7]=0;}}}
#endif
#include "hot2.inc"
