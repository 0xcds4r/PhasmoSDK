// Vulkan layer that sees every frame the game presents.
//
// This is the Linux-side counterpart of the Present hook: libvulkan loads the
// layer inside the game process (DXVK included), so vkQueuePresentKHR is
// intercepted without any Windows DLL, without patching any vtable and without
// a remote thread. For now it only counts presents; the drawing comes next.
//
// Build:  cc -shared -fPIC -O2 -o build-native/libphasmovk_overlay.so \
//             native/vkoverlay.c -I/usr/include -ldl
// Use:    VK_LAYER_PATH=<dir> VK_INSTANCE_LAYERS=VK_LAYER_PHASMO_overlay

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define LAYER_NAME "VK_LAYER_PHASMO_overlay"

static PFN_vkGetInstanceProcAddr g_next_instance_proc = NULL;
static PFN_vkGetDeviceProcAddr g_next_device_proc = NULL;
static PFN_vkQueuePresentKHR g_next_present = NULL;

static unsigned long g_present_count = 0;
static double g_last_report = 0.0;

static void log_line(const char *format, ...) {
    FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
    if (file == NULL) {
        return;
    }
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

// --- layer chaining ---------------------------------------------------------

static VkLayerInstanceCreateInfo *instance_chain_info(const VkInstanceCreateInfo *info) {
    VkLayerInstanceCreateInfo *chain = (VkLayerInstanceCreateInfo *)info->pNext;
    while (chain != NULL &&
           !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
             chain->function == VK_LAYER_LINK_INFO)) {
        chain = (VkLayerInstanceCreateInfo *)chain->pNext;
    }
    return chain;
}

static VkLayerDeviceCreateInfo *device_chain_info(const VkDeviceCreateInfo *info) {
    VkLayerDeviceCreateInfo *chain = (VkLayerDeviceCreateInfo *)info->pNext;
    while (chain != NULL &&
           !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
             chain->function == VK_LAYER_LINK_INFO)) {
        chain = (VkLayerDeviceCreateInfo *)chain->pNext;
    }
    return chain;
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_CreateDevice(VkPhysicalDevice physical_device,
                                                           const VkDeviceCreateInfo *create_info,
                                                           const VkAllocationCallbacks *allocator,
                                                           VkDevice *device);
static VKAPI_ATTR VkResult VKAPI_CALL overlay_QueuePresentKHR(
    VkQueue queue, const VkPresentInfoKHR *present_info);

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL overlay_GetDeviceProcAddr(VkDevice device,
                                                                          const char *name) {
    if (strcmp(name, "vkQueuePresentKHR") == 0) {
        return (PFN_vkVoidFunction)overlay_QueuePresentKHR;
    }
    if (strcmp(name, "vkGetDeviceProcAddr") == 0) {
        return (PFN_vkVoidFunction)overlay_GetDeviceProcAddr;
    }
    if (g_next_device_proc == NULL) {
        return NULL;
    }
    return g_next_device_proc(device, name);
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_CreateInstance(
    const VkInstanceCreateInfo *create_info, const VkAllocationCallbacks *allocator,
    VkInstance *instance) {
    VkLayerInstanceCreateInfo *chain = instance_chain_info(create_info);
    if (chain == NULL || chain->u.pLayerInfo == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    PFN_vkGetInstanceProcAddr next_proc = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    PFN_vkCreateInstance create = (PFN_vkCreateInstance)next_proc(NULL, "vkCreateInstance");
    if (create == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkResult result = create(create_info, allocator, instance);
    if (result != VK_SUCCESS) {
        return result;
    }
    g_next_instance_proc = next_proc;
    log_line("overlay: instance created %p", (void *)*instance);
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_CreateDevice(VkPhysicalDevice physical_device,
                                                           const VkDeviceCreateInfo *create_info,
                                                           const VkAllocationCallbacks *allocator,
                                                           VkDevice *device) {
    VkLayerDeviceCreateInfo *chain = device_chain_info(create_info);
    if (chain == NULL || chain->u.pLayerInfo == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }

    PFN_vkGetInstanceProcAddr next_instance_proc =
        chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr next_device_proc = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    PFN_vkCreateDevice create =
        (PFN_vkCreateDevice)next_instance_proc(VK_NULL_HANDLE, "vkCreateDevice");
    if (create == NULL) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkResult result = create(physical_device, create_info, allocator, device);
    if (result != VK_SUCCESS) {
        return result;
    }

    g_next_instance_proc = next_instance_proc;
    g_next_device_proc = next_device_proc;
    g_next_present = (PFN_vkQueuePresentKHR)next_device_proc(*device, "vkQueuePresentKHR");
    log_line("overlay: device created %p, present=%p", (void *)*device, (void *)g_next_present);
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL overlay_QueuePresentKHR(
    VkQueue queue, const VkPresentInfoKHR *present_info) {
    ++g_present_count;
    const double now = now_seconds();
    if (now - g_last_report >= 5.0) {
        log_line("overlay: %lu presents (%.1f fps)", g_present_count,
                 (double)g_present_count / (now - g_last_report));
        g_present_count = 0;
        g_last_report = now;
    }
    if (g_next_present == NULL) {
        return VK_SUCCESS;
    }
    return g_next_present(queue, present_info);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL overlay_GetInstanceProcAddr(
    VkInstance instance, const char *name) {
    if (strcmp(name, "vkCreateInstance") == 0) {
        return (PFN_vkVoidFunction)overlay_CreateInstance;
    }
    if (strcmp(name, "vkCreateDevice") == 0) {
        return (PFN_vkVoidFunction)overlay_CreateDevice;
    }
    if (strcmp(name, "vkGetInstanceProcAddr") == 0) {
        return (PFN_vkVoidFunction)overlay_GetInstanceProcAddr;
    }
    if (g_next_instance_proc == NULL) {
        return NULL;
    }
    PFN_vkVoidFunction next = g_next_instance_proc(instance, name);
    if (strcmp(name, "vkQueuePresentKHR") == 0) {
        return (PFN_vkVoidFunction)overlay_QueuePresentKHR;
    }
    return next;
}

// --- loader interface -------------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *version) {
    if (version->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    version->loaderLayerInterfaceVersion = 2;
    version->pfnGetInstanceProcAddr = overlay_GetInstanceProcAddr;
    version->pfnGetDeviceProcAddr = overlay_GetDeviceProcAddr;
    version->pfnGetPhysicalDeviceProcAddr = NULL;
    return VK_SUCCESS;
}

// The manifest can name these directly; keep them exported as well.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL phasmo_GetInstanceProcAddr(VkInstance instance,
                                                                   const char *name) {
    return overlay_GetInstanceProcAddr(instance, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL phasmo_GetDeviceProcAddr(VkDevice device,
                                                                 const char *name) {
    return overlay_GetDeviceProcAddr(device, name);
}
