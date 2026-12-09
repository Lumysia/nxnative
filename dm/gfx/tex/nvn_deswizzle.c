//     (x%64/32)·256 + (y%8/2)·64 + (x%32/16)·32 + (y%2)·16 + x%16
// Tegra X1 block-linear layout (public descriptions: deko3d / Ryujinx BlockLinearLayout):
//   GOB = 64 bytes × 8 rows = 512 bytes; offset of (x byte, y row) within a GOB =
//     (x%64/32)·256 + (y%8/2)·64 + (x%32/16)·32 + (y%2)·16 + x%16
//   The Switch 2 (NVN2) orders a GOB's 16-byte pieces otherwise: (x%64/32)·256 + (y%8/4)·128 + (x%32/16)·64 + (y%4/2)·32 + (y%2)·16 + x%16 (nvn_gob_order)
//   block = 1 GOB wide × 2^tileH GOBs high × 2^tileD GOBs deep, ordered y first then z within a block; blocks fill the level in x → y → z row-major order.
// Level / layer start offsets and the actual block height and block depth of this level come from nvn_tex.c; here we only do intra-level addressing and copying.
#include "nvn_deswizzle.h"
#include <string.h>

static uint32_t gob_off(uint32_t x, uint32_t y, int switch2) {
    if (switch2) return (x % 64 / 32) * 256 + (y % 8 / 4) * 128 + (x % 32 / 16) * 64 + (y % 4 / 2) * 32 + (y % 2) * 16 + x % 16;
    return (x % 64 / 32) * 256 + (y % 8 / 2) * 64 + (x % 32 / 16) * 32 + (y % 2) * 16 + x % 16;
}

// Byte offsets of a 16-byte segment in a GOB, split into its column and row.
typedef struct { uint16_t x[4], y[8]; } gob_segments;
static const gob_segments g_segments[2] = {
    {{0, 32, 256, 288}, {0, 16, 64, 80, 128, 144, 192, 208}},
    {{0, 64, 256, 320}, {0, 16, 32, 48, 128, 144, 160, 176}},
};

