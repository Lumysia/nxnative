// Verify unused-attachment load elision (pass_unused_plan + ul_guard_draw) on real Metal 4 hardware:
// bit-exact preservation of untouched color/depth/stencil planes, image_write color elision, multi-draw and
// same-target continuation scans, runtime split guards for unexpected draws and scissored clears, and --bench.
#include "../nvn/nvn_mtl.m"
void *front_metal_layer(void) { return NULL; }
module_t *module_of(const void *p) { (void)p; return NULL; }
module_t *g_mod; int g_nmod;
void svc_thread_dump(void) {}
uint64_t now_ns(void) { return bp_now(); }

static int checks, failed;
#define CHECK(c, label) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL: %s\n", label); } } while (0)

enum { NCOL = 6 };
static tex_t col[NCOL], depth, alt_col;
static prog_t pr_c0 = {.serial = 99601}, pr_c0_iw = {.serial = 99602}, pr_c2 = {.serial = 99603}, pr_c3 = {.serial = 99604};
static prog_t pr_c1 = {.serial = 99605}, pr_seed = {.serial = 99606}, pr_noise = {.serial = 99607};

static uint8_t cmd_buf[4096];
static size_t cmd_len;
static void cmd_reset(void) { cmd_len = 0; }
static void cmd_emit(uint32_t op, const void *body, size_t n) {
    size_t sz = (8 + n + 7) & ~7ull;
    op_hdr h = {op, (uint32_t)sz};
    memset(cmd_buf + cmd_len, 0, sz);
    memcpy(cmd_buf + cmd_len, &h, 8);
    if (n) memcpy(cmd_buf + cmd_len + 8, body, n);
    cmd_len += sz;
}

static void alloc_tex(tex_t *t, uint64_t ser, uint32_t fmt, unsigned w, unsigned h) {
    *t = (tex_t){.magic = MAGIC('T','E','X',0), .serial = ser,
        .d = {.target = NVN_TEXTURE_TARGET_2D, .format = fmt, .width = w, .height = h, .depth = 1, .levels = 1, .samples = 1}};
    id<MTLTexture> mt = [g_dev newTextureWithDescriptor:tex_desc(t, 0)];
    if (!mt) abort();
    res_add(mt); serial_put(t->serial, mt);
}

static void init_textures(unsigned w, unsigned h) {
    for (int i = 0; i < NCOL; i++)
        alloc_tex(&col[i], 99620u + (uint64_t)i, NVN_FORMAT_RGBA8, w, h);
    alloc_tex(&depth, 99630, NVN_FORMAT_DEPTH32F_STENCIL8, w, h);
    alloc_tex(&alt_col, 99631, NVN_FORMAT_RGBA8, w, h);
}

static p_set_rt make_rt6(int with_depth) {
    p_set_rt rt = {0};
    rt.n = NCOL;
    for (int i = 0; i < NCOL; i++) rt.color[i] = &col[i];
    if (with_depth) rt.depth = &depth;
    return rt;
}

static void seed_planes(void) {
    MTL4RenderPassDescriptor *p = [MTL4RenderPassDescriptor new];
    for (int i = 0; i < NCOL; i++) {
        p.colorAttachments[i].texture = tex_mtl(&col[i]);
        p.colorAttachments[i].loadAction = MTLLoadActionClear;
        p.colorAttachments[i].storeAction = MTLStoreActionStore;
        p.colorAttachments[i].clearColor = MTLClearColorMake((i + 1) / 10.0, (i + 2) / 10.0, (i + 3) / 10.0, 1.0);
    }
    p.depthAttachment.texture = p.stencilAttachment.texture = tex_mtl(&depth);
    p.depthAttachment.loadAction = p.stencilAttachment.loadAction = MTLLoadActionClear;
    p.depthAttachment.storeAction = p.stencilAttachment.storeAction = MTLStoreActionStore;
    p.depthAttachment.clearDepth = 0.75;
    p.stencilAttachment.clearStencil = 0x5a;
    enc_r_end(enc_r_begin(p));
}

typedef struct {
    uint8_t c[NCOL][256];
    float d[64];
    uint8_t s[64];
    uint64_t ul_saved, udc_saved, bw_load, ul_splits;
} snap_t;

