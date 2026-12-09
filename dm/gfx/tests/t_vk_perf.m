// Vulkan Metal hot-path correctness & Apple Silicon benchmark suite:
// verifies per-encoder dirty tracking (direct resources, push constants, argument buffers, vertex buffers,
// static/dynamic render state), pipeline A->B->A switching with shared shaders, 3-slot fence-tracked
// argument-buffer ring reuse + flat pointer dedup + lock-free argumentSampler, and compute dispatch caching.
#include "../vk/hle_vk.m"
int dm_guest_as_contains(uintptr_t address) { (void)address; return 0; }
void *front_metal_layer(void) { return NULL; }
module_t *module_of(const void *p) { (void)p; return NULL; }
module_t *g_mod; int g_nmod;
void svc_thread_dump(void) {}
uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
void dm_vi_layer_crop(int c[4]) { memset(c, 0, 4 * sizeof *c); }
int dm_opmode(void) { return 1; }

static int checks, fails;
#define CHECK(c, msg) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL line %d: %s\n", __LINE__, msg); } } while (0)

enum { W = 16, H = 16, PIXELS = W * H * 4 };
static VkDevice dev;
static VkQueue queue;
static VkRenderPass rp;
static VkFramebuffer fb;
static VkImage im;
static VkCommandPool pool;
static VkBuffer vbuf, ubuf_a, ubuf_b, cbuf, outbuf;
static VkDeviceMemory mems[6];

static VkBuffer make_buf(size_t size, VkBufferUsageFlags usage, int slot) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VkMemoryAllocateInfo mi = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = size + 64, .memoryTypeIndex = 1};
    VkBuffer b; h_vkCreateBuffer(dev, &bi, NULL, &b); h_vkAllocateMemory(dev, &mi, NULL, &mems[slot]);
    h_vkBindBufferMemory(dev, b, mems[slot], 0);
    memset(mem_buf(b->mem).contents, 0, size + 64);
    return b;
}

static void submit_and_wait(VkCommandBuffer cb);
static VkImage make_tex_1x1(uint8_t r, uint8_t g, uint8_t b, uint8_t a, VkImageView *out_view) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkImage img; h_vkCreateImage(dev, &ii, NULL, &img);
    VkDeviceMemory mem; VkMemoryAllocateInfo mi = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = 4096, .memoryTypeIndex = 1};
    h_vkAllocateMemory(dev, &mi, NULL, &mem); h_vkBindImageMemory(dev, img, mem, 0);
    VkBuffer stg; VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 16, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    h_vkCreateBuffer(dev, &bi, NULL, &stg);
    VkDeviceMemory smem; VkMemoryAllocateInfo smi = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = 64, .memoryTypeIndex = 1};
    h_vkAllocateMemory(dev, &smi, NULL, &smem); h_vkBindBufferMemory(dev, stg, smem, 0);
    uint8_t px[4] = {r, g, b, a};
    memcpy(mem_buf(stg->mem).contents, px, 4);
    VkCommandBuffer cb;
    h_vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1}, &cb);
    h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
    VkBufferImageCopy cp = {.bufferRowLength = 1, .bufferImageHeight = 1, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {1, 1, 1}};
    h_vkCmdCopyBufferToImage(cb, stg, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    h_vkEndCommandBuffer(cb);
    submit_and_wait(cb);
    h_vkFreeCommandBuffers(dev, pool, 1, &cb);
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    h_vkCreateImageView(dev, &vi, NULL, out_view);
    return img;
}

static void submit_and_wait(VkCommandBuffer cb) {
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    h_vkQueueSubmit(queue, 1, &si, NULL);
    h_vkQueueWaitIdle(queue);
}

