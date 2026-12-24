// make_heart.cpp - runs on a PC, not on the clock.
// It calculates smooth pictures of the turning heart and writes them, packed, to heart_frames.cpp
//   g++ -O3 -fopenmp make_heart.cpp -o make_heart && ./make_heart
//
// Two tricks make them 6 times smaller than before:
// 1. A picture does not hold colours but the DIRECTION in which every point of the heart looks (u, v).
//    The heart is symmetrical, so the second half of the turn is the mirror image of the first: 49 pictures, not 96.
// 2. Neighbouring points look almost the same way, so we store only the small DIFFERENCE from a guess.
//    Most points then need half a byte.
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <algorithm>
const int HW = 120, HH = 108, FRAMES = 96, STORED = FRAMES / 2 + 1;   // picture size, pictures per half turn
const int G = 4;                             // the shape is calculated on a 4x finer grid
const int SS = 5;                            // 5x5 samples per pixel = smooth edges
const float DEPTH = 24;                      // half thickness of the heart in pixels
const int W = HW * G, H = HH * G;

int main() {
  // 1) inflate the outline like a balloon: solve "how high does a stretched sheet rise?"
  std::vector<float> f(W * H, 0);
  std::vector<uint8_t> in(W * H, 0);
  for (int j = 1; j < H - 1; j++) for (int i = 1; i < W - 1; i++) {
    float y = 1.3f - (j + 0.5f) / G * 2.45f / HH, x = ((i + 0.5f) / G - HW / 2.0f) / (HW / 2.0f) * 1.3f;
    float a = x * x + y * y - 1;
    in[j * W + i] = a * a * a - x * x * y * y * y <= 0;
  }
  for (int it = 0; it < 3000; it++)
    for (int c = 0; c < 2; c++)
      for (int j = 1; j < H - 1; j++) for (int i = 1 + ((j + c) & 1); i < W - 1; i += 2) {
        int k = j * W + i;
        if (in[k]) f[k] += 1.98f * ((f[k-1] + f[k+1] + f[k-W] + f[k+W] + 1) * 0.25f - f[k]);
      }
  float top = *std::max_element(f.begin(), f.end());
  for (float& v : f) v *= DEPTH * DEPTH / top;       // now: height squared
  // continue the shape a little outside the outline (below zero) and smooth it, so the side has no seam
  std::vector<uint8_t> known = in;
  for (int layer = 0; layer < 3 * G; layer++) {
    std::vector<uint8_t> next = known;
    for (int j = 2; j < H - 2; j++) for (int i = 2; i < W - 2; i++) {
      int k = j * W + i, n = 0; float sum = 0;
      if (known[k]) continue;
      for (int dj = -1; dj <= 1; dj++) for (int di = -1; di <= 1; di++) {
        int o = dj * W + di;
        if (o && known[k + o] && known[k + 2 * o]) { sum += 2 * f[k + o] - f[k + 2 * o]; n++; }
      }
      if (n) { f[k] = sum / n; next[k] = 1; }
    }
    known = next;
  }
  for (size_t k = 0; k < f.size(); k++) if (!known[k]) f[k] = -200;
  for (int pass = 0; pass < 10; pass++) {
    std::vector<float> g = f;
    for (int j = 1; j < H - 1; j++) for (int i = 1; i < W - 1; i++) {
      int k = j * W + i; float sum = 0; bool all = true;
      for (int dj = -1; dj <= 1; dj++) for (int di = -1; di <= 1; di++) { sum += f[k + dj * W + di]; all &= known[k + dj * W + di]; }
      if (all) g[k] = sum / 9;
    }
    f = g;
  }
  auto at = [&](float x, float y) {                  // x, y in pixels
    x = x * G - 0.5f; y = y * G - 0.5f;
    int i = (int)floorf(x), j = (int)floorf(y);
    if (i < 0 || j < 0 || i >= W - 1 || j >= H - 1) return -200.0f;
    float u = x - i, v = y - j; const float* p = &f[j * W + i];
    return (p[0] * (1-u) + p[1] * u) * (1-v) + (p[W] * (1-u) + p[W+1] * u) * v;
  };

  // 2) for every picture and pixel: how much is covered (0..15) and the direction (u, v), each -127..127
  struct P { uint8_t alpha; int8_t u, v; };
  std::vector<P> pic((size_t)STORED * HH * HW);
  #pragma omp parallel for schedule(dynamic)
  for (int fr = 0; fr < STORED; fr++) {
    float an = M_PI * fr / FRAMES, c = cosf(an), s = sinf(an);
    for (int py = 0; py < HH; py++)
      for (int px = 0; px < HW; px++) {
        float mx = 0, my = 0, mz = 0; int hit = 0;
        for (int sy = 0; sy < SS; sy++) for (int sx = 0; sx < SS; sx++) {
          float X = px + (sx + 0.5f) / SS - HW / 2.0f, Y = py + (sy + 0.5f) / SS;
          // look along the view direction until we hit the surface z*z = height squared
          auto inside = [&](float d) { float z = X * s + d * c; return at(X * c - d * s + HW / 2.0f, Y) - z * z; };
          float d = 62; bool ok = false;
          for (; d > -62; d -= 0.5f) if (inside(d) > 0) { ok = true; break; }
          if (!ok) continue;
          float lo = d, hi = d + 0.5f;
          for (int k = 0; k < 10; k++) { float m = (lo + hi) / 2; (inside(m) > 0 ? lo : hi) = m; }
          float x = X * c - lo * s + HW / 2.0f, z = X * s + lo * c;
          // 3) which way does the surface face there?
          float nx = -(at(x + 0.6f, Y) - at(x - 0.6f, Y)) / 1.2f, ny = (at(x, Y + 0.6f) - at(x, Y - 0.6f)) / 1.2f, nz = 2 * z;
          float l = sqrtf(nx * nx + ny * ny + nz * nz) + 1e-6f; nx /= l; ny /= l; nz /= l;
          float rx = nx * c + nz * s, rz = -nx * s + nz * c;
          mx += rx; my += ny; mz += rz; hit++;
        }
        P& p = pic[((size_t)fr * HH + py) * HW + px];
        p.alpha = lroundf(hit * 15.0f / (SS * SS));
        p.u = p.v = 0;
        if (!p.alpha) continue;
        float l = sqrtf(mx * mx + my * my + mz * mz) + 1e-9f, nz = std::max(0.0f, mz / l);
        p.u = lroundf(mx / l / (1 + nz) * 127);              // "stereographic": the same precision everywhere
        p.v = lroundf(my / l / (1 + nz) * 127);
      }
  }

  // 3) pack them. One row: first column, number of columns, then the pixels in half bytes:
  //      0..8        the guess was right within 1:  (du+1)*3 + (dv+1), fully covered
  //      9..14, x    code = (n-9)*16 + x.  0..80: within 4, (du+4)*9 + (dv+4).  81..95: soft edge, alpha = code-81, then the direction
  //      15, 4 more  u and v as they are
  std::vector<uint8_t> out; std::vector<uint32_t> start;
  for (int fr = 0; fr < STORED; fr++) {
    start.push_back(out.size());
    const P* q = &pic[(size_t)fr * HH * HW];
    for (int y = 0; y < HH; y++) {
      int a = 0, b = HW - 1;
      while (a < HW && !q[y * HW + a].alpha) a++;
      if (a == HW) { out.push_back(0); out.push_back(0); continue; }
      while (!q[y * HW + b].alpha) b--;
      out.push_back(a); out.push_back(b - a + 1);
      std::vector<uint8_t> n;
      for (int x = a; x <= b; x++) {
        const P& p = q[y * HW + x];
        if (p.alpha < 15) { int code = 81 + p.alpha; n.push_back(9 + (code >> 4)); n.push_back(code & 15); }
        if (!p.alpha) continue;
        const P* L = x > a && q[y * HW + x - 1].alpha ? &q[y * HW + x - 1] : nullptr;
        const P* U = y && q[(y - 1) * HW + x].alpha ? &q[(y - 1) * HW + x] : nullptr;
        const P* C = y && x && q[(y - 1) * HW + x - 1].alpha ? &q[(y - 1) * HW + x - 1] : nullptr;
        int gu = 0, gv = 0;                                  // the guess: continue the slope of the neighbours
        if (L && U && C) { gu = L->u + U->u - C->u; gv = L->v + U->v - C->v; }
        else if (U) { gu = U->u; gv = U->v; }
        else if (L) { gu = L->u; gv = L->v; }
        int du = p.u - gu, dv = p.v - gv;
        if (abs(du) <= 1 && abs(dv) <= 1) n.push_back((du + 1) * 3 + dv + 1);
        else if (abs(du) <= 4 && abs(dv) <= 4) { int code = (du + 4) * 9 + dv + 4; n.push_back(9 + (code >> 4)); n.push_back(code & 15); }
        else { uint8_t u = p.u, v = p.v; n.push_back(15); n.push_back(u >> 4); n.push_back(u & 15); n.push_back(v >> 4); n.push_back(v & 15); }
      }
      if (n.size() & 1) n.push_back(0);
      for (size_t k = 0; k < n.size(); k += 2) out.push_back(n[k] << 4 | n[k + 1]);
    }
  }
  FILE* o = fopen("heart_frames.cpp", "w");
  fprintf(o, "// Made by tools/make_heart.cpp - do not edit by hand.\n// %d pictures of the turning heart, %u KB.\n#include \"heart_frames.h\"\n", STORED, (unsigned)(out.size() / 1024));
  fprintf(o, "const uint32_t heartStart[] = {");
  for (uint32_t k : start) fprintf(o, "%u,", k);
  fprintf(o, "};\nconst uint8_t heartData[] = {\n");
  for (size_t k = 0; k < out.size(); k++) fprintf(o, "%u,%s", out[k], k % 32 == 31 ? "\n" : "");
  fprintf(o, "};\n"); fclose(o);
  printf("%zu bytes\n", out.size());
}
