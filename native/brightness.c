#include "brightness.h"

#include <string.h>

#include "brightness_shaders.h"

typedef struct {
    VkDevice device;
    const VkAllocationCallbacks *allocator;
    VkFormat format;
    VkShaderModule vert;
    VkShaderModule frag;
    VkPipelineLayout layout;
    VkRenderPass render_pass;
    VkPipeline gain;
    VkPipeline lift;

    PFN_vkCreateShaderModule CreateShaderModule;
    PFN_vkDestroyShaderModule DestroyShaderModule;
    PFN_vkCreatePipelineLayout CreatePipelineLayout;
    PFN_vkDestroyPipelineLayout DestroyPipelineLayout;
    PFN_vkCreateRenderPass CreateRenderPass;
    PFN_vkDestroyRenderPass DestroyRenderPass;
    PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
    PFN_vkDestroyPipeline DestroyPipeline;
    PFN_vkCmdBeginRenderPass CmdBeginRenderPass;
    PFN_vkCmdEndRenderPass CmdEndRenderPass;
    PFN_vkCmdBindPipeline CmdBindPipeline;
    PFN_vkCmdPushConstants CmdPushConstants;
    PFN_vkCmdDraw CmdDraw;
    PFN_vkCmdSetViewport CmdSetViewport;
    PFN_vkCmdSetScissor CmdSetScissor;
    PFN_vkCreateFramebuffer CreateFramebuffer;
    PFN_vkDestroyFramebuffer DestroyFramebuffer;
} Brightness;

typedef struct {
    VkImageView view;
    VkFramebuffer framebuffer;
} FramebufferEntry;

static FramebufferEntry g_framebuffers[16];
static int g_framebuffer_count;

static Brightness g_brightness;

static VkShaderModule make_shader(VkDevice device, const uint32_t *code, size_t size) {
    VkShaderModuleCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = size,
        .pCode = code,
    };
    VkShaderModule module = VK_NULL_HANDLE;
    if (g_brightness.CreateShaderModule(device, &info, g_brightness.allocator, &module) !=
        VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return module;
}

static VkPipeline make_pipeline(VkRenderPass pass, VkPipelineLayout layout,
                                VkBlendFactor source, VkBlendFactor destination) {
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = g_brightness.vert,
         .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = g_brightness.frag,
         .pName = "main"},
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = source,
        .dstColorBlendFactor = destination,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &blend_attachment};
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2,
        .pDynamicStates = dynamic_states};
    VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = layout,
        .renderPass = pass,
    };
    VkPipeline pipeline = VK_NULL_HANDLE;
    if (g_brightness.CreateGraphicsPipelines(g_brightness.device, VK_NULL_HANDLE, 1, &info,
                                             g_brightness.allocator, &pipeline) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

static int build_pipeline(VkFormat format) {
    if (g_brightness.render_pass != VK_NULL_HANDLE) {
        return 1;
    }
    VkAttachmentDescription attachment = {
        .format = format,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference reference = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &reference,
    };
    VkSubpassDependency dependency = {
        .srcSubpass = VK_SUBPASS_EXTERNAL,
        .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };
    VkRenderPassCreateInfo pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = 1,
        .pDependencies = &dependency,
    };
    if (g_brightness.CreateRenderPass(g_brightness.device, &pass_info, g_brightness.allocator,
                                      &g_brightness.render_pass) != VK_SUCCESS) {
        return 0;
    }
    VkPushConstantRange range = {
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = 16,
    };
    VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    };
    if (g_brightness.CreatePipelineLayout(g_brightness.device, &layout_info,
                                          g_brightness.allocator,
                                          &g_brightness.layout) != VK_SUCCESS) {
        return 0;
    }
    // result = dst * src + dst (gain), then dst + src (lift).
    g_brightness.gain = make_pipeline(g_brightness.render_pass, g_brightness.layout,
                                      VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE);
    g_brightness.lift = make_pipeline(g_brightness.render_pass, g_brightness.layout,
                                      VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
    g_brightness.format = format;
    return g_brightness.gain != VK_NULL_HANDLE && g_brightness.lift != VK_NULL_HANDLE;
}

int brightness_init(VkDevice device, const VkAllocationCallbacks *allocator,
                    PFN_vkGetDeviceProcAddr get_device_proc) {
    if (g_brightness.device == device) {
        return 1;
    }
    brightness_destroy();
    g_brightness.device = device;
    g_brightness.allocator = allocator;
#define LOAD(field, name) g_brightness.field = (PFN_vk##name)get_device_proc(device, "vk" #name)
    LOAD(CreateShaderModule, CreateShaderModule);
    LOAD(DestroyShaderModule, DestroyShaderModule);
    LOAD(CreatePipelineLayout, CreatePipelineLayout);
    LOAD(DestroyPipelineLayout, DestroyPipelineLayout);
    LOAD(CreateRenderPass, CreateRenderPass);
    LOAD(DestroyRenderPass, DestroyRenderPass);
    LOAD(CreateGraphicsPipelines, CreateGraphicsPipelines);
    LOAD(DestroyPipeline, DestroyPipeline);
    LOAD(CmdBeginRenderPass, CmdBeginRenderPass);
    LOAD(CmdEndRenderPass, CmdEndRenderPass);
    LOAD(CmdBindPipeline, CmdBindPipeline);
    LOAD(CmdPushConstants, CmdPushConstants);
    LOAD(CmdDraw, CmdDraw);
    LOAD(CmdSetViewport, CmdSetViewport);
    LOAD(CmdSetScissor, CmdSetScissor);
    LOAD(CreateFramebuffer, CreateFramebuffer);
    LOAD(DestroyFramebuffer, DestroyFramebuffer);
#undef LOAD
    if (g_brightness.CreateShaderModule == NULL || g_brightness.CreateGraphicsPipelines == NULL ||
        g_brightness.CmdDraw == NULL || g_brightness.CmdBeginRenderPass == NULL ||
        g_brightness.CmdEndRenderPass == NULL || g_brightness.CmdBindPipeline == NULL ||
        g_brightness.CmdPushConstants == NULL || g_brightness.CmdSetViewport == NULL ||
        g_brightness.CmdSetScissor == NULL || g_brightness.CreateRenderPass == NULL ||
        g_brightness.CreatePipelineLayout == NULL || g_brightness.CreateFramebuffer == NULL) {
        g_brightness.device = VK_NULL_HANDLE;
        return 0;
    }
    g_brightness.vert = make_shader(device, kFullscreenVertSpv, sizeof(kFullscreenVertSpv));
    g_brightness.frag = make_shader(device, kFullscreenFragSpv, sizeof(kFullscreenFragSpv));
    if (g_brightness.vert == VK_NULL_HANDLE || g_brightness.frag == VK_NULL_HANDLE) {
        return 0;
    }
    return 1;
}

