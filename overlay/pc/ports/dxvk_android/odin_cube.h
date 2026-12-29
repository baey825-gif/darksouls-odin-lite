// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// odin-lite (d3d9.fixCube24): the DS1 PC runtime reads 24-bit DDS cube maps as 32-bit, which shuffles the colours,
// puts a colour in alpha and leaves two faces empty. It creates the cube and copies the faces in one go, so the DDS
// it is reading is still referenced from its registers or stack: find it, check it against the bytes it copied to
// face 0, and fill all six faces correctly. Its own copies then go to a scratch buffer.
#include <sys/uio.h>
#include <unistd.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace odincube {
  struct Pending {
    void* tex = nullptr; uint32_t edge = 0; bool filled = false;
    std::vector<uint64_t> found; std::vector<uint8_t> scratch;
    void clear() { tex = nullptr; filled = false; found.clear(); }
  };
  inline thread_local Pending g;

  inline bool read(uint64_t from, void* to, size_t n) {
    iovec l = { to, n }, r = { reinterpret_cast<void*>(from), n };
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == ssize_t(n);
  }
  inline uint32_t u32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }

  __attribute__((noinline)) inline void begin(void* tex, uint32_t edge) {
    uint64_t v[10 + 512] = { };
#if defined(__aarch64__)
    __asm__ volatile("stp x19, x20, [%0]\n stp x21, x22, [%0, #16]\n stp x23, x24, [%0, #32]\n stp x25, x26, [%0, #48]\n stp x27, x28, [%0, #64]\n" : : "r"(v) : "memory");
#endif
    const uint64_t top = reinterpret_cast<uint64_t>(v + 10 + 512);
    for (int k = 0; k < 8; k++) if (!read(top + k * 512, v + 10 + k * 64, 512)) break;
    g.clear();
    for (uint64_t p : v) {
      p &= 0x00ffffffffffffffull;
      uint8_t h[128];
      if (p < 0x10000 || !read(p, h, sizeof(h)) || std::memcmp(h, "DDS ", 4)) continue;
      if (u32(h + 12) != edge || u32(h + 16) != edge || (u32(h + 80) & 4) || u32(h + 88) != 24 || !(u32(h + 112) & 0x200)) continue;
      bool known = false; for (uint64_t q : g.found) known |= q == p;
      if (!known) g.found.push_back(p);
    }
    if (g.found.empty()) return;
    g.tex = tex; g.edge = edge; g.scratch.assign(size_t(edge) * edge * 4, 0);
  }

  // The runtime finished writing face 0: returns the correct 32-bit pixels of all six faces, or nothing.
  inline std::vector<uint8_t> convert() {
    const size_t n = size_t(g.edge) * g.edge;
    std::vector<uint8_t> s(128 + n * 18), o;
    for (uint64_t p : g.found) {
      if (!read(p, s.data(), s.size()) || std::memcmp(s.data() + 128, g.scratch.data(), g.scratch.size())) continue;
      const bool swap = u32(s.data() + 92) == 0xff;
      o.resize(n * 24);
      for (size_t i = 0; i < n * 6; i++) {
        const uint8_t* a = &s[128 + i * 3];
        o[i * 4] = a[swap ? 2 : 0]; o[i * 4 + 1] = a[1]; o[i * 4 + 2] = a[swap ? 0 : 2]; o[i * 4 + 3] = 255;
      }
      break;
    }
    return o;
  }
}
