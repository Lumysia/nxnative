// OpenGL Metal hot-path correctness & Apple Silicon benchmark suite:
// verifies per-stage argument-buffer caching and invalidation (textures, samplers, UBOs, short UBO copies),
// shared static GL_QUADS/GL_TRIANGLE_FAN index buffers, zero-malloc direct index conversion, compact UInt16
// client/u8 index paths, NEON draw_span, cached clear_quad DSS/PSO, and glInvalidateFramebuffer / unwritten
// depth-stencil MTLStoreActionDontCare preservation.
#include "../gl/hle_gl.m"
#include "../nvn/nvn_protos.h"
#include <assert.h>

void *front_metal_layer(void) { return NULL; }
module_t *module_of(const void *p) { (void)p; return NULL; }
module_t *g_mod; int g_nmod;
struct dm_flags g_flag;
pthread_key_t g_key18;
void svc_thread_dump(void) {}
void dm_vi_layer_size(int *w, int *h) { *w = 64; *h = 64; }
void dm_vi_layer_crop(int c[4]) { memset(c, 0, 4 * sizeof *c); }
int dm_opmode(void) { return 1; }
uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
uint64_t guest_ns(void) { return 0; }
uint64_t guest_ticks(void) { return 0; }
void guest_clock_read_wait(void) {}
void guest_applet_wait(void) {}
void thr_svc_enter(uint64_t *r, uint64_t a) { (void)r; (void)a; }
void thr_svc_leave(void) {}
void dm_spin_wait(uint64_t r, uint64_t a) { (void)r; (void)a; }
uint64_t svc_dispatch(int n, uint64_t *r, uint64_t a) { (void)n; (void)r; (void)a; return 0; }
void dm_guest_frame_tick(void) {}
uint64_t unimpl_stubs[4096];
void *hlecount_wrap(const char *kind, const char *name, void *fn) { (void)kind; (void)name; return fn; }

static int checks, failed;
#define CHECK(c, msg) do { checks++; if (!(c)) { failed++; fprintf(stderr, "FAIL line %d: %s\n", __LINE__, msg); } } while (0)
enum { GL_STATIC_DRAW = 0x88e4, GL_DYNAMIC_DRAW = 0x88e8, GL_LESS = 0x0201, GL_EQUAL = 0x0202 };

