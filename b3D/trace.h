/* The path tracer of scene.c once more, for the graphics card (GLSL 4.3): the same random numbers, lights and surfaces, so that the
   picture is the same. scene.c writes the materials as functions (mat_eval) and defines NL (layers of a surface at most), CLEAR,
   GLASS, COAT, SHEEN, BACK, LTRI (glowing triangles), ENVK and SKY. What the numbers of D mean is said in gpu_scene(). */
#define GLSL(...) #__VA_ARGS__ "\n"
static const char trace_head[] =
  "layout(local_size_x = 64) in;\n"
  "#define F(i) uintBitsToFloat(D[i])\n#define F3(i) vec3(F(i), F((i) + 1), F((i) + 2))\n#define H(i) int(D[i])\n#define PI 3.14159265358979\n"
  "#define sat(x) clamp(x, 0., 1.)\n#define LUM vec3(.2126, .7152, .0722)\n#define UNIT(h) min(float(h) / 4294967296., .99999994)\n"
  GLSL(
    struct N { vec3 lo; int at; vec3 hi; int n; };
    struct T { vec3 p; int f; vec3 a; int o; vec3 b; int m; };             /* f: 1 stops all light, 2 glows, then 8 bits: not there, see skips() */
    struct Hit { float t, u, v; int i; };
    struct Rnd { uint i, seed; int d; };
    struct Cx { vec3 P, N, Ng, I, T, L, G; vec2 uv; vec4 col; float hand; int back, ray, isl, o; };
    struct Lobe { vec3 c; float w; vec3 f0; float f90; vec3 n; float a, eta; int k, refl; };
    layout(std430, binding = 0) readonly buffer B0 { N nodes[]; };
    layout(std430, binding = 1) readonly buffer B1 { T tris[]; };
    layout(std430, binding = 2) readonly buffer B2 { float X[]; };           /* 16 for each triangle: normals, uv, island */
    layout(std430, binding = 3) readonly buffer B3 { uint D[]; };
    layout(std430, binding = 4) readonly buffer B4 { uvec2 pix[]; };
    layout(std430, binding = 5) buffer B5 { uint O[]; };
    layout(location = 0) uniform int J;                      /* the first job: tiles are counted on from pass to pass */
    shared int st[64 * DEEP];                                /* here and not in trace(): much nearer to the card */
    Lobe l[NL];
    int nl;
    bool mute;                                               /* only the light it gives is wanted */
    vec3 em;

    float dot2(vec3 a) { return dot(a, a); }
    vec3 norm(vec3 a) { float q = dot(a, a); return q > 0. ? a * inversesqrt(q) : a; }
    uint hash3(int x, int y, int z) {
      uint h = uint(x) * 0x8DA6B343u ^ uint(y) * 0xD8163841u ^ uint(z) * 0xCB1AB31Fu;
      h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
      return h;
    }
    uint owen(uint x, uint s) { x += s; x ^= x * 0x6C50B47Cu; x ^= x * 0xB82F1E52u; x ^= x * 0xC7AFE638u; return x ^ x * 0x8D22F6E6u; }
    float rnd_a(inout Rnd r, out uint s, out uint i) {
      s = hash3(int(r.seed), r.d++, 77); i = bitfieldReverse(owen(bitfieldReverse(r.i), s));
      return UNIT(bitfieldReverse(owen(i, s * 0x9E3779B9u + 1u)));
    }
    vec2 rnd2(inout Rnd r) {
      uint s, i, y = 0u;
      float a = rnd_a(r, s, i);
      for (int q = 0; q < 8; q++) y ^= D[H(22) + q * 16 + int(i >> 4 * q & 15u)];
      return vec2(a, UNIT(bitfieldReverse(owen(y, s * 0x85EBCA6Bu + 7u))));
    }
    float rnd1(inout Rnd r) { uint s, i; return rnd_a(r, s, i); }
    void onb(vec3 n, out vec3 x, out vec3 y) {
      float s = n.z >= 0. ? 1. : -1., a = -1. / (s + n.z), b = n.x * n.y * a;
      x = vec3(1. + s * n.x * n.x * a, s * b, -s * n.x); y = vec3(b, s + n.y * n.y * a, -n.y);
    }
    vec3 mdir(int m, vec3 p) { return vec3(dot(F3(m), p), dot(F3(m + 4), p), dot(F3(m + 8), p)); }
    vec3 mpt(int m, vec3 p) { return mdir(m, p) + vec3(F(m + 3), F(m + 7), F(m + 11)); }

    Hit trace(vec3 O, vec3 R, float tmin, float best, bool any, int ray) {
      Hit h = Hit(best, 0., 0., -1);
      int sp = int(gl_LocalInvocationIndex), cur = ray > 0 ? H(49) : 0;
      vec3 I = 1. / mix(R, vec3(1e-20), lessThan(abs(R), vec3(1e-20)));
      for (;;) {
        int n = nodes[cur].n, at = nodes[cur].at;
        if (n > 0) for (int i = at; i < at + n; i++) {
          vec3 a = tris[i].a, b = tris[i].b, p = cross(R, b);
          float det = dot(a, p);
          if (det == 0. || (tris[i].f >> ((det < 0. ? 6 : 2) + ray) & 1) != 0) continue;
          vec3 s = O - tris[i].p, q = cross(s, a);
          float inv = 1. / det, u = dot(s, p) * inv, v = dot(R, q) * inv, t = dot(b, q) * inv;
          if (u >= 0. && u <= 1. && v >= 0. && u + v <= 1.000001 && t > tmin && t < h.t) {
            h = Hit(t, u, v, i);
            if (any && (tris[i].f & 1) != 0) return h;
          }
        }
        else {
          vec3 l0 = (nodes[at].lo - O) * I, h0 = (nodes[at].hi - O) * I, l1 = (nodes[at + 1].lo - O) * I, h1 = (nodes[at + 1].hi - O) * I;
          vec3 a0 = min(l0, h0), z0 = max(l0, h0), a1 = min(l1, h1), z1 = max(l1, h1);
          float n0 = max(max(a0.x, a0.y), max(a0.z, 0.)), f0 = min(min(z0.x, z0.y), min(z0.z, h.t)), n1 = max(max(a1.x, a1.y), max(a1.z, 0.)), f1 = min(min(z1.x, z1.y), min(z1.z, h.t));
          bool g0 = n0 <= f0 * 1.0000005, g1 = n1 <= f1 * 1.0000005;
          if (g0 && g1) { bool sw = n1 < n0; st[sp] = sw ? at : at + 1; sp += 64; cur = sw ? at + 1 : at; continue; }
          if (g0 || g1) { cur = g0 ? at : at + 1; continue; }
        }
        if (sp < 64) return h;
        sp -= 64; cur = st[sp];
      }
    }

    /* ── patterns ── */
    float h01(int x, int y, int z, int k) { return UNIT(hash3(x + k * 131, y - k * 57, z + k * 911)); }
    float perlin(vec3 p) {
      ivec3 c = ivec3(floor(p));
      vec3 f = p - floor(p), t = f * f * f * (f * (f * 6. - 15.) + 10.);
      float g[8];
      for (int i = 0; i < 8; i++) {
        ivec3 e = ivec3(i & 1, i >> 1 & 1, i >> 2);
        uint h = hash3(c.x + e.x, c.y + e.y, c.z + e.z) & 15u;
        vec3 a = f - vec3(e);
        float q = h < 8u ? a.x : a.y, r = h < 4u ? a.y : h == 12u || h == 14u ? a.x : a.z;
        g[i] = ((h & 1u) != 0u ? -q : q) + ((h & 2u) != 0u ? -r : r);
      }
      return mix(mix(mix(g[0], g[1], t.x), mix(g[2], g[3], t.x), t.y), mix(mix(g[4], g[5], t.x), mix(g[6], g[7], t.x), t.y), t.z) * .982;
    }
    float fbm(vec3 p, float de, float ro, float la, bool no) {
      float a = 1., s = 0., m = 0.;
      de = clamp(de, 0., 15.);
      int n = int(de);
      for (int i = 0; i <= n; i++) { s += perlin(p) * a; m += a; a *= ro; p *= la; }
      if (de - float(n) > 1e-6) { s += perlin(p) * a * (de - float(n)); m += a * (de - float(n)); }
      return no ? .5 + .5 * s / m : s;
    }
    vec4 noise(vec3 v, float W, float sc, float de, float ro, float la, float ds, int di, bool no, bool ridge, int o) {
      if (di == 0) v = vec3(W, 0., 0.);
      if (di == 1) v.z = 0.;
      v *= sc;
      if (di == 3) v += vec3(1., 1.31, .73) * W;
      if (ds != 0.) v += vec3(perlin(v + 13.5), perlin(v), perlin(v - 13.5)) * ds;
      float f;
      if (ridge) {
        float am = 1., s = 0., q = 0.;
        vec3 p = v;
        for (int i = 0; i <= int(clamp(de, 0., 15.)); i++) { float k = 1. - abs(perlin(p)); s += am * k * k; q += am; am *= ro; p *= la; }
        f = s / q;
      }
      else f = fbm(v, de, ro, la, no);
      return o == 0 ? vec4(f, f, f, 1.) : vec4(f, fbm(v + vec3(33.7, 11.1, 7.9), de, ro, la, no), fbm(v + vec3(-17.3, 41.9, 23.3), de, ro, la, no), 1.);
    }
    vec4 voronoi(vec3 p, float W, float sc, float rn, int di, int feat, int metric, int o) {
      if (di < 2) p.z = 0.;
      p *= sc;
      if (di == 3) p += vec3(1., 1.31, .73) * W;
      ivec3 c = ivec3(floor(p));
      float d1 = 1e9, d2 = 1e9;
      vec3 c1 = p;
      uint id = 0u;
      for (int n = 0; n < 27; n++) {
        ivec3 z = c + ivec3(n % 3, n / 3 % 3, n / 9) - 1;
        vec3 q = vec3(z) + .5 + (vec3(h01(z.x, z.y, z.z, 1), h01(z.x, z.y, z.z, 2), h01(z.x, z.y, z.z, 3)) - .5) * rn, e = abs(q - p);
        float d = metric == 1 ? e.x + e.y + e.z : metric == 2 ? max(e.x, max(e.y, e.z)) : length(e);
        if (d < d1) { d2 = d1; d1 = d; c1 = q; id = hash3(z.x, z.y, z.z); }
        else if (d < d2) d2 = d;
      }
      if (o == 0) return vec4(vec3(feat == 1 ? d2 : feat == 3 ? (d2 - d1) / 2. : d1), 1.);
      return o == 1 ? vec4(vec3(id >> 24, id >> 12 & 255u, id & 255u) / 255., 1.) : vec4(c1 / max(sc, 1e-9), 1.);
    }
    float wave(vec3 v, float sc, float ds, float de, float ds2, float ro, float ph, int ring, int d, int form) {
      float q;
      v *= sc;
      if (ring == 0) q = d < 3 ? v[d] * 20. : (v.x + v.y + v.z) * 10.;
      else { if (d < 3) v[d] = 0.; q = length(v) * 20.; }
      q += ph;
      if (ds != 0.) q += ds * (fbm(v * ds2, de, ro, 2., true) * 2. - 1.);
      return form == 0 ? .5 + .5 * sin(q - PI / 2.) : form == 1 ? fract(q / (2. * PI)) : abs(q / (2. * PI) - floor(q / (2. * PI) + .5)) * 2.;
    }
    bool checker(vec3 v) { ivec3 i = ivec3(floor(v * .999999 + 1e-6)); return (i.x + i.y + i.z & 1) != 0; }
    float gradient(vec3 v, int k) {
      float f = sat(v.x), r = max(1. - length(v), 0.);
      return sat(k == 0 ? v.x : k == 1 ? f * f : k == 2 ? f * f * (3. - 2. * f) : k == 3 ? (v.x + v.y) / 2. : k == 6 ? atan(v.y, v.x) / (2. * PI) + .5 : k == 4 ? r : r * r);
    }
    vec4 brick(vec3 v, vec3 a, vec3 b, vec3 m, float ms, float sm, float bias, float w, float h, float off, int o) {
      w = max(w, 1e-6); h = max(h, 1e-6);
      int row = int(floor(v.y / h)), col;
      float x = v.x + ((row & 1) != 0 ? off * w : 0.), y = v.y - float(row) * h, d, f;
      col = int(floor(x / w)); x -= float(col) * w;
      d = min(min(x, y), min(w - x, h - y));
      f = d >= ms ? 0. : sm <= 0. ? 1. : sat((1. - d / max(ms, 1e-9)) / sm);
      return vec4(o == 1 ? vec3(f) : mix(mix(a, b, sat(h01(col, row, 0, 5) + bias)), m, f), 1.);
    }
    vec4 magic(vec3 v, float d, int e, int o) {
      v = v - 2. * PI * trunc(v / (2. * PI));
      float x = sin((v.x + v.y + v.z) * 5.), y = cos((-v.x + v.y - v.z) * 5.), z = -cos((-v.x - v.y + v.z) * 5.);
      for (int i = 0; i < clamp(e, 0, 10); i++) if (i % 3 == 0) y = -cos(x - y + z) * d; else if (i % 3 == 1) x = cos(x - y - z) * d; else z = sin(-x - y - z) * d;
      if (d != 0.) { x /= d * 2.; y /= d * 2.; z /= d * 2.; }
      vec3 q = .5 - vec3(x, y, z);
      return vec4(o == 1 ? vec3((q.x + q.y + q.z) / 3.) : q, 1.);
    }
    vec4 white(vec3 v, int o) {
      uint h = 0x739D0383u;
      for (int i = 0; i < 12; i++) h = (h ^ (floatBitsToUint(v[i / 4]) >> 8 * (i % 4) & 255u)) * 0x1B3u;
      float a = h01(int(h), 1, 2, 3);
      return o == 0 ? vec4(a, a, a, 1.) : vec4(a, h01(int(h), 4, 5, 6), h01(int(h), 7, 8, 9), 1.);
    }
    vec3 rgb_hsv(vec3 c) {
      float a = max(c.x, max(c.y, c.z)), d = a - min(c.x, min(c.y, c.z)), h = d <= 0. ? 0. : a == c.x ? (c.y - c.z) / d / 6. : a == c.y ? (2. + (c.z - c.x) / d) / 6. : (4. + (c.x - c.y) / d) / 6.;
      return vec3(h < 0. ? h + 1. : h, a > 0. ? d / a : 0., a);
    }
    vec3 hsv_rgb(vec3 h) {
      float x = fract(h.x) * 6., s = sat(h.y), V = h.z, f = fract(x), p = V * (1. - s), q = V * (1. - s * f), t = V * (1. - s * (1. - f));
      int i = int(x) % 6;
      return i == 0 ? vec3(V, t, p) : i == 1 ? vec3(q, V, p) : i == 2 ? vec3(p, V, t) : i == 3 ? vec3(p, q, V) : i == 4 ? vec3(t, p, V) : vec3(V, p, q);
    }
    float blend1(int t, float A, float B) {
      switch (t) {
      case 1: return min(A, B);
      case 2: return A * B;
      case 3: return B <= 0. ? 0. : sat(1. - (1. - A) / B);
      case 4: return max(A, B);
      case 5: return 1. - (1. - A) * (1. - B);
      case 6: return A <= 0. ? 0. : B >= 1. ? 1. : min(A / (1. - B), 1.);
      case 7: return A + B;
      case 8: return A < .5 ? 2. * A * B : 1. - 2. * (1. - A) * (1. - B);
      case 9: return (1. - A) * B * A + A * (1. - (1. - A) * (1. - B));
      case 10: return A + 2. * B - 1.;
      case 11: return abs(A - B);
      case 12: return A + B - 2. * A * B;
      case 13: return A - B;
      case 14: return B != 0. ? A / B : 0.;
      }
      return B;
    }
    vec4 blend(int t, float f, vec4 a, vec4 b) {
      vec3 r = vec3(blend1(t, a.x, b.x), blend1(t, a.y, b.y), blend1(t, a.z, b.z));
      if (t >= 15) {
        vec3 p = rgb_hsv(a.xyz), q = rgb_hsv(b.xyz);
        r = hsv_rgb(vec3(t == 15 || t == 17 ? q.x : p.x, t == 16 || t == 17 ? q.y : p.y, t == 18 ? q.z : p.z));
      }
      return vec4(mix(a.xyz, r, f), a.w);
    }
    float math(int op, float a, float b, float c) {
      switch (op) {
      case 0: return a + b;
      case 1: return a - b;
      case 2: return a * b;
      case 3: return b != 0. ? a / b : 0.;
      case 4: return a * b + c;
      case 5: { float r = pow(abs(a), b); return a >= 0. ? r : b != floor(b) ? 0. : mod(b, 2.) != 0. ? -r : r; }
      case 6: return a > 0. && b > 0. && b != 1. ? log(a) / log(b) : 0.;
      case 7: return a > 0. ? sqrt(a) : 0.;
      case 8: return a > 0. ? inversesqrt(a) : 0.;
      case 9: return abs(a);
      case 10: return exp(a);
      case 11: return min(a, b);
      case 12: return max(a, b);
      case 13: return a < b ? 1. : 0.;
      case 14: return a > b ? 1. : 0.;
      case 15: return sign(a);
      case 16: return abs(a - b) <= max(c, 1e-5) ? 1. : 0.;
      case 17: case 18: {
        float s = op == 18 ? -1. : 1., h;
        a *= s; b *= s;
        if (c <= 0.) return s * min(a, b);
        h = max(c - abs(a - b), 0.) / c;
        return s * (min(a, b) - h * h * h * c / 6.);
      }
      case 19: return floor(a + .5);
      case 20: return floor(a);
      case 21: return ceil(a);
      case 22: return trunc(a);
      case 23: return fract(a);
      case 24: return b != 0. ? a - b * trunc(a / b) : 0.;
      case 25: return b != c ? a - (b - c) * floor((a - c) / (b - c)) : c;
      case 26: return b != 0. ? floor(a / b) * b : 0.;
      case 27: return b != 0. ? abs(a / (2. * b) - floor(a / (2. * b)) - .5) * -2. * abs(b) + abs(b) : 0.;
      case 28: return sin(a);
      case 29: return cos(a);
      case 30: return tan(a);
      case 31: return asin(clamp(a, -1., 1.));
      case 32: return acos(clamp(a, -1., 1.));
      case 33: return atan(a);
      case 34: return a == 0. && b == 0. ? 0. : atan(a, b);
      case 35: return sinh(a);
      case 36: return cosh(a);
      case 37: return tanh(a);
      case 38: return a * (PI / 180.);
      }
      return a / (PI / 180.);
    }
    float finite(float f) { return isnan(f) || isinf(f) ? 0. : f; }
    float range(float x, float a, float b, float c, float d, float st, int ip, bool cl) {
      float t = b != a ? (x - a) / (b - a) : 0.;
      if (ip == 1) t = st > 0. ? floor(t * (st + 1.)) / st : 0.;
      if (ip >= 2) { t = sat(t); t = ip == 2 ? t * t * (3. - 2. * t) : t * t * t * (t * (t * 6. - 15.) + 10.); }
      t = c + (d - c) * t;
      return cl ? clamp(t, min(c, d), max(c, d)) : t;
    }
    vec4 ramp(int q, int n, int ip, float f) {               /* five numbers for each step: place and colour */
      int i = 0;
      while (i < n && F(q + i * 5) <= f) i++;
      int a = q + max(i - 1, 0) * 5, b = q + i * 5;
      vec4 x = vec4(F3(a + 1), F(a + 4));
      if (i == 0 || i == n || ip == 2) return x;
      float u = (f - F(a)) / max(F(b) - F(a), 1e-9);
      if (ip == 1 || ip > 2) u = u * u * (3. - 2. * u);
      return mix(x, vec4(F3(b + 1), F(b + 4)), u);
    }
    vec3 euler(vec3 p, vec3 e, bool back) {
      vec3 c = cos(e), s = sin(e);
      mat3 m = mat3(c.y * c.z, c.y * s.z, -s.y, s.x * s.y * c.z - c.x * s.z, s.x * s.y * s.z + c.x * c.z, s.x * c.y, c.x * s.y * c.z + s.x * s.z, c.x * s.y * s.z - s.x * c.z, c.x * c.y);
      return back ? p * m : m * p;
    }
    vec3 mapping(vec3 v, vec3 l, vec3 r, vec3 s, int t) {
      if (t == 1) { v = euler(v - l, r, true); return vec3(s.x != 0. ? v.x / s.x : 0., s.y != 0. ? v.y / s.y : 0., s.z != 0. ? v.z / s.z : 0.); }
      v = euler(v * s, r, false);
      return t == 0 ? v + l : t == 3 ? norm(v) : v;
    }
    vec3 to_lin(vec3 c) { return mix(pow((c + .055) / 1.055, vec3(2.4)), c / 12.92, lessThanEqual(c, vec3(.04045))); }
    vec3 to_srgb(vec3 c) { return mix(1.055 * pow(max(c, 0.), vec3(1. / 2.4)) - .055, c * 12.92, lessThanEqual(c, vec3(.0031308))); }
    vec3 blackbody(float t) {
      float x = clamp(t, 800., 20000.) / 100.;
      vec3 c = to_lin(sat(vec3(x <= 66. ? 1. : 1.292936 * pow(x - 60., -.1332047592), x <= 66. ? .3900815788 * log(x) - .6318414438 : 1.129890861 * pow(x - 60., -.0755148492), x >= 66. ? 1. : x <= 19. ? 0. : .5432067891 * log(x - 10.) - 1.19625408914)));
      return c / max(dot(c, LUM), 1e-3);
    }
    vec4 img_px(int m, ivec2 p, ivec2 s, int ext) {
      if (ext == 2 && (p.x < 0 || p.y < 0 || p.x >= s.x || p.y >= s.y)) return vec4(0.);
      if (ext == 1) p = clamp(p, ivec2(0), s - 1);
      else if (ext == 3) { ivec2 d = s * 2; p = (p % d + d) % d; p = ivec2(p.x >= s.x ? d.x - 1 - p.x : p.x, p.y >= s.y ? d.y - 1 - p.y : p.y); }
      else p = (p % s + s) % s;
      uvec2 q = pix[m + p.y * s.x + p.x];
      return vec4(unpackHalf2x16(q.x), unpackHalf2x16(q.y));
    }
    vec4 img_at(int q, vec2 uv, int ip, int ext) {           /* q: where it begins, width, height */
      int m = H(q);
      ivec2 s = ivec2(H(q + 1), H(q + 2));
      vec2 p = vec2(clamp(uv.x, -1e6, 1e6), 1. - clamp(uv.y, -1e6, 1e6)) * vec2(s) - .5, f = p - floor(p);
      if (ip == 1) return img_px(m, ivec2(floor(p + .5)), s, ext);
      ivec2 a = ivec2(floor(p));
      return mix(mix(img_px(m, a, s, ext), img_px(m, a + ivec2(1, 0), s, ext), f.x), mix(img_px(m, a + ivec2(0, 1), s, ext), img_px(m, a + 1, s, ext), f.x), f.y);
    }
    vec2 box_uv(vec3 n, vec3 v) {
      vec3 q = abs(n);
      return q.x > q.y && q.x > q.z ? vec2(n.x > 0. ? v.y : -v.y, v.z) : q.y > q.z ? vec2(n.y > 0. ? -v.x : v.x, v.z) : v.xy;
    }
    vec2 round_uv(vec3 q, bool ball) {
      q -= .5;
      return vec2(atan(q.x, -q.y) / (2. * PI) + .5, ball ? asin(clamp(q.z / max(length(q), 1e-9), -1., 1.)) / PI + .5 : q.z + .5);
    }
    vec2 env_uv(vec3 v) { v = norm(v); return vec2(-atan(v.y, v.x) / (2. * PI) + .5, asin(clamp(v.z, -1., 1.)) / PI + .5); }
    vec4 sky_at(vec3 d) {                                    /* the table of sky_make: SKYW 128, SKYH 96 */
      vec3 s = F3(43);
      float a = abs(atan(d.x, d.y) - atan(s.x, s.y)), v = sqrt(asin(sat(d.z)) / (PI / 2.)) * 95., u, dim = d.z < 0. ? exp(d.z * 20.) : 1.;
      if (a > PI) a = 2. * PI - a;
      u = a / PI * 127.;
      int x = clamp(int(u), 0, 126), y = clamp(int(v), 0, 94), q = H(19) + (y * 128 + x) * 3;
      return vec4(mix(mix(F3(q), F3(q + 3), u - float(x)), mix(F3(q + 384), F3(q + 387), u - float(x)), v - float(y)) * dim, 1.);
    }
    float fresnel(float ci, float eta) {
      float c = abs(ci), g = eta * eta - 1. + c * c, a, b;
      if (g <= 0.) return 1.;
      g = sqrt(g); a = (g - c) / (g + c); b = (c * (g + c) - 1.) / (c * (g - c) + 1.);
      return .5 * a * a * (1. + b * b);
    }
    vec3 toward(in Cx c, vec3 n) { n = norm(n); float d = dot(n, c.I); return d < .02 ? norm(n + c.I * (.02 - d)) : n; }
    vec4 layer(float f, float g, int back, int o) {
      f = clamp(f, 0., 1. - 1e-5); g = abs(g);
      return vec4(vec3(o == 0 ? fresnel(g, back != 0 ? 1. - f : 1. / (1. - f)) : 1. - (f == .5 ? g : pow(g, f < .5 ? 2. * f : .5 / (1. - f)))), 1.);
    }
    vec3 nmap(in Cx c, vec3 a, float f, int sp) {
      vec3 v = a * 2. - 1.;
      if (sp == 0) v = c.T * v.x + cross(c.N, c.T) * (c.hand * v.y) + c.N * max(v.z, 1e-3);
      else if (sp == 1 && c.o >= 0) v = mdir(H(12) + c.o * 40 + 24, v);
      return norm(mix(c.N, norm(v), f));
    }
    float bump_e(in Cx c) { return c.o < 0 ? 1e-3 : 1e-3 * max(length(mdir(H(12) + c.o * 40 + 24, vec3(1.))) * .5, 1e-6); }
    Cx nudge(Cx c, vec3 q, vec2 uv) {                        /* a little beside, for the slope */
      if (c.o >= 0) { int b = H(12) + c.o * 40; vec3 v = mdir(b, q); c.L += v; c.G += v * F3(b + 15); }
      c.P += q; c.uv += uv;
      return c;
    }

  );
