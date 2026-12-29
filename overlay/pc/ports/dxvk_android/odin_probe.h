// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// odin-lite test aid (d3d9.odinProbe = <file>): change pixel shader constants and sampler bias while the game runs.
// Lines: "c <reg> <x> <y> <z> <w>" (nan keeps the game's value), "b <sampler> <lod bias>", "dump <n>".
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <array>
#include <string>
#include <vector>
#include <sys/uio.h>
#include <unistd.h>
#include "../util/log/log.h"
#include "../util/util_string.h"
#include "odin_prof.h"

namespace odinprobe {
  // Guest memory: "w i|f <value> <base> <off>..." writes through a pointer chain every frame, "r <base> <off>..." logs once.
  struct Chain { bool write = false, real = false; double value = 0; std::vector<uint32_t> at; };
  inline bool copy(uint64_t from, uint64_t to, size_t n, bool write) {
    iovec a = { reinterpret_cast<void*>(write ? from : to), n }, b = { reinterpret_cast<void*>(write ? to : from), n };
    return (write ? process_vm_writev(getpid(), &a, 1, &b, 1, 0) : process_vm_readv(getpid(), &a, 1, &b, 1, 0)) == ssize_t(n);
  }
  inline uint64_t guest() {
    static uint64_t base = 0; static int tries = 0;
    if (base || tries++ > 600) return base;
    if (FILE* f = std::fopen("/proc/self/maps", "r")) {
      char l[512]; unsigned long long a, b;
      while (!base && std::fgets(l, sizeof(l), f)) if (std::sscanf(l, "%llx-%llx", &a, &b) == 2)
        for (uint64_t c : { uint64_t(a), uint64_t(a) - 0x400000 }) {
          uint8_t h[64]; uint32_t pe = 0, o = 0;
          if (c + 0x400000 < 0x10000 || !copy(c + 0x400000, uint64_t(h), 64, false) || h[0] != 'M' || h[1] != 'Z') continue;
          std::memcpy(&o, h + 60, 4);
          if (copy(c + 0x400000 + o, uint64_t(&pe), 4, false) && pe == 0x4550) { base = c; break; }
        }
      std::fclose(f);
    }
    dxvk::Logger::warn(dxvk::str::format("[ODIN-MEM] base ", std::hex, base));
    return base;
  }
  inline void run(const Chain& c) {
    const uint64_t g = guest(); if (!g || c.at.empty()) return;
    uint32_t p = c.at[0], v = 0;
    for (size_t i = 1; i < c.at.size(); i++) { if (!copy(g + p, uint64_t(&v), 4, false) || v < 0x10000) return; p = v + c.at[i]; }
    if (c.write) {
      if (c.real) { float f = float(c.value); std::memcpy(&v, &f, 4); } else v = uint32_t(int64_t(c.value));
      copy(uint64_t(&v), g + p, 4, true);
    } else {
      uint32_t b[16] = { }; copy(g + p, uint64_t(b), sizeof(b), false);
      std::string s = dxvk::str::format("[ODIN-MEM] ", std::hex, p, ":");
      for (uint32_t x : b) { float f; std::memcpy(&f, &x, 4); s += dxvk::str::format(" ", std::hex, x, "(", std::dec, f, ")"); }
      dxvk::Logger::warn(s);
    }
  }

  struct State {
    std::vector<Chain> chains;
    std::map<int, std::array<float, 4>> consts;
    float bias[16] = { };
    std::string text; uint32_t variant = 0; int dump = 0; bool dumping = false, changed = false; int draw = 0, tick = 0;
    void frame(const std::string& path) {
      draw = 0; dumping = false; changed = false;
      for (const auto& c : chains) if (c.write) run(c);
      if (++tick % 6) return;
      std::string s; char line[256];
      if (FILE* f = std::fopen(path.c_str(), "r")) { while (std::fgets(line, sizeof(line), f)) s += line; std::fclose(f); }
      if (s == text) return;
      text = s; consts.clear(); chains.clear(); std::memset(bias, 0, sizeof(bias)); variant = 0; changed = true;
      size_t a = 0;
      while (a < s.size()) {
        size_t b = s.find('\n', a); if (b == std::string::npos) b = s.size();
        std::string l = s.substr(a, b - a); a = b + 1;
        char t[5][32] = { }; int r = 0;
        if (l.size() > 2 && (l[0] == 'w' || l[0] == 'r') && l[1] == ' ') {
          Chain c; c.write = l[0] == 'w'; char* q = &l[2];
          if (c.write) { c.real = *q == 'f'; c.value = std::strtod(q + 1, &q); }
          for (char* e = q; ; q = e) { unsigned long v = std::strtoul(q, &e, 16); if (e == q) break; c.at.push_back(uint32_t(v)); }
          if (c.write) chains.push_back(c); else run(c);
        }
        else if (l.compare(0, 5, "stat ") == 0) { int x = 0, y = 0; if (std::sscanf(l.c_str() + 5, "%d %d", &x, &y) == 2) odinprof::stat(x, y, path + ".stat"); }
        else if (l.compare(0, 5, "prof ") == 0) {
          char* q = &l[5]; const int sec = int(std::strtol(q, &q, 10)); std::vector<int> t;
          for (char* e = q; ; q = e) { long v = std::strtol(q, &e, 10); if (e == q) break; t.push_back(int(v)); }
          odinprof::start(sec, t, path + ".prof");
        }
        else if (std::sscanf(l.c_str(), "c %d %31s %31s %31s %31s", &r, t[0], t[1], t[2], t[3]) == 5)
          consts[r] = { std::strtof(t[0], nullptr), std::strtof(t[1], nullptr), std::strtof(t[2], nullptr), std::strtof(t[3], nullptr) };
        else if (std::sscanf(l.c_str(), "b %d %31s", &r, t[0]) == 2 && r >= 0 && r < 16) bias[r] = std::strtof(t[0], nullptr);
        else if (std::sscanf(l.c_str(), "v %d", &r) == 1) variant = uint32_t(r);
        else if (std::sscanf(l.c_str(), "dump %d", &r) == 1) dumping = true;
      }
    }
  };
  inline State g;
}
