// Indirect draws Metal cannot take as they are: records converted to indexed indirect draws (nvn_mtl.m ixc_run)
#include <metal_stdlib>
using namespace metal;
struct ajob { device const uint *rec; device uint *args; uint prim, cap; };
kernel void ixc_arrays(device const ajob *j [[buffer(0)]], uint i [[threadgroup_position_in_grid]]) {
  device const uint *s = j[i].rec; uint n = s[0], c = j[i].prim == 7u ? (n >> 2) * 6u : n >= 3u ? (n - 2u) * 3u : 0u;
  device uint *d = j[i].args; d[0] = min(c, j[i].cap); d[1] = s[1]; d[2] = 0u; d[3] = s[2]; d[4] = s[3];
}
struct ejob { device const uint *rec; device const uchar *ib; device uint *out; device uint *args; uint prim, isz, ilen, cap; };
static inline uint ixc_rd(constant ejob &j, uint x) {
  return (ulong)x * j.isz + j.isz > j.ilen ? 0u : j.isz == 1u ? uint(j.ib[x]) : j.isz == 2u ? uint(((device const ushort *)j.ib)[x]) : ((device const uint *)j.ib)[x];
}
kernel void ixc_expand(constant ejob &j [[buffer(0)]], uint gid [[thread_position_in_grid]]) {
  uint n = j.rec[0], first = j.rec[2];
  uint m = min(j.prim == 7u ? (n >> 2) * 6u : j.prim == 6u ? (n >= 3u ? (n - 2u) * 3u : 0u) : n, j.cap);
  if (gid == 0u) { j.args[0] = m; j.args[1] = j.rec[1]; j.args[2] = 0u; j.args[3] = j.rec[3]; j.args[4] = j.rec[4]; }
  if (j.prim == 7u) {
    uint o = gid * 12u;
    if (o >= m) return;
    uint x = first + (gid << 3);
    uint a0 = ixc_rd(j, x), b0 = ixc_rd(j, x + 1u), c0 = ixc_rd(j, x + 2u), d0 = ixc_rd(j, x + 3u);
    if (o + 12u <= m) {
      uint a1 = ixc_rd(j, x + 4u), b1 = ixc_rd(j, x + 5u), c1 = ixc_rd(j, x + 6u), d1 = ixc_rd(j, x + 7u);
      device uint4 *o4 = (device uint4 *)(j.out + o);
      o4[0] = uint4(a0, b0, c0, a0);
      o4[1] = uint4(c0, d0, a1, b1);
      o4[2] = uint4(c1, a1, c1, d1);
    } else {
      uint v[12] = {a0, b0, c0, a0, c0, d0, 0u, 0u, 0u, 0u, 0u, 0u};
      if (o + 6u < m) {
        uint a1 = ixc_rd(j, x + 4u), b1 = ixc_rd(j, x + 5u), c1 = ixc_rd(j, x + 6u), d1 = ixc_rd(j, x + 7u);
        v[6] = a1; v[7] = b1; v[8] = c1; v[9] = a1; v[10] = c1; v[11] = d1;
      }
      for (uint k = 0u; o + k < m; k++) j.out[o + k] = v[k];
    }
  } else if (j.prim == 6u) {
    uint o = gid * 12u;
    if (o >= m) return;
    uint f0 = ixc_rd(j, first), x = first + (gid << 2) + 1u;
    if (o + 12u <= m) {
      uint v0 = ixc_rd(j, x), v1 = ixc_rd(j, x + 1u), v2 = ixc_rd(j, x + 2u), v3 = ixc_rd(j, x + 3u), v4 = ixc_rd(j, x + 4u);
      device uint4 *o4 = (device uint4 *)(j.out + o);
      o4[0] = uint4(f0, v0, v1, f0);
      o4[1] = uint4(v1, v2, f0, v2);
      o4[2] = uint4(v3, f0, v3, v4);
    } else {
      for (uint t = 0u; t < 4u && o + t * 3u < m; t++) {
        uint va = ixc_rd(j, x + t), vb = ixc_rd(j, x + t + 1u);
        uint tri[3] = {f0, va, vb};
        for (uint k = 0u; k < 3u && o + t * 3u + k < m; k++) j.out[o + t * 3u + k] = tri[k];
      }
    }
  } else {
    uint o = gid << 2;
    if (o >= m) return;
    uint x = first + o;
    if (o + 4u <= m) {
      *(device uint4 *)(j.out + o) = uint4(ixc_rd(j, x), ixc_rd(j, x + 1u), ixc_rd(j, x + 2u), ixc_rd(j, x + 3u));
    } else {
      for (uint k = 0u; o + k < m; k++) j.out[o + k] = ixc_rd(j, x + k);
    }
  }
}