// Build a synthetic shader program using Metal argument buffers (exact ABI expected by hle_gl.m):
// VS: buffer(0) = argbuf { constant float4 *vs_ub [[id(0)]] }, stage_in attr 0 (float2 pos), attr 1 (float2 uv)
// FS: buffer(0) = argbuf { constant float4 *fs_ub [[id(0)]], constant float4 *ubo [[id(1)]], texture2d<float> t0 [[id(2)]], sampler s0 [[id(3)]] }
static GLuint make_test_program(void) {
    NSError *err = nil;
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n"
        "struct VIn { float2 pos [[attribute(0)]]; float2 uv [[attribute(1)]]; };\n"
        "struct VOut { float4 pos [[position]]; float2 uv; };\n"
        "struct VArgs { constant float4 *ub [[id(0)]]; };\n"
        "struct FArgs { constant float4 *ub [[id(0)]]; constant float4 *blk [[id(1)]]; texture2d<float> tex [[id(2)]]; sampler smp [[id(3)]]; };\n"
        "vertex VOut vs_main(VIn in [[stage_in]], constant VArgs &a [[buffer(0)]]) {\n"
        "  VOut o; o.pos = float4(in.pos + a.ub[0].xy, a.ub[0].z, 1.0); o.uv = in.uv; return o;\n"
        "}\n"
        "fragment float4 fs_main(VOut in [[stage_in]], constant FArgs &a [[buffer(0)]]) {\n"
        "  return a.tex.sample(a.smp, in.uv) * a.ub[0] + a.blk[0];\n"
        "}\n";
    id<MTLLibrary> lib = [g_dev newLibraryWithSource:src options:nil error:&err];
    CHECK(lib != nil, "test GL Metal library compiles");
    if (!lib) { fprintf(stderr, "err: %s\n", err.localizedDescription.UTF8String); exit(1); }

    static shattr va[2] = {{"a_pos", 0, T_VEC2}, {"a_uv", 1, T_VEC2}};
    static shuni vu[1] = {{"u_off", 0, T_VEC4, 0, 0}};
    static shuni fu[1] = {{"u_mul", 0, T_VEC4, 0, 0}};
    static shsamp fsamp[1] = {{"u_tex", 2, 3, T_SAMP2D, 0, 0}};
    static shblk fblk[1] = {{"TestBlock", 1, 64, 0}};
    static shinfo vsi = {.key = "test_vs_perf0001", .frag = 0, .na = 2, .a = va, .nu = 1, .u = vu, .ub_slot = 0, .ub_size = 16, .arg_slot = 0, .nargs = 1};
    static shinfo fsi = {.key = "test_fs_perf0001", .frag = 1, .nu = 1, .u = fu, .nt = 1, .t = fsamp, .nb = 1, .b = fblk, .ub_slot = 0, .ub_size = 16, .arg_slot = 0, .nargs = 4};

    GLuint pr = h_glCreateProgram();
    prog_t *p = prog_of(pr);
    p->si[0] = &vsi; p->si[1] = &fsi;
    p->fn[0] = [lib newFunctionWithName:@"vs_main"];
    p->fn[1] = [lib newFunctionWithName:@"fs_main"];
    p->ae[0] = [p->fn[0] newArgumentEncoderWithBufferIndex:0];
    p->ae[1] = [p->fn[1] newArgumentEncoderWithBufferIndex:0];
    p->ub[0] = zalloc(32); p->ub[1] = zalloc(32);
    p->nu = 3;
    p->u = zalloc(3 * sizeof *p->u);
    strlcpy(p->u[0].name, "u_off", 48); p->u[0].type = T_VEC4; p->u[0].off[0] = 0; p->u[0].off[1] = -1; p->u[0].slot[0] = p->u[0].slot[1] = -1;
    strlcpy(p->u[1].name, "u_mul", 48); p->u[1].type = T_VEC4; p->u[1].off[0] = -1; p->u[1].off[1] = 0; p->u[1].slot[0] = p->u[1].slot[1] = -1;
    strlcpy(p->u[2].name, "u_tex", 48); p->u[2].type = T_SAMP2D; p->u[2].off[0] = p->u[2].off[1] = -1; p->u[2].slot[0] = -1; p->u[2].slot[1] = 2; p->u[2].sampler[0] = -1; p->u[2].sampler[1] = 3; p->u[2].samp_count[1] = 1; p->u[2].unit = 0;
    p->samps = zalloc(sizeof *p->samps); p->samps[0] = 2; p->nsamp = 1; p->has_samp[1] = 1;
    p->nblk = 1; p->blk = zalloc(sizeof *p->blk);
    strlcpy(p->blk[0].name, "TestBlock", 48); p->blk[0].slot[0] = -1; p->blk[0].slot[1] = 1; p->blk[0].size = 64; p->blk[0].binding = 0;
    p->has_blk[1] = 1;
    p->serial = 100; p->ub_gen[0] = 1; p->ub_gen[1] = 1; p->linked = 1;
    return pr;
}

static GLuint make_solid_tex(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    GLuint t; h_glGenTextures(1, &t); h_glBindTexture(GL_TEXTURE_2D, t);
    uint8_t px[4] = {r, g, b, a};
    h_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    h_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    h_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return t;
}

static uint32_t read_fb_pixel(int x, int y) {
    uint32_t px = 0;
    h_glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &px);
    return px;
}

