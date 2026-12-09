// nn::ndve's movie network (Ocarina of Time's title and opening movies) in place of its translated dispatches (nvn_mtl.m ndve_*, DM_NDVE_ENGINE=1; shaders.md, "The NDVE movie
// network by the host"). Preserves exact Ampere HMMA.16816.F16 arithmetic and rounding order (8 products summed in f32 onto the f16 accumulator, rounded once to f16 per 8-deep block).
#pragma METAL fp math_mode(safe)
#include <metal_stdlib>
using namespace metal;

typedef simdgroup_half8x8 hmat;

struct LayerArgs { uint W, H; uint tiles_x, tiles_y; };

static inline hmat hmma_round(simdgroup_float8x8 f) {
    hmat h;
    h.thread_elements()[0] = half(f.thread_elements()[0]);
    h.thread_elements()[1] = half(f.thread_elements()[1]);
    return h;
}

template <bool FIRST>
static inline void hmma_t(thread hmat &acc, hmat a0, hmat a1, hmat b0, hmat b1) {
    simdgroup_float8x8 f;
    if (FIRST) simdgroup_multiply(f, a0, b0);
    else simdgroup_multiply_accumulate(f, a0, b0, acc);
    const hmat c = hmma_round(f);
    simdgroup_multiply_accumulate(f, a1, b1, c);
    acc = hmma_round(f);
}

template <bool FIRST>
static inline void hmma2_same_a(thread hmat &acc0, thread hmat &acc1,
                                hmat a0, hmat a1, hmat b00, hmat b10, hmat b01, hmat b11) {
    simdgroup_float8x8 f0, f1;
    if (FIRST) {
        simdgroup_multiply(f0, a0, b00);
        simdgroup_multiply(f1, a0, b01);
    } else {
        simdgroup_multiply_accumulate(f0, a0, b00, acc0);
        simdgroup_multiply_accumulate(f1, a0, b01, acc1);
    }
    const hmat c0 = hmma_round(f0), c1 = hmma_round(f1);
    simdgroup_multiply_accumulate(f0, a1, b10, c0);
    simdgroup_multiply_accumulate(f1, a1, b11, c1);
    acc0 = hmma_round(f0);
    acc1 = hmma_round(f1);
}

template <bool FIRST>
static inline void hmma2_same_b(thread hmat &acc0, thread hmat &acc1,
                                hmat a00, hmat a10, hmat a01, hmat a11, hmat b0, hmat b1) {
    simdgroup_float8x8 f0, f1;
    if (FIRST) {
        simdgroup_multiply(f0, a00, b0);
        simdgroup_multiply(f1, a01, b0);
    } else {
        simdgroup_multiply_accumulate(f0, a00, b0, acc0);
        simdgroup_multiply_accumulate(f1, a01, b0, acc1);
    }
    const hmat c0 = hmma_round(f0), c1 = hmma_round(f1);
    simdgroup_multiply_accumulate(f0, a10, b1, c0);
    simdgroup_multiply_accumulate(f1, a11, b1, c1);
    acc0 = hmma_round(f0);
    acc1 = hmma_round(f1);
}

// 4-way HMMA: 2 A rows x 2 B columns (4 independent accumulators overlapped across both 8-deep halves).
template <bool FIRST>
static inline void hmma4_2x2(thread hmat &c00, thread hmat &c01, thread hmat &c10, thread hmat &c11,
                             hmat a00, hmat a01, hmat a10, hmat a11,
                             hmat b00, hmat b10, hmat b01, hmat b11) {
    simdgroup_float8x8 f00, f01, f10, f11;
    if (FIRST) {
        simdgroup_multiply(f00, a00, b00);
        simdgroup_multiply(f01, a00, b01);
        simdgroup_multiply(f10, a10, b00);
        simdgroup_multiply(f11, a10, b01);
    } else {
        simdgroup_multiply_accumulate(f00, a00, b00, c00);
        simdgroup_multiply_accumulate(f01, a00, b01, c01);
        simdgroup_multiply_accumulate(f10, a10, b00, c10);
        simdgroup_multiply_accumulate(f11, a10, b01, c11);
    }
    const hmat m00 = hmma_round(f00), m01 = hmma_round(f01), m10 = hmma_round(f10), m11 = hmma_round(f11);
    simdgroup_multiply_accumulate(f00, a01, b10, m00);
    simdgroup_multiply_accumulate(f01, a01, b11, m01);
    simdgroup_multiply_accumulate(f10, a11, b10, m10);
    simdgroup_multiply_accumulate(f11, a11, b11, m11);
    c00 = hmma_round(f00); c01 = hmma_round(f01); c10 = hmma_round(f10); c11 = hmma_round(f11);
}