static VkFramebuffer framebuffer_for(VkImageView view, VkExtent2D extent) {
    for (int i = 0; i < g_framebuffer_count; ++i) {
        if (g_framebuffers[i].view == view) {
            return g_framebuffers[i].framebuffer;
        }
    }
    if (g_framebuffer_count >= 16 || g_brightness.CreateFramebuffer == NULL) {
        return VK_NULL_HANDLE;
    }
    VkFramebufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = g_brightness.render_pass,
        .attachmentCount = 1,
        .pAttachments = &view,
        .width = extent.width,
        .height = extent.height,
        .layers = 1,
    };
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    if (g_brightness.CreateFramebuffer(g_brightness.device, &info, g_brightness.allocator,
                                       &framebuffer) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    g_framebuffers[g_framebuffer_count].view = view;
    g_framebuffers[g_framebuffer_count].framebuffer = framebuffer;
    ++g_framebuffer_count;
    return framebuffer;
}

int brightness_draw(VkCommandBuffer cmd, VkFormat format, VkExtent2D extent, VkImageView view) {
    if (g_brightness.device == VK_NULL_HANDLE || view == VK_NULL_HANDLE) {
        return 0;
    }
    if (g_brightness.render_pass == VK_NULL_HANDLE || g_brightness.format != format) {
        brightness_destroy();
        if (!build_pipeline(format)) {
            return 0;
        }
    }
    const VkFramebuffer framebuffer = framebuffer_for(view, extent);
    if (framebuffer == VK_NULL_HANDLE) {
        return 0;
    }
    VkClearValue clear = {0};
    VkRenderPassBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = g_brightness.render_pass,
        .framebuffer = framebuffer,
        .renderArea = {.offset = {0, 0}, .extent = extent},
        .clearValueCount = 1,
        .pClearValues = &clear,
    };
    g_brightness.CmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)extent.width,
        .height = (float)extent.height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {.offset = {0, 0}, .extent = extent};
    g_brightness.CmdSetViewport(cmd, 0, 1, &viewport);
    g_brightness.CmdSetScissor(cmd, 0, 1, &scissor);

    // Gain: result = dst * src + dst = dst * (1 + src).
    const float gain[4] = {0.28f, 0.28f, 0.28f, 0.0f};
    g_brightness.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_brightness.gain);
    g_brightness.CmdPushConstants(cmd, g_brightness.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16,
                                  gain);
    g_brightness.CmdDraw(cmd, 3, 1, 0, 0);

    // Lift: result = dst + src, which is what reveals unlit corners.
    const float lift[4] = {0.055f, 0.055f, 0.062f, 0.0f};
    g_brightness.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_brightness.lift);
    g_brightness.CmdPushConstants(cmd, g_brightness.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16,
                                  lift);
    g_brightness.CmdDraw(cmd, 3, 1, 0, 0);

    g_brightness.CmdEndRenderPass(cmd);
    return 1;
}

void brightness_destroy(void) {
    if (g_brightness.device == VK_NULL_HANDLE) {
        return;
    }
    for (int i = 0; i < g_framebuffer_count; ++i) {
        if (g_framebuffers[i].framebuffer != VK_NULL_HANDLE &&
            g_brightness.DestroyFramebuffer != NULL) {
            g_brightness.DestroyFramebuffer(g_brightness.device,
                                            g_framebuffers[i].framebuffer,
                                            g_brightness.allocator);
        }
    }
    g_framebuffer_count = 0;
    if (g_brightness.gain != VK_NULL_HANDLE) {
        g_brightness.DestroyPipeline(g_brightness.device, g_brightness.gain,
                                     g_brightness.allocator);
    }
    if (g_brightness.lift != VK_NULL_HANDLE) {
        g_brightness.DestroyPipeline(g_brightness.device, g_brightness.lift,
                                     g_brightness.allocator);
    }
    if (g_brightness.layout != VK_NULL_HANDLE) {
        g_brightness.DestroyPipelineLayout(g_brightness.device, g_brightness.layout,
                                           g_brightness.allocator);
    }
    if (g_brightness.render_pass != VK_NULL_HANDLE) {
        g_brightness.DestroyRenderPass(g_brightness.device, g_brightness.render_pass,
                                       g_brightness.allocator);
    }
    if (g_brightness.vert != VK_NULL_HANDLE) {
        g_brightness.DestroyShaderModule(g_brightness.device, g_brightness.vert,
                                         g_brightness.allocator);
    }
    if (g_brightness.frag != VK_NULL_HANDLE) {
        g_brightness.DestroyShaderModule(g_brightness.device, g_brightness.frag,
                                         g_brightness.allocator);
    }
    memset(&g_brightness, 0, sizeof(g_brightness));
}
