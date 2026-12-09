// Host-side frame synthesis (DM_FRAMEGEN, nvn_fg.inc):
//   fgw_luma0 / fgw_down2   5-level quarter-resolution luma pyramid per snapshot slot
//   fgw_search / fgw_median coarse-to-fine block matching (vectors from cur to prev in level pixels) + 3x3 median
//   fgw_conf / fgw_pin      mean camera motion accumulation + still-overlay (HUD) pinning to zero motion
//   fgw_pick                per 2x2 pixels of the picture: pick best motion among {0, global mean, 3x3 block neighbours}
//   fgw_interp              per pixel: pick best of 4 nearest 2x2 tiles (5-tap plus), Catmull-Rom bidirectional warp,
//                           and newer-frame fine-detail preservation (so moving camera pans keep real-frame sharpness)
#include <metal_stdlib>
using namespace metal;

struct FgwParams {
    int R, coarse, patch, sub;
    float lambda, zbias;
    int gx, gy;
};

kernel void fgw_luma0(texture2d<float> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    float2 sz = float2(dst.get_width(), dst.get_height()), uv = (float2(g) + 0.5f) / sz, o = 0.25f / sz;
    float3 c = src.sample(s, uv + float2(-o.x, -o.y)).rgb + src.sample(s, uv + float2(o.x, -o.y)).rgb
             + src.sample(s, uv + float2(-o.x,  o.y)).rgb + src.sample(s, uv + float2(o.x,  o.y)).rgb;
    dst.write(float4(dot(c * 0.25f, float3(0.299f, 0.587f, 0.114f)), 0, 0, 0), g);
}

kernel void fgw_down2(texture2d<float> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    float2 uv = (float2(g) * 2.0f + 1.0f) / float2(src.get_width(), src.get_height());
    dst.write(src.sample(s, uv), g);
}

static inline float fgw_px(texture2d<float> t, int2 q, int2 lim) { return t.read(uint2(clamp(q, int2(0), lim))).r; }

static float fgw_sad(texture2d<float> cur, texture2d<float> prev, int2 q, int2 d, int r, int2 lim) {
    float c = 0;
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++)
        c += fabs(fgw_px(cur, q + int2(x, y), lim) - fgw_px(prev, q + d + int2(x, y), lim));
    return c;
}

static inline float fgw_sad_c2(thread const float (&cp)[25], texture2d<float> prev, int2 q, int2 d, int2 lim) {
    float c = 0;
    #pragma unroll
    for (int y = -2; y <= 2; y++) {
        #pragma unroll
        for (int x = -2; x <= 2; x++)
            c += fabs(cp[(y + 2) * 5 + (x + 2)] - fgw_px(prev, q + d + int2(x, y), lim));
    }
    return c;
}

static inline float fgw_sad_c1(thread const float (&cp)[9], texture2d<float> prev, int2 q, int2 d, int2 lim) {
    float c = 0;
    #pragma unroll
    for (int y = -1; y <= 1; y++) {
        #pragma unroll
        for (int x = -1; x <= 1; x++)
            c += fabs(cp[(y + 1) * 3 + (x + 1)] - fgw_px(prev, q + d + int2(x, y), lim));
    }
    return c;
}

static inline float fgw_sad_any(texture2d<float> cur, texture2d<float> prev, int2 q, int2 d, int r, int2 lim,
                                thread const float (&cp2)[25], thread const float (&cp1)[9]) {
    if (r == 2) return fgw_sad_c2(cp2, prev, q, d, lim);
    if (r == 1) return fgw_sad_c1(cp1, prev, q, d, lim);
    return fgw_sad(cur, prev, q, d, r, lim);
}