// 4-way HMMA: 1 A row x 4 B columns.
template <bool FIRST>
static inline void hmma4_1x4(thread hmat &c0, thread hmat &c1, thread hmat &c2, thread hmat &c3,
                             hmat a0, hmat a1,
                             hmat b00, hmat b10, hmat b01, hmat b11,
                             hmat b02, hmat b12, hmat b03, hmat b13) {
    simdgroup_float8x8 f0, f1, f2, f3;
    if (FIRST) {
        simdgroup_multiply(f0, a0, b00);
        simdgroup_multiply(f1, a0, b01);
        simdgroup_multiply(f2, a0, b02);
        simdgroup_multiply(f3, a0, b03);
    } else {
        simdgroup_multiply_accumulate(f0, a0, b00, c0);
        simdgroup_multiply_accumulate(f1, a0, b01, c1);
        simdgroup_multiply_accumulate(f2, a0, b02, c2);
        simdgroup_multiply_accumulate(f3, a0, b03, c3);
    }
    const hmat m0 = hmma_round(f0), m1 = hmma_round(f1), m2 = hmma_round(f2), m3 = hmma_round(f3);
    simdgroup_multiply_accumulate(f0, a1, b10, m0);
    simdgroup_multiply_accumulate(f1, a1, b11, m1);
    simdgroup_multiply_accumulate(f2, a1, b12, m2);
    simdgroup_multiply_accumulate(f3, a1, b13, m3);
    c0 = hmma_round(f0); c1 = hmma_round(f1); c2 = hmma_round(f2); c3 = hmma_round(f3);
}

static inline ushort2 lane_rc(uint l) { return ushort2(((l >> 4) & 1) * 4 + ((l >> 1) & 3), ((l >> 3) & 1) * 4 + (l & 1) * 2); }

template <bool RELU>
static inline half2 epi_b(hmat acc, float b0, float b1) {
    float v0 = float(acc.thread_elements()[0]) + b0, v1 = float(acc.thread_elements()[1]) + b1;
    if (RELU) { v0 = max(v0, 0.0f); v1 = max(v1, 0.0f); }
    return half2(half(v0), half(v1));
}