static void run_correctness(GLuint pr) {
    // Create 16x16 FBO with RGBA8 + D32F_S8
    GLuint fbo, col, ds;
    h_glGenFramebuffers(1, &fbo); h_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    h_glGenTextures(1, &col); h_glBindTexture(GL_TEXTURE_2D, col);
    h_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    h_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, col, 0);
    h_glGenRenderbuffers(1, &ds); h_glBindRenderbuffer(GL_RENDERBUFFER, ds);
    h_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 16, 16);
    h_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ds);
    h_glViewport(0, 0, 16, 16);

    GLuint t_red = make_solid_tex(255, 0, 0, 255);
    GLuint t_grn = make_solid_tex(0, 255, 0, 255);
    GLuint t_blu = make_solid_tex(0, 0, 255, 255);

    GLuint ubo; h_glGenBuffers(1, &ubo); h_glBindBuffer(GL_UNIFORM_BUFFER, ubo);
    float ubo_zero[16] = {0};
    h_glBufferData(GL_UNIFORM_BUFFER, sizeof ubo_zero, ubo_zero, GL_DYNAMIC_DRAW);
    h_glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo);

    // Full-screen quad vertices (4 verts) + offset copy at vertex 4..7 for non-zero baseVertex / first
    float verts[8 * 4] = {
        -1,-1, 0,0,   1,-1, 1,0,   1, 1, 1,1,  -1, 1, 0,1,
        -1,-1, 0,0,   1,-1, 1,0,   1, 1, 1,1,  -1, 1, 0,1,
    };
    GLuint vao, vbo;
    h_glGenVertexArrays(1, &vao); h_glBindVertexArray(vao);
    h_glGenBuffers(1, &vbo); h_glBindBuffer(GL_ARRAY_BUFFER, vbo);
    h_glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    h_glEnableVertexAttribArray(0); h_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, (void *)0);
    h_glEnableVertexAttribArray(1); h_glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, (void *)8);

    h_glUseProgram(pr);
    GLint loc_off = h_glGetUniformLocation(pr, "u_off");
    GLint loc_mul = h_glGetUniformLocation(pr, "u_mul");
    GLint loc_tex = h_glGetUniformLocation(pr, "u_tex");
    h_glUniform4f(loc_off, 0, 0, 0.5f, 0);
    h_glUniform4f(loc_mul, 1, 1, 1, 1);
    h_glUniform1i(loc_tex, 0);

    // 1. AB cache hit + texture bind invalidation + per-stage VS-only update (FS still hits!)
    h_glActiveTexture(GL_TEXTURE0); h_glBindTexture(GL_TEXTURE_2D, t_red);
    h_glClearColor(0, 0, 0, 1); h_glClear(GL_COLOR_BUFFER_BIT);
    uint64_t h0 = g_gl_ab_hits;
    h_glDrawArrays(GL_QUADS, 0, 4);
    h_glDrawArrays(GL_QUADS, 4, 4);   // same bindings + non-zero first via shared g_gl_quad_ib -> both VS & FS hit!
    CHECK(g_gl_ab_hits >= h0 + 2, "repeated draw hits per-stage argument-buffer cache");
    CHECK(read_fb_pixel(8, 8) == 0xff0000ffu, "GL_QUADS draw with red texture reads red");

    // Change texture -> FS must invalidate and draw green
    h_glBindTexture(GL_TEXTURE_2D, t_grn);
    h_glDrawArrays(GL_TRIANGLE_FAN, 4, 4);   // shared g_gl_fan_ib with non-zero first!
    CHECK(read_fb_pixel(8, 8) == 0xff00ff00u, "texture change invalidates AB cache & GL_TRIANGLE_FAN reads green");

    // Change only VS uniform -> FS must STILL hit AB cache!
    h_glClear(GL_COLOR_BUFFER_BIT);
    h_glDrawArrays(GL_QUADS, 0, 4);
    uint64_t h1 = g_gl_ab_hits, m1 = g_gl_ab_miss;
    h_glUniform4f(loc_off, 1.0f, 0.0f, 0.5f, 0);   // shifts quad to right half (x >= 0)
    h_glDrawArrays(GL_QUADS, 0, 4);
    CHECK(g_gl_ab_hits == h1 + 1 && g_gl_ab_miss == m1 + 1, "VS-only uniform change re-encodes VS while FS hits AB cache");
    CHECK(read_fb_pixel(12, 8) == 0xff00ff00u, "shifted quad writes right half");
    h_glUniform4f(loc_off, 0, 0, 0.5f, 0);

    // Change UBO data (orphaned) -> FS must invalidate and add blue!
    float ubo_blue[16] = {0, 0, 1, 0};
    h_glBindBuffer(GL_UNIFORM_BUFFER, ubo);
    h_glBufferData(GL_UNIFORM_BUFFER, sizeof ubo_blue, ubo_blue, GL_DYNAMIC_DRAW);
    h_glDrawArrays(GL_QUADS, 0, 4);
    CHECK(read_fb_pixel(8, 8) == 0xffff0000u + 0x0000ff00u, "UBO orphan invalidates AB cache (green+blue=cyan)");

    // Short-UBO copy test (range 16 < 64): must NOT cache across in-place subdata!
    float ubo_short[4] = {1, 0, 0, 0};
    GLuint ubo_s; h_glGenBuffers(1, &ubo_s); h_glBindBuffer(GL_UNIFORM_BUFFER, ubo_s);
    h_glBufferData(GL_UNIFORM_BUFFER, sizeof ubo_short, ubo_short, GL_DYNAMIC_DRAW);
    h_glBindBufferRange(GL_UNIFORM_BUFFER, 0, ubo_s, 0, sizeof ubo_short);
    h_glBindTexture(GL_TEXTURE_2D, t_blu);
    h_glUniform4f(loc_mul, 0, 0, 0, 1);
    h_glDrawArrays(GL_QUADS, 0, 4);
    CHECK(read_fb_pixel(8, 8) == 0xff0000ffu, "short UBO copy draws red");
    float ubo_short2[4] = {0, 1, 0, 0};
    h_glFinish();   // ensure buffer idle so glBufferSubData writes in-place without orphan
    h_glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof ubo_short2, ubo_short2);
    h_glDrawArrays(GL_QUADS, 0, 4);
    CHECK(read_fb_pixel(8, 8) == 0xff00ff00u, "in-place update to short UBO copy is visible on next draw");
    h_glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo);
    h_glBufferData(GL_UNIFORM_BUFFER, sizeof ubo_zero, ubo_zero, GL_DYNAMIC_DRAW);
    h_glUniform4f(loc_mul, 1, 1, 1, 1);

    // 2. Indexed draws: client u8 (NEON widen->UInt16), client u16 (UInt16 memcpy), indexed GL_QUADS (zero-malloc direct convert), client vertex array (NEON draw_span)
    h_glBindTexture(GL_TEXTURE_2D, t_red);
    const uint8_t idx_tri_u8[6] = {0, 1, 2, 0, 2, 3};
    const uint16_t idx_quad_u16[4] = {0, 1, 2, 3};
    h_glClear(GL_COLOR_BUFFER_BIT);
    h_glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, idx_tri_u8);
    CHECK(read_fb_pixel(8, 8) == 0xff0000ffu, "client u8 TRIANGLES (NEON u8->u16) draws red");

    h_glBindTexture(GL_TEXTURE_2D, t_blu);
    h_glClear(GL_COLOR_BUFFER_BIT);
    h_glDrawElementsBaseVertex(GL_QUADS, 4, GL_UNSIGNED_SHORT, idx_quad_u16, 4);
    CHECK(read_fb_pixel(8, 8) == 0xffff0000u, "indexed u16 GL_QUADS + baseVertex draws blue");

    // Client vertex array with 32-element client u16 index array -> triggers NEON draw_span()!
    GLuint cvao; h_glGenVertexArrays(1, &cvao); h_glBindVertexArray(cvao);
    h_glBindBuffer(GL_ARRAY_BUFFER, 0);
    h_glEnableVertexAttribArray(0); h_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, verts);
    h_glEnableVertexAttribArray(1); h_glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, verts + 2);
    uint16_t many_idx[36];
    for (int i = 0; i < 6; i++) { many_idx[i*6+0]=0; many_idx[i*6+1]=1; many_idx[i*6+2]=2; many_idx[i*6+3]=0; many_idx[i*6+4]=2; many_idx[i*6+5]=3; }
    h_glBindTexture(GL_TEXTURE_2D, t_grn);
    h_glClear(GL_COLOR_BUFFER_BIT);
    h_glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, many_idx);
    CHECK(read_fb_pixel(8, 8) == 0xff00ff00u, "client VAO + 36 u16 indices (NEON draw_span) draws green");
    h_glBindVertexArray(vao);

    // 3. Cached clear_quad (scissored color+depth+stencil clears)
    h_glClearColor(0, 0, 0, 1); h_glClearDepth(0.75); h_glClearStencil(0x5a);
    h_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    h_glEnable(GL_SCISSOR_TEST);
    h_glScissor(0, 0, 8, 8);
    h_glClearColor(1, 0, 1, 1); h_glClearDepth(0.25); h_glClearStencil(0x33);
    h_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    h_glScissor(8, 8, 8, 8);
    h_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);   // second clear hits cached DSS & PSO!
    h_glDisable(GL_SCISSOR_TEST);
    CHECK(read_fb_pixel(4, 4) == 0xffff00ffu && read_fb_pixel(12, 12) == 0xffff00ffu && read_fb_pixel(12, 4) == 0xff000000u,
          "cached clear_quad scissored clears preserve outside pixels");

    // 4. Unwritten depth/stencil MTLStoreActionDontCare preserves DRAM contents + glInvalidateFramebuffer works!
    h_glClearColor(0, 0, 0, 1); h_glClearDepth(0.75); h_glClearStencil(0x5a);
    h_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    h_glFinish();   // force clear pass to commit & store depth=0.75, stencil=0x5a

    // Pass with depth OFF, stencil OFF -> both depth & stencil stores MUST be DontCare, yet DRAM keeps 0.75 & 0x5a!
    uint64_t dc0 = g_gl_store_dc;
    h_glDisable(GL_DEPTH_TEST); h_glDisable(GL_STENCIL_TEST);
    h_glBindTexture(GL_TEXTURE_2D, t_red);
    h_glDrawArrays(GL_QUADS, 0, 4);
    h_glFinish();
    CHECK(g_gl_store_dc >= dc0 + 2, "unwritten depth & stencil elide stores with MTLStoreActionDontCare");

    // Verify depth (0.75) and stencil (0x5a) survived untouched by drawing green at z=0.5 (passes LESS 0.75) with stencil EQUAL 0x5a!
    h_glEnable(GL_DEPTH_TEST); h_glDepthFunc(GL_LESS); h_glDepthMask(0);
    h_glEnable(GL_STENCIL_TEST); h_glStencilFunc(GL_EQUAL, 0x5a, 0xff); h_glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    h_glBindTexture(GL_TEXTURE_2D, t_grn);
    h_glUniform4f(loc_off, 0, 0, 0.5f, 0);
    h_glDrawArrays(GL_QUADS, 0, 4);
    CHECK(read_fb_pixel(8, 8) == 0xff00ff00u, "depth=0.75 and stencil=0x5a survived DontCare store pass");

    // Verify glInvalidateFramebuffer marks depth/stencil DontCare even after writing them!
    h_glDepthMask(1); h_glDisable(GL_STENCIL_TEST);
    uint64_t dc1 = g_gl_store_dc;
    h_glDrawArrays(GL_QUADS, 0, 4);
    const GLenum inv[2] = {GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT};
    h_glInvalidateFramebuffer(GL_FRAMEBUFFER, 2, inv);
    h_glFinish();
    CHECK(g_gl_store_dc >= dc1 + 2, "glInvalidateFramebuffer converts written depth/stencil store to DontCare");
    h_glDisable(GL_DEPTH_TEST);
}