kernel void fgw_search(texture2d<float> cur [[texture(0)]], texture2d<float> prev [[texture(1)]], texture2d<float> coarse [[texture(2)]],
                       texture2d<float, access::write> mv [[texture(3)]], constant FgwParams &p [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {
    int2 lim = int2(cur.get_width(), cur.get_height()) - 1;
    if (g.x > uint(lim.x) || g.y > uint(lim.y)) return;
    int2 q = int2(g); int r = p.patch;
    float cp2[25], cp1[9];
    if (r == 2) {
        #pragma unroll
        for (int y = -2; y <= 2; y++) {
            #pragma unroll
            for (int x = -2; x <= 2; x++) cp2[(y + 2) * 5 + (x + 2)] = fgw_px(cur, q + int2(x, y), lim);
        }
    } else if (r == 1) {
        #pragma unroll
        for (int y = -1; y <= 1; y++) {
            #pragma unroll
            for (int x = -1; x <= 1; x++) cp1[(y + 1) * 3 + (x + 1)] = fgw_px(cur, q + int2(x, y), lim);
        }
    }
    float2 base = 0;
    if (p.coarse) {
        float bc0 = fgw_sad_any(cur, prev, q, int2(0), r, lim, cp2, cp1);
        float bc = bc0;
        int2 cl = int2(coarse.get_width(), coarse.get_height()) - 1, cq = q / 2;
        int2 prev_rd = int2(0);
        float prev_s = bc0;
        for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {
            float2 v = coarse.read(uint2(clamp(cq + int2(x, y), int2(0), cl))).xy * 2.0f;
            int2 rd = int2(round(v));
            float s;
            if (all(rd == int2(0))) s = bc0;
            else if (all(rd == prev_rd)) s = prev_s;
            else { s = fgw_sad_any(cur, prev, q, rd, r, lim, cp2, cp1); prev_rd = rd; prev_s = s; }
            float c = s + p.zbias * length(v);
            if (c < bc) { bc = c; base = v; }
        }
    }
    int2 b0 = int2(round(base)), best = b0; float bestc = 1e30f, best_raw = 0.0f;
    for (int y = -p.R; y <= p.R; y++) for (int x = -p.R; x <= p.R; x++) {
        int2 d = b0 + int2(x, y);
        float raw = fgw_sad_any(cur, prev, q, d, r, lim, cp2, cp1);
        float c = raw + p.lambda * length(float2(x, y)) + p.zbias * length(float2(d));
        if (c < bestc) { bestc = c; best = d; best_raw = raw; }
    }
    float2 v = float2(best);
    if (p.sub) {
        float c0 = best_raw;
        float cl = fgw_sad_any(cur, prev, q, best + int2(-1, 0), r, lim, cp2, cp1);
        float cr = fgw_sad_any(cur, prev, q, best + int2(1, 0), r, lim, cp2, cp1);
        float cu = fgw_sad_any(cur, prev, q, best + int2(0, -1), r, lim, cp2, cp1);
        float cd = fgw_sad_any(cur, prev, q, best + int2(0, 1), r, lim, cp2, cp1);
        float dx = cl - 2.0f * c0 + cr, dy = cu - 2.0f * c0 + cd;
        if (dx > 1e-4f) v.x += clamp(0.5f * (cl - cr) / dx, -0.5f, 0.5f);
        if (dy > 1e-4f) v.y += clamp(0.5f * (cu - cd) / dy, -0.5f, 0.5f);
    }
    mv.write(float4(v, 0, 0), g);
}

#define FGW_SW(a, b) do { float lo = min(a, b), hi = max(a, b); a = lo; b = hi; } while (0)
static inline float fgw_med9(float v0, float v1, float v2, float v3, float v4, float v5, float v6, float v7, float v8) {
    FGW_SW(v1, v2); FGW_SW(v4, v5); FGW_SW(v7, v8);
    FGW_SW(v0, v1); FGW_SW(v3, v4); FGW_SW(v6, v7);
    FGW_SW(v1, v2); FGW_SW(v4, v5); FGW_SW(v7, v8);
    v3 = max(v0, v3); v6 = max(v3, v6);
    v5 = min(v2, v5); v5 = min(v5, v8);
    FGW_SW(v4, v7); v4 = max(v1, v4); v4 = min(v4, v7);
    FGW_SW(v6, v4); FGW_SW(v4, v5);
    return max(v6, v4);
}
#undef FGW_SW

kernel void fgw_median(texture2d<float> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]], uint2 g [[thread_position_in_grid]]) {
    int2 lim = int2(src.get_width(), src.get_height()) - 1;
    if (g.x > uint(lim.x) || g.y > uint(lim.y)) return;
    float2 v[9]; int n = 0;
    #pragma unroll
    for (int y = -1; y <= 1; y++) {
        #pragma unroll
        for (int x = -1; x <= 1; x++)
            v[n++] = src.read(uint2(clamp(int2(g) + int2(x, y), int2(0), lim))).xy;
    }
    float mx = fgw_med9(v[0].x, v[1].x, v[2].x, v[3].x, v[4].x, v[5].x, v[6].x, v[7].x, v[8].x);
    float my = fgw_med9(v[0].y, v[1].y, v[2].y, v[3].y, v[4].y, v[5].y, v[6].y, v[7].y, v[8].y);
    dst.write(float4(mx, my, 0, 0), g);
}