template <int K, int N, int RY>
static inline void down_body(device const half *in, device half *out, device const half *w, device const half *bias, constant LayerArgs &a, uint tile, uint lane) {
    const uint tx = tile % a.tiles_x, ty = tile / a.tiles_x;
    if (ty >= a.tiles_y) return;
    const uint x0 = tx * 8, y0 = ty * RY;
    const uint IW = a.W * 2 + 2;
    const ulong st = 2 * K;
    hmat acc[RY][N / 8];
    _Pragma("unroll") for (int t = 0; t < 4; t++) {
        const int dy = t >> 1, dx = t & 1;
        _Pragma("unroll") for (int kb = 0; kb < K; kb += 16) {
            if (RY == 1) {
                device const half *ap = in + ((ulong)(2 * y0 + dy + 1) * IW + 2 * x0 + dx + 1) * K + kb;
                hmat a0, a1; simdgroup_load(a0, ap, st); simdgroup_load(a1, ap + 8, st);
                _Pragma("unroll") for (int q = 0; q < N / 8; q += 4) {
                    device const half *wp = w + (t * K + kb) * N + q * 8;
                    hmat b00, b10, b01, b11, b02, b12, b03, b13;
                    simdgroup_load(b00, wp,      N); simdgroup_load(b10, wp + 8 * N,      N);
                    simdgroup_load(b01, wp + 8,  N); simdgroup_load(b11, wp + 8 * N + 8,  N);
                    simdgroup_load(b02, wp + 16, N); simdgroup_load(b12, wp + 8 * N + 16, N);
                    simdgroup_load(b03, wp + 24, N); simdgroup_load(b13, wp + 8 * N + 24, N);
                    if (t == 0 && kb == 0) hmma4_1x4<true>(acc[0][q], acc[0][q+1], acc[0][q+2], acc[0][q+3], a0, a1, b00, b10, b01, b11, b02, b12, b03, b13);
                    else hmma4_1x4<false>(acc[0][q], acc[0][q+1], acc[0][q+2], acc[0][q+3], a0, a1, b00, b10, b01, b11, b02, b12, b03, b13);
                }
            } else {
                hmat a00, a01, a10, a11;
                device const half *ap0 = in + ((ulong)(2 * y0 + dy + 1) * IW + 2 * x0 + dx + 1) * K + kb;
                device const half *ap1 = in + ((ulong)(2 * (y0 + 1) + dy + 1) * IW + 2 * x0 + dx + 1) * K + kb;
                simdgroup_load(a00, ap0, st); simdgroup_load(a01, ap0 + 8, st);
                simdgroup_load(a10, ap1, st); simdgroup_load(a11, ap1 + 8, st);
                _Pragma("unroll") for (int q = 0; q < N / 8; q += 2) {
                    device const half *wp = w + (t * K + kb) * N + q * 8;
                    hmat b00, b10, b01, b11;
                    simdgroup_load(b00, wp,     N); simdgroup_load(b10, wp + 8 * N,     N);
                    simdgroup_load(b01, wp + 8, N); simdgroup_load(b11, wp + 8 * N + 8, N);
                    if (t == 0 && kb == 0) hmma4_2x2<true>(acc[0][q], acc[0][q+1], acc[1][q], acc[1][q+1], a00, a01, a10, a11, b00, b10, b01, b11);
                    else hmma4_2x2<false>(acc[0][q], acc[0][q+1], acc[1][q], acc[1][q+1], a00, a01, a10, a11, b00, b10, b01, b11);
                }
            }
        }
    }
    const ushort2 rc = lane_rc(lane);
    float b0v[N / 8], b1v[N / 8];
    _Pragma("unroll") for (int q = 0; q < N / 8; q++) {
        b0v[q] = float(bias[q * 8 + rc.y]);
        b1v[q] = float(bias[q * 8 + rc.y + 1]);
    }
    _Pragma("unroll") for (int r = 0; r < RY; r++) {
        if (y0 + r >= a.H) break;
        _Pragma("unroll") for (int q = 0; q < N / 8; q++)
            *(device half2 *)(out + ((ulong)(y0 + r + 1) * (a.W + 2) + x0 + rc.x + 1) * N + q * 8 + rc.y) = epi_b<true>(acc[r][q], b0v[q], b1v[q]);
    }
}
#define DOWN(name, K, N, RY) \
kernel void name(device const half *in [[buffer(0)]], device half *out [[buffer(1)]], device const half *w [[buffer(2)]], device const half *b [[buffer(3)]], \
                 constant LayerArgs &a [[buffer(4)]], uint sg [[simdgroup_index_in_threadgroup]], uint nsg [[simdgroups_per_threadgroup]], \
                 uint tgi [[threadgroup_position_in_grid]], uint lane [[thread_index_in_simdgroup]]) { down_body<K, N, RY>(in, out, w, b, a, tgi * nsg + sg, lane); }
DOWN(down_16_32, 16, 32, 2)
DOWN(down_32_64, 32, 64, 1)

template <int K, int RY>
static inline void stage_tile3(device const half *in, threadgroup half *st, uint IW, uint X0, uint y0, uint tid) {
    constexpr uint ROW8 = (34u * K) / 8u;
    constexpr uint TOT8 = (RY + 2u) * ROW8;
    threadgroup uint4 *tp = (threadgroup uint4 *)st;
    const ulong base = ((ulong)y0 * IW + X0) * K;
    const ulong row_stride8 = ((ulong)IW * K) >> 3;
    device const uint4 *sp0 = (device const uint4 *)(in + base);
    for (uint idx = tid; idx < TOT8; idx += 128u) {
        const uint r = idx / ROW8, c = idx - r * ROW8;
        tp[idx] = sp0[r * row_stride8 + c];
    }
}

