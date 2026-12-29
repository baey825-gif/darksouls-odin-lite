// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// odin-lite test aid: "prof <seconds> <tid>..." in the probe file samples where the given threads spend CPU time
// (one signal per millisecond of thread CPU time) and writes "tid module offset lr-module lr-offset" lines.
#include <link.h>
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <signal.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace odinprof {
  struct Sample { int tid; uint64_t pc, lr; uint64_t up[28]; };
  constexpr uint32_t Max = 24000;
  inline Sample* g_buf = nullptr; inline std::atomic<uint32_t> g_n = { 0 }; inline std::atomic<bool> g_busy = { false };
  inline void hit(int, siginfo_t*, void* u) {
#if defined(__aarch64__)
    auto& m = static_cast<ucontext_t*>(u)->uc_mcontext; const uint32_t i = g_n++;
    if (!g_buf || i >= Max) return;
    Sample& s = g_buf[i]; s = { gettid(), m.pc, m.regs[30], { } };
    // Host frame records: x29 -> { caller x29, return address }.
    uint64_t fp = m.regs[29], low = m.sp; const int e = errno; const pid_t me = getpid();
    for (int k = 0; k < 28 && fp >= low && !(fp & 7) && fp - low < (1u << 20); k++) {
      uint64_t f[2]; iovec a = { f, 16 }, b = { reinterpret_cast<void*>(fp), 16 };
      if (process_vm_readv(me, &a, 1, &b, 1, 0) != 16) break;
      s.up[k] = f[1]; low = fp + 16; fp = f[0];
    }
    errno = e;
#endif
  }
  struct Mod { uint64_t from, to, base; std::string name; };
  inline void start(int seconds, std::vector<int> tids, std::string out) {
    if (g_busy.exchange(true)) return;
    std::thread([=] {
      if (!g_buf) g_buf = new Sample[Max]; g_n = 0;
      struct sigaction a = { }; a.sa_sigaction = hit; a.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK; sigaction(SIGPROF, &a, nullptr);
      std::vector<timer_t> timers;
      for (int t : tids) {
        sigevent e = { }; e.sigev_notify = SIGEV_THREAD_ID; e.sigev_signo = SIGPROF; e.sigev_notify_thread_id = t;
        timer_t id; if (timer_create(clockid_t((~unsigned(t) << 3) | 6), &e, &id)) continue;
        itimerspec s = { { 0, 1000000 }, { 0, 1000000 } }; timer_settime(id, 0, &s, nullptr); timers.push_back(id);
      }
      sleep(seconds);
      for (auto t : timers) timer_delete(t);
      usleep(200000);
      std::vector<Mod> mods;
      dl_iterate_phdr([] (dl_phdr_info* i, size_t, void* p) {
        for (int k = 0; k < i->dlpi_phnum; k++) if (i->dlpi_phdr[k].p_type == PT_LOAD && (i->dlpi_phdr[k].p_flags & PF_X)) {
          const char* n = std::strrchr(i->dlpi_name, '/'); const uint64_t v = i->dlpi_addr + i->dlpi_phdr[k].p_vaddr;
          static_cast<std::vector<Mod>*>(p)->push_back({ v, v + i->dlpi_phdr[k].p_memsz, i->dlpi_addr, n ? n + 1 : i->dlpi_name });
        }
        return 0; }, &mods);
      auto name = [&] (uint64_t p, char* o, size_t n) {
        for (auto& m : mods) if (p >= m.from && p < m.to) { std::snprintf(o, n, "%s %llx", m.name.c_str(), (unsigned long long)(p - m.base)); return; }
        std::snprintf(o, n, "? %llx", (unsigned long long)p); };
      if (FILE* f = std::fopen(out.c_str(), "w")) {
        const uint32_t n = std::min(g_n.load(), Max); char x[256], y[256];
        for (uint32_t i = 0; i < n; i++) { name(g_buf[i].pc, x, 256); name(g_buf[i].lr, y, 256); std::fprintf(f, "%d %s %s", g_buf[i].tid, x, y);
          for (uint64_t u : g_buf[i].up) { if (!u) break; name(u, y, 256); if (char* q = std::strchr(y, ' ')) *q = ':'; std::fprintf(f, " %s", y); }
          std::fputc('\n', f); }
        std::fprintf(f, "end %u timers %zu\n", n, timers.size()); std::fclose(f);
      }
      g_busy = false;
    }).detach();
  }

  // "stat <seconds> <tid>": hardware counters of one thread, a few at a time.
  inline void stat(int seconds, int tid, std::string out) {
    if (g_busy.exchange(true)) return;
    std::thread([=] {
      static const struct { const char* n; uint64_t c; } E[] = { { "cycles", 0x11 }, { "inst", 0x08 }, { "stall_front", 0x23 }, { "stall_back", 0x24 },
        { "l1i_miss", 0x14 | 0x10000 }, { "l1i_refill", 0x01 }, { "itlb_refill", 0x02 }, { "itlb_walk", 0x35 }, { "dtlb_walk", 0x34 }, { "l1d_refill", 0x03 },
        { "l2_refill", 0x17 }, { "l3_refill", 0x2a }, { "br_miss", 0x10 }, { "br_all", 0x21 }, { "mem", 0x13 } };
      FILE* f = std::fopen(out.c_str(), "w"); const int n = sizeof(E) / sizeof(E[0]);
      for (int g = 1; f && g < n; g += 4) {
        int fd[5]; int id[5] = { 0, g, g + 1, g + 2, g + 3 };
        for (int k = 0; k < 5; k++) { fd[k] = -1; if (id[k] >= n) continue;
          perf_event_attr a = { }; a.size = sizeof(a); a.type = PERF_TYPE_RAW; a.config = E[id[k]].c & 0xffff; a.exclude_kernel = 1; a.exclude_hv = 1;
          a.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
          fd[k] = int(syscall(__NR_perf_event_open, &a, tid, -1, -1, 0)); if (fd[k] < 0) std::fprintf(f, "%s errno %d\n", E[id[k]].n, errno); }
        sleep(seconds); double cyc = 0;
        for (int k = 0; k < 5; k++) if (fd[k] >= 0) { uint64_t v[3] = { }; if (read(fd[k], v, 24) == 24 && v[2]) { double x = double(v[0]) * double(v[1]) / double(v[2]); if (!k) cyc = x;
          std::fprintf(f, "%s %.0f per1000cycles %.2f run %.2f\n", E[id[k]].n, x, cyc ? 1000 * x / cyc : 0, double(v[2]) / double(v[1])); } close(fd[k]); }
      }
      if (f) { std::fprintf(f, "end\n"); std::fclose(f); }
      g_busy = false;
    }).detach();
  }
}