// Unpack or pack one full 512-byte GOB (64 bytes x 8 rows) with constant offsets so all 4 cache lines stay L1-hot.
static inline void gob_full_sw0_deswz(const uint8_t * __restrict g, uint8_t * __restrict l, size_t pitch) {
    for (int k = 0; k < 4; k++) {
        const uint8_t *gk = g + k * 64;
        uint8_t *r0 = l + (size_t)(2 * k) * pitch;
        uint8_t *r1 = r0 + pitch;
        memcpy(r0,      gk,       16); memcpy(r0 + 16, gk + 32,  16);
        memcpy(r0 + 32, gk + 256, 16); memcpy(r0 + 48, gk + 288, 16);
        memcpy(r1,      gk + 16,  16); memcpy(r1 + 16, gk + 48,  16);
        memcpy(r1 + 32, gk + 272, 16); memcpy(r1 + 48, gk + 304, 16);
    }
}
static inline void gob_full_sw0_swz(uint8_t * __restrict g, const uint8_t * __restrict l, size_t pitch) {
    for (int k = 0; k < 4; k++) {
        uint8_t *gk = g + k * 64;
        const uint8_t *r0 = l + (size_t)(2 * k) * pitch;
        const uint8_t *r1 = r0 + pitch;
        memcpy(gk,       r0,      16); memcpy(gk + 32,  r0 + 16, 16);
        memcpy(gk + 256, r0 + 32, 16); memcpy(gk + 288, r0 + 48, 16);
        memcpy(gk + 16,  r1,      16); memcpy(gk + 48,  r1 + 16, 16);
        memcpy(gk + 272, r1 + 32, 16); memcpy(gk + 304, r1 + 48, 16);
    }
}
static inline void gob_full_sw1_deswz(const uint8_t * __restrict g, uint8_t * __restrict l, size_t pitch) {
    for (int r = 0; r < 4; r++) {
        const uint8_t *gr = g + r * 16;
        uint8_t *lr = l + (size_t)r * pitch;
        memcpy(lr,      gr,       16); memcpy(lr + 16, gr + 64,  16);
        memcpy(lr + 32, gr + 256, 16); memcpy(lr + 48, gr + 320, 16);
    }
    for (int r = 0; r < 4; r++) {
        const uint8_t *gr = g + 128 + r * 16;
        uint8_t *lr = l + (size_t)(r + 4) * pitch;
        memcpy(lr,      gr,       16); memcpy(lr + 16, gr + 64,  16);
        memcpy(lr + 32, gr + 256, 16); memcpy(lr + 48, gr + 320, 16);
    }
}
static inline void gob_full_sw1_swz(uint8_t * __restrict g, const uint8_t * __restrict l, size_t pitch) {
    for (int r = 0; r < 4; r++) {
        uint8_t *gr = g + r * 16;
        const uint8_t *lr = l + (size_t)r * pitch;
        memcpy(gr,       lr,      16); memcpy(gr + 64,  lr + 16, 16);
        memcpy(gr + 256, lr + 32, 16); memcpy(gr + 320, lr + 48, 16);
    }
    for (int r = 0; r < 4; r++) {
        uint8_t *gr = g + 128 + r * 16;
        const uint8_t *lr = l + (size_t)(r + 4) * pitch;
        memcpy(gr,       lr,      16); memcpy(gr + 64,  lr + 16, 16);
        memcpy(gr + 256, lr + 32, 16); memcpy(gr + 320, lr + 48, 16);
    }
}
static inline void move_gob_partial(uint8_t *g, uint8_t *l, size_t pitch, uint32_t col_bytes, uint32_t n_rows,
                                    const gob_segments *gob, int to_linear) {
    uint32_t nfull = col_bytes >> 4, tail = col_bytes & 15u;
    if (to_linear) {
        for (uint32_t r = 0; r < n_rows; r++) {
            const uint8_t *gr = g + gob->y[r];
            uint8_t *lr = l + (size_t)r * pitch;
            for (uint32_t j = 0; j < nfull; j++) memcpy(lr + (j << 4), gr + gob->x[j], 16);
            if (tail) memcpy(lr + (nfull << 4), gr + gob->x[nfull], tail);
        }
    } else {
        for (uint32_t r = 0; r < n_rows; r++) {
            uint8_t *gr = g + gob->y[r];
            const uint8_t *lr = l + (size_t)r * pitch;
            for (uint32_t j = 0; j < nfull; j++) memcpy(gr + gob->x[j], lr + (j << 4), 16);
            if (tail) memcpy(gr + gob->x[nfull], lr + (nfull << 4), tail);
        }
    }
}
static void move_block_row(uint8_t *by_bl, uint8_t *by_lin, uint32_t row_bytes, uint32_t rows_in_blk,
                           size_t pitch, uint64_t block, int sw2, int to_linear) {
    const gob_segments *gob = &g_segments[sw2 != 0];
    uint32_t full_gx = row_bytes >> 6, rem_x = row_bytes & 63u;
    uint32_t gobs_y = (rows_in_blk + 7u) >> 3;
    uint32_t full_gy = rows_in_blk >> 3;
    if (to_linear) {
        for (uint32_t gy = 0; gy < full_gy; gy++) {
            uint8_t *row_bl = by_bl + (size_t)gy * 512;
            uint8_t *row_lin = by_lin + (size_t)(gy << 3) * pitch;
            if (!sw2) {
                for (uint32_t gx = 0; gx < full_gx; gx++)
                    gob_full_sw0_deswz(row_bl + (uint64_t)gx * block, row_lin + ((size_t)gx << 6), pitch);
            } else {
                for (uint32_t gx = 0; gx < full_gx; gx++)
                    gob_full_sw1_deswz(row_bl + (uint64_t)gx * block, row_lin + ((size_t)gx << 6), pitch);
            }
            if (rem_x) move_gob_partial(row_bl + (uint64_t)full_gx * block, row_lin + ((size_t)full_gx << 6), pitch, rem_x, 8, gob, 1);
        }
    } else {
        // Swizzle in 4-GOB horizontal strips so each 512-byte GOB is written whole without partial cache-line RFOs.
        for (uint32_t gx0 = 0; gx0 < full_gx; gx0 += 4) {
            uint32_t gx1 = gx0 + 4 < full_gx ? gx0 + 4 : full_gx;
            for (uint32_t gy = 0; gy < full_gy; gy++) {
                uint8_t *row_bl = by_bl + (size_t)gy * 512;
                uint8_t *row_lin = by_lin + (size_t)(gy << 3) * pitch;
                if (!sw2) {
                    for (uint32_t gx = gx0; gx < gx1; gx++)
                        gob_full_sw0_swz(row_bl + (uint64_t)gx * block, row_lin + ((size_t)gx << 6), pitch);
                } else {
                    for (uint32_t gx = gx0; gx < gx1; gx++)
                        gob_full_sw1_swz(row_bl + (uint64_t)gx * block, row_lin + ((size_t)gx << 6), pitch);
                }
            }
        }
        if (rem_x) {
            for (uint32_t gy = 0; gy < full_gy; gy++) {
                uint8_t *row_bl = by_bl + (size_t)gy * 512 + (uint64_t)full_gx * block;
                uint8_t *row_lin = by_lin + (size_t)(gy << 3) * pitch + ((size_t)full_gx << 6);
                move_gob_partial(row_bl, row_lin, pitch, rem_x, 8, gob, 0);
            }
        }
    }
    if (full_gy < gobs_y) {
        uint32_t rem_y = rows_in_blk - (full_gy << 3);
        uint8_t *row_bl = by_bl + (size_t)full_gy * 512;
        uint8_t *row_lin = by_lin + (size_t)(full_gy << 3) * pitch;
        for (uint32_t gx = 0; gx < full_gx; gx++)
            move_gob_partial(row_bl + (uint64_t)gx * block, row_lin + ((size_t)gx << 6), pitch, 64, rem_y, gob, to_linear);
        if (rem_x) move_gob_partial(row_bl + (uint64_t)full_gx * block, row_lin + ((size_t)full_gx << 6), pitch, rem_x, rem_y, gob, to_linear);
    }
}

