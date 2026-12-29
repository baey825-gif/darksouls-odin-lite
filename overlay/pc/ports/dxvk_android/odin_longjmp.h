// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// odin-lite: the recompiled game (libds1pc.so) cannot perform the guest's longjmp: the recompiler treats
// "jmp [buf+0x14]" as a call to an unknown function, returns, and the game crashes on garbage registers.
// Guest registers live in the context structure across every call, so it is enough to also remember the host
// registers when the guest calls setjmp and to put both back when it calls longjmp.
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <link.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../util/log/log.h"
#include "../util/util_string.h"

namespace odinjmp {
  using dxvk::Logger; namespace str = dxvk::str;
  using HostFn = void (*)(uint8_t*, uint8_t*);
  using ICallFn = void (*)(uint8_t*, uint8_t*, uint32_t);

  // libds1pc.so, build id 8c5a32bac85d7d96811024cdc8ae05565c56c9ff
  constexpr uint64_t kSetjmp = 0x2e3e284, kLongjmp = 0x2e18020, kRawRun = 0x14b655c, kThrow = 0x14b6350, kICall = 0x54b2e60;
  constexpr uint32_t EAX = 0x00, EBX = 0x0c, ESP = 0x10, EBP = 0x14, ESI = 0x18, EDI = 0x1c, EIP = 0x20, FLAGS = 0x24, FS = 0x2c, CACHE = 0x108;

  inline uint8_t* g_lib = nullptr;
  inline bool g_test = false;
  inline uint32_t g_logged = 0;

  struct Saved { uint64_t host[22]; uint8_t guest[CACHE - FLAGS]; };
  inline std::unordered_map<uint32_t, Saved>& table() { static thread_local std::unordered_map<uint32_t, Saved> t; return t; }

  inline uint32_t rd(const uint8_t* b, uint32_t a) { uint32_t v; std::memcpy(&v, b + a, 4); return v; }
  inline void wr(uint8_t* b, uint32_t a, uint32_t v) { std::memcpy(b + a, &v, 4); }

  inline std::string luaMessage(const uint8_t* base, uint32_t L) {
    const uint32_t top = rd(base, L + 8);
    for (uint32_t size : { 8u, 16u }) {
      if (top < 0x10000 + size || rd(base, top - size / 2) != 4) continue;
      const uint32_t s = rd(base, top - size); if (s < 0x10000) continue;
      const char* p = reinterpret_cast<const char*>(base + s + 16);
      return std::string(p, strnlen(p, 300));
    }
    return "(no text)";
  }

  inline void testThrow(uint8_t* ctx, uint8_t* base) {
    const uint32_t esp = rd(ctx, ESP), L = rd(base, esp + 4), e = esp - 12;
    wr(base, e, 0x00698000); wr(base, e + 4, L); wr(base, e + 8, 2);
    wr(ctx, ESP, e); wr(ctx, EBX, 0x11111111); wr(ctx, ESI, 0x22222222); wr(ctx, EDI, 0x33333333);
    reinterpret_cast<HostFn>(g_lib + kThrow)(ctx, base);
    Logger::err("[ODIN-JMP] self test: throw returned");
  }

  inline void selfTest(uint8_t* ctx, uint8_t* base) {
    const uint32_t L = rd(base, rd(ctx, EBP) + 8), fake = 0x00000A50, slot = CACHE + ((fake ^ (fake >> 9)) & 0xff) * 16;
    uint8_t regs[CACHE], cache[16]; std::memcpy(regs, ctx, CACHE); std::memcpy(cache, ctx + slot, 16);
    const uint32_t esp = rd(ctx, ESP) - 0x400, before = rd(base, L + 0x58);
    wr(base, esp, 0x00698000); wr(base, esp + 4, L); wr(base, esp + 8, fake); wr(base, esp + 12, 0);
    wr(ctx, ESP, esp); wr(ctx, slot, fake);
    HostFn f = &testThrow; std::memcpy(ctx + slot + 8, &f, 8);
    reinterpret_cast<HostFn>(g_lib + kRawRun)(ctx, base);
    const bool ok = rd(ctx, EAX) == 2 && rd(ctx, ESP) == esp + 4 && rd(base, L + 0x58) == before
      && !std::memcmp(ctx + EBX, regs + EBX, 4) && !std::memcmp(ctx + EBP, regs + EBP, 12);
    Logger::warn(str::format("[ODIN-JMP] self test ", ok ? "passed" : "FAILED", " eax=", rd(ctx, EAX), " esp ok=", rd(ctx, ESP) == esp + 4));
    std::memcpy(ctx + slot, cache, 16); std::memcpy(ctx, regs, CACHE);
  }

