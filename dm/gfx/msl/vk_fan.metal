// Vulkan fans: preserve rim-first provoking vertices and compact restart-separated runs after GPU index writes.
#include <metal_stdlib>
using namespace metal;
struct Fan { ulong offset; uint count, isz, restart, inst; int base; uint first_inst; };
static inline uint index_at(device const uchar *src, uint i, uint isz) {
    return isz == 2 ? ((device const ushort *)src)[i] : ((device const uint *)src)[i];
}
static inline int simd_prefix_max(int v, uint lane) {
    int t = simd_shuffle_up(v, 1);  if (lane >= 1)  v = max(v, t);
    t = simd_shuffle_up(v, 2);      if (lane >= 2)  v = max(v, t);
    t = simd_shuffle_up(v, 4);      if (lane >= 4)  v = max(v, t);
    t = simd_shuffle_up(v, 8);      if (lane >= 8)  v = max(v, t);
    t = simd_shuffle_up(v, 16);     if (lane >= 16) v = max(v, t);
    return v;
}
kernel void vk_fan(device const uchar *input [[buffer(0)]], device uint *out [[buffer(1)]], device uint *args [[buffer(2)]],
                   constant Fan &p [[buffer(3)]], uint i [[thread_position_in_grid]]) {
    device const uchar *src = input + p.offset;
    if (!p.restart) {
        if (i < p.count - 2) {
            out[3*i] = index_at(src, i+1, p.isz); out[3*i+1] = index_at(src, i+2, p.isz); out[3*i+2] = index_at(src, 0, p.isz);
        }
        if (i) return;
        args[0] = (p.count - 2) * 3;
    } else {
        if (i) return;
        uint n = 0, have = 0, anchor = 0, previous = 0, stop = p.isz == 2 ? 0xffffu : 0xffffffffu;
        for (uint j = 0; j < p.count; j++) {
            uint v = index_at(src, j, p.isz);
            if (v == stop) { have = 0; continue; }   // compare before applying baseVertex
            if (!have) anchor = v;
            else if (have >= 2) { out[n++] = previous; out[n++] = v; out[n++] = anchor; }
            previous = v; if (have < 2) have++;
        }
        args[0] = n;
    }
    // MTLDrawIndexedPrimitivesIndirectArguments; baseVertex stays signed in its own word.
    args[1] = p.inst; args[2] = 0; args[3] = as_type<uint>(p.base); args[4] = p.first_inst;
}
// 1024-thread (32 SIMD-group) parallel restart-aware fan compaction (1 threadgroup of 1024 threads).
// Processes 1024 indices per chunk using 2-level simd_shuffle_up prefix-max for anchor discovery
// and simd_prefix_inclusive_sum for output slot compaction.
kernel void vk_fan_restart(device const uchar *input [[buffer(0)]], device uint *out [[buffer(1)]], device uint *args [[buffer(2)]],
                           constant Fan &p [[buffer(3)]], uint tid [[thread_index_in_threadgroup]],
                           uint lane [[thread_index_in_simdgroup]], uint sg [[simdgroup_index_in_threadgroup]]) {
    constexpr uint TG = 1024;
    constexpr uint NSG = TG / 32;
    device const uchar *src = input + p.offset;
    uint stop = p.isz == 2 ? 0xffffu : 0xffffffffu;
    threadgroup int sg_last[NSG];
    threadgroup uint sg_cnt[NSG];
    threadgroup uint sg_v[TG];

    int carry_stop = -1;
    uint carry_anchor = 0;
    uint carry_prev1 = 0;
    uint out_base = 0;

    for (uint base = 0; base < p.count; base += TG) {
        uint j = base + tid;
        bool valid = j < p.count;
        uint v = valid ? index_at(src, j, p.isz) : stop;
        bool is_stop = !valid || (v == stop);
        sg_v[tid] = v;

        int my_stop = (valid && is_stop) ? int(j) : -1;
        int sp = simd_prefix_max(my_stop, lane);
        if (lane == 31) sg_last[sg] = sp;
        threadgroup_barrier(mem_flags::mem_threadgroup);

        if (sg == 0) sg_last[lane] = simd_prefix_max(sg_last[lane], lane);
        threadgroup_barrier(mem_flags::mem_threadgroup);

        int prior_sg_stop = sg > 0 ? max(carry_stop, sg_last[sg - 1]) : carry_stop;
        int last_stop = max(prior_sg_stop, sp);
        bool emit = valid && !is_stop && (int(j) - last_stop >= 3);

        uint ep = simd_prefix_inclusive_sum(emit ? 1u : 0u);
        if (lane == 31) sg_cnt[sg] = ep;
        threadgroup_barrier(mem_flags::mem_threadgroup);

        if (sg == 0) sg_cnt[lane] = simd_prefix_inclusive_sum(sg_cnt[lane]);
        threadgroup_barrier(mem_flags::mem_threadgroup);

        if (emit) {
            uint prior_tris = sg > 0 ? sg_cnt[sg - 1] : 0u;
            uint pos = out_base + (prior_tris + ep - 1u) * 3u;
            uint prev = tid > 0 ? sg_v[tid - 1u] : carry_prev1;
            int aidx = last_stop + 1;
            uint anchor = (aidx >= int(base)) ? sg_v[uint(aidx) - base] : carry_anchor;
            out[pos] = prev;
            out[pos + 1u] = v;
            out[pos + 2u] = anchor;
        }

        uint chunk_end = min(p.count, base + TG);
        int end_stop = max(carry_stop, sg_last[NSG - 1]);
        int next_aidx = end_stop + 1;
        if (next_aidx >= int(base) && uint(next_aidx) < chunk_end) carry_anchor = sg_v[uint(next_aidx) - base];
        carry_stop = end_stop;
        carry_prev1 = sg_v[chunk_end - base - 1u];
        out_base += sg_cnt[NSG - 1] * 3u;
        if (base + TG < p.count) threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    if (tid == 0) {
        args[0] = out_base;
        args[1] = p.inst; args[2] = 0; args[3] = as_type<uint>(p.base); args[4] = p.first_inst;
    }
}