uint64_t nvn_bl_offset(uint32_t x, uint32_t y, uint32_t z, uint32_t row_bytes, uint32_t rows, unsigned th, unsigned td, int switch2) {
    uint32_t bh = 1u << th, bd = 1u << td;
    uint64_t gobs_x = (row_bytes + 63) / 64, blocks_y = (rows + 8 * bh - 1) / (8 * bh);
    uint64_t block = 512ull * bh * bd;                                  // bytes in one block
    return (z / bd) * gobs_x * blocks_y * block                        // which block layer (along depth)
         + (y / (8 * bh)) * gobs_x * block                             // which block row
         + (x / 64) * block                                            // which block column
         + ((z % bd) * bh + (y % (8 * bh)) / 8) * 512ull               // which GOB within the block
         + gob_off(x, y, switch2);
}

static uint32_t mip(uint32_t s, unsigned l) { s >>= l; return s ? s : 1; }

// Geometry of this level: width-in-blocks byte count, block row count, slice count, and where this level and layer starts in storage; returns -1 for unsupported textures
int nvn_deswizzle_geom(const nvn_texdesc *d, unsigned level, unsigned layer,
                       uint32_t *row_bytes, uint32_t *rows, uint32_t *slices, uint64_t *base, unsigned *th, unsigned *td, uint32_t *bpb) {
    if (d->target == 5 || d->target == 6 || d->target == 10 || (d->flags & 0x50) || d->samples > 1) return -1;   // MS / BUFFER / LINEAR / LINEAR_RENDER_TARGET
    int bw, bh; *bpb = (uint32_t)nvn_fmt_bpb(d->format, &bw, &bh);
    if (!*bpb || level >= (d->levels ? d->levels : 1)) return -1;
    nvn_texlayout L; nvn_tex_layout(d, &L);
    if (layer >= L.layers) return -1;
    int one_d = d->target == 0 || d->target == 3;
    uint32_t w = mip(d->width, level), h = one_d ? 1 : mip(d->height, level);
    *slices = d->target == 2 ? mip(d->depth ? d->depth : 1, level) : 1;
    *row_bytes = (w + bw - 1) / bw * *bpb; *rows = (h + bh - 1) / bh;
    *base = (uint64_t)layer * L.layer_size + nvn_tex_level_offset(d, level);
    nvn_tex_level_tiles(d, level, th, td);
    return 0;
}

