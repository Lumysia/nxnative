// Expand indexed lists/fans/quads into triangle lists (respecting NVN primitive restart) and widen 8-bit indices to 16-bit.
#pragma once
#include <stdint.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

static inline void nvn_widen_u8_u16(uint16_t *dst, const uint8_t *src, uint32_t count) {
    uint32_t i = 0;
#if defined(__aarch64__)
    for (; i + 32 <= count; i += 32) {
        uint8x16_t a = vld1q_u8(src + i);
        uint8x16_t b = vld1q_u8(src + i + 16);
        vst1q_u16(dst + i,      vmovl_u8(vget_low_u8(a)));
        vst1q_u16(dst + i + 8,  vmovl_high_u8(a));
        vst1q_u16(dst + i + 16, vmovl_u8(vget_low_u8(b)));
        vst1q_u16(dst + i + 24, vmovl_high_u8(b));
    }
    for (; i + 16 <= count; i += 16) {
        uint8x16_t a = vld1q_u8(src + i);
        vst1q_u16(dst + i,     vmovl_u8(vget_low_u8(a)));
        vst1q_u16(dst + i + 8, vmovl_high_u8(a));
    }
#endif
    for (; i < count; i++) dst[i] = src[i];
}

static inline uint32_t nvn_idx_rd(const uint8_t *src, uint32_t i, unsigned bytes) {
    if (bytes == 1) return src[i];
    if (bytes == 2) { uint16_t v; memcpy(&v, src + (size_t)i * 2, 2); return v; }
    uint32_t v; memcpy(&v, src + (size_t)i * 4, 4); return v;
}

#if defined(__aarch64__)
static inline void nvn_quad_store4(uint32_t *out, uint32x4_t q) {
    vst1q_u32(out, vsetq_lane_u32(vgetq_lane_u32(q, 0), q, 3));
    vst1_u32(out + 4, vget_high_u32(q));
}
#endif

static inline uint32_t nvn_expand_trilist_no_restart(uint32_t *out, const uint8_t *src, uint32_t count, unsigned bytes) {
    uint32_t n = (count / 3u) * 3u;
    if (!n) return 0;
    if (bytes == 4) { memcpy(out, src, (size_t)n * 4); return n; }
    uint32_t i = 0;
    if (bytes == 2) {
#if defined(__aarch64__)
        for (; i + 16 <= n; i += 16) {
            uint16x8_t a = vld1q_u16((const uint16_t *)(src + (size_t)i * 2));
            uint16x8_t b = vld1q_u16((const uint16_t *)(src + (size_t)(i + 8) * 2));
            vst1q_u32(out + i,      vmovl_u16(vget_low_u16(a)));
            vst1q_u32(out + i + 4,  vmovl_high_u16(a));
            vst1q_u32(out + i + 8,  vmovl_u16(vget_low_u16(b)));
            vst1q_u32(out + i + 12, vmovl_high_u16(b));
        }
        for (; i + 8 <= n; i += 8) {
            uint16x8_t a = vld1q_u16((const uint16_t *)(src + (size_t)i * 2));
            vst1q_u32(out + i,     vmovl_u16(vget_low_u16(a)));
            vst1q_u32(out + i + 4, vmovl_high_u16(a));
        }
#endif
        for (; i < n; i++) { uint16_t v; memcpy(&v, src + (size_t)i * 2, 2); out[i] = v; }
        return n;
    }
#if defined(__aarch64__)
    for (; i + 16 <= n; i += 16) {
        uint8x16_t a = vld1q_u8(src + i);
        uint16x8_t lo = vmovl_u8(vget_low_u8(a)), hi = vmovl_high_u8(a);
        vst1q_u32(out + i,      vmovl_u16(vget_low_u16(lo)));
        vst1q_u32(out + i + 4,  vmovl_high_u16(lo));
        vst1q_u32(out + i + 8,  vmovl_u16(vget_low_u16(hi)));
        vst1q_u32(out + i + 12, vmovl_high_u16(hi));
    }
#endif
    for (; i < n; i++) out[i] = src[i];
    return n;
}

