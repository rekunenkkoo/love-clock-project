// make_heart.cpp - runs on a PC, not on the clock.
// It calculates 96 smooth pictures of the turning heart and writes them to heart_frames.cpp
//   g++ -O3 make_heart.cpp -o make_heart && ./make_heart
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>
#include <algorithm>
const int HW = 120, HH = 108, FRAMES = 96;   // picture size, pictures per half turn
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

  const float Lx = -0.501f, Ly = 0.602f, Lz = 0.622f, Hx = -0.278f, Hy = 0.334f, Hz = 0.901f;
  std::vector<uint32_t> start; std::vector<uint16_t> data;
  for (int fr = 0; fr < FRAMES; fr++) {
    float an = M_PI * fr / FRAMES, c = cosf(an), s = sinf(an);
    start.push_back(data.size());
    for (int py = 0; py < HH; py++) {
      uint16_t row[HW]; int a = HW, b = -1;
      for (int px = 0; px < HW; px++) {
        float light = 0, shine = 0; int hit = 0;
        for (int sy = 0; sy < SS; sy++) for (int sx = 0; sx < SS; sx++) {
          float X = px + (sx + 0.5f) / SS - HW / 2.0f, Y = py + (sy + 0.5f) / SS;
          // 2) look along the view direction until we hit the surface z*z = height squared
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
          float diff = std::max(0.0f, (rx * Lx + ny * Ly + rz * Lz + 0.25f) / 1.25f);   // soft light
          float sp = std::max(0.0f, rx * Hx + ny * Hy + rz * Hz);
          light += 0.22f + 0.88f * diff; shine += powf(sp, 32) * 0.75f; hit++;
        }
        int alpha = lroundf(hit * 15.0f / (SS * SS));
        if (!alpha) { row[px] = 0; continue; }
        // few steps per value: a small fixed pattern hides the steps ("dithering")
        static const int B[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
        float di = (B[py & 3][px & 3] + 0.5f) / 16;
        int li = std::min(127, (int)(light / hit * 110 + di));
        int sh = std::min(31, (int)(sqrtf(shine / hit / 0.75f) * 31 + di));   // square root: more steps for faint shine
        row[px] = li << 9 | sh << 4 | alpha;
        a = std::min(a, px); b = px;
      }
      if (b < 0) { data.push_back(0); continue; }
      data.push_back((b - a + 1) << 8 | a);          // where this row starts and how long it is
      data.insert(data.end(), row + a, row + b + 1);
    }
  }
  start.push_back(data.size());
  FILE* o = fopen("heart_frames.cpp", "w");
  fprintf(o, "// Made by tools/make_heart.cpp - do not edit by hand.\n// %d pictures of the turning heart, %u KB.\n#include \"heart_frames.h\"\n", FRAMES, (unsigned)(data.size() / 512));
  fprintf(o, "const uint32_t heartStart[] = {");
  for (size_t k = 0; k < start.size(); k++) fprintf(o, "%u,", start[k]);
  fprintf(o, "};\nconst uint16_t heartData[] = {\n");
  for (size_t k = 0; k < data.size(); k++) fprintf(o, "%u,%s", data[k], k % 24 == 23 ? "\n" : "");
  fprintf(o, "};\n"); fclose(o);
  printf("%zu bytes\n", data.size() * 2);
}