static int move(const nvn_texdesc *d, unsigned level, unsigned layer, uint8_t *bl, uint64_t bl_at, uint8_t *lin, size_t pitch, int to_linear) {   // bl: the storage from byte bl_at on
    uint32_t row_bytes, rows, slices, bpb; uint64_t base; unsigned th, td;
    if (nvn_deswizzle_geom(d, level, layer, &row_bytes, &rows, &slices, &base, &th, &td, &bpb)) return -1;
    if (pitch < row_bytes || base < bl_at) return -1;
    bl += base - bl_at; uint32_t lb = nvn_tex_level_gobs(d, level) * 64;   // the row as laid out (padded in the tiled levels of a sparse texture or a packaged layout with width alignment)
    if (lb < row_bytes) lb = row_bytes;
    int sw2 = nvn_gob_order(d) != 0;
    uint32_t bh = 1u << th, bd = 1u << td, blk_rows = 8u * bh;
    uint64_t block = 512ull * bh * bd, gobs_x = (uint64_t)(lb + 63) >> 6, blocks_y = ((uint64_t)rows + blk_rows - 1) >> (3 + th);
    for (uint32_t z = 0; z < slices; z++) {
        uint64_t zb = (uint64_t)(z >> td) * gobs_x * blocks_y * block + (uint64_t)(z & (bd - 1)) * bh * 512;
        uint8_t *slice_lin = lin + (size_t)z * rows * pitch;
        for (uint64_t by = 0; by < blocks_y; by++) {
            uint32_t y0 = (uint32_t)(by << (3 + th));
            uint32_t n = rows - y0 < blk_rows ? rows - y0 : blk_rows;
            move_block_row(bl + zb + by * gobs_x * block, slice_lin + (size_t)y0 * pitch, row_bytes, n, pitch, block, sw2, to_linear);
        }
    }
    return 0;
}

int nvn_deswizzle(const nvn_texdesc *d, unsigned level, unsigned layer, const void *src, void *dst, size_t dst_pitch) {
    return move(d, level, layer, (uint8_t *)src, 0, (uint8_t *)dst, dst_pitch, 1);
}
int nvn_swizzle(const nvn_texdesc *d, unsigned level, unsigned layer, const void *src, size_t src_pitch, void *dst) {
    return move(d, level, layer, (uint8_t *)dst, 0, (uint8_t *)src, src_pitch, 0);
}