template <int K, int N, int RY, bool FIRST_TAP>
static inline void conv3s_tap(thread hmat (&acc)[RY][N / 8], threadgroup const half *st, device const half *w, uint sg, int t) {
    constexpr uint ROWH = 34u * K;
    const int dy = t / 3, dx = t % 3;
    _Pragma("unroll") for (int kb = 0; kb < K; kb += 16) {
        if (RY == 1) {
            threadgroup const half *ap = st + dy * ROWH + (sg * 8 + dx) * K + kb;
            hmat a0, a1; simdgroup_load(a0, ap, K); simdgroup_load(a1, ap + 8, K);
            _Pragma("unroll") for (int q = 0; q < N / 8; q += 4) {
                device const half *wp = w + (t * K + kb) * N + q * 8;
                hmat b00, b10, b01, b11, b02, b12, b03, b13;
                simdgroup_load(b00, wp,      N); simdgroup_load(b10, wp + 8 * N,      N);
                simdgroup_load(b01, wp + 8,  N); simdgroup_load(b11, wp + 8 * N + 8,  N);
                simdgroup_load(b02, wp + 16, N); simdgroup_load(b12, wp + 8 * N + 16, N);
                simdgroup_load(b03, wp + 24, N); simdgroup_load(b13, wp + 8 * N + 24, N);
                if (FIRST_TAP && kb == 0) hmma4_1x4<true>(acc[0][q], acc[0][q+1], acc[0][q+2], acc[0][q+3], a0, a1, b00, b10, b01, b11, b02, b12, b03, b13);
                else hmma4_1x4<false>(acc[0][q], acc[0][q+1], acc[0][q+2], acc[0][q+3], a0, a1, b00, b10, b01, b11, b02, b12, b03, b13);
            }
        } else if (RY == 2) {
            hmat a00, a01, a10, a11;
            threadgroup const half *ap0 = st + dy * ROWH + (sg * 8 + dx) * K + kb;
            threadgroup const half *ap1 = ap0 + ROWH;
            simdgroup_load(a00, ap0, K); simdgroup_load(a01, ap0 + 8, K);
            simdgroup_load(a10, ap1, K); simdgroup_load(a11, ap1 + 8, K);
            _Pragma("unroll") for (int q = 0; q < N / 8; q += 2) {
                device const half *wp = w + (t * K + kb) * N + q * 8;
                hmat b00, b10, b01, b11;
                simdgroup_load(b00, wp,     N); simdgroup_load(b10, wp + 8 * N,     N);
                simdgroup_load(b01, wp + 8, N); simdgroup_load(b11, wp + 8 * N + 8, N);
                if (FIRST_TAP && kb == 0) hmma4_2x2<true>(acc[0][q], acc[0][q+1], acc[1][q], acc[1][q+1], a00, a01, a10, a11, b00, b10, b01, b11);
                else hmma4_2x2<false>(acc[0][q], acc[0][q+1], acc[1][q], acc[1][q+1], a00, a01, a10, a11, b00, b10, b01, b11);
            }
        } else {
            device const half *wp = w + (t * K + kb) * N;
            hmat b00, b10, b01, b11;
            simdgroup_load(b00, wp, N); simdgroup_load(b10, wp + 8 * N, N);
            simdgroup_load(b01, wp + 8, N); simdgroup_load(b11, wp + 8 * N + 8, N);
            _Pragma("unroll") for (int r = 0; r < RY; r += 2) {
                threadgroup const half *ap0 = st + (r + dy) * ROWH + (sg * 8 + dx) * K + kb;
                threadgroup const half *ap1 = ap0 + ROWH;
                hmat a00, a01, a10, a11;
                simdgroup_load(a00, ap0, K); simdgroup_load(a01, ap0 + 8, K);
                simdgroup_load(a10, ap1, K); simdgroup_load(a11, ap1 + 8, K);
                if (FIRST_TAP && kb == 0) hmma4_2x2<true>(acc[r][0], acc[r][1], acc[r+1][0], acc[r+1][1], a00, a01, a10, a11, b00, b10, b01, b11);
                else hmma4_2x2<false>(acc[r][0], acc[r][1], acc[r+1][0], acc[r+1][1], a00, a01, a10, a11, b00, b10, b01, b11);
            }
        }
    }
}

template <int K, int N, int RY>
static inline void conv3s_compute(thread hmat (&acc)[RY][N / 8], threadgroup const half *st, device const half *w, uint sg) {
    conv3s_tap<K, N, RY, true>(acc, st, w, sg, 0);
    _Pragma("unroll") for (int t = 1; t < 9; t++) {
        conv3s_tap<K, N, RY, false>(acc, st, w, sg, t);
    }
}