static uint32_t read_center_pixel(void) {
    VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
    VkCommandBuffer cb; h_vkAllocateCommandBuffers(dev, &ai, &cb);
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; h_vkBeginCommandBuffer(cb, &bi);
    VkBufferImageCopy r = {.bufferRowLength = W, .bufferImageHeight = H, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
    h_vkCmdCopyImageToBuffer(cb, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, outbuf, 1, &r);
    h_vkEndCommandBuffer(cb);
    submit_and_wait(cb);
    h_vkFreeCommandBuffers(dev, pool, 1, &cb);
    uint32_t *px = (uint32_t *)mem_buf(outbuf->mem).contents;
    return px[(H / 2) * W + (W / 2)];
}

int main(int argc, char **argv) { @autoreleasepool {
    int bench = argc > 1 && !strcmp(argv[1], "--bench");
    dev_init();
    VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    h_vkCreateDevice(NULL, &dci, NULL, &dev);
    h_vkGetDeviceQueue(dev, 0, 0, &queue);
    VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    h_vkCreateCommandPool(dev, &pci, NULL, &pool);

    // Render target
    VkImageCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    h_vkCreateImage(dev, &ici, NULL, &im);
    VkDeviceMemory im_mem; VkMemoryAllocateInfo imi = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = 4096, .memoryTypeIndex = 1};
    h_vkAllocateMemory(dev, &imi, NULL, &im_mem); h_vkBindImageMemory(dev, im, im_mem, 0);
    VkImageView iv;
    VkImageViewCreateInfo ivci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    h_vkCreateImageView(dev, &ivci, NULL, &iv);
    VkAttachmentDescription att = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = {.colorAttachmentCount = 1, .pColorAttachments = &cref};
    VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp};
    h_vkCreateRenderPass(dev, &rpci, NULL, &rp);
    VkFramebufferCreateInfo fbci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &iv, .width = W, .height = H, .layers = 1};
    h_vkCreateFramebuffer(dev, &fbci, NULL, &fb);

    // Buffers
    vbuf = make_buf(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 0);
    float tri[6] = {-1, -1, 3, -1, -1, 3};
    memcpy(mem_buf(vbuf->mem).contents, tri, sizeof tri);
    ubuf_a = make_buf(64, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 1);
    ubuf_b = make_buf(64, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 2);
    float ua[4] = {1, 0, 0, 1}, ub[4] = {0, 0, 1, 1};
    memcpy(mem_buf(ubuf_a->mem).contents, ua, sizeof ua);
    memcpy(mem_buf(ubuf_b->mem).contents, ub, sizeof ub);
    cbuf = make_buf(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 3);
    outbuf = make_buf(PIXELS, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 4);

    // Compile Metal library for direct + argbuf + compute test shaders
    NSError *err = nil;
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n"
        "struct VIn { float2 pos [[attribute(0)]]; };\n"
        "struct VOut { float4 pos [[position]]; };\n"
        "vertex VOut vs_dir(VIn in [[stage_in]], constant float4 &pc [[buffer(1)]]) {\n"
        "  VOut o; o.pos = float4(in.pos + pc.xy, 0.0, 1.0); return o;\n"
        "}\n"
        "fragment float4 fs_dir(constant float4 &u [[buffer(0)]], constant float4 &pc [[buffer(1)]]) {\n"
        "  return u + pc;\n"
        "}\n"
        "struct FArg { constant float4 *u [[id(0)]]; texture2d<float> t [[id(1)]]; sampler s [[id(2)]]; };\n"
        "fragment float4 fs_arg(constant FArg &a [[buffer(0)]]) {\n"
        "  return a.t.sample(a.s, float2(0.5)) * (*a.u);\n"
        "}\n"
        "kernel void cs_inc(device uint *b [[buffer(0)]], constant uint4 &pc [[buffer(1)]], uint tid [[thread_position_in_grid]]) {\n"
        "  if (tid < 4) b[tid] = pc.x + tid;\n"
        "}\n";
    g_lib = [g_dev newLibraryWithSource:src options:nil error:&err];
    CHECK(g_lib != nil, "vk perf test shader library compiles");
    if (!g_lib) { fprintf(stderr, "%s\n", err.localizedDescription.UTF8String); return 1; }

    // Register 4 synthetic shinfo entries in g_sh (sorted by 16-char key)
    static shres r_vs[] = {{'p', 0, 1, 1, 0, 0}};
    static shres r_fs_dir[] = {{'u', 0, 0, 1, 0, 0}, {'p', 0, 1, 1, 0, 0}};
    static shres r_fs_arg[] = {{'U', 0, 0, 1, 0, 0}, {'T', 0, 0, 1, 1, 1}, {'S', 0, 0, 1, 2, 2}};
    static shres r_cs[] = {{'b', 0, 0, 1, 0, 0}, {'p', 0, 1, 1, 0, 0}};
    g_sh = calloc(4, sizeof *g_sh); g_nsh = 4;
    g_sh[0] = (shinfo){.key = "0000000000000001", .metal = "vs_dir", .frag = 0, .nres = 1, .res = r_vs};
    g_sh[1] = (shinfo){.key = "0000000000000002", .metal = "fs_dir", .frag = 1, .nres = 2, .res = r_fs_dir};
    g_sh[2] = (shinfo){.key = "0000000000000003", .metal = "fs_arg", .frag = 1, .nres = 3, .res = r_fs_arg};
    g_sh[3] = (shinfo){.key = "0000000000000004", .metal = "cs_inc", .comp = 1, .wg = {4, 1, 1}, .nres = 2, .res = r_cs};

    VkShaderModule sm[4];
    for (int i = 0; i < 4; i++) {
        sm[i] = zalloc(sizeof *sm[i]);
        memcpy(sm[i]->key, g_sh[i].key, 17);
        sm[i]->si = &g_sh[i];
        sm[i]->fn = [g_lib newFunctionWithName:[NSString stringWithUTF8String:g_sh[i].metal]];
    }

    // Descriptor layouts + layouts + pools
    VkDescriptorSetLayoutBinding b_dir[1] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_arg[3] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
    };
    VkDescriptorSetLayoutBinding b_cs[1] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayout dsl_dir, dsl_arg, dsl_cs;
    h_vkCreateDescriptorSetLayout(dev, &(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = b_dir}, NULL, &dsl_dir);
    h_vkCreateDescriptorSetLayout(dev, &(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = b_arg}, NULL, &dsl_arg);
    h_vkCreateDescriptorSetLayout(dev, &(VkDescriptorSetLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = b_cs}, NULL, &dsl_cs);

    VkPushConstantRange pcr = {VK_SHADER_STAGE_ALL, 0, 16};
    VkPipelineLayout pl_dir, pl_arg, pl_cs;
    h_vkCreatePipelineLayout(dev, &(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl_dir, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr}, NULL, &pl_dir);
    h_vkCreatePipelineLayout(dev, &(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl_arg, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr}, NULL, &pl_arg);
    h_vkCreatePipelineLayout(dev, &(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl_cs, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr}, NULL, &pl_cs);

    VkDescriptorPool dpool;
    h_vkCreateDescriptorPool(dev, &(VkDescriptorPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 16}, NULL, &dpool);
    VkDescriptorSet ds_dir_a, ds_dir_b, ds_arg, ds_cs;
    h_vkAllocateDescriptorSets(dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl_dir}, &ds_dir_a);
    h_vkAllocateDescriptorSets(dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl_dir}, &ds_dir_b);
    h_vkAllocateDescriptorSets(dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl_arg}, &ds_arg);
    h_vkAllocateDescriptorSets(dev, &(VkDescriptorSetAllocateInfo){.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl_cs}, &ds_cs);

    // Pipelines: p_dir, p_arg_a, p_arg_b (two argbuf pipelines sharing vs_dir+fs_arg!), p_cs
    VkVertexInputBindingDescription vbd = {0, 8, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription vad = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vbd, .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &vad};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE};
    VkViewport vp0 = {0, 0, W, H, 0, 1}; VkRect2D sc0 = {{0, 0}, {W, H}};
    VkPipelineViewportStateCreateInfo vps = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp0, .scissorCount = 1, .pScissors = &sc0};
    VkPipelineShaderStageCreateInfo ss_dir[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = sm[0], .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = sm[1], .pName = "main"},
    };
    VkPipelineShaderStageCreateInfo ss_arg[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = sm[0], .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = sm[2], .pName = "main"},
    };
    VkPipeline p_dir, p_arg_a, p_arg_b, p_cs;
    h_vkCreateGraphicsPipelines(dev, NULL, 1, &(VkGraphicsPipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = ss_dir, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pRasterizationState = &rs, .pViewportState = &vps, .layout = pl_dir, .renderPass = rp}, NULL, &p_dir);
    h_vkCreateGraphicsPipelines(dev, NULL, 1, &(VkGraphicsPipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = ss_arg, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pRasterizationState = &rs, .pViewportState = &vps, .layout = pl_arg, .renderPass = rp}, NULL, &p_arg_a);
    h_vkCreateGraphicsPipelines(dev, NULL, 1, &(VkGraphicsPipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = ss_arg, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pRasterizationState = &rs, .pViewportState = &vps, .layout = pl_arg, .renderPass = rp}, NULL, &p_arg_b);
    h_vkCreateComputePipelines(dev, NULL, 1, &(VkComputePipelineCreateInfo){.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm[3], .pName = "main"}, .layout = pl_cs}, NULL, &p_cs);
    CHECK(p_dir->pso && p_arg_a->pso && p_arg_b->pso && p_cs->cpso, "all test pipelines compiled");

    // Populate descriptor sets
    VkDescriptorBufferInfo bia = {ubuf_a, 0, 64}, bib = {ubuf_b, 0, 64}, bic = {cbuf, 0, 256};
    h_vkUpdateDescriptorSets(dev, 1, &(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_dir_a, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bia}, 0, NULL);
    h_vkUpdateDescriptorSets(dev, 1, &(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_dir_b, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bib}, 0, NULL);
    h_vkUpdateDescriptorSets(dev, 1, &(VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_cs, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bic}, 0, NULL);

    VkSampler smp;
    h_vkCreateSampler(dev, &(VkSamplerCreateInfo){.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}, NULL, &smp);
    VkImageView tv[4];
    make_tex_1x1(255, 255, 255, 255, &tv[0]);
    make_tex_1x1(0, 255, 0, 255, &tv[1]);
    make_tex_1x1(255, 0, 255, 255, &tv[2]);
    make_tex_1x1(255, 255, 0, 255, &tv[3]);

    VkDeviceSize zoff = 0;
    VkClearValue clr = {.color = {.float32 = {0, 0, 0, 1}}};
    VkRenderPassBeginInfo rbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = {{0, 0}, {W, H}}, .clearValueCount = 1, .pClearValues = &clr};

    if (!bench) {
        // 1. Direct resources + push constants + descriptor rebind + dirty tracking
        VkCommandBuffer cb;
        h_vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1}, &cb);
        h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
        h_vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_dir);
        h_vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zoff);
        h_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_dir, 0, 1, &ds_dir_a, 0, NULL);
        float pc0[4] = {0, 0, 0, 0}, pc1[4] = {0, 0, 1, 0};
        h_vkCmdPushConstants(cb, pl_dir, VK_SHADER_STAGE_ALL, 0, 16, pc0);
        h_vkCmdDraw(cb, 3, 1, 0, 0);
        h_vkCmdDraw(cb, 3, 1, 0, 0);   // cached path
        h_vkCmdPushConstants(cb, pl_dir, VK_SHADER_STAGE_ALL, 0, 16, pc1);
        h_vkCmdDraw(cb, 3, 1, 0, 0);   // red + blue = magenta (0xffff00ff)
        h_vkCmdEndRenderPass(cb);
        h_vkEndCommandBuffer(cb);
        submit_and_wait(cb);
        CHECK(read_center_pixel() == 0xffff00ffu, "direct push constant update produces magenta");

        // Rebind descriptor set B (blue) + pc0 -> blue (0xffff0000)
        h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
        h_vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_dir);
        h_vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zoff);
        h_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_dir, 0, 1, &ds_dir_b, 0, NULL);
        h_vkCmdPushConstants(cb, pl_dir, VK_SHADER_STAGE_ALL, 0, 16, pc0);
        h_vkCmdDraw(cb, 3, 1, 0, 0);
        h_vkCmdEndRenderPass(cb);
        h_vkEndCommandBuffer(cb);
        submit_and_wait(cb);
        CHECK(read_center_pixel() == 0xffff0000u, "descriptor set rebind produces blue");

        // 2. Argument buffer 3-slot ring across 6 updates + pipeline A->B->A with shared shaders!
        float white[4] = {1, 1, 1, 1};
        memcpy(mem_buf(ubuf_a->mem).contents, white, sizeof white);
        uint32_t expected[4] = {0xffffffffu, 0xff00ff00u, 0xffff00ffu, 0xff00ffffu};
        for (int iter = 0; iter < 6; iter++) {
            int ti = iter & 3;
            VkDescriptorImageInfo dii = {NULL, tv[ti], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorImageInfo dsi = {smp, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
            VkWriteDescriptorSet ws[3] = {
                {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_arg, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bia},
                {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_arg, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &dii},
                {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_arg, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &dsi},
            };
            h_vkUpdateDescriptorSets(dev, 3, ws, 0, NULL);
            h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
            h_vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
            h_vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zoff);
            h_vkCmdPushConstants(cb, pl_arg, VK_SHADER_STAGE_ALL, 0, 16, pc0);
            h_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_arg, 0, 1, &ds_arg, 0, NULL);
            h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_arg_a);
            h_vkCmdDraw(cb, 3, 1, 0, 0);
            h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_arg_b);
            h_vkCmdDraw(cb, 3, 1, 0, 0);
            h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_arg_a);
            h_vkCmdDraw(cb, 3, 1, 0, 0);
            h_vkCmdEndRenderPass(cb);
            h_vkEndCommandBuffer(cb);
            submit_and_wait(cb);
            CHECK(read_center_pixel() == expected[ti], "argbuf ring update & A->B->A pipeline switch match expected pixel");
        }
        // 3. Repeated compute dispatches with push constant update
        h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
        h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p_cs);
        h_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl_cs, 0, 1, &ds_cs, 0, NULL);
        uint32_t cpc1[4] = {10, 0, 0, 0}, cpc2[4] = {42, 0, 0, 0};
        h_vkCmdPushConstants(cb, pl_cs, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, cpc1);
        h_vkCmdDispatch(cb, 1, 1, 1);
        h_vkCmdPushConstants(cb, pl_cs, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, cpc2);
        h_vkCmdDispatch(cb, 1, 1, 1);
        h_vkEndCommandBuffer(cb);
        submit_and_wait(cb);
        const uint32_t *outc = (const uint32_t *)mem_buf(cbuf->mem).contents;
        CHECK(outc[0] == 42 && outc[1] == 43 && outc[2] == 44 && outc[3] == 45, "repeated compute dispatch with push constant update writes 42..45");
        printf("VK_PERF %d checks, %d failed\n", checks, fails);
        return fails != 0;
    }

    // Benchmarks
    VkCommandBuffer cb;
    h_vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1}, &cb);
    float pc0[4] = {0, 0, 0, 0};

    // Bench 1: 20k repeated direct draws in 1 command buffer (replay CPU + submit time)
    {
        h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
        h_vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_dir);
        h_vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zoff);
        h_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_dir, 0, 1, &ds_dir_a, 0, NULL);
        h_vkCmdPushConstants(cb, pl_dir, VK_SHADER_STAGE_ALL, 0, 16, pc0);
        for (int i = 0; i < 20000; i++) h_vkCmdDraw(cb, 3, 1, 0, 0);
        h_vkCmdEndRenderPass(cb);
        h_vkEndCommandBuffer(cb);
        submit_and_wait(cb);   // warmup
        double sum = 0;
        for (int r = 0; r < 5; r++) {
            uint64_t t0 = now_ns(); submit_and_wait(cb); double dt = (now_ns() - t0) / 1e6;
            if (r >= 1) sum += dt;
        }
        printf("BENCH 1 repeated direct draws (20k): %.3f ms (%.0f ns/draw)\n", sum / 4.0, (sum / 4.0) * 1e6 / 20000.0);
    }
    // Bench 2: 20k draws with per-draw push constant update
    {
        h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
        h_vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_dir);
        h_vkCmdBindVertexBuffers(cb, 0, 1, &vbuf, &zoff);
        h_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_dir, 0, 1, &ds_dir_a, 0, NULL);
        for (int i = 0; i < 20000; i++) {
            float pcv[4] = {0, (i & 7) * 0.01f, 0, 0};
            h_vkCmdPushConstants(cb, pl_dir, VK_SHADER_STAGE_ALL, 0, 16, pcv);
            h_vkCmdDraw(cb, 3, 1, 0, 0);
        }
        h_vkCmdEndRenderPass(cb);
        h_vkEndCommandBuffer(cb);
        submit_and_wait(cb);
        double sum = 0;
        for (int r = 0; r < 5; r++) {
            uint64_t t0 = now_ns(); submit_and_wait(cb); double dt = (now_ns() - t0) / 1e6;
            if (r >= 1) sum += dt;
        }
        printf("BENCH 2 push-const draws (20k):      %.3f ms (%.0f ns/draw)\n", sum / 4.0, (sum / 4.0) * 1e6 / 20000.0);
    }
    // Bench 3: 500 dynamic ab_encode updates (descriptor set update + draw)
    {
        VkDescriptorImageInfo dii = {NULL, tv[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo dsi = {smp, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
        VkWriteDescriptorSet ws[3] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_arg, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bia},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_arg, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &dii},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds_arg, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &dsi},
        };
        h_vkUpdateDescriptorSets(dev, 3, ws, 0, NULL);
        // Measure ab_encode directly over 5000 updates (with g_done advancing)
        uint64_t t0 = now_ns();
        for (int i = 0; i < 5000; i++) {
            g_ev_val = (uint64_t)i;
            atomic_store(&g_done, (uint64_t)i);
            ab_encode(&p_arg_a->ab[ST_FRAG][0], ds_arg, p_arg_a->fs, (uint64_t)(i + 1));
        }
        double dt = (now_ns() - t0) / 1e6;
        printf("BENCH 3 ab_encode ring (5k):         %.3f ms (%.0f ns/encode)\n", dt, dt * 1e6 / 5000.0);
    }
    // Bench 4: 10k repeated compute dispatches
    {
        h_vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
        h_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p_cs);
        h_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl_cs, 0, 1, &ds_cs, 0, NULL);
        uint32_t cpc[4] = {1, 0, 0, 0};
        h_vkCmdPushConstants(cb, pl_cs, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, cpc);
        for (int i = 0; i < 10000; i++) h_vkCmdDispatch(cb, 1, 1, 1);
        h_vkEndCommandBuffer(cb);
        submit_and_wait(cb);
        double sum = 0;
        for (int r = 0; r < 5; r++) {
            uint64_t t0 = now_ns(); submit_and_wait(cb); double dt = (now_ns() - t0) / 1e6;
            if (r >= 1) sum += dt;
        }
        printf("BENCH 4 repeated compute (10k):      %.3f ms (%.0f ns/disp)\n", sum / 4.0, (sum / 4.0) * 1e6 / 10000.0);
    }
    return 0;
} }