// Every step-th block of every step-th block row of a level and layer (2D, one slice), from half a step in: the block in the middle of each step x step cell. nx x ny blocks, rows of
// nx blocks in dst. A block lies in one 16-byte piece of the storage, so only block sizes of 1, 2, 4, 8 and 16 bytes (-1 for others, and what nvn_deswizzle refuses)
int nvn_deswizzle_pick(const nvn_texdesc *d, unsigned level, unsigned layer, const void *src, uint32_t step, void *dst, uint32_t nx, uint32_t ny) {
    uint32_t row_bytes, rows, slices, bpb; uint64_t base; unsigned th, td;
    if (!step || nvn_deswizzle_geom(d, level, layer, &row_bytes, &rows, &slices, &base, &th, &td, &bpb) || slices != 1 || bpb > 16 || (bpb & (bpb - 1))) return -1;
    uint32_t lb = nvn_tex_level_gobs(d, level) * 64, bx = row_bytes / bpb;   // lb: the row as laid out (move)
    if (lb < row_bytes) lb = row_bytes;
    const uint8_t *bl = (const uint8_t *)src + base; uint8_t *o = dst;
    for (uint32_t j = 0; j < ny; j++) {
        uint32_t y = j * step + step / 2; if (y >= rows) y = rows - 1;
        for (uint32_t i = 0; i < nx; i++, o += bpb) { uint32_t x = i * step + step / 2; if (x >= bx) x = bx - 1; memcpy(o, bl + nvn_bl_offset(x * bpb, y, 0, lb, rows, th, td, nvn_gob_order(d)), bpb); }
    }
    return 0;
}

// One 64 KB tile of a sparse texture's tiled level (2D, one slice). Such a level is laid out with its width padded to whole tiles (nvn_tex.c level_walk), and a tile is one block row of
// 128 / block height GOB columns: 64 KB of its own, at the level's start + (ty × tiles across + tx) × 64 KB. So it decodes as a block-linear surface of that size; the part inside the level
// goes to dst (block rows of pitch bytes). *wb and *rows: the bytes and block rows written (0 for a tile past the level)
int nvn_deswizzle_tile(const nvn_texdesc *d, unsigned level, uint32_t tx, uint32_t ty, const void *tile, void *dst, size_t pitch, uint32_t *wb, uint32_t *nrows) {
    uint32_t row_bytes, rows, slices, bpb; uint64_t base; unsigned th, td;
    *wb = *nrows = 0;
    if (nvn_deswizzle_geom(d, level, 0, &row_bytes, &rows, &slices, &base, &th, &td, &bpb) || td || slices != 1 || th > 7) return -1;
    uint32_t trb = (128u >> th) * 64, trows = 8u << th, x0 = tx * trb, y0 = ty * trows;
    if (x0 >= row_bytes || y0 >= rows) return 0;
    uint32_t w = row_bytes - x0 < trb ? row_bytes - x0 : trb, h = rows - y0 < trows ? rows - y0 : trows;
    if (pitch < w) return -1;
    int sw2 = nvn_gob_order(d) != 0;
    uint64_t block = 512ull << th;
    // The tile is one block row. Unpack one 512-byte GOB (8 rows x 64 bytes) at a time.
    move_block_row((uint8_t *)tile, (uint8_t *)dst, w, h, pitch, block, sw2, 1);
    *wb = w; *nrows = h;
    return 0;
}
// One 64 KB tile (tx, ty, tz) of a sparse 3D texture's tiled level. The level's width is padded to whole tiles (nvn_tex.c level_walk), and a tile is one block row and one block slice of
// 128 / (block height × block depth) GOB columns: 64 KB of its own, at the level's start + ((tz × tiles_y + ty) × tiles_x + tx) × 64 KB. Decodes the part inside the level into dst.
int nvn_deswizzle_tile_3d(const nvn_texdesc *d, unsigned level, uint32_t tx, uint32_t ty, uint32_t tz, const void *tile, void *dst, size_t pitch, size_t image, uint32_t *wb, uint32_t *nrows, uint32_t *nslices) {
    uint32_t row_bytes, rows, slices, bpb; uint64_t base; unsigned th, td;
    *wb = *nrows = *nslices = 0;
    if (nvn_deswizzle_geom(d, level, 0, &row_bytes, &rows, &slices, &base, &th, &td, &bpb) || d->target != 2 || th + td > 7) return -1;
    uint32_t bh = 1u << th, bd = 1u << td;
    uint32_t trb = (128u >> (th + td)) * 64, trows = 8u << th, x0 = tx * trb, y0 = ty * trows, z0 = tz * bd;
    if (x0 >= row_bytes || y0 >= rows || z0 >= slices) return 0;
    uint32_t w = row_bytes - x0 < trb ? row_bytes - x0 : trb, h = rows - y0 < trows ? rows - y0 : trows, nz = slices - z0 < bd ? slices - z0 : bd;
    if (pitch < w || image < (size_t)h * pitch) return -1;
    int sw2 = nvn_gob_order(d) != 0;
    uint64_t block = 512ull << (th + td);
    for (uint32_t z = 0; z < nz; z++) {
        uint64_t zb = (uint64_t)z * bh * 512;
        uint8_t *slice = (uint8_t *)dst + (size_t)z * image;
        move_block_row((uint8_t *)tile + zb, slice, w, h, pitch, block, sw2, 1);
    }
    *wb = w; *nrows = h; *nslices = nz;
    return 0;
}
// nvn_deswizzle with the storage given from byte src_at on (a sparse texture's mip tail gathered on its own): the level must lie at or after it
int nvn_deswizzle_from(const nvn_texdesc *d, unsigned level, unsigned layer, const void *src, uint64_t src_at, void *dst, size_t dst_pitch) {
    return move(d, level, layer, (uint8_t *)src, src_at, (uint8_t *)dst, dst_pitch, 1);
}