static const char trace_nodes[] =
  GLSL(
    vec3 bump_x(vec3 N, vec3 T) { return norm(T - N * dot(T, N)); }
    vec3 bump_y(vec3 N, vec3 T) { return cross(N, bump_x(N, T)); }
    vec3 bent(vec3 N, vec3 T, float k, float e, float h, float hx, float hy) { return norm(N - (bump_x(N, T) * (hx - h) + bump_y(N, T) * (hy - h)) / e * k); }
    vec4 srgb4(vec4 a) { return vec4(to_srgb(a.xyz), a.w); }
    vec4 sat3(vec4 a) { return vec4(sat(a.xyz), a.w); }
    vec4 hsv_node(vec4 a, float h, float s, float v, float f) {
      vec3 x = rgb_hsv(a.xyz);
      return vec4(mix(a.xyz, hsv_rgb(vec3(x.x + h - .5, sat(x.y * s), x.z * v)), f), a.w);
    }
    vec4 obj_info(in Cx c, int o) {
      int b = H(12) + c.o * 40;
      if (c.o < 0) return vec4(0., 0., 0., 1.);
      return vec4(o == 0 ? vec3(F(b + 27), F(b + 31), F(b + 35)) : o == 1 ? F3(b + 18) : vec3(o == 2 ? F(b + 21) : o == 5 ? h01(H(b + 22), 1, 2, 3) : 0.), 1.);
    }

    /* ── surfaces ── */
    vec2 env_fit(float r, float c) {
      float x = 1. - r, y = r * -.0275 + .0425, z = r * -.572 + 1.04, w = r * .022 - .04, q = min(x * x, exp2(-9.28 * c)) * x + y;
      return sat(vec2(-1.04, 1.04) * q + vec2(z, w));
    }
    int lobe(int k, vec3 w, vec3 c, vec3 n) {                /* its place, or -1 */
      if (mute || nl >= NL || dot(w, c) <= 1e-9) return -1;
      l[nl] = Lobe(max(w * c, 0.), 0., vec3(0.), 1., n, 0., 1., k, 1);
      return nl++;
    }
    float rough2(float r) { return max(r * r, 2e-4); }
    float spec_lobe(in Cx c, vec3 w, vec3 f0, float f90, float r, vec3 n) {
      r = sat(r);
      vec2 e = env_fit(r, abs(dot(n, c.I)));
      vec3 k = 1. + f0 * (1. / max(e.x + e.y, .1) - 1.), q;
      int i = lobe(1, w, vec3(1.), n);
      if (i >= 0) { l[i].a = rough2(r); l[i].f90 = f90; l[i].f0 = f0; l[i].c *= k; }
      q = (f0 * e.x + e.y * f90) * k;
      return max(max(q.x, max(q.y, q.z)), 0.);
    }
    void glossy(in Cx c, vec3 w, vec3 col, float r, vec3 n) { int k = nl; spec_lobe(c, w, col, 1., r, n); if (nl > k) l[k].f90 = -1.; }
    void glass(in Cx c, vec3 w, vec3 col, float r, float ior, vec3 n, int refl) {
      int i = lobe(2, w, col, n);
      ior = max(ior, 1.0001);
      if (i >= 0) { l[i].a = rough2(r); l[i].eta = c.back != 0 ? 1. / ior : ior; l[i].refl = refl; }
    }
    void principled(in Cx c, vec3 w, vec3 N, vec3 base, float me, float ro, float ior, float al, float spec, vec3 tint, float tr, float co, float cor, float coi, vec3 cot, float sh, float shr, vec3 sht, vec3 ec, float es) {
      float e;
      al = sat(al); me = sat(me); tr = sat(tr); ro = sat(ro); ior = max(ior, 1.); co = sat(co); sh = sat(sh);
      if (al < 1.) { lobe(3, w * (1. - al), vec3(1.), c.N); w *= al; }
      if (es > 0.) em += w * ec * es;
      if (mute) return;
  ) "\n#ifdef COAT\n" GLSL(
      if (co > 0.) {
        float q = max(coi, 1.); q = (q - 1.) / (q + 1.);
        e = spec_lobe(c, w * co, vec3(q * q), 1., cor, c.N);
        w *= (1. - co * e) * (1. - co + co * cot);
      }
  ) "\n#endif\n#ifdef SHEEN\n" GLSL(
      if (sh > 0.) {
        int i = lobe(5, w * sh, sht, N);
        if (i >= 0) l[i].a = clamp(shr, .07, 1.);
        e = 1. - abs(dot(N, c.I)); w *= 1. - sh * .35 * e * e;
      }
  ) "\n#endif\n" GLSL(
      if (me > 0.) spec_lobe(c, w * me, base, 1., ro, N);
      w *= 1. - me;
      if (tr > 0.) glass(c, w * tr, sqrt(base), ro, ior, N, 1);
      w *= 1. - tr;
      if (w.x + w.y + w.z > 1e-7) {
        float q = (ior - 1.) / (ior + 1.); q *= q * 2. * sat(spec);
        e = q > 0. ? spec_lobe(c, w, sat(q * tint), sat(q * 50.), ro, N) : 0.;
        lobe(0, w * (1. - sat(e)), base, N);
      }
    }
  );
