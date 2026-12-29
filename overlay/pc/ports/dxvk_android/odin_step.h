// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// odin-lite test aid (d3d9.odinStep = <file>): the file holds "<sequence> <frames>". The game runs that many
// frames, writes the sequence to <file>.done and waits for the next line. frames < 0 runs freely.
#include <cstdio>
#include <string>
#include <unistd.h>

namespace odinstep {
  inline void frame(const std::string& path) {
    static long seq = -1, left = -1;
    auto poll = [&] {
      long s = -1, n = -1;
      if (FILE* f = std::fopen(path.c_str(), "r")) { if (std::fscanf(f, "%ld %ld", &s, &n) != 2) s = -1; std::fclose(f); }
      if (s != -1 && s != seq) { seq = s; left = n; return true; }
      return false;
    };
    if (left > 0) left--;
    if (left < 0) { static int k = 0; if (++k % 4 == 0) poll(); return; }
    if (left > 0) return;
    if (FILE* f = std::fopen((path + ".done").c_str(), "w")) { std::fprintf(f, "%ld\n", seq); std::fclose(f); }
    for (int k = 0; k < 60000 && !poll(); k++) usleep(10000);   // at most ten minutes, then run freely
    if (left == 0) left = -1;
  }
}