static snap_t run_case(int enabled, int mode) {
    static uint64_t frame = 100;
    mtl_set_frame(++frame);
    g_udc = enabled;
    state_reset(); memset(&R, 0, sizeof R);
    mtl_sub_begin();
    seed_planes();

    uint64_t ul0 = g_ul_saved_bytes, udc0 = g_udc_saved_bytes, bwl0 = g_bw_load, spl0 = g_ul_splits;
    p_set_rt rt6 = make_rt6(1);
    p_set_rt rt_alt = {.n = 1}; rt_alt.color[0] = &alt_col;
    p_draw tri = {NVN_DRAW_PRIMITIVE_TRIANGLES, 0, 3};

    // Set initial depth/stencil state
    S.ds = (ds_st){.dt = (mode == 2), .dw = 0, .df = NVN_DEPTH_FUNC_LESS, .st = 0,
        .sf_f = NVN_STENCIL_FUNC_ALWAYS, .sf_b = NVN_STENCIL_FUNC_ALWAYS,
        .fail_f = NVN_STENCIL_OP_KEEP, .zfail_f = NVN_STENCIL_OP_KEEP, .zpass_f = NVN_STENCIL_OP_KEEP,
        .fail_b = NVN_STENCIL_OP_KEEP, .zfail_b = NVN_STENCIL_OP_KEEP, .zpass_b = NVN_STENCIL_OP_KEEP};

    cmd_reset();
    cmd_emit(OP_SET_RT, &rt6, sizeof rt6);
    p_bind_program bp0 = {mode == 1 ? &pr_c0_iw : &pr_c0, 3};
    cmd_emit(OP_BIND_PROGRAM, &bp0, sizeof bp0);
    cmd_emit(OP_DRAW, &tri, sizeof tri);

    if (mode == 3) {
        // Multi-draw pass: second draw writes c2 and enables depth write
        p_bind_state bds = {.kind = 5};
        ds_st ds2 = S.ds; ds2.dt = 1; ds2.dw = 1;
        memcpy(bds.bytes, &ds2, sizeof ds2);
        cmd_emit(OP_BIND_STATE, &bds, sizeof bds);
        p_bind_program bp2 = {&pr_c2, 3};
        cmd_emit(OP_BIND_PROGRAM, &bp2, sizeof bp2);
        cmd_emit(OP_DRAW, &tri, sizeof tri);
    } else if (mode == 4) {
        // Same-target OP_SET_RT continuation followed by draw writing c3
        cmd_emit(OP_SET_RT, &rt6, sizeof rt6);
        p_bind_program bp3 = {&pr_c3, 3};
        cmd_emit(OP_BIND_PROGRAM, &bp3, sizeof bp3);
        cmd_emit(OP_DRAW, &tri, sizeof tri);
    }

    if (mode != 5 && mode != 6) {
        // Explicit pass-ending OP_SET_RT to new targets
        cmd_emit(OP_SET_RT, &rt_alt, sizeof rt_alt);
    }
    cmd_emit(OP_END, NULL, 0);

    mtl_exec_rest(NULL, 0);
    mtl_exec(cmd_buf);

    if (mode == 5) {
        // Unexpected second draw in same open pass touching unloaded c1 and depth -> ul_guard_draw must split!
        cmd_reset();
        p_bind_state bds = {.kind = 5};
        ds_st ds2 = S.ds; ds2.dt = 1; ds2.dw = 1;
        memcpy(bds.bytes, &ds2, sizeof ds2);
        cmd_emit(OP_BIND_STATE, &bds, sizeof bds);
        p_bind_program bp1 = {&pr_c1, 3};
        cmd_emit(OP_BIND_PROGRAM, &bp1, sizeof bp1);
        cmd_emit(OP_DRAW, &tri, sizeof tri);
        cmd_emit(OP_END, NULL, 0);
        mtl_exec(cmd_buf);
    } else if (mode == 6) {
        // Unexpected scissored clears on unloaded c1 and unloaded depth in same open pass -> clear_*_tri must split!
        cmd_reset();
        p_scissor sc = {0, 0, 4, 4};
        cmd_emit(OP_SCISSOR, &sc, sizeof sc);
        p_clear_color cc = {.index = 1, .mask = 0xf, .rgba = {1.f, 0.f, 1.f, 1.f}};
        cmd_emit(OP_CLEAR_COLOR, &cc, sizeof cc);
        p_clear_ds cd = {.depth = 0.25f, .depth_mask = 1, .stencil = 0, .stencil_mask = 0};
        cmd_emit(OP_CLEAR_DS, &cd, sizeof cd);
        cmd_emit(OP_END, NULL, 0);
        mtl_exec(cmd_buf);
    }
    rp_end();

    id<MTLBuffer> bc[NCOL], bd, bs;
    for (int i = 0; i < NCOL; i++) {
        bc[i] = [g_dev newBufferWithLength:256 options:MTLResourceStorageModeShared];
        [blit() copyFromTexture:tex_mtl(&col[i]) sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(8,8,1) toBuffer:bc[i] destinationOffset:0 destinationBytesPerRow:32 destinationBytesPerImage:256];
    }
    bd = [g_dev newBufferWithLength:256 options:MTLResourceStorageModeShared];
    bs = [g_dev newBufferWithLength:64 options:MTLResourceStorageModeShared];
    [blit() copyFromTexture:tex_mtl(&depth) sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(8,8,1) toBuffer:bd destinationOffset:0 destinationBytesPerRow:32 destinationBytesPerImage:256 options:MTLBlitOptionDepthFromDepthStencil];
    [blit() copyFromTexture:tex_mtl(&depth) sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(8,8,1) toBuffer:bs destinationOffset:0 destinationBytesPerRow:8 destinationBytesPerImage:64 options:MTLBlitOptionStencilFromDepthStencil];
    CHECK(mtl_wait(mtl_sub_commit(), 5000000000ull), "GPU submission completes");
    CHECK(!mtl_last_commit_error(), "GPU submission has no error");

    snap_t out = {0};
    for (int i = 0; i < NCOL; i++) memcpy(out.c[i], bc[i].contents, 256);
    memcpy(out.d, bd.contents, 256);
    memcpy(out.s, bs.contents, 64);
    out.ul_saved = g_ul_saved_bytes - ul0;
    out.udc_saved = g_udc_saved_bytes - udc0;
    out.bw_load = g_bw_load - bwl0;
    out.ul_splits = g_ul_splits - spl0;
    return out;
}

