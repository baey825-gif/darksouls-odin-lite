// SPDX-License-Identifier: GPL-3.0-only
// BC1/BC2/BC3 blocks -> ASTC 4x4 LDR blocks, for GPUs without BC (Mali). No search: the BC endpoints
// and indices are re-expressed directly (BC colour is exact to ~1/255; BC3 alpha keeps 4 or 8 levels).
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace bcastc {

using u128 = unsigned __int128;

struct Tables {
  uint8_t trit[243];            // 5 trits (t0 + 3 t1 + ...) -> 8 bit ISE code
  uint8_t q48[256], u48[48];    // 8 bit -> QUANT_48 index, and back
  uint8_t q192[256], u192[192];
  Tables() {
    std::memset(trit, 0xff, sizeof(trit));
    for (int T = 0; T < 256; T++) {
      int t[5], C;
      if (((T >> 2) & 7) == 7) { C = ((T >> 5) << 2) | (T & 3); t[4] = t[3] = 2; }
      else { C = T & 31; if (((T >> 5) & 3) == 3) { t[4] = 2; t[3] = T >> 7; } else { t[4] = T >> 7; t[3] = (T >> 5) & 3; } }
      if ((C & 3) == 3) { t[2] = 2; t[1] = (C >> 4) & 1; int c3 = (C >> 3) & 1; t[0] = (c3 << 1) | (((C >> 2) & 1) & (c3 ^ 1)); }
      else if (((C >> 2) & 3) == 3) { t[2] = 2; t[1] = 2; t[0] = C & 3; }
      else { t[2] = (C >> 4) & 1; t[1] = (C >> 2) & 3; int c1 = (C >> 1) & 1; t[0] = (c1 << 1) | ((C & 1) & (c1 ^ 1)); }
      int k = t[0] + 3 * (t[1] + 3 * (t[2] + 3 * (t[3] + 3 * t[4])));
      if (trit[k] == 0xff) trit[k] = uint8_t(T);
    }
    for (int q = 0; q < 48; q++) {
      int D = q >> 4, m = q & 15, A = (m & 1) ? 0x1ff : 0, b = m >> 1;   // b = dcb
      int B = (b << 6) | b, V = (D * 22 + B) ^ A;                         // dcb000dcb
      u48[q] = uint8_t((A & 0x80) | (V >> 2));
    }
    for (int q = 0; q < 192; q++) {
      int D = q >> 6, m = q & 63, A = (m & 1) ? 0x1ff : 0, b = m >> 1;    // b = fedcb
      int B = (b << 4) | (b >> 4), V = (D * 5 + B) ^ A;                   // fedcb000f
      u192[q] = uint8_t((A & 0x80) | (V >> 2));
    }
    for (int v = 0; v < 256; v++) {
      int best = 999; for (int q = 0; q < 48; q++)  { int d = std::abs(u48[q] - v);  if (d < best) { best = d; q48[v] = uint8_t(q); } }
      best = 999;     for (int q = 0; q < 192; q++) { int d = std::abs(u192[q] - v); if (d < best) { best = d; q192[v] = uint8_t(q); } }
    }
  }
};
inline const Tables& tables() { static const Tables t; return t; }

struct Writer {   // low bits: mode and endpoints; the weight stream grows down from bit 127
  u128 v = 0; unsigned lo = 0, hi = 0;
  inline void put(unsigned n, uint32_t x) { v |= u128(x) << lo; lo += n; }
  inline void weight(unsigned n, uint32_t x) { for (unsigned i = 0; i < n; i++, hi++) v |= u128((x >> i) & 1) << (127 - hi); }
  inline void store(uint8_t* out) const { std::memcpy(out, &v, 16); }
};

// 8 endpoint values, each a trit plus n bits.
inline void putTritEndpoints(Writer& w, const Tables& t, const uint8_t q[8], unsigned n) {
  const uint32_t mask = (1u << n) - 1;
  for (unsigned g = 0; g < 8; g += 5) {
    unsigned c = std::min(5u, 8u - g), k = 0;
    for (unsigned i = c; i-- > 0; ) k = k * 3 + (q[g + i] >> n);
    uint32_t T = t.trit[k];
    static const uint8_t bits[5] = { 2, 2, 1, 2, 1 };
    for (unsigned i = 0; i < c; i++) { w.put(n, q[g + i] & mask); w.put(bits[i], T & ((1u << bits[i]) - 1)); T >>= bits[i]; }
  }
}

inline void putTritWeights(Writer& w, const Tables& t, const uint8_t* s, unsigned count) {
  static const uint8_t len[6] = { 0, 2, 4, 5, 7, 8 };
  for (unsigned g = 0; g < count; g += 5) {
    unsigned c = std::min(5u, count - g), k = 0;
    for (unsigned i = c; i-- > 0; ) k = k * 3 + s[g + i];
    w.weight(len[c], t.trit[k]);
  }
}

struct Rgb { uint8_t r, g, b; inline int sum() const { return r + g + b; } };
inline Rgb expand565(uint32_t c) {
  uint32_t r = c >> 11, g = (c >> 5) & 63, b = c & 31;
  return { uint8_t((r << 3) | (r >> 2)), uint8_t((g << 2) | (g >> 4)), uint8_t((b << 3) | (b >> 2)) };
}
inline int sq(int x) { return x * x; }

// Colour block of BC1 (alpha == nullptr) or of BC2/BC3 (16 alpha values).
inline void encode(const uint8_t* color, const uint8_t* alpha, uint8_t* out) {
  const Tables& t = tables();
  uint16_t c0, c1; uint32_t idx;
  std::memcpy(&c0, color, 2); std::memcpy(&c1, color + 2, 2); std::memcpy(&idx, color + 4, 4);
  Rgb e0 = expand565(c0), e1 = expand565(c1);
  const bool swap = e0.sum() > e1.sum();
  if (swap) std::swap(e0, e1);
  Writer w;

  if (!alpha && c0 <= c1) {                       // BC1 3-colour mode
    bool punch = (idx & (idx >> 1) & 0x55555555u) != 0;
    static const uint8_t map[2][4] = { { 0, 2, 1, 0 }, { 2, 0, 1, 0 } };
    uint8_t s[32];
    if (!punch) {
      for (unsigned i = 0; i < 16; i++) s[i] = map[swap][(idx >> (2 * i)) & 3];
      w.put(11, 0x51); w.put(2, 0); w.put(4, 8);
      w.put(8, e0.r); w.put(8, e1.r); w.put(8, e0.g); w.put(8, e1.g); w.put(8, e0.b); w.put(8, e1.b);
      putTritWeights(w, t, s, 16);
    } else {                                      // transparent texels: alpha on its own weight plane
      for (unsigned i = 0; i < 16; i++) { unsigned x = (idx >> (2 * i)) & 3; s[2 * i] = map[swap][x]; s[2 * i + 1] = x == 3 ? 0 : 2; }
      w.put(11, 0x451); w.put(2, 0); w.put(4, 12);
      const uint8_t e[8] = { e0.r, e1.r, e0.g, e1.g, e0.b, e1.b, 0, 255 };
      for (uint8_t x : e) w.put(7, x >> 1);
      putTritWeights(w, t, s, 32);
      w.v |= u128(3) << (128 - 52 - 2);
    }
    w.store(out);
    return;
  }

  static const uint8_t map4[2][4] = { { 0, 3, 1, 2 }, { 3, 0, 2, 1 } };
  uint8_t cw[16];
  for (unsigned i = 0; i < 16; i++) cw[i] = map4[swap][(idx >> (2 * i)) & 3];

  int amin = 255, amax = 255;
  if (alpha) { amin = *std::min_element(alpha, alpha + 16); amax = *std::max_element(alpha, alpha + 16); }

  if (amin == amax) {                             // constant alpha: colour is exact
    w.put(11, 0x42); w.put(2, 0); w.put(4, alpha ? 12 : 8);
    w.put(8, e0.r); w.put(8, e1.r); w.put(8, e0.g); w.put(8, e1.g); w.put(8, e0.b); w.put(8, e1.b);
    if (alpha) { w.put(8, amin); w.put(8, amin); }
    for (unsigned i = 0; i < 16; i++) w.weight(2, cw[i]);
    w.store(out);
    return;
  }

  // Varying alpha. Plan 1: two planes, 4 levels each. Plan 2: flat colour, 8 alpha levels.
  static const uint8_t pos4[4] = { 0, 21, 43, 64 }, pos8[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };
  const uint8_t qa0 = t.q48[amin], qa1 = t.q48[amax];
  uint8_t aw[16]; int err1 = 0, err2 = 0, sum = 0;
  int lv[4]; for (int k = 0; k < 4; k++) lv[k] = (t.u48[qa0] * (64 - pos4[k]) + t.u48[qa1] * pos4[k] + 32) >> 6;
  for (unsigned i = 0; i < 16; i++) {
    int b = 1 << 30; for (int k = 0; k < 4; k++) { int d = sq(lv[k] - alpha[i]); if (d < b) { b = d; aw[i] = uint8_t(k); } }
    err1 += b; sum += pos4[cw[i]];
  }
  const int m = (sum + 8) >> 4;                   // mean position on the colour line, 0..64
  int dr = e1.r - e0.r, dg = e1.g - e0.g, db = e1.b - e0.b, var = 0;
  for (unsigned i = 0; i < 16; i++) var += sq(pos4[cw[i]] - m);
  err2 = int((int64_t(var) * (sq(dr) + sq(dg) + sq(db))) >> 12);

  if (err2 < err1) {
    const uint8_t r = uint8_t(e0.r + ((dr * m + 32) >> 6)), g = uint8_t(e0.g + ((dg * m + 32) >> 6)), b = uint8_t(e0.b + ((db * m + 32) >> 6));
    const uint8_t q[8] = { t.q192[r], t.q192[r], t.q192[g], t.q192[g], t.q192[b], t.q192[b], t.q192[amin], t.q192[amax] };
    w.put(11, 0x53); w.put(2, 0); w.put(4, 12);
    putTritEndpoints(w, t, q, 6);
    const int a0 = t.u192[q[6]], a1 = t.u192[q[7]];
    int l8[8]; for (int k = 0; k < 8; k++) l8[k] = (a0 * (64 - pos8[k]) + a1 * pos8[k] + 32) >> 6;
    for (unsigned i = 0; i < 16; i++) {
      int bd = 1 << 30, bk = 0; for (int k = 0; k < 8; k++) { int d = std::abs(l8[k] - alpha[i]); if (d < bd) { bd = d; bk = k; } }
      w.weight(3, bk);
    }
    w.store(out);
    return;
  }

  uint8_t q[8] = { t.q48[e0.r], t.q48[e1.r], t.q48[e0.g], t.q48[e1.g], t.q48[e0.b], t.q48[e1.b], qa0, qa1 };
  // The decoder swaps the endpoints when the first sum is larger; quantisation may flip a near tie.
  if (t.u48[q[0]] + t.u48[q[2]] + t.u48[q[4]] > t.u48[q[1]] + t.u48[q[3]] + t.u48[q[5]]) {
    q[1] = q[0]; q[3] = q[2]; q[5] = q[4];
  }
  w.put(11, 0x442); w.put(2, 0); w.put(4, 12);
  putTritEndpoints(w, t, q, 4);
  for (unsigned i = 0; i < 16; i++) { w.weight(2, cw[i]); w.weight(2, aw[i]); }
  w.v |= u128(3) << (128 - 64 - 2);
  w.store(out);
}

// type: 1 = BC1, 2 = BC2, 3 = BC3
inline void block(int type, const uint8_t* in, uint8_t* out) {
  if (type == 1) { encode(in, nullptr, out); return; }
  uint8_t a[16];
  if (type == 2) {
    for (int i = 0; i < 16; i++) a[i] = uint8_t(((in[i >> 1] >> ((i & 1) * 4)) & 15) * 17);
  } else {
    int p[8] = { in[0], in[1] };
    if (p[0] > p[1]) for (int i = 1; i < 7; i++) p[i + 1] = ((7 - i) * p[0] + i * p[1] + 3) / 7;
    else { for (int i = 1; i < 5; i++) p[i + 1] = ((5 - i) * p[0] + i * p[1] + 2) / 5; p[6] = 0; p[7] = 255; }
    uint64_t bits = 0; std::memcpy(&bits, in + 2, 6);
    for (int i = 0; i < 16; i++) a[i] = uint8_t(p[(bits >> (3 * i)) & 7]);
  }
  encode(in + 8, a, out);
}

inline void rows(int type, const uint8_t* src, size_t srcPitch, uint8_t* dst, uint32_t blocksX, uint32_t blocksY) {
  const size_t in = type == 1 ? 8 : 16;
  for (uint32_t y = 0; y < blocksY; y++)
    for (uint32_t x = 0; x < blocksX; x++, dst += 16)
      block(type, src + size_t(y) * srcPitch + x * in, dst);
}

}