template <int K, int N, int RY>
static inline void conv3s_body(device const half *in, device half *out, device const half *w, device const half *bias, constant LayerArgs &a,
                               uint tgi, uint sg, uint lane, uint tid, threadgroup half *st) {
    const uint tgx = (a.W + 31) / 32;
    const uint tx = tgi % tgx, ty = tgi / tgx;
    if (ty >= a.tiles_y) return;
    const uint X0 = tx * 32, y0 = ty * RY, IW = a.W + 2;
    stage_tile3<K, RY>(in, st, IW, X0, y0, tid);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    const uint x0 = X0 + sg * 8;
    if (x0 >= a.W) return;
    hmat acc[RY][N / 8];
    conv3s_compute<K, N, RY>(acc, st, w, sg);
    const ushort2 rc = lane_rc(lane);
    float b0v[N / 8], b1v[N / 8];
    _Pragma("unroll") for (int q = 0; q < N / 8; q++) {
        b0v[q] = float(bias[q * 8 + rc.y]);
        b1v[q] = float(bias[q * 8 + rc.y + 1]);
    }
    _Pragma("unroll") for (int r = 0; r < RY; r++) {
        if (y0 + r >= a.H) break;
        _Pragma("unroll") for (int q = 0; q < N / 8; q++)
            *(device half2 *)(out + ((ulong)(y0 + r + 1) * IW + x0 + rc.x + 1) * N + q * 8 + rc.y) = epi_b<true>(acc[r][q], b0v[q], b1v[q]);
    }
}
#define CONV3S(name, K, N, RY) \
kernel void name(device const half *in [[buffer(0)]], device half *out [[buffer(1)]], device const half *w [[buffer(2)]], device const half *b [[buffer(3)]], \
                 constant LayerArgs &a [[buffer(4)]], uint sg [[simdgroup_index_in_threadgroup]], uint tgi [[threadgroup_position_in_grid]], \
                 uint lane [[thread_index_in_simdgroup]], uint tid [[thread_index_in_threadgroup]]) { \
    threadgroup half st[(RY + 2) * 34 * K]; conv3s_body<K, N, RY>(in, out, w, b, a, tgi, sg, lane, tid, st); }
CONV3S(conv3s_16_16, 16, 16, 4)
CONV3S(conv3s_32_32, 32, 32, 2)
CONV3S(conv3s_64_64, 64, 64, 1)

template <int K, int N, int RY>
static inline void up_body(device const half *in, device const half *skip, device half *out, device const half *w, device const half *bias, constant LayerArgs &a,
                           uint tile, uint lane) {
    const uint tx = tile % a.tiles_x, ty = tile / a.tiles_x;
    if (ty >= a.tiles_y) return;
    const uint x0 = tx * 8, y0 = ty * RY, IW = a.W + 2, OW = 2 * a.W + 2;
    const ushort2 rc = lane_rc(lane);
    float b0v[N / 8], b1v[N / 8];
    _Pragma("unroll") for (int q = 0; q < N / 8; q++) {
        b0v[q] = float(bias[q * 8 + rc.y]);
        b1v[q] = float(bias[q * 8 + rc.y + 1]);
    }
    _Pragma("unroll") for (int t = 0; t < 4; t++) {
        const int dy = t >> 1, dx = t & 1;
        hmat acc[RY][N / 8];
        _Pragma("unroll") for (int r = 0; r < RY; r++) _Pragma("unroll") for (int q = 0; q < N / 8; q++)
            simdgroup_load(acc[r][q], skip + ((ulong)(2 * (y0 + r) + dy + 1) * OW + 2 * x0 + dx + 1) * N + q * 8, 2 * N);
        _Pragma("unroll") for (int kb = 0; kb < K; kb += 16) {
            if (RY == 1) {
                device const half *ap = in + ((ulong)(y0 + 1) * IW + x0 + 1) * K + kb;
                hmat a0, a1; simdgroup_load(a0, ap, K); simdgroup_load(a1, ap + 8, K);
                _Pragma("unroll") for (int q = 0; q < N / 8; q += 4) {
                    device const half *wp = w + (t * K + kb) * N + q * 8;
                    hmat b00, b10, b01, b11, b02, b12, b03, b13;
                    simdgroup_load(b00, wp,      N); simdgroup_load(b10, wp + 8 * N,      N);
                    simdgroup_load(b01, wp + 8,  N); simdgroup_load(b11, wp + 8 * N + 8,  N);
                    simdgroup_load(b02, wp + 16, N); simdgroup_load(b12, wp + 8 * N + 16, N);
                    simdgroup_load(b03, wp + 24, N); simdgroup_load(b13, wp + 8 * N + 24, N);
                    hmma4_1x4<false>(acc[0][q], acc[0][q+1], acc[0][q+2], acc[0][q+3], a0, a1, b00, b10, b01, b11, b02, b12, b03, b13);
                }
            } else {
                device const half *ap0 = in + ((ulong)(y0 + 1) * IW + x0 + 1) * K + kb;
                device const half *ap1 = in + ((ulong)(y0 + 2) * IW + x0 + 1) * K + kb;
                hmat a00, a01, a10, a11;
                simdgroup_load(a00, ap0, K); simdgroup_load(a01, ap0 + 8, K);
                simdgroup_load(a10, ap1, K); simdgroup_load(a11, ap1 + 8, K);
                device const half *wp = w + (t * K + kb) * N;
                hmat b00, b10, b01, b11;
                simdgroup_load(b00, wp,     N); simdgroup_load(b10, wp + 8 * N,     N);
                simdgroup_load(b01, wp + 8, N); simdgroup_load(b11, wp + 8 * N + 8, N);
                hmma4_2x2<false>(acc[0][0], acc[0][1], acc[1][0], acc[1][1], a00, a01, a10, a11, b00, b10, b01, b11);
            }
        }
        _Pragma("unroll") for (int r = 0; r < RY; r++) {
            if (y0 + r >= a.H) break;
            _Pragma("unroll") for (int q = 0; q < N / 8; q++)
                *(device half2 *)(out + ((ulong)(2 * (y0 + r) + dy + 1) * OW + 2 * (x0 + rc.x) + dx + 1) * N + q * 8 + rc.y) = epi_b<true>(acc[r][q], b0v[q], b1v[q]);
        }
    }
}
#define UP(name, K, N, RY) \
kernel void name(device const half *in [[buffer(0)]], device half *out [[buffer(1)]], device const half *w [[buffer(2)]], device const half *b [[buffer(3)]], \
                 constant LayerArgs &a [[buffer(4)]], device const half *skip [[buffer(5)]], uint sg [[simdgroup_index_in_threadgroup]], uint nsg [[simdgroups_per_threadgroup]], \
                 uint tgi [[threadgroup_position_in_grid]], uint lane [[thread_index_in_simdgroup]]) { up_body<K, N, RY>(in, skip, out, w, b, a, tgi * nsg + sg, lane); }