kernel void fgw_conf(texture2d<float> cur [[texture(0)]], texture2d<float> prev [[texture(1)]], texture2d<float> mv [[texture(2)]],
                     texture2d<float, access::write> dst [[texture(3)]], device FgwParams &p [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {
    int2 lim = int2(cur.get_width(), cur.get_height()) - 1;
    bool active = g.x <= uint(lim.x) && g.y <= uint(lim.y);
    float2 vf = active ? mv.read(g).xy : float2(0.0f);
    int gx = active ? int(clamp(vf.x, -512.0f, 512.0f) * 16.0f) : 0;
    int gy = active ? int(clamp(vf.y, -512.0f, 512.0f) * 16.0f) : 0;
    int sgx = simd_sum(gx), sgy = simd_sum(gy);
    if (simd_is_first()) {
        if (sgx) atomic_fetch_add_explicit((device atomic_int *)&p.gx, sgx, memory_order_relaxed);
        if (sgy) atomic_fetch_add_explicit((device atomic_int *)&p.gy, sgy, memory_order_relaxed);
    }
    if (!active) return;
    int2 q = int2(g), d = int2(round(vf));
    float cp[25];
    float r = 0, m = 0;
    #pragma unroll
    for (int y = -2; y <= 2; y++) {
        #pragma unroll
        for (int x = -2; x <= 2; x++) {
            float cv = fgw_px(cur, q + int2(x, y), lim);
            cp[(y + 2) * 5 + (x + 2)] = cv;
            m += cv;
            r += fabs(cv - fgw_px(prev, q + d + int2(x, y), lim));
        }
    }
    r *= (1.0f / 25.0f);
    m *= (1.0f / 25.0f);
    float a = 0;
    #pragma unroll
    for (int i = 0; i < 25; i++) a += fabs(cp[i] - m);
    a *= (1.0f / 25.0f);
    float denom = a + 0.004f + 0.02f * m;
    float u = smoothstep(p.lambda, p.zbias, r / denom);
    if (p.sub > 0 && length(vf) >= 1.0f && a > 0.01f) {
        float r0 = fgw_sad_c2(cp, prev, q, int2(0), lim) * (1.0f / 25.0f);
        if (r0 / denom < float(p.sub) * 0.01f && r0 < 0.5f * r) u = 2.0f;
    }
    dst.write(float4(u), g);
}

kernel void fgw_pin(texture2d<float> mv [[texture(0)]], texture2d<float> cf [[texture(1)]], texture2d<float, access::write> dst [[texture(2)]], uint2 g [[thread_position_in_grid]]) {
    int2 lim = int2(mv.get_width(), mv.get_height()) - 1;
    if (g.x > uint(lim.x) || g.y > uint(lim.y)) return;
    float s = 0;
    for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) s = max(s, cf.read(uint2(clamp(int2(g) + int2(x, y), int2(0), lim))).r);
    dst.write(s > 1.5f ? float4(0) : mv.read(g), g);
}

static inline float fgw_lum(float4 c) { return dot(c.rgb, float3(0.299f, 0.587f, 0.114f)); }

static float4 fgw_cr(texture2d<float> t, float2 uv) {
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    float2 sz = float2(t.get_width(), t.get_height()), p = uv * sz - 0.5f, tc = floor(p) + 0.5f, f = p - floor(p);
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f)), w1 = 1.0f + f * f * (-2.5f + 1.5f * f), w2 = f * (0.5f + f * (2.0f - 1.5f * f)), w3 = f * f * (-0.5f + 0.5f * f);
    float2 w12 = w1 + w2, o12 = w2 / w12, t0 = (tc - 1.0f) / sz, t3 = (tc + 2.0f) / sz, t12 = (tc + o12) / sz;
    float4 r = 0;
    r += t.sample(s, float2(t0.x,  t0.y))  * w0.x  * w0.y  + t.sample(s, float2(t12.x, t0.y))  * w12.x * w0.y  + t.sample(s, float2(t3.x,  t0.y))  * w3.x * w0.y;
    r += t.sample(s, float2(t0.x,  t12.y)) * w0.x  * w12.y + t.sample(s, float2(t12.x, t12.y)) * w12.x * w12.y + t.sample(s, float2(t3.x,  t12.y)) * w3.x * w12.y;
    r += t.sample(s, float2(t0.x,  t3.y))  * w0.x  * w3.y  + t.sample(s, float2(t12.x, t3.y))  * w12.x * w3.y  + t.sample(s, float2(t3.x,  t3.y))  * w3.x * w3.y;
    return max(r, 0.0f);
}

