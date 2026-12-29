// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int8_t i8; typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;
typedef struct C { u32 eax,ecx,edx,ebx,esp,ebp,esi,edi,fs,cw; void*rt; double f[4]; u64 xl[8],xh[8]; u32 d; } C;
typedef struct X86 { u32 r[8]; u32 eip; u8 fl[8]; u32 fsbase; double st[8]; u8 tag[8]; u16 cw; u8 pad[4]; u8 top; u8 pad2; u64 x[16]; } X86;
typedef void (*Guest)(X86*,u8*);
typedef struct Root { u32 va; int net,need; void (*fn)(C*restrict,u8*); Guest entry; } Root;
extern const Root odin_fast_roots[], odin_check_roots[];
void odin_ext(C*,u8*,u32 va,int slot,int net,int need,u32 site); void odin_exti(C*,u8*,u32 va,int net,u32 site); void odin_skip(void);
void odin_check(int r,X86*R,u8*m); u64 sh_load(u32 a,int n); void sh_store(u32 a,u64 v,int n);