UP(up_64_32, 64, 32, 1)
UP(up_32_16, 32, 16, 2)

static inline bool out16_unstaged(thread hmat (&acc)[4][2], device const half *in, device const half *w, constant LayerArgs &a, uint tile, thread uint &x0, thread uint &y0) {
    const uint tx = tile % a.tiles_x, ty = tile / a.tiles_x;
    if (ty >= a.tiles_y) return false;
    x0 = tx * 8; y0 = ty * 4;
    const uint IW = a.W + 2;
    _Pragma("unroll") for (int t = 0; t < 9; t++) {
        const int dy = t / 3, dx = t % 3;
        device const half *wp = w + t * 256;
        hmat b00, b10, b01, b11;
        simdgroup_load(b00, wp, 16); simdgroup_load(b10, wp + 128, 16);
        simdgroup_load(b01, wp + 8, 16); simdgroup_load(b11, wp + 136, 16);
        _Pragma("unroll") for (int r = 0; r < 4; r += 2) {
            device const half *ap0 = in + ((ulong)(y0 + r + dy) * IW + x0 + dx) * 16;
            device const half *ap1 = ap0 + (ulong)IW * 16;
            hmat a00, a01, a10, a11;
            simdgroup_load(a00, ap0, 16); simdgroup_load(a01, ap0 + 8, 16);
            simdgroup_load(a10, ap1, 16); simdgroup_load(a11, ap1 + 8, 16);
            if (t == 0) hmma4_2x2<true>(acc[r][0], acc[r][1], acc[r+1][0], acc[r+1][1], a00, a01, a10, a11, b00, b10, b01, b11);
            else hmma4_2x2<false>(acc[r][0], acc[r][1], acc[r+1][0], acc[r+1][1], a00, a01, a10, a11, b00, b10, b01, b11);
        }
    }
    return true;
}