  // Called by the setjmp stub: returns where to keep the host registers.
  extern "C" __attribute__((used, visibility("hidden"))) inline uint64_t* odin_jmp_slot(uint8_t* ctx, uint8_t* base) {
    const uint32_t esp = rd(ctx, ESP), buf = rd(base, esp + 4);
    if (g_test && rd(base, esp) == 0x006980D8) { g_test = false; selfTest(ctx, base); }
    Saved& s = table()[buf];
    std::memcpy(s.guest, ctx + FLAGS, sizeof(s.guest));
    return s.host;
  }

  extern "C" { __attribute__((used, visibility("hidden"))) inline void* odin_jmp_orig_setjmp = nullptr; }

  __attribute__((naked, used)) static void setjmpStub(uint8_t*, uint8_t*) {
    __asm__(
      "stp x29, x30, [sp, #-32]!\n stp x0, x1, [sp, #16]\n mov x29, sp\n"
      "bl odin_jmp_slot\n"
      "mov x9, x0\n ldp x0, x1, [sp, #16]\n ldp x29, x30, [sp], #32\n"
      "stp x19, x20, [x9]\n stp x21, x22, [x9, #16]\n stp x23, x24, [x9, #32]\n stp x25, x26, [x9, #48]\n"
      "stp x27, x28, [x9, #64]\n stp x29, x30, [x9, #80]\n mov x10, sp\n str x10, [x9, #96]\n"
      "stp d8, d9, [x9, #112]\n stp d10, d11, [x9, #128]\n stp d12, d13, [x9, #144]\n stp d14, d15, [x9, #160]\n"
      "adrp x16, odin_jmp_orig_setjmp\n ldr x16, [x16, :lo12:odin_jmp_orig_setjmp]\n br x16\n");
  }

  __attribute__((naked, noreturn, used)) static void resume(const uint64_t*) {
    __asm__(
      "ldp x19, x20, [x0]\n ldp x21, x22, [x0, #16]\n ldp x23, x24, [x0, #32]\n ldp x25, x26, [x0, #48]\n"
      "ldp x27, x28, [x0, #64]\n ldp x29, x30, [x0, #80]\n"
      "ldp d8, d9, [x0, #112]\n ldp d10, d11, [x0, #128]\n ldp d12, d13, [x0, #144]\n ldp d14, d15, [x0, #160]\n"
      "ldr x10, [x0, #96]\n mov sp, x10\n ret\n");
  }

  inline HostFn g_origLongjmp = nullptr;

  inline void longjmpHook(uint8_t* ctx, uint8_t* base) {
    const uint32_t esp = rd(ctx, ESP), from = rd(base, esp), buf = rd(base, esp + 4), val = rd(base, esp + 8);
    auto& t = table(); auto it = t.find(buf);
    const bool alive = it != t.end() && it->second.host[12] > reinterpret_cast<uint64_t>(__builtin_frame_address(0));
    if (g_logged < 40) {
      g_logged++;
      Logger::warn(str::format("[ODIN-JMP] longjmp from 0x", std::hex, from, " to 0x", rd(base, buf + 0x14), " value ", val, alive ? "" : " (NO SAVED FRAME)",
        from == 0x00698090 ? " lua: " + luaMessage(base, rd(base, buf + 0x4c)) : std::string()));
    }
    if (!alive) { g_origLongjmp(ctx, base); return; }
    if (rd(base, buf + 0x20) == 0x56433230) if (const uint32_t unwind = rd(base, buf + 0x24)) {
      wr(base, esp - 4, buf); wr(base, esp - 8, 0x00ABCA1E); wr(ctx, ESP, esp - 8);
      reinterpret_cast<ICallFn>(g_lib + kICall)(ctx, base, unwind);
    }
    Saved& s = it->second;
    std::memcpy(ctx + FLAGS, s.guest, sizeof(s.guest));
    wr(base, rd(ctx, FS), rd(base, buf + 0x18));
    wr(ctx, EBP, rd(base, buf)); wr(ctx, EBX, rd(base, buf + 4)); wr(ctx, EDI, rd(base, buf + 8)); wr(ctx, ESI, rd(base, buf + 12));
    wr(ctx, ESP, rd(base, buf + 16) + 4); wr(ctx, EAX, val ? val : 1); wr(ctx, EIP, rd(base, buf + 20));
    resume(s.host);
  }