static void bench_one(const char *label, const uint8_t *stream, int dt, int with_load_elide) {
    double sum_wall = 0; int cnt = 0;
    uint64_t last_bwl = 0, last_ul = 0, last_udc = 0;
    for (int t = 0; t < 8; t++) {
        uint64_t fr = 600 + (uint64_t)t;
        mtl_set_frame(fr); g_udc = 1;
        state_reset(); memset(&R, 0, sizeof R);
        S.ds = (ds_st){.dt = dt, .dw = 0, .df = NVN_DEPTH_FUNC_LESS, .st = 0};
        uint64_t ul0 = g_ul_saved_bytes, udc0 = g_udc_saved_bytes, bwl0 = g_bw_load;
        uint64_t t0 = bp_now();
        mtl_sub_begin();
        if (with_load_elide) mtl_exec_rest(NULL, 0);
        mtl_exec(stream);
        mtl_wait(mtl_sub_commit(), 5000000000ull);
        double wall = (bp_now() - t0) / 1e6;
        if (t >= 2) { sum_wall += wall; cnt++; last_bwl = g_bw_load - bwl0; last_ul = g_ul_saved_bytes - ul0; last_udc = g_udc_saved_bytes - udc0; }
    }
    printf("  %-26s: %.3f ms (%.1f us/pass) bw_load=%.1f MB ul_saved=%.1f MB udc_saved=%.1f MB\n",
           label, sum_wall / cnt, (sum_wall / cnt) * 1000.0 / 32.0, last_bwl / 1e6, last_ul / 1e6, last_udc / 1e6);
}