kernel void out_16(device const half *in [[buffer(0)]], device const half *w [[buffer(2)]], device const half *bias [[buffer(3)]], constant LayerArgs &a [[buffer(4)]],
                   texture2d<float, access::read> rgba [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]],
                   uint sg [[simdgroup_index_in_threadgroup]], uint nsg [[simdgroups_per_threadgroup]], uint tgi [[threadgroup_position_in_grid]],
                   uint lane [[thread_index_in_simdgroup]], uint tid [[thread_index_in_threadgroup]]) {
    constexpr int RY = 4;
    threadgroup half scratch[(RY + 2) * 34 * 16];
    hmat acc[RY][2]; uint x0, y0;
    const bool can_stage = (nsg == 4u) && ((a.tiles_x & 3u) == 0u);
    if (can_stage) {
        const uint tgx = a.tiles_x >> 2;
        const uint tx4 = tgi % tgx, ty = tgi / tgx;
        if (ty >= a.tiles_y) return;
        const uint X0 = tx4 * 32;
        y0 = ty * RY; x0 = X0 + sg * 8;
        stage_tile3<16, RY>(in, scratch, a.W + 2, X0, y0, tid);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        conv3s_compute<16, 16, RY>(acc, scratch, w, sg);
        threadgroup_barrier(mem_flags::mem_threadgroup);
    } else {
        if (!out16_unstaged(acc, in, w, a, tgi * nsg + sg, x0, y0)) return;
    }
    threadgroup half *dd_sg = scratch + sg * (RY * 8 * 16);
    _Pragma("unroll") for (int r = 0; r < RY; r++) {
        simdgroup_store(acc[r][0], dd_sg + r * 128, 16, ulong2(0, 0));
        simdgroup_store(acc[r][1], dd_sg + r * 128, 16, ulong2(8, 0));
    }
    simdgroup_barrier(mem_flags::mem_threadgroup);
    const uint sub = lane & 3u;
    const uint n0 = 2u * sub, n1 = 8u + 2u * sub;
    const float b0 = float(bias[n0]), b1 = float(bias[n0 + 1]), b2 = float(bias[n1]), b3 = float(bias[n1 + 1]);
    _Pragma("unroll") for (int j = 0; j < 4; j++) {
        const uint idx = j * 32u + lane, px = (idx >> 2) & 7u, r = idx >> 5;
        if (y0 + r >= a.H) continue;
        const uint2 p = uint2(2 * (x0 + px) + (sub & 1u), 2 * (y0 + r) + (sub >> 1));
        const float4 t = rgba.read(p);
        threadgroup const half *d = dd_sg + (r * 8 + px) * 16;
        float4 v;
        v.x = (t.x + float(d[n0])) + b0; v.y = (t.y + float(d[n0 + 1])) + b1;
        v.z = (t.z + float(d[n1])) + b2; v.w = (t.w + float(d[n1 + 1])) + b3;
        dst.write(v, p);
    }
}