kernel void fgw_pick(texture2d<float> a [[texture(0)]], texture2d<float> b [[texture(1)]], texture2d<float> mv [[texture(2)]],
                     texture2d<float, access::write> dst [[texture(3)]], constant FgwParams &q [[buffer(0)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    constexpr sampler sn(filter::nearest, address::clamp_to_edge, coord::normalized);
    float2 msz = float2(mv.get_width(), mv.get_height()), uv = (float2(g) + 0.5f) / float2(dst.get_width(), dst.get_height());
    float2 px1 = 1.0f / float2(a.get_width(), a.get_height());
    float n = msz.x * msz.y;
    float2 best_v = 0; float best = 1e9f;
    for (int i = 0; i < 11; i++) {
        float2 v = i == 0 ? float2(0) : i == 1 ? float2(q.gx, q.gy) / 16.0f / n / msz
                 : mv.sample(sn, uv + float2((i - 2) % 3 - 1, (i - 2) / 3 - 1) / msz).xy / msz;
        float2 h = 0.5f * v; float e = 0;
        for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {
            float2 o = float2(x, y) * px1 * 1.5f;
            e += fabs(fgw_lum(a.sample(s, uv + h + o)) - fgw_lum(b.sample(s, uv - h + o)));
        }
        e *= i == 0 ? 0.98f : i == 6 ? 0.95f : 1.0f;
        if (e < best) { best = e; best_v = v; }
    }
    dst.write(float4(best_v, best / 9.0f, 0), g);
}

kernel void fgw_interp(texture2d<float> a [[texture(0)]], texture2d<float> b [[texture(1)]], texture2d<float> ms [[texture(2)]],
                       texture2d<float, access::write> dst [[texture(3)]], texture2d<float> p2 [[texture(4)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= dst.get_width() || g.y >= dst.get_height()) return;
    float4 cb0 = b.read(g);
    float3 ca0 = a.read(g).rgb;
    float3 da = fabs(cb0.rgb - ca0), db = fabs(ca0 - p2.read(g).rgb);
    float3 dm = max(da, db);
    if (max(dm.x, max(dm.y, dm.z)) <= 2.5f / 255.0f) { dst.write(cb0, g); return; }
    constexpr sampler s(filter::linear, address::clamp_to_edge, coord::normalized);
    constexpr sampler sn(filter::nearest, address::clamp_to_edge, coord::normalized);
    float2 dsz = float2(dst.get_width(), dst.get_height()), uv = (float2(g) + 0.5f) / dsz, px1 = 1.0f / dsz;
    float2 msz = float2(ms.get_width(), ms.get_height()), p = uv * msz - 0.5f, b0 = (floor(p) + 0.5f) / msz;
    float best = 1e9f; float2 h = 0;
    float2 seen[4]; int nseen = 0;
    for (int i = 0; i < 4; i++) {
        float2 hh = 0.5f * ms.sample(sn, b0 + float2(i & 1, i >> 1) / msz).xy;
        bool dup = false;
        for (int k = 0; k < nseen; k++) if (all(hh == seen[k])) { dup = true; break; }
        if (dup) continue;
        seen[nseen++] = hh;
        float e = fabs(fgw_lum(a.sample(s, uv + hh)) - fgw_lum(b.sample(s, uv - hh)));
        e += fabs(fgw_lum(a.sample(s, uv + hh + float2(-px1.x, 0))) - fgw_lum(b.sample(s, uv - hh + float2(-px1.x, 0))));
        e += fabs(fgw_lum(a.sample(s, uv + hh + float2( px1.x, 0))) - fgw_lum(b.sample(s, uv - hh + float2( px1.x, 0))));
        e += fabs(fgw_lum(a.sample(s, uv + hh + float2(0, -px1.y))) - fgw_lum(b.sample(s, uv - hh + float2(0, -px1.y))));
        e += fabs(fgw_lum(a.sample(s, uv + hh + float2(0,  px1.y))) - fgw_lum(b.sample(s, uv - hh + float2(0,  px1.y))));
        if (e < best) { best = e; h = hh; }
    }
    float4 cb = fgw_cr(b, uv - h);
    float2 d1 = px1 * 0.75f, d2 = float2(d1.x, -d1.y);
    float4 la = 0.25f * (a.sample(s, uv + h + d1) + a.sample(s, uv + h - d1) + a.sample(s, uv + h + d2) + a.sample(s, uv + h - d2));
    float4 lb = 0.25f * (b.sample(s, uv - h + d1) + b.sample(s, uv - h - d1) + b.sample(s, uv - h + d2) + b.sample(s, uv - h - d2));
    dst.write(max(0.5f * (la + lb) + (cb - lb), 0.0f), g);
}
