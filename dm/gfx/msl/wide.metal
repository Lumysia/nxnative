// 8-bit indices widened to 16-bit on the GPU (nvn_mtl.m wide_run)
#include <metal_stdlib>
using namespace metal;
struct wjob { device const uchar *src; device ushort *dst; uint n, shift; };
kernel void wide_u8(constant wjob &j [[buffer(0)]], uint gid [[thread_position_in_grid]]) {
  uint base = gid << 2;
  if (base >= j.n) return;
  device const uchar *s = j.src + j.shift + base;
  if (base + 4u <= j.n) {
    *(device ushort4 *)(j.dst + base) = ushort4(ushort(s[0]), ushort(s[1]), ushort(s[2]), ushort(s[3]));
  } else {
    for (uint k = 0u; base + k < j.n; k++) j.dst[base + k] = ushort(s[k]);
  }
}