static void run_bench(GLuint pr) {
    GLuint fbo, col, ds;
    h_glGenFramebuffers(1, &fbo); h_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    h_glGenTextures(1, &col); h_glBindTexture(GL_TEXTURE_2D, col);
    h_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1280, 720, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    h_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, col, 0);
    h_glGenRenderbuffers(1, &ds); h_glBindRenderbuffer(GL_RENDERBUFFER, ds);
    h_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 1280, 720);
    h_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, ds);
    h_glViewport(0, 0, 1280, 720);

    GLuint t_red = make_solid_tex(255, 0, 0, 255);
    GLuint ubo; h_glGenBuffers(1, &ubo); h_glBindBuffer(GL_UNIFORM_BUFFER, ubo);
    float ubo_zero[16] = {0}; h_glBufferData(GL_UNIFORM_BUFFER, sizeof ubo_zero, ubo_zero, GL_STATIC_DRAW);
    h_glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo);

    enum { NQ = 64 };
    float verts[NQ * 4 * 4];
    uint16_t idx_q[NQ * 4];
    uint8_t idx_t8[256];
    for (int i = 0; i < NQ * 4; i++) {
        verts[i*4+0] = -0.01f; verts[i*4+1] = -0.01f; verts[i*4+2] = 0; verts[i*4+3] = 0;
        idx_q[i] = (uint16_t)i;
    }
    for (int i = 0; i < 252; i++) idx_t8[i] = (uint8_t)(i & 3);
    GLuint vao, vbo;
    h_glGenVertexArrays(1, &vao); h_glBindVertexArray(vao);
    h_glGenBuffers(1, &vbo); h_glBindBuffer(GL_ARRAY_BUFFER, vbo);
    h_glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    h_glEnableVertexAttribArray(0); h_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 16, (void *)0);
    h_glEnableVertexAttribArray(1); h_glVertexAttribPointer(1, 2, GL_FLOAT, 0, 16, (void *)8);

    h_glUseProgram(pr);
    GLint loc_off = h_glGetUniformLocation(pr, "u_off");
    GLint loc_mul = h_glGetUniformLocation(pr, "u_mul");
    GLint loc_tex = h_glGetUniformLocation(pr, "u_tex");
    h_glUniform4f(loc_off, 0, 0, 0.5f, 0);
    h_glUniform4f(loc_mul, 1, 1, 1, 1);
    h_glUniform1i(loc_tex, 0);
    h_glActiveTexture(GL_TEXTURE0); h_glBindTexture(GL_TEXTURE_2D, t_red);
    h_glClearColor(0, 0, 0, 1); h_glClear(GL_COLOR_BUFFER_BIT);
    h_glDrawArrays(GL_TRIANGLES, 0, 3);
    h_glFinish();

    // Bench 1: 2000 repeated draws/pass (encode CPU time)
    {
        h_glClear(GL_COLOR_BUFFER_BIT);
        h_glDrawArrays(GL_TRIANGLES, 0, 3);
        uint64_t t0 = now_ns();
        for (int i = 0; i < 20000; i++) h_glDrawArrays(GL_TRIANGLES, 0, 3);
        double dt = (now_ns() - t0) / 1e6;
        h_glFinish();
        printf("BENCH 1 repeated draws (20k):       %.3f ms (%.0f ns/draw)\n", dt, dt * 1e6 / 20000.0);
    }
    // Bench 2: 20k draws with per-draw VS uniform update (FS texture unchanged)
    {
        h_glClear(GL_COLOR_BUFFER_BIT);
        h_glDrawArrays(GL_TRIANGLES, 0, 3);
        uint64_t t0 = now_ns();
        for (int i = 0; i < 20000; i++) {
            h_glUniform4f(loc_off, (i & 7) * 0.001f, 0, 0.5f, 0);
            h_glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        double dt = (now_ns() - t0) / 1e6;
        h_glFinish();
        printf("BENCH 2 VS-uniform draws (20k):     %.3f ms (%.0f ns/draw)\n", dt, dt * 1e6 / 20000.0);
    }
    // Bench 3: 5000 glDrawArrays(GL_QUADS, 0, 256) (64 quads each)
    {
        h_glClear(GL_COLOR_BUFFER_BIT);
        h_glDrawArrays(GL_QUADS, 0, NQ * 4);
        uint64_t t0 = now_ns();
        for (int i = 0; i < 5000; i++) h_glDrawArrays(GL_QUADS, 0, NQ * 4);
        double dt = (now_ns() - t0) / 1e6;
        h_glFinish();
        printf("BENCH 3 GL_QUADS arrays (5k x 64q): %.3f ms (%.0f ns/draw)\n", dt, dt * 1e6 / 5000.0);
    }
    // Bench 4: 5000 indexed GL_QUADS (u16, 256 indices) + 5000 u8 client TRIANGLES
    {
        h_glClear(GL_COLOR_BUFFER_BIT);
        uint64_t t0 = now_ns();
        for (int i = 0; i < 5000; i++) h_glDrawElements(GL_QUADS, NQ * 4, GL_UNSIGNED_SHORT, idx_q);
        for (int i = 0; i < 5000; i++) h_glDrawElements(GL_TRIANGLES, 252, GL_UNSIGNED_BYTE, idx_t8);
        double dt = (now_ns() - t0) / 1e6;
        h_glFinish();
        printf("BENCH 4 idx quads+u8 (10k):         %.3f ms (%.0f ns/draw)\n", dt, dt * 1e6 / 10000.0);
    }
    // Bench 5: 2000 scissored glClear (clear_quad)
    {
        h_glEnable(GL_SCISSOR_TEST); h_glScissor(0, 0, 16, 16);
        h_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        uint64_t t0 = now_ns();
        for (int i = 0; i < 2000; i++) h_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        double dt = (now_ns() - t0) / 1e6;
        h_glDisable(GL_SCISSOR_TEST);
        h_glFinish();
        printf("BENCH 5 scissored glClear (2k):     %.3f ms (%.0f ns/clear)\n", dt, dt * 1e6 / 2000.0);
    }
    // Bench 6: 64 passes x 1920x1080 color+D32S8 without depth/stencil writes (wall GPU time)
    {
        GLuint fb2, c2, d2;
        h_glGenFramebuffers(1, &fb2); h_glBindFramebuffer(GL_FRAMEBUFFER, fb2);
        h_glGenTextures(1, &c2); h_glBindTexture(GL_TEXTURE_2D, c2);
        h_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1920, 1080, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        h_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c2, 0);
        h_glGenRenderbuffers(1, &d2); h_glBindRenderbuffer(GL_RENDERBUFFER, d2);
        h_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 1920, 1080);
        h_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, d2);
        h_glViewport(0, 0, 1920, 1080);
        h_glDisable(GL_DEPTH_TEST); h_glDisable(GL_STENCIL_TEST);
        h_glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        h_glFinish();
        // Warmup + measure 64 passes
        double sum = 0;
        for (int r = 0; r < 6; r++) {
            uint64_t t0 = now_ns();
            for (int p = 0; p < 64; p++) {
                h_glBindFramebuffer(GL_FRAMEBUFFER, fb2);
                h_glDrawArrays(GL_TRIANGLES, 0, 3);
                h_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                h_glDrawArrays(GL_TRIANGLES, 0, 3);
            }
            h_glFinish();
            double dt = (now_ns() - t0) / 1e6;
            if (r >= 2) sum += dt;
        }
        printf("BENCH 6 128x 1080p/720p D32S8-dc:   %.3f ms (avg 4 trials)\n", sum / 4.0);
    }
}

int main(int argc, char **argv) { @autoreleasepool {
    int bench = argc > 1 && !strcmp(argv[1], "--bench");
    dev_init();
    GLuint pr = make_test_program();
    if (bench) { run_bench(pr); return 0; }
    run_correctness(pr);
    printf("GL_PERF %d checks, %d failed\n", checks, failed);
    return failed != 0;
} }