/* between these two: void mat_eval(in Cx c, int cls, int q) with the materials and the surroundings of the scene */
static const char trace_main[] =
  GLSL(
    void eval(in Cx c, int m) {                              /* m: material, or -1 */
      nl = 0; em = vec3(0.);
      int at = H(17) + (m + 2) * 2;
      mat_eval(c, H(at), H(at + 1));
      if (mute) return;
      float sum = 0.;
      for (int i = 0; i < nl; i++) {
        float k = dot(l[i].c, LUM);
        if (l[i].k == 1) {
          float f = dot(l[i].f0, LUM);
          vec2 e = env_fit(sqrt(l[i].a), abs(dot(l[i].n, c.I)));
          k *= l[i].f90 < 0. ? f : max(f * e.x + e.y * l[i].f90, .02);
        }
        sum += l[i].w = k;
      }
      for (int i = 0; i < nl; i++) l[i].w = sum > 0. ? l[i].w / sum : 0.;
    }
    float ggx_d(float a, float c, float s2) { float t = c * c * a * a + s2; return c <= 0. ? 0. : a * a / (PI * t * t); }      /* s2: the squared sine, as 1 - c * c is too coarse */
    float ggx_l(float a, float c) { float c2 = c * c; if (c2 <= 0.) return 1e9; float x = a * a * max(1. - c2, 0.) / c2; return x / (sqrt(1. + x) + 1.) / 2.; }
    vec3 ggx_vndf(vec3 v, float a, vec2 u) {
      vec3 h = norm(vec3(a * v.x, a * v.y, v.z)), t1, t2;
      float q = h.x * h.x + h.y * h.y, r = sqrt(u.x), p = 2. * PI * u.y, x = r * cos(p), y = r * sin(p), s = .5 * (1. + h.z);
      t1 = q > 0. ? vec3(-h.y, h.x, 0.) * inversesqrt(q) : vec3(1., 0., 0.);
      t2 = cross(h, t1);
      y = (1. - s) * sqrt(max(1. - x * x, 0.)) + s * y;
      h = t1 * x + t2 * y + h * sqrt(max(1. - x * x - y * y, 0.));
      return norm(vec3(a * h.x, a * h.y, max(h.z, 0.)));
    }
    float bsdf_at(vec3 o, vec3 i, vec3 ng, out vec3 f) {
      float pdf = 0.;
      bool side = (dot(ng, o) > 0.) == (dot(ng, i) > 0.);
      f = vec3(0.);
      for (int q = 0; q < nl; q++) {
        int k = l[q].k;
        vec3 n = l[q].n;
        float ci = dot(n, i), co = dot(n, o), p = 0., v = 0.;
        if (k == 3 || co <= 0.) continue;
        if (k == 0) {
          if (ci <= 0. || !side) continue;
          p = v = ci / PI;
        }
  ) "\n#ifdef BACK\n" GLSL(
        else if (k == 4) {
          if (ci >= 0. || side) continue;
          p = v = -ci / PI;
        }
  ) "\n#endif\n#ifdef SHEEN\n" GLSL(
        else if (k == 5) {
          if (ci <= 0. || !side) continue;
          float hn = dot(n, norm(o + i)), r = 1. / l[q].a;
          v = (2. + r) * pow(sqrt(max(1. - hn * hn, 0.)), r) / (2. * PI) / (4. * (ci + co - ci * co)) * ci;
          p = ci / PI;
        }
  ) "\n#endif\n" GLSL(
        else if (k == 1 || ci > 0.) {
          vec3 h = norm(o + i);
          float hn = dot(h, n), ho = dot(h, o), d, lo;
          if (ci <= 0. || !side || ho <= 0. || (k == 2 && l[q].refl == 0)) continue;
          d = ggx_d(l[q].a, hn, dot2(cross(n, h))); lo = ggx_l(l[q].a, co);
          v = d / (4. * co) / (1. + lo + ggx_l(l[q].a, ci));
          p = d / (1. + lo) / (4. * co);
          if (k == 1) {
            float s = sat(1. - ho), t = l[q].f90 < 0. ? 0. : s * s * s * s * s;
            f += l[q].c * (l[q].f0 + (max(l[q].f90, 0.) - l[q].f0) * t) * v;
            pdf += l[q].w * p;
            continue;
          }
          d = fresnel(ho, l[q].eta);
          f += mix(vec3(0.), vec3(max(l[q].c.x, max(l[q].c.y, l[q].c.z))), greaterThan(l[q].c, vec3(0.))) * v * d;
          pdf += l[q].w * p * d;
          continue;
        }
  ) "\n#ifdef GLASS\n" GLSL(
        else {
          if (side) continue;
          float eta = l[q].eta, hn, ho, hi, F_, d, lo, dn;
          vec3 h = norm(o + i * eta);
          if (dot(h, n) < 0.) h = -h;
          hn = dot(h, n); ho = dot(h, o); hi = dot(h, i);
          if (ho <= 0. || hi >= 0.) continue;
          F_ = l[q].refl != 0 ? fresnel(ho, eta) : 0.;
          d = ggx_d(l[q].a, hn, dot2(cross(n, h))); lo = ggx_l(l[q].a, co);
          dn = ho + eta * hi; dn *= dn;
          if (dn < 1e-12) continue;
          v = (1. - F_) * d * abs(ho * hi) * eta * eta / dn / co / (1. + lo + ggx_l(l[q].a, -ci));
          p = (1. - F_) * d * ho / (1. + lo) / co * eta * eta * abs(hi) / dn;
        }
  ) "\n#endif\n" GLSL(
        f += l[q].c * v;
        pdf += l[q].w * p;
      }
      return pdf;
    }
    int bsdf_pick(vec3 o, float u, vec2 r, out vec3 i) {
      int q = 0;
      i = o;
      if (nl == 0) return -1;
      while (q < nl - 1 && u >= l[q].w) u -= l[q++].w;
      if (l[q].w <= 0.) return -1;
      int k = l[q].k;
      vec3 n = l[q].n, x, y, h, v;
      if (k == 3) { i = -o; return k; }
      onb(n, x, y);
      if (k == 0 || k > 3) {
        float s = sqrt(r.x), p = 2. * PI * r.y;
        i = x * (s * cos(p)) + y * (s * sin(p)) + n * (sqrt(max(1. - r.x, 0.)) * (k == 4 ? -1. : 1.));
        return k;
      }
      v = vec3(dot(o, x), dot(o, y), dot(o, n));
      if (v.z <= 0.) return -1;
      h = ggx_vndf(v, l[q].a, r);
      h = x * h.x + y * h.y + n * h.z;
      float c = dot(o, h);
      if (k == 2) {
        float eta = l[q].eta, t;
        if (clamp(u / l[q].w, 0., .999999) >= (l[q].refl != 0 ? fresnel(c, eta) : 0.)) {
          t = 1. - (1. - c * c) / (eta * eta);
          if (t <= 0.) return -1;
          i = norm(h * (c / eta - sqrt(t)) - o / eta);
          return k;
        }
      }
      i = h * (2. * c) - o;
      return k;
    }

    /* ── lights: 24 numbers for each lamp ── */
    float chance(int k, vec3 p) {                            /* how much source k counts at p; lamps, glowing triangles, surroundings */
      int n = H(7);
      if (k >= n) return k == n ? F(40) : F(41);
      int b = H(13) + k * 24;
      float w = F(b + 23), r = F(b + 19);
      return H(b) == 1 ? w : w / max(dot2(p - F3(b + 3)), r * r + 1e-6);
    }
    float chances(vec3 p) { float s = 0.; for (int k = 0; k < H(7) + 2; k++) s += chance(k, p); return s; }
    float lamp_hit(int b, vec3 o, vec3 d, inout float t, out vec3 e) {
      int k = H(b);
      vec3 n = F3(b + 12);
      float r = F(b + 19), m = 1., pdf;
      e = vec3(0.);
      if (k == 1) {
        if (r <= 0. || dot2(d + n) / 2. > F(b + 20) * 1.000001) return 0.;
        t = 1e30; pdf = 1. / (2. * PI * F(b + 20));
      }
      else if (k == 3) {
        vec3 x = F3(b + 6), y = F3(b + 9), h;
        float c = -dot(d, n), q, u, v;
        if (c <= 1e-6) return 0.;
        q = dot(F3(b + 3) - o, n) / -c;
        if (q <= 1e-9 || q >= t) return 0.;
        h = o + d * q - F3(b + 3);
        u = dot(h, x) / max(dot(x, x), 1e-20); v = dot(h, y) / max(dot(y, y), 1e-20);
        if (H(b + 1) != 0 ? u * u + v * v > 1. : abs(u) > 1. || abs(v) > 1.) return 0.;
        t = q; pdf = q * q / (F(b + 18) * c);
      }
      else {
        vec3 q = F3(b + 3) - o;
        float a = dot(q, d), D2 = dot(q, q), x = r * r - dot2(q - d * a), s2;
        if (r <= 0. || x < 0. || D2 <= r * r) return 0.;
        x = a - sqrt(x);
        if (x <= 1e-9 || x >= t) return 0.;
        t = x; s2 = r * r / D2;
        pdf = 1. / (2. * PI * (s2 / (1. + sqrt(1. - s2))));
        if (k == 2) { m = sat((dot(n, -q * inversesqrt(D2)) - F(b + 21)) / F(b + 22)); m = m * m * (3. - 2. * m); }
      }
      e = F3(b + 15) * m;
      return pdf;
    }
    float lamp_pick(int b, vec3 p, vec2 u, out vec3 d, out float t, out vec3 e) {      /* -1: it is a point, divided already */
      int k = H(b);
      vec3 n = F3(b + 12), x, y, q;
      float r = F(b + 19), a;
      e = vec3(0.); d = n; t = 1e30;
      if (k == 3) {
        u = u * 2. - 1.;
        if (H(b + 1) != 0) { a = (u.y + 1.) * PI; u = sqrt((u.x + 1.) / 2.) * vec2(cos(a), sin(a)); }
        d = norm(F3(b + 3) + (F3(b + 6) * u.x + F3(b + 9) * u.y) * .9999 - p);
        return lamp_hit(b, p, d, t, e);
      }
      q = k == 1 ? -n : F3(b + 3) - p;
      float dist = k == 1 ? 1. : length(q), m = F(b + 20);
      if (dist < 1e-9) return 0.;
      q /= dist;
      if (k != 1) {
        if (r >= dist) return 0.;
        a = r * r / (dist * dist); m = a / (1. + sqrt(1. - a));
      }
      if (r <= 0.) {
        a = 1.; d = q;
        if (k != 1) t = dist;
        if (k == 2) { a = sat((-dot(n, q) - F(b + 21)) / F(b + 22)); a = a * a * (3. - 2. * a); }
        e = F3(b + 15) * a / (k == 1 ? 1. : dist * dist);
        return -1.;
      }
      onb(q, x, y);
      a = u.x * m; u.y *= 2. * PI;
      d = norm((x * cos(u.y) + y * sin(u.y)) * sqrt(max(a * (2. - a), 0.)) + q * (1. - a));
      a = lamp_hit(b, p, d, t, e);
      if (a <= 0.) { d = q; t = 1e30; a = lamp_hit(b, p, d, t, e); }
      return a;
    }
    float env_pdf(vec3 d) {                                  /* a table of 256 * 128 */
      float s = sqrt(max(1. - d.z * d.z, 0.));
      if (H(9) == 0 || s < 1e-6) return 0.;
      int x = clamp(int((atan(d.y, d.x) / (2. * PI) + .5) * 256.), 0, 255), y = clamp(int(acos(clamp(d.z, -1., 1.)) / PI * 128.), 0, 127), c = H(15) + y * 257 + x, r = H(16) + y;
      return (F(c + 1) - F(c)) * 256. * (F(r + 1) - F(r)) * 128. / (2. * PI * PI * s);
    }
    int cdf(int c, int n, float u) { int a = 0, b = n; while (b - a > 1) { int m = (a + b) / 2; if (F(c + m) <= u) a = m; else b = m; } return a; }
    vec3 env_pick(vec2 u) {
      int y = cdf(H(16), 128, u.y), c = H(15) + y * 257, x = cdf(c, 256, u.x), r = H(16) + y;
      float t = (float(y) + (u.y - F(r)) / max(F(r + 1) - F(r), 1e-12)) / 128. * PI, p = ((float(x) + (u.x - F(c + x)) / max(F(c + x + 1) - F(c + x), 1e-12)) / 256. - .5) * 2. * PI;
      return vec3(cos(p) * sin(t), sin(p) * sin(t), cos(t));
    }
    vec3 world_at(vec3 d, int ray) {
      Cx c;
      c.P = c.G = c.L = d; c.N = c.Ng = c.I = -d; c.T = vec3(1., 0., 0.); c.uv = vec2(0.); c.col = vec4(0.); c.hand = 1.; c.back = 0; c.ray = ray; c.isl = 0; c.o = -1;
      em = vec3(0.); mute = true; mat_world(c, H(H(17) + 1)); mute = false;
      return em;
    }
    Cx hit_cx(in Hit h, vec3 d, int ray) {
      Cx c;
      int x = h.i * 16;
      float w = 1. - h.u - h.v;
      vec3 a = tris[h.i].a, b = tris[h.i].b, n = norm(vec3(X[x], X[x + 1], X[x + 2]) * w + vec3(X[x + 3], X[x + 4], X[x + 5]) * h.u + vec3(X[x + 6], X[x + 7], X[x + 8]) * h.v);
      vec2 u0 = vec2(X[x + 9], X[x + 10]), u1 = vec2(X[x + 11], X[x + 12]), u2 = vec2(X[x + 13], X[x + 14]);
      c.o = tris[h.i].o; c.isl = int(X[x + 15]); c.ray = ray; c.I = -d;
      c.P = tris[h.i].p + a * h.u + b * h.v;
      c.Ng = norm(cross(a, b));
      if (dot(c.Ng, n) < 0.) c.Ng = -c.Ng;
      c.back = dot(c.Ng, c.I) < 0. ? 1 : 0;
      if (c.back != 0) { c.Ng = -c.Ng; n = -n; }
      float k = dot(n, c.I);
      c.N = k < .001 ? norm(n + c.I * (.001 - k)) : n;
      c.uv = u0 * w + u1 * h.u + u2 * h.v;
      u1 -= u0; u2 -= u0;
      float det = u1.x * u2.y - u2.x * u1.y;
      c.hand = det < 0. != (c.back != 0) ? -1. : 1.;
      c.T = abs(det) > 1e-14 ? (a * u2.y - b * u1.y) / det : a;
      c.T -= c.N * dot(c.T, c.N);
      if (length(c.T) < 1e-12) onb(c.N, c.T, n);
      c.T = norm(c.T);
      int q = H(12) + c.o * 40;
      c.L = mpt(q, c.P);
      c.G = (c.L - F3(q + 12)) * F3(q + 15);
      c.col = vec4(1.);
      if (H(18) != 0 && D[H(18) + h.i * 2 + 1] != 0u) {      /* colours of the corners of the face */
        int f = H(18) + h.i * 2;
        float tot = 0.;
        c.col = vec4(0.);
        for (int i = 0, z = H(f); i < H(f + 1); i++, z += 7) {
          float g = 1. / (1e-9 + dot2(F3(z) - c.L));
          tot += g; c.col += g * vec4(F3(z + 3), F(z + 6));
        }
        c.col /= tot;
      }
      return c;
    }
    float eps_at(vec3 p, int i) {
      vec3 m = max(abs(p), max(abs(tris[i].a), abs(tris[i].b)));
      return max(m.x, max(m.y, m.z)) * 1e-6 + 1e-9;
    }
    vec3 seen(vec3 o, vec3 d, float t) {                     /* what arrives of light on its way */
      vec3 k = vec3(1.);
      float at = 0., e = 0.;
      for (int n = 0; n < 64; n++) {
        Hit h = trace(o + d * at, d, e, t - at, true, 1);
        if (h.i < 0) return k;
  ) "\n#ifdef CLEAR\n" GLSL(
        if ((tris[h.i].f & 1) != 0) break;
        eval(hit_cx(h, d, 1), tris[h.i].m);
        vec3 a = vec3(0.);
        for (int i = 0; i < nl; i++) if (l[i].k == 3) a += l[i].c;
        k *= a;
        if (k.x + k.y + k.z < 1e-5) break;
        at += h.t; e = eps_at(o, h.i) + at * 2e-7;
  ) "\n#else\n" GLSL(
        break;
  ) "\n#endif\n" GLSL(
      }
      return vec3(0.);
    }
    vec3 capped(vec3 e, bool first) {                        /* no single path outshines the picture */
      float m = max(e.x, max(e.y, e.z));
      return isnan(m) || isinf(m) ? vec3(0.) : m > 10. && !first ? e * (10. / m) : e;
    }
    float mis(float a, float b) { return a * a / (a * a + b * b); }
    void add(int at, vec3 v) { O[at] = floatBitsToUint(uintBitsToFloat(O[at]) + v.x); O[at + 1] = floatBitsToUint(uintBitsToFloat(O[at + 1]) + v.y); O[at + 2] = floatBitsToUint(uintBitsToFloat(O[at + 2]) + v.z); }

    void main() {
      int id = int(gl_GlobalInvocationID.x), W = H(0), Y = H(1), nt = H(2) * ((Y + 31) / 32), job = J + id / 1024, tile = job % nt, pass = job / nt, g = id % 1024 / 64, k = id % 64;
      int x = tile % H(2) * 32 + g % 4 * 8 + k % 8, y = tile / H(2) * 32 + g / 4 * 8 + k / 8, nk = H(7), bounces = H(5);
      if (x >= W || y >= Y || pass >= H(3)) return;
      bool live = true, lit = pass < H(4);
      Rnd rn = Rnd(uint(pass), hash3(x, y, 12345), 0);
      vec3 o = vec3(0.), d, from, Th = vec3(1.), oc = vec3(0.), alb = oc, nor = oc, gp = oc;
      float pdf = -1., tmin = F(47), oa = 0.;
      int ray = 0, clear = 0, first = 1, b = 0, who = -1, gi = -1;
      vec2 u = rnd2(rn), a = rnd2(rn), q;
      u = mix(1. - sqrt(2. - 2. * u), sqrt(2. * u) - 1., lessThan(u, vec2(.5))) * .8 + .5;
      q = (vec2(float(x) + u.x, float(y) + u.y) / vec2(W, Y) * 2. - 1.) * vec2(F(20), -F(21)) + vec2(F(23), F(24));
      d = vec3(q, -1.);
      if (H(25) != 0) { o = vec3(q, 0.); d = vec3(0., 0., -1.); }
      else if (F(26) > 0.) { o = vec3(sqrt(a.x) * F(26) * vec2(cos(a.y * 2. * PI), sin(a.y * 2. * PI)), 0.); d = d * F(27) - o; }
      from = o = mpt(28, o); d = norm(mdir(28, d));
      rn.i += uint(H(6) * H(3));
      while (live) {                                         /* from one place to the next */
        Hit h = trace(o, d, tmin, 1e30, false, ray);
        vec3 so, sd, sk = vec3(0.), e, f, w;
        float st = 0., all, lt, t, off;
        int hl = -1;
        bool sfirst = false;
        live = false;                                        /* until it is known to go on */
        do {
          if (b >= bounces + 33) break;
          if (ray != 0 || H(42) != 0) {
            float best = 1e30;
            for (int i = 0; i < nk; i++) {
              int lb = H(13) + i * 24;
              if (ray == 0 && H(lb + 2) == 0) continue;
              t = h.i < 0 ? 1e30 : h.t;
              lt = lamp_hit(lb, o, d, t, e);
              if (lt > 0. && (t < best || hl < 0)) {
                best = t; hl = i;
                f = e * (pdf > 0. ? mis(pdf, lt * chance(i, from) / chances(from)) : 1.);
              }
            }
          }
          if (hl >= 0) {
            bool sun = H(H(13) + hl * 24) == 1;
            if (!sun || h.i < 0) oc += capped(Th * f, first != 0);
            if (!sun) { oa = 1.; break; }
          }
          if (h.i < 0) {
            if (ray == 0 && H(10) != 0) break;
            e = world_at(d, ray);
            oc += capped(Th * e * (pdf > 0. && H(9) != 0 ? mis(pdf, env_pdf(d) * chance(nk + 1, from) / chances(from)) : 1.), first != 0);
            if (ray == 0) { if (first == 1 && clear == 0) alb = min(e, 1.); oa = 1.; }
            break;
          }
          Cx c = hit_cx(h, d, ray);
          off = eps_at(c.P, h.i) * 4.;
          eval(c, tris[h.i].m);
          if (who < 0) who = c.o;
          if (em.x + em.y + em.z > 0.) {
            float p = 1.;
            if (pdf > 0. && (tris[h.i].f & 2) != 0) p = mis(pdf, dot2(c.P - from) / max(abs(dot(c.Ng, d)), 1e-9) / F(48) * chance(nk, from) / chances(from));
            oc += capped(Th * em * p, first != 0);
          }
          if (first == 1) {
            float s = 0.;
            for (int i = 0; i < nl; i++) if (l[i].k != 3) { s += l[i].w; alb += l[i].k == 1 ? l[i].c * l[i].f0 : l[i].c; }
            alb = min(alb + em, 1.);
            if (s > .5) { nor = c.N; first = 0; gi = c.o; gp = c.P; }
            if (s > 0.) oa = 1.;
          }
          if (!lit && first == 0) break;
          if (b - clear >= bounces) { oa = 1.; break; }
          all = chances(c.P);
          bool rough = false;
          for (int i = 0; i < nl; i++) rough = rough || l[i].k != 3;
          vec2 r2 = rnd2(rn);
          float un = rnd1(rn) * all;
          if (rough && all > 0.) {
            int i = 0;
            float cj = chance(0, c.P);
            while (i < nk + 1 && un >= cj) { un -= cj; cj = chance(++i, c.P); }
            all = cj / all; lt = 0.; t = 1e30;
            if (all > 0.) {
              if (i < nk) lt = lamp_pick(H(13) + i * 24, c.P, r2, w, t, e);
  ) "\n#ifdef LTRI\n" GLSL(
              else if (i == nk) {
                int a = 0, z = H(8) - 1, q = H(14);
                float at = un / cj * F(48), s = sqrt(r2.x);
                while (a < z) { int m = (a + z) / 2; if (F(q + m * 2) <= at) a = m + 1; else z = m; }
                a = H(q + a * 2 + 1);
                w = tris[a].p + tris[a].a * (s * (1. - r2.y)) + tris[a].b * (s * r2.y) - c.P; t = length(w);
                if (t > 1e-9) {
                  w /= t;
                  Cx lc = hit_cx(Hit(t, s * (1. - r2.y), s * r2.y, a), w, 1);
                  mute = true; vec3 keep = em; int n0 = nl; eval(lc, tris[a].m); e = em; em = keep; nl = n0; mute = false;
                  lt = t * t / max(abs(dot(lc.Ng, w)), 1e-9) / F(48);
                  t *= .99999;
                }
              }
  ) "\n#endif\n#ifdef ENVK\n" GLSL(
              else if (i == nk + 1) {
                w = env_pick(r2); lt = env_pdf(w);
                if (lt > 0.) { int n0 = nl; e = world_at(w, 1); nl = n0; }
              }
  ) "\n#endif\n" GLSL(
            }
            if (lt != 0.) {
              float pb = bsdf_at(c.I, w, c.Ng, f);
              if (f.x + f.y + f.z > 0.) {
                so = c.P + c.Ng * (dot(w, c.Ng) > 0. ? off : -off); sd = w; st = t; sfirst = first != 0;
                if (lt > 0.) lt *= all;
                sk = Th * f * e * (lt < 0. ? 1. / all : lt / (lt * lt + pb * pb));
              }
            }
          }
          r2 = rnd2(rn);
          int i = bsdf_pick(c.I, rnd1(rn), r2, w);
          if (i < 0) break;
          if (i == 3) {
            float q = 0.;
            vec3 s = vec3(0.);
            for (int z = 0; z < nl; z++) if (l[z].k == 3) { q += l[z].w; s += l[z].c; }
            Th *= s / q; o = c.P - c.Ng * off;
            if (++clear > 32) break;
          }
          else {
            float p = bsdf_at(c.I, w, c.Ng, f);
            if (!(p > 0.)) break;
            Th *= f / p; pdf = p; from = c.P; first = 0;
            ray = i == 0 || i > 3 ? 2 : 3;
            o = c.P + c.Ng * (dot(w, c.Ng) > 0. ? off : -off);
          }
          d = w; tmin = 0.;
          if (b > 2) {
            float p = min(max(Th.x, max(Th.y, Th.z)), 1.);
            if (rnd1(rn) >= p) break;
            Th /= p;
          }
          b++;
          live = true;
        } while (false);
        if (sk.x + sk.y + sk.z > 0.) oc += capped(sk * seen(so, sd, st), sfirst);
      }
      int at = (y * W + x) * H(11);
      if (lit) {
        if (any(isnan(oc)) || any(isinf(oc))) oc = vec3(0.);
        add(at, oc); O[at + 3] = floatBitsToUint(uintBitsToFloat(O[at + 3]) + oa);
        if (H(46) != 0) add(at + 12, alb);
      }
      add(at + 4, alb); add(at + 8, nor);
      if (pass == 0) {
        O[at + 7] = uint(who < 0 ? -1 : who + 1); O[at + 11] = uint(gi < 0 ? -1 : gi + 1);
        if (H(46) != 0) { O[at + 16] = floatBitsToUint(gp.x); O[at + 17] = floatBitsToUint(gp.y); O[at + 18] = floatBitsToUint(gp.z); }
      }
    }
  );