static inline uint32_t nvn_expand_quads_no_restart(uint32_t *out, const uint8_t *src, uint32_t count, unsigned bytes) {
    uint32_t nq = count >> 2, q = 0, used = 0;
    if (!nq) return 0;
    if (bytes == 4) {
#if defined(__aarch64__)
        for (; q + 2 <= nq; q += 2, used += 12) {
            uint32x4_t v0 = vld1q_u32((const uint32_t *)(src + (size_t)q * 16));
            uint32x4_t v1 = vld1q_u32((const uint32_t *)(src + (size_t)(q + 1) * 16));
            nvn_quad_store4(out + used, v0);
            nvn_quad_store4(out + used + 6, v1);
        }
#endif
        for (; q < nq; q++, used += 6) {
            uint32_t v[4]; memcpy(v, src + (size_t)q * 16, 16);
            out[used] = v[0]; out[used + 1] = v[1]; out[used + 2] = v[2];
            out[used + 3] = v[0]; out[used + 4] = v[2]; out[used + 5] = v[3];
        }
        return used;
    }
    if (bytes == 2) {
#if defined(__aarch64__)
        for (; q + 2 <= nq; q += 2, used += 12) {
            uint16x8_t v = vld1q_u16((const uint16_t *)(src + (size_t)q * 8));
            nvn_quad_store4(out + used, vmovl_u16(vget_low_u16(v)));
            nvn_quad_store4(out + used + 6, vmovl_high_u16(v));
        }
#endif
        for (; q < nq; q++, used += 6) {
            uint16_t v[4]; memcpy(v, src + (size_t)q * 8, 8);
            out[used] = v[0]; out[used + 1] = v[1]; out[used + 2] = v[2];
            out[used + 3] = v[0]; out[used + 4] = v[2]; out[used + 5] = v[3];
        }
        return used;
    }
#if defined(__aarch64__)
    for (; q + 4 <= nq; q += 4, used += 24) {
        uint8x16_t v = vld1q_u8(src + (size_t)q * 4);
        uint16x8_t lo = vmovl_u8(vget_low_u8(v)), hi = vmovl_high_u8(v);
        nvn_quad_store4(out + used,      vmovl_u16(vget_low_u16(lo)));
        nvn_quad_store4(out + used + 6,  vmovl_high_u16(lo));
        nvn_quad_store4(out + used + 12, vmovl_u16(vget_low_u16(hi)));
        nvn_quad_store4(out + used + 18, vmovl_high_u16(hi));
    }
#endif
    for (; q < nq; q++, used += 6) {
        const uint8_t *p = src + (size_t)q * 4;
        out[used] = p[0]; out[used + 1] = p[1]; out[used + 2] = p[2];
        out[used + 3] = p[0]; out[used + 4] = p[2]; out[used + 5] = p[3];
    }
    return used;
}