static void run_bench(void) {
    init_textures(1600, 896);
    // Seed noisy non-compressible data into all 6 1600x896 RGBA8 targets + D32S8 once
    mtl_set_frame(500);
    g_udc = 0; state_reset(); memset(&R, 0, sizeof R); mtl_sub_begin();
    p_set_rt rt6 = make_rt6(1);
    p_set_rt rt1d = {.n = 1, .depth = &depth}; rt1d.color[0] = &col[0];
    p_draw tri = {NVN_DRAW_PRIMITIVE_TRIANGLES, 0, 3};
    S.ds = (ds_st){.dt = 1, .dw = 1, .df = NVN_DEPTH_FUNC_ALWAYS, .st = 0};
    cmd_reset();
    cmd_emit(OP_SET_RT, &rt6, sizeof rt6);
    p_bind_program bps = {&pr_seed, 3};
    cmd_emit(OP_BIND_PROGRAM, &bps, sizeof bps);
    cmd_emit(OP_DRAW, &tri, sizeof tri);
    cmd_emit(OP_END, NULL, 0);
    mtl_exec_rest(NULL, 0); mtl_exec(cmd_buf); rp_end();
    mtl_wait(mtl_sub_commit(), 5000000000ull);

    p_set_rt rt_alt = {.n = 1}; rt_alt.color[0] = &alt_col;
    uint8_t *stream = malloc(65536);
    #define BUILD(RT, PROG, PASS_END) do { \
        size_t slen = 0; \
        p_bind_program bp_ = {(PROG), 3}; \
        size_t z_ = (8 + sizeof bp_ + 7) & ~7ull; op_hdr h_ = {OP_BIND_PROGRAM, (uint32_t)z_}; memset(stream + slen, 0, z_); memcpy(stream + slen, &h_, 8); memcpy(stream + slen + 8, &bp_, sizeof bp_); slen += z_; \
        for (int i = 0; i < 32; i++) { \
            z_ = (8 + sizeof(p_set_rt) + 7) & ~7ull; h_ = (op_hdr){OP_SET_RT, (uint32_t)z_}; memset(stream + slen, 0, z_); memcpy(stream + slen, &h_, 8); memcpy(stream + slen + 8, &(RT), sizeof(p_set_rt)); slen += z_; \
            z_ = (8 + sizeof tri + 7) & ~7ull; h_ = (op_hdr){OP_DRAW, (uint32_t)z_}; memset(stream + slen, 0, z_); memcpy(stream + slen, &h_, 8); memcpy(stream + slen + 8, &tri, sizeof tri); slen += z_; \
            if (PASS_END) { z_ = (8 + sizeof rt_alt + 7) & ~7ull; h_ = (op_hdr){OP_SET_RT, (uint32_t)z_}; memset(stream + slen, 0, z_); memcpy(stream + slen, &h_, 8); memcpy(stream + slen + 8, &rt_alt, sizeof rt_alt); slen += z_; } \
        } \
        h_ = (op_hdr){OP_END, 8}; memcpy(stream + slen, &h_, 8); \
    } while (0)

    printf("--- BENCH (32 passes x 1600x896, noisy incompressible textures, avg 6 trials) ---\n");
    // 1. MRT-6 (c0 written, c1..c5 + D32S8 unused)
    BUILD(rt6, &pr_noise, 1);
    bench_one("MRT-6 (load+store elide)", stream, 0, 1);
    // 2. MRT-6 + image_write (c0 written, c1..c5 unused, SBUFP rw=1 -> color load+store elided)
    BUILD(rt6, &pr_c0_iw, 1);
    bench_one("MRT-6 + SBUFP rw (c1..5)", stream, 0, 1);
    // 3. Color + Unused D32S8 (c0 written, D32S8 dt=0 dw=0 st=0 -> depth+stencil load+store elided)
    BUILD(rt1d, &pr_noise, 1);
    bench_one("C0 + unused D32S8", stream, 0, 1);
    #undef BUILD
    free(stream);
}

