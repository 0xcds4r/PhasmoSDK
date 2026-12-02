// Full-screen brightness overlay drawn with an additive/gain blend.
//
// The game's own brightness is a post-process volume; writing its parameters from
// outside did not survive URP's volume update. This instead composites two
// full-screen triangles over the finished frame: a multiplicative gain and an
// additive lift, which is what makes unlit corners visible.
#pragma once

#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

int brightness_init(VkDevice device, const VkAllocationCallbacks *allocator,
                    PFN_vkGetDeviceProcAddr get_device_proc);
void brightness_destroy(void);

// Draws into `cmd`; the image must be in COLOR_ATTACHMENT_OPTIMAL.
int brightness_draw(VkCommandBuffer cmd, VkFormat format, VkExtent2D extent, VkImageView view);

#ifdef __cplusplus
}
#endif