  inline void* detour(uint64_t offset, void* target, const uint32_t (&expect)[4]) {
    auto* p = reinterpret_cast<uint32_t*>(g_lib + offset);
    static uint8_t* pool = nullptr; static size_t used = 0;
    if (!pool) {
      pool = static_cast<uint8_t*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
      if (pool == MAP_FAILED) { pool = nullptr; Logger::err("[ODIN-JMP] no executable page"); return nullptr; }
    }
    if (std::memcmp(p, expect, 16)) {
      Logger::err(str::format("[ODIN-JMP] unexpected code at 0x", std::hex, offset, ": ", p[0], " ", p[1], " ", p[2], " ", p[3])); return nullptr;
    }
    auto* o = reinterpret_cast<uint32_t*>(pool + used); used += 32;
    const uint32_t jump[2] = { 0x58000050, 0xd61f0200 };  // ldr x16, #8 ; br x16 (both functions load w16 right after their first four instructions)
    const uint64_t back = reinterpret_cast<uint64_t>(p + 4), to = reinterpret_cast<uint64_t>(target);
    std::memcpy(o, p, 16); std::memcpy(o + 4, jump, 8); std::memcpy(o + 6, &back, 8);
    const uintptr_t page = reinterpret_cast<uintptr_t>(p) & ~uintptr_t(4095);
    if (mprotect(reinterpret_cast<void*>(page), 8192, PROT_READ | PROT_WRITE | PROT_EXEC)) { Logger::err(str::format("[ODIN-JMP] mprotect failed ", errno)); return nullptr; }
    std::memcpy(p, jump, 8); std::memcpy(p + 2, &to, 8);
    mprotect(reinterpret_cast<void*>(page), 8192, PROT_READ | PROT_EXEC);
    __builtin___clear_cache(reinterpret_cast<char*>(p), reinterpret_cast<char*>(p + 4));
    __builtin___clear_cache(reinterpret_cast<char*>(o), reinterpret_cast<char*>(o + 8));
    return o;
  }

  inline void install(bool test) {
    static bool done = false; if (done) return; done = true;
    dl_iterate_phdr([] (dl_phdr_info* i, size_t, void*) -> int {
      if (!i->dlpi_name || !std::strstr(i->dlpi_name, "libds1pc.so")) return 0;
      for (int k = 0; k < i->dlpi_phnum; k++) {
        const auto& h = i->dlpi_phdr[k]; if (h.p_type != PT_NOTE) continue;
        static const uint8_t id[4] = { 0x8c, 0x5a, 0x32, 0xba };
        if (memmem(reinterpret_cast<void*>(i->dlpi_addr + h.p_vaddr), h.p_memsz, id, 4)) g_lib = reinterpret_cast<uint8_t*>(i->dlpi_addr);
      }
      return 1;
    }, nullptr);
    if (!g_lib) { Logger::err("[ODIN-JMP] libds1pc.so not found or another build"); return; }
    odin_jmp_orig_setjmp = detour(kSetjmp, reinterpret_cast<void*>(&setjmpStub), { 0x2941a00b, 0x2942bc0c, 0xb9401c0e, 0x52864611 });
    if (!odin_jmp_orig_setjmp) return;
    g_origLongjmp = reinterpret_cast<HostFn>(detour(kLongjmp, reinterpret_cast<void*>(&longjmpHook), { 0xa9bd7bfd, 0xa90157f6, 0xa9024ff4, 0x910003fd }));
    g_test = test && g_origLongjmp;
    Logger::warn(str::format("[ODIN-JMP] setjmp/longjmp ", g_origLongjmp ? "installed" : "FAILED"));
  }
}
