// Direct triangle lists with NVN primitive restart compacted on the GPU into 32-bit indices and indirect draw arguments (nvn_mtl.m trst_run).
#include <metal_stdlib>
using namespace metal;

struct rjob {
    device const uchar *src;
    device uint *dst;
    device uint *args;
    uint count, shift, isz, restart, inst;
    int base;
    uint binst, _pad;
};

static inline uint read_idx(device const uchar *p, uint i, uint isz, uint shift) {
    if (isz == 1) return uint(p[shift + i]);
    if (isz == 2 && (shift & 1u) == 0u) return uint(((device const ushort *)(p + shift))[i]);
    if (isz == 4 && (shift & 3u) == 0u) return ((device const uint *)(p + shift))[i];
    device const uchar *q = p + shift + ulong(i) * isz;
    if (isz == 2) return uint(q[0]) | (uint(q[1]) << 8);
    return uint(q[0]) | (uint(q[1]) << 8) | (uint(q[2]) << 16) | (uint(q[3]) << 24);
}

kernel void prim_restart_tri(device const rjob *jobs [[buffer(0)]],
                             uint gid [[threadgroup_position_in_grid]],
                             uint tid [[thread_position_in_threadgroup]],
                             uint si [[simdgroup_index_in_threadgroup]],
                             uint sl [[thread_index_in_simdgroup]],
                             uint sw [[threads_per_simdgroup]]) {
    rjob j = jobs[gid];
    if (!j.count) return;

    threadgroup uint vals[256];
    threadgroup int sg_max[32];
    threadgroup uint sg_sum[32];
    threadgroup uint carry_have, carry_v0, carry_v1, out_total;
    const uint nsg = (256u + sw - 1u) / sw;

    if (tid == 0) { carry_have = 0; carry_v0 = 0; carry_v1 = 0; out_total = 0; }
    threadgroup_barrier(mem_flags::mem_threadgroup);

    for (uint base = 0; base < j.count; base += 256) {
        uint n = min(256u, j.count - base);
        bool in_bounds = tid < n;
        uint v = in_bounds ? read_idx(j.src, base + tid, j.isz, j.shift) : 0u;
        bool is_rst = !in_bounds || v == j.restart;
        vals[tid] = v;

        int lr = is_rst ? int(tid) : -1;
        for (uint d = 1; d < sw; d <<= 1) {
            int o = simd_shuffle_up(lr, ushort(d));
            if (sl >= d && o > lr) lr = o;
        }
        if (sl == sw - 1u) sg_max[si] = lr;
        threadgroup_barrier(mem_flags::mem_threadgroup);

        int prev_max = -1;
        for (uint s = 0; s < si; s++) prev_max = max(prev_max, sg_max[s]);
        lr = max(lr, prev_max);

        uint run_pos = lr < 0 ? carry_have + tid : tid - uint(lr) - 1u;
        bool completes = !is_rst && (run_pos % 3u == 2u);
        uint sg_inc = simd_prefix_inclusive_sum(completes ? 1u : 0u);
        if (sl == sw - 1u) sg_sum[si] = sg_inc;
        threadgroup_barrier(mem_flags::mem_threadgroup);

        uint sg_off = 0u;
        for (uint s = 0; s < si; s++) sg_off += sg_sum[s];
        uint emit_inc = sg_off + sg_inc;

        if (completes) {
            uint v0 = tid >= 2 ? vals[tid - 2] : carry_v0;
            uint v1 = tid >= 1 ? vals[tid - 1] : carry_v1;
            uint o = out_total + (emit_inc - 1u) * 3u;
            j.dst[o] = v0;
            j.dst[o + 1] = v1;
            j.dst[o + 2] = v;
        }

        if (tid == n - 1u) {
            uint tot = 0u;
            for (uint s = 0; s < nsg; s++) tot += sg_sum[s];
            out_total += tot * 3u;
            if (is_rst) {
                carry_have = 0;
            } else {
                uint rem = (run_pos + 1u) % 3u;
                carry_have = rem;
                if (rem == 1u) {
                    carry_v0 = v;
                } else if (rem == 2u) {
                    carry_v0 = tid >= 1 ? vals[tid - 1] : carry_v0;
                    carry_v1 = v;
                }
            }
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }

    if (tid == 0) {
        j.args[0] = out_total;
        j.args[1] = j.inst;
        j.args[2] = 0;
        j.args[3] = as_type<uint>(j.base);
        j.args[4] = j.binst;
    }
}