static inline uint32_t nvn_expand_fan_no_restart(uint32_t *out, const uint8_t *src, uint32_t count, unsigned bytes) {
    if (count < 3) return 0;
    uint32_t first = nvn_idx_rd(src, 0, bytes), prev = nvn_idx_rd(src, 1, bytes), used = 0, i = 2;
#if defined(__aarch64__)
    if (bytes == 2) {
        uint32x4_t vf = vdupq_n_u32(first);
        for (; i + 4 <= count; i += 4, used += 12) {
            uint16x4_t cur4 = vld1_u16((const uint16_t *)(src + (size_t)i * 2));
            uint32x4_t c = vmovl_u16(cur4);                                    // {c0, c1, c2, c3}
            uint32x4_t p = vextq_u32(vdupq_n_u32(prev), c, 3);                 // {prev, c0, c1, c2}
            uint32x4x3_t tri = {{vf, p, c}};
            vst3q_u32(out + used, tri);
            prev = vgetq_lane_u32(c, 3);
        }
        for (; i < count; i++, used += 3) {
            uint16_t cur; memcpy(&cur, src + (size_t)i * 2, 2);
            out[used] = first; out[used + 1] = prev; out[used + 2] = cur; prev = cur;
        }
        return used;
    }
    if (bytes == 4) {
        uint32x4_t vf = vdupq_n_u32(first);
        for (; i + 4 <= count; i += 4, used += 12) {
            uint32x4_t c = vld1q_u32((const uint32_t *)(src + (size_t)i * 4));
            uint32x4_t p = vextq_u32(vdupq_n_u32(prev), c, 3);
            uint32x4x3_t tri = {{vf, p, c}};
            vst3q_u32(out + used, tri);
            prev = vgetq_lane_u32(c, 3);
        }
        for (; i < count; i++, used += 3) {
            uint32_t cur; memcpy(&cur, src + (size_t)i * 4, 4);
            out[used] = first; out[used + 1] = prev; out[used + 2] = cur; prev = cur;
        }
        return used;
    }
    {
        uint32x4_t vf = vdupq_n_u32(first);
        for (; i + 8 <= count; i += 8, used += 24) {
            uint8x8_t cur8 = vld1_u8(src + i);
            uint16x8_t w = vmovl_u8(cur8);
            uint32x4_t c0 = vmovl_u16(vget_low_u16(w)), c1 = vmovl_high_u16(w);
            uint32x4_t p0 = vextq_u32(vdupq_n_u32(prev), c0, 3);
            uint32x4_t p1 = vextq_u32(c0, c1, 3);
            uint32x4x3_t t0 = {{vf, p0, c0}}, t1 = {{vf, p1, c1}};
            vst3q_u32(out + used, t0);
            vst3q_u32(out + used + 12, t1);
            prev = vgetq_lane_u32(c1, 3);
        }
        for (; i < count; i++, used += 3) {
            uint32_t cur = src[i];
            out[used] = first; out[used + 1] = prev; out[used + 2] = cur; prev = cur;
        }
        return used;
    }
#else
    if (bytes == 4) {
        for (; i < count; i++, used += 3) {
            uint32_t cur; memcpy(&cur, src + (size_t)i * 4, 4);
            out[used] = first; out[used + 1] = prev; out[used + 2] = cur; prev = cur;
        }
    } else if (bytes == 2) {
        for (; i < count; i++, used += 3) {
            uint16_t cur; memcpy(&cur, src + (size_t)i * 2, 2);
            out[used] = first; out[used + 1] = prev; out[used + 2] = cur; prev = cur;
        }
    } else {
        for (; i < count; i++, used += 3) {
            uint32_t cur = src[i];
            out[used] = first; out[used + 1] = prev; out[used + 2] = cur; prev = cur;
        }
    }
    return used;
#endif
}