kernel void pack_input(texture2d<float, access::read> img [[texture(0)]], device half *out [[buffer(1)]], constant LayerArgs &a [[buffer(4)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= a.W || g.y >= a.H) return;
    device half4 *op = (device half4 *)(out + ((ulong)(g.y + 1) * (a.W + 2) + g.x + 1) * 16);
    const uint x2 = 2 * g.x, y2 = 2 * g.y;
    op[0] = half4(img.read(uint2(x2,     y2)));
    op[1] = half4(img.read(uint2(x2 + 1, y2)));
    op[2] = half4(img.read(uint2(x2,     y2 + 1)));
    op[3] = half4(img.read(uint2(x2 + 1, y2 + 1)));
}

struct RsConst { int4 rin; int4 rout; float4 s2; float4 s3; int4 c4; int4 c5; };

kernel void rs_luma(texture2d<float, access::read> pic [[texture(0)]], device half *luma [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= 1920 || g.y >= 1080) return;
    const float3 c = pic.read(g).xyz;
    const float t = c.y * 0.715200006961822509765625f;
    luma[g.y * 1920 + g.x] = half(fma(c.z, 0.072200000286102294921875f, fma(c.x, 0.2125999927520751953125f, t)));
}

static inline hmat relu_h(hmat a) {
    hmat h;
    h.thread_elements()[0] = half(max(float(a.thread_elements()[0]), 0.0f));
    h.thread_elements()[1] = half(max(float(a.thread_elements()[1]), 0.0f));
    return h;
}

// Resampler block: zero threadgroup barriers in the loop (L1-resident device weights), deduplicated stage-2 B loads, 4-way HMMA ILP.
static inline void rs_block(thread hmat (&X)[2][2], device const half *wb) {
    hmat acc[2][2];
    _Pragma("unroll") for (int g = 0; g < 2; g++) {
        hmat H[2][2];
        _Pragma("unroll") for (int mi = 0; mi < 2; mi++) {
            hmat A0, A1;
            simdgroup_load(A0, wb + 256 * g + 64 * mi, 8);
            simdgroup_load(A1, wb + 256 * g + 128 + 64 * mi, 8);
            hmma2_same_a<true>(H[mi][0], H[mi][1], A0, A1, X[0][0], X[1][0], X[0][1], X[1][1]);
        }
        _Pragma("unroll") for (int j = 0; j < 2; j++) {
            hmat B0, B1;
            device const half *wp = wb + 512 + 256 * g + 128 * j;
            simdgroup_load(B0, wp, 8);
            simdgroup_load(B1, wp + 64, 8);
            if (g == 0) hmma2_same_b<true>(acc[0][j], acc[1][j], H[0][0], H[0][1], H[1][0], H[1][1], B0, B1);
            else hmma2_same_b<false>(acc[0][j], acc[1][j], H[0][0], H[0][1], H[1][0], H[1][1], B0, B1);
        }
    }
    X[0][0] = relu_h(acc[0][0]); X[0][1] = relu_h(acc[0][1]);
    X[1][0] = relu_h(acc[1][0]); X[1][1] = relu_h(acc[1][1]);
}
static inline hmat rs_last(thread hmat (&X)[2][2], device const half *wb) {
    hmat acc;
    _Pragma("unroll") for (int g = 0; g < 2; g++) {
        hmat A0, A1, H0, H1, B0, B1;
        simdgroup_load(A0, wb + 256 * g, 8);
        simdgroup_load(A1, wb + 256 * g + 128, 8);
        hmma2_same_a<true>(H0, H1, A0, A1, X[0][0], X[1][0], X[0][1], X[1][1]);
        device const half *wp = wb + 512 + 256 * g;
        simdgroup_load(B0, wp, 8);
        simdgroup_load(B1, wp + 64, 8);
        if (g == 0) hmma_t<true>(acc, H0, H1, B0, B1);
        else hmma_t<false>(acc, H0, H1, B0, B1);
    }
    return acc;
}

kernel void resample(device const half *luma [[buffer(0)]], device const half *w [[buffer(2)]], constant RsConst &cc [[buffer(3)]],
                     texture2d<float, access::sample> pic [[texture(0)]], texture2d<float, access::read> dith [[texture(1)]], texture2d<float, access::write> dst [[texture(2)]],
                     uint sg [[simdgroup_index_in_threadgroup]], uint2 tgp [[threadgroup_position_in_grid]], uint lane [[thread_index_in_simdgroup]], uint tid [[thread_index_in_threadgroup]]) {
    constexpr sampler smp(coord::normalized, address::clamp_to_edge, filter::linear, min_filter::nearest, mag_filter::linear, mip_filter::linear);
    // Shared 16 x 34 luma strip (1,152 bytes total -> max occupancy) loaded cooperatively across 4 SIMD-groups.
    threadgroup half strip[16 * 36];
    const uint bx0 = tgp.x * 4u, bx = bx0 + sg, by = tgp.y;
    const int x_base = int(6u * bx0) - 5, y_base = int(6u * by) - 5;
    for (uint i = tid; i < 16u * 34u; i += 128u) {
        const uint r = i / 34u, c = i - r * 34u;
        const int y = min(max(0, y_base + int(r)), cc.rin.w);
        const int x = min(max(0, x_base + int(c)), cc.rin.z);
        strip[r * 36u + c] = luma[y * 1920 + x];
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    hmat X[2][2];
    threadgroup const half *sg_win = strip + sg * 6u;
    simdgroup_load(X[0][0], sg_win, 36, ulong2(0, 0));
    simdgroup_load(X[0][1], sg_win, 36, ulong2(8, 0));
    simdgroup_load(X[1][0], sg_win, 36, ulong2(0, 8));
    simdgroup_load(X[1][1], sg_win, 36, ulong2(8, 8));

    for (int blk = 0; blk < 5; blk++) rs_block(X, w + 1024 * blk);
    const hmat d6 = rs_last(X, w + 1024 * 5);

    const ushort2 rc = lane_rc(lane);
    const uint y = 8u * by + rc.x;
    const uint yo = cc.c4.w ? uint(cc.c4.z - int(y)) : y;
    const float v_uv = (float(y) + 0.5f) * cc.s2.w;
    _Pragma("unroll") for (int e = 0; e < 2; e++) {
        const uint x = 8u * bx + rc.y + e;
        const float delta = float(d6.thread_elements()[e]);
        const float2 uv = float2((float(x) + 0.5f) * cc.s2.z, v_uv);
        const float3 s = pic.sample(smp, uv, level(0.0f)).xyz;
        const float3 dv = dith.read(uint2(x & 511u, y & 511u)).xyz;
        const float3 off = fma(dv, 2.0f, -1.0f);
        const float3 v = -0.0f + (s + delta);
        const float3 k = rint(fma(v, 255.0f, off));
        dst.write(float4(k * 0.0039215688593685626983642578125f, 1.0f), uint2(x, yo));
    }
}

kernel void cmp_img(texture2d<float, access::read> a [[texture(0)]], texture2d<float, access::read> b [[texture(1)]], device atomic_uint *n [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= a.get_width() || g.y >= a.get_height()) return;
    const float4 d = abs(a.read(g) - b.read(g));
    const float m = max(max(d.x, d.y), max(d.z, d.w));
    if (m == 0.0f) return;
    atomic_fetch_add_explicit(&n[0], 1u, memory_order_relaxed);
    if (m > 1.0f / 255.0f) atomic_fetch_add_explicit(&n[1], 1u, memory_order_relaxed);
    atomic_fetch_max_explicit(&n[2], uint(rint(m * 1023.0f)), memory_order_relaxed);
}