int nvn_deswizzle_visit(const nvn_texdesc *d, unsigned level, unsigned layer, const void *src,
                        int (*fn)(const uint8_t *p, size_t n, void *ctx), void *ctx) {
    if (!d || !src || !fn) return -1;
    uint32_t row_bytes, rows, slices, bpb; uint64_t base; unsigned th, td;
    if (nvn_deswizzle_geom(d, level, layer, &row_bytes, &rows, &slices, &base, &th, &td, &bpb)) return -1;
    const uint8_t *bl = (const uint8_t *)src + base;
    uint32_t lb = nvn_tex_level_gobs(d, level) * 64;
    if (lb < row_bytes) lb = row_bytes;
    uint32_t bh = 1u << th, bd = 1u << td;
    uint64_t block = 512ull * bh * bd, gobs_x = (uint64_t)(lb + 63) >> 6, blocks_y = ((uint64_t)rows + 8 * bh - 1) >> (3 + th);
    // When every GOB column, block row, and block depth slice is completely full, the level has no padding bytes.
    if ((row_bytes & 63u) == 0 && lb == row_bytes && (rows & (8u * bh - 1u)) == 0 && (slices & (bd - 1u)) == 0) {
        uint64_t total = (uint64_t)(slices >> td) * blocks_y * gobs_x * block;
        return total && fn(bl, (size_t)total, ctx) ? 1 : 0;
    }
    const gob_segments *gob = &g_segments[nvn_gob_order(d) != 0];
    uint32_t nfull = row_bytes >> 4, tail = row_bytes & 15u;
    for (uint32_t z = 0; z < slices; z++) {
        uint64_t zb = (uint64_t)(z >> td) * gobs_x * blocks_y * block + (uint64_t)(z & (bd - 1u)) * bh * 512;
        for (uint32_t y = 0; y < rows; y++) {
            uint64_t p = (uint64_t)(y >> (3 + th)) * gobs_x * block + (uint64_t)((y & (8u * bh - 1u)) >> 3) * 512 + gob->y[y & 7u];
            const uint8_t *r = bl + zb + p;
            for (uint32_t j = 0; j < nfull; j++)
                if (fn(r + (j >> 2) * block + gob->x[j & 3u], 16, ctx)) return 1;
            if (tail && fn(r + (nfull >> 2) * block + gob->x[nfull & 3u], tail, ctx)) return 1;
        }
    }
    return 0;
}