static inline uint32_t nvn_expand_trilist_restart(uint32_t *out, const uint8_t *src, uint32_t count, unsigned bytes, uint32_t ridx) {
    uint32_t used = 0, have = 0, tri[3], i = 0;
#if defined(__aarch64__)
    if (bytes == 4) {
        uint32x4_t vr = vdupq_n_u32(ridx);
        while (i < count) {
            if (!have && i + 12 <= count) {
                uint32x4_t v0 = vld1q_u32((const uint32_t *)(src + (size_t)i * 4));
                uint32x4_t v1 = vld1q_u32((const uint32_t *)(src + (size_t)(i + 4) * 4));
                uint32x4_t v2 = vld1q_u32((const uint32_t *)(src + (size_t)(i + 8) * 4));
                uint32x4_t eq = vorrq_u32(vorrq_u32(vceqq_u32(v0, vr), vceqq_u32(v1, vr)), vceqq_u32(v2, vr));
                if (!vmaxvq_u32(eq)) {
                    vst1q_u32(out + used, v0); vst1q_u32(out + used + 4, v1); vst1q_u32(out + used + 8, v2);
                    used += 12; i += 12; continue;
                }
            }
            uint32_t idx; memcpy(&idx, src + (size_t)i * 4, 4); i++;
            if (idx == ridx) { have = 0; continue; }
            tri[have++] = idx;
            if (have == 3) { out[used++] = tri[0]; out[used++] = tri[1]; out[used++] = tri[2]; have = 0; }
        }
        return used;
    }
    if (bytes == 2) {
        uint16x8_t vr = vdupq_n_u16((uint16_t)ridx);
        while (i < count) {
            if (!have && i + 24 <= count) {
                uint16x8_t v0 = vld1q_u16((const uint16_t *)(src + (size_t)i * 2));
                uint16x8_t v1 = vld1q_u16((const uint16_t *)(src + (size_t)(i + 8) * 2));
                uint16x8_t v2 = vld1q_u16((const uint16_t *)(src + (size_t)(i + 16) * 2));
                uint16x8_t eq = vorrq_u16(vorrq_u16(vceqq_u16(v0, vr), vceqq_u16(v1, vr)), vceqq_u16(v2, vr));
                if (!vmaxvq_u16(eq)) {
                    vst1q_u32(out + used,      vmovl_u16(vget_low_u16(v0)));
                    vst1q_u32(out + used + 4,  vmovl_high_u16(v0));
                    vst1q_u32(out + used + 8,  vmovl_u16(vget_low_u16(v1)));
                    vst1q_u32(out + used + 12, vmovl_high_u16(v1));
                    vst1q_u32(out + used + 16, vmovl_u16(vget_low_u16(v2)));
                    vst1q_u32(out + used + 20, vmovl_high_u16(v2));
                    used += 24; i += 24; continue;
                }
            }
            uint16_t idx; memcpy(&idx, src + (size_t)i * 2, 2); i++;
            if (idx == ridx) { have = 0; continue; }
            tri[have++] = idx;
            if (have == 3) { out[used++] = tri[0]; out[used++] = tri[1]; out[used++] = tri[2]; have = 0; }
        }
        return used;
    }
    {
        uint8x16_t vr = vdupq_n_u8((uint8_t)ridx);
        while (i < count) {
            if (!have && i + 48 <= count) {
                uint8x16_t v0 = vld1q_u8(src + i);
                uint8x16_t v1 = vld1q_u8(src + i + 16);
                uint8x16_t v2 = vld1q_u8(src + i + 32);
                uint8x16_t eq = vorrq_u8(vorrq_u8(vceqq_u8(v0, vr), vceqq_u8(v1, vr)), vceqq_u8(v2, vr));
                if (!vmaxvq_u8(eq)) {
                    uint8x16_t vs[3] = {v0, v1, v2};
                    for (int k = 0; k < 3; k++) {
                        uint16x8_t lo = vmovl_u8(vget_low_u8(vs[k])), hi = vmovl_high_u8(vs[k]);
                        vst1q_u32(out + used,      vmovl_u16(vget_low_u16(lo)));
                        vst1q_u32(out + used + 4,  vmovl_high_u16(lo));
                        vst1q_u32(out + used + 8,  vmovl_u16(vget_low_u16(hi)));
                        vst1q_u32(out + used + 12, vmovl_high_u16(hi));
                        used += 16;
                    }
                    i += 48; continue;
                }
            }
            uint32_t idx = src[i++];
            if (idx == ridx) { have = 0; continue; }
            tri[have++] = idx;
            if (have == 3) { out[used++] = tri[0]; out[used++] = tri[1]; out[used++] = tri[2]; have = 0; }
        }
        return used;
    }
#else
    for (; i < count; i++) {
        uint32_t idx = nvn_idx_rd(src, i, bytes);
        if (idx == ridx) { have = 0; continue; }
        tri[have++] = idx;
        if (have == 3) { out[used++] = tri[0]; out[used++] = tri[1]; out[used++] = tri[2]; have = 0; }
    }
    return used;
#endif
}

static inline uint32_t nvn_expand_primitive(uint32_t *out, const uint8_t *src, uint32_t count,
                                            unsigned bytes, unsigned primitive, int restart, uint32_t restart_index) {
    if (restart && ((bytes == 1 && restart_index > 0xffu) || (bytes == 2 && restart_index > 0xffffu))) restart = 0;
    if (!restart) {
        if (primitive == 4) return nvn_expand_trilist_no_restart(out, src, count, bytes);
        if (primitive == 6) return nvn_expand_fan_no_restart(out, src, count, bytes);
        return nvn_expand_quads_no_restart(out, src, count, bytes);
    }
    if (primitive == 4) return nvn_expand_trilist_restart(out, src, count, bytes, restart_index);
    uint32_t used = 0, have = 0, first = 0, previous = 0, quad[4];
    if (primitive == 6) {
        for (uint32_t i = 0; i < count; i++) {
            uint32_t index = nvn_idx_rd(src, i, bytes);
            if (index == restart_index) { have = 0; continue; }
            if (!have) first = index;
            else if (have >= 2) { out[used++] = first; out[used++] = previous; out[used++] = index; }
            previous = index;
            if (have < 2) have++;
        }
        return used;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint32_t index = nvn_idx_rd(src, i, bytes);
        if (index == restart_index) { have = 0; continue; }
        quad[have++] = index;
        if (have == 4) {
            out[used++] = quad[0]; out[used++] = quad[1]; out[used++] = quad[2];
            out[used++] = quad[0]; out[used++] = quad[2]; out[used++] = quad[3];
            have = 0;
        }
    }
    return used;
}