int main(int argc, char **argv) { @autoreleasepool {
    int bench = argc > 1 && !strcmp(argv[1], "--bench");
    mtl_init();
    NSError *err = nil;
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n"
        "vertex float4 vs_tri(uint id [[vertex_id]]) {\n"
        "  float2 p[3] = {float2(-1,-1), float2(3,-1), float2(-1,3)};\n"
        "  return float4(p[id], 0.5, 1.0);\n"
        "}\n"
        "fragment float4 fs_c0() { return float4(1, 0, 0, 1); }\n"
        "struct o1 { float4 c1 [[color(1)]]; };\n"
        "fragment o1 fs_c1() { return {float4(0, 1, 0, 1)}; }\n"
        "struct o2 { float4 c2 [[color(2)]]; };\n"
        "fragment o2 fs_c2() { return {float4(0, 0, 1, 1)}; }\n"
        "struct o3 { float4 c3 [[color(3)]]; };\n"
        "fragment o3 fs_c3() { return {float4(1, 1, 0, 1)}; }\n"
        "float4 noise_v(float4 pos) {\n"
        "  uint2 p = uint2(pos.xy);\n"
        "  uint h = (p.x * 73856093u) ^ (p.y * 19349663u);\n"
        "  h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15;\n"
        "  return float4((h & 255)/255.0, ((h>>8)&255)/255.0, ((h>>16)&255)/255.0, 1.0);\n"
        "}\n"
        "fragment float4 fs_noise(float4 pos [[position]]) { return noise_v(pos); }\n"
        "struct o6 { float4 c0 [[color(0)]]; float4 c1 [[color(1)]]; float4 c2 [[color(2)]]; float4 c3 [[color(3)]]; float4 c4 [[color(4)]]; float4 c5 [[color(5)]]; };\n"
        "fragment o6 fs_seed6(float4 pos [[position]]) { float4 v = noise_v(pos); return {v, v.yzwx, v.zwxy, v.wxyz, v*0.5, v*0.25}; }\n";
    id<MTLLibrary> lib = [g_dev newLibraryWithSource:src options:nil error:&err];
    CHECK(lib != nil, "test shaders compile");
    if (!lib) { fprintf(stderr, "shader err: %s\n", err.localizedDescription.UTF8String); return 1; }

    id<MTLFunction> vfn = [lib newFunctionWithName:@"vs_tri"];
    struct { prog_t *p; NSString *fn; uint8_t mask; int iw; } defs[] = {
        {&pr_c0,    @"fs_c0",    0x01, 0},
        {&pr_c0_iw, @"fs_c0",    0x01, 1},
        {&pr_c1,    @"fs_c1",    0x02, 0},
        {&pr_c2,    @"fs_c2",    0x04, 0},
        {&pr_c3,    @"fs_c3",    0x08, 0},
        {&pr_seed,  @"fs_seed6", 0x3f, 0},
        {&pr_noise, @"fs_noise", 0x01, 0},
    };
    for (size_t i = 0; i < sizeof defs / sizeof defs[0]; i++) {
        NvProg *pr = [NvProg new];
        pr->sh[0] = [NvShader new]; pr->sh[1] = [NvShader new];
        pr->sh[0]->fn = vfn;
        pr->sh[1]->fn = [lib newFunctionWithName:defs[i].fn];
        pr->sh[1]->stage = 1;
        pr->sh[1]->rf.color_known = 1;
        pr->sh[1]->rf.color_mask = defs[i].mask;
        if (defs[i].iw) {
            pr->sh[1]->rf.nb = 1;
            pr->sh[1]->rf.b[0] = (nvn_rbind){.kind = NVN_RB_SBUFP, .rw = 1};
        }
        serial_put(defs[i].p->serial, pr);
    }

    if (bench) { run_bench(); return 0; }

    init_textures(8, 8);
    // Expected saved load bytes per 8x8 pixel (64 pixels):
    // mode 0: c1..c5 (5*4=20) + depth (4) + stencil (1) = 25 * 64 = 1600
    // mode 1: c1..c5 (5*4=20) with image_write (depth & stencil stay loaded) = 20 * 64 = 1280
    // mode 2: c1..c5 (20) + stencil (1) (depth tested read-only) = 21 * 64 = 1344
    // mode 3: c1,c3,c4,c5 (4*4=16) + stencil (1) (c2 & depth written in draw 1) = 17 * 64 = 1088
    // mode 4: c1,c2,c4,c5 (4*4=16) + depth (4) + stencil (1) (c3 written after same-target SET_RT) = 21 * 64 = 1344
    // mode 5: pass 1 elides 25*64=1600, runtime guard splits before draw 1 (1 split), pass 2 elides c0,c2..c5+s (21*64=1344) -> 2944 total
    // mode 6: pass 1 elides 25*64=1600, clear_*_tri splits before scissored clears -> 1 split (both clears share reopened pass)!
    const uint64_t want_ul[7] = {1600, 1280, 1344, 1088, 1344, 2944, 1600};
    const uint64_t want_spl[7] = {0, 0, 0, 0, 0, 1, 1};

    for (int mode = 0; mode < 7; mode++) {
        snap_t off = run_case(0, mode);
        snap_t on  = run_case(1, mode);
        int eq = !memcmp(off.d, on.d, sizeof off.d) && !memcmp(off.s, on.s, sizeof off.s);
        for (int i = 0; i < NCOL; i++) eq &= !memcmp(off.c[i], on.c[i], sizeof off.c[i]);
        CHECK(eq, "on and off readbacks match byte for byte");
        CHECK(off.ul_saved == 0, "off control elides 0 load bytes");
        CHECK(on.ul_saved == want_ul[mode], "on elides exact expected unused load bytes");
        CHECK(on.ul_splits == want_spl[mode], "expected runtime guard split count");
        printf("mode %d: eq=%d ul_saved=%llu (want %llu) bw_load=%llu->%llu splits=%llu\n",
               mode, eq, (unsigned long long)on.ul_saved, (unsigned long long)want_ul[mode],
               (unsigned long long)off.bw_load, (unsigned long long)on.bw_load, (unsigned long long)on.ul_splits);
    }
    printf("UNUSED_LOAD %d checks, %d failed\n", checks, failed);
    return failed != 0;
} }
