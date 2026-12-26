/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A Vulkan layer for PC5's tests that gives a PC's driver two of the console's limits
 * (tests/test.sh, check_d3d_shared, the 1 GiB shadow texture of #887):
 *  - depth and stencil formats can't be sparse (resident): the console's RADV, as RADV on a
 *    PC, refuses them (radv_formats.c), so VKD3D-Proton commits a reserved depth texture;
 *  - no one allocation is larger than PC5_PS5_LIMIT_MAX_ALLOCATION bytes (default 256 MiB):
 *    on the console every allocation is a run of direct memory, and where the CPU's memory
 *    leaves the pool in pieces no run is as large as 1 GiB.
 * Loaded by the Vulkan loader as VK_LAYER_PC5_ps5_limits (VK_LAYER_PATH, VK_INSTANCE_LAYERS);
 * each refused allocation is a line on stderr. */
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#define EXPORT __attribute__((visibility("default")))

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static struct instance {
    void *key;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkDestroyInstance destroy;
    PFN_vkGetPhysicalDeviceSparseImageFormatProperties sparse;
    PFN_vkGetPhysicalDeviceSparseImageFormatProperties2 sparse2;
    PFN_vkGetPhysicalDeviceImageFormatProperties format;
    PFN_vkGetPhysicalDeviceImageFormatProperties2 format2;
} instances[16];

static struct device {
    void *key;
    PFN_vkGetDeviceProcAddr gdpa;
    PFN_vkDestroyDevice destroy;
    PFN_vkAllocateMemory allocate;
} devices[16];

static void *key_of(const void *dispatchable) { return *(void *const *)dispatchable; }

static struct instance *instance_of(const void *dispatchable) {
    struct instance *found = NULL;
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < sizeof(instances) / sizeof(instances[0]); i++)
        if (instances[i].key == key_of(dispatchable)) found = &instances[i];
    pthread_mutex_unlock(&lock);
    return found;
}

static struct device *device_of(const void *dispatchable) {
    struct device *found = NULL;
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < sizeof(devices) / sizeof(devices[0]); i++)
        if (devices[i].key == key_of(dispatchable)) found = &devices[i];
    pthread_mutex_unlock(&lock);
    return found;
}

static int depth_or_stencil(VkFormat format) {
    switch (format) {
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_S8_UINT: case VK_FORMAT_D16_UNORM_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return 1;
    default:
        return 0;
    }
}

static VkDeviceSize max_allocation(void) {
    const char *value = getenv("PC5_PS5_LIMIT_MAX_ALLOCATION");
    return value && *value ? strtoull(value, NULL, 0) : (VkDeviceSize)256 << 20;
}

static VKAPI_ATTR VkResult VKAPI_CALL layer_CreateInstance(const VkInstanceCreateInfo *info,
        const VkAllocationCallbacks *allocator, VkInstance *instance) {
    VkLayerInstanceCreateInfo *chain = (VkLayerInstanceCreateInfo *)info->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerInstanceCreateInfo *)chain->pNext;
    if (!chain)
        return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    VkResult result = create(info, allocator, instance);
    if (result != VK_SUCCESS)
        return result;
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < sizeof(instances) / sizeof(instances[0]); i++) {
        if (instances[i].key)
            continue;
        instances[i] = (struct instance){
            .key = key_of(*instance), .gipa = gipa,
            .destroy = (PFN_vkDestroyInstance)gipa(*instance, "vkDestroyInstance"),
            .sparse = (PFN_vkGetPhysicalDeviceSparseImageFormatProperties)gipa(*instance, "vkGetPhysicalDeviceSparseImageFormatProperties"),
            .sparse2 = (PFN_vkGetPhysicalDeviceSparseImageFormatProperties2)gipa(*instance, "vkGetPhysicalDeviceSparseImageFormatProperties2"),
            .format = (PFN_vkGetPhysicalDeviceImageFormatProperties)gipa(*instance, "vkGetPhysicalDeviceImageFormatProperties"),
            .format2 = (PFN_vkGetPhysicalDeviceImageFormatProperties2)gipa(*instance, "vkGetPhysicalDeviceImageFormatProperties2"),
        };
        break;
    }
    pthread_mutex_unlock(&lock);
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL layer_DestroyInstance(VkInstance instance, const VkAllocationCallbacks *allocator) {
    struct instance *i = instance_of(instance);
    if (!i)
        return;
    PFN_vkDestroyInstance destroy = i->destroy;
    pthread_mutex_lock(&lock);
    i->key = NULL;
    pthread_mutex_unlock(&lock);
    destroy(instance, allocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL layer_CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
        const VkAllocationCallbacks *allocator, VkDevice *device) {
    VkLayerDeviceCreateInfo *chain = (VkLayerDeviceCreateInfo *)info->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (VkLayerDeviceCreateInfo *)chain->pNext;
    if (!chain)
        return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr gdpa = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    PFN_vkCreateDevice create = (PFN_vkCreateDevice)gipa(NULL, "vkCreateDevice");
    VkResult result = create(physical, info, allocator, device);
    if (result != VK_SUCCESS)
        return result;
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
        if (devices[i].key)
            continue;
        devices[i] = (struct device){
            .key = key_of(*device), .gdpa = gdpa,
            .destroy = (PFN_vkDestroyDevice)gdpa(*device, "vkDestroyDevice"),
            .allocate = (PFN_vkAllocateMemory)gdpa(*device, "vkAllocateMemory"),
        };
        break;
    }
    pthread_mutex_unlock(&lock);
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL layer_DestroyDevice(VkDevice device, const VkAllocationCallbacks *allocator) {
    struct device *d = device_of(device);
    if (!d)
        return;
    PFN_vkDestroyDevice destroy = d->destroy;
    pthread_mutex_lock(&lock);
    d->key = NULL;
    pthread_mutex_unlock(&lock);
    destroy(device, allocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL layer_AllocateMemory(VkDevice device, const VkMemoryAllocateInfo *info,
        const VkAllocationCallbacks *allocator, VkDeviceMemory *memory) {
    struct device *d = device_of(device);
    if (info->allocationSize > max_allocation()) {
        fprintf(stderr, "ps5-limits: an allocation of %" PRIu64 " bytes refused (no run of the pool is larger than %" PRIu64 ")\n",
                (uint64_t)info->allocationSize, (uint64_t)max_allocation());
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    return d->allocate(device, info, allocator, memory);
}

static VKAPI_ATTR void VKAPI_CALL layer_GetPhysicalDeviceSparseImageFormatProperties(VkPhysicalDevice physical,
        VkFormat format, VkImageType type, VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageTiling tiling,
        uint32_t *count, VkSparseImageFormatProperties *properties) {
    if (depth_or_stencil(format)) {
        *count = 0;
        return;
    }
    instance_of(physical)->sparse(physical, format, type, samples, usage, tiling, count, properties);
}

static VKAPI_ATTR void VKAPI_CALL layer_GetPhysicalDeviceSparseImageFormatProperties2(VkPhysicalDevice physical,
        const VkPhysicalDeviceSparseImageFormatInfo2 *info, uint32_t *count, VkSparseImageFormatProperties2 *properties) {
    if (depth_or_stencil(info->format)) {
        *count = 0;
        return;
    }
    instance_of(physical)->sparse2(physical, info, count, properties);
}

static VKAPI_ATTR VkResult VKAPI_CALL layer_GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice physical,
        VkFormat format, VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags,
        VkImageFormatProperties *properties) {
    if ((flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT) && depth_or_stencil(format))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return instance_of(physical)->format(physical, format, type, tiling, usage, flags, properties);
}

static VKAPI_ATTR VkResult VKAPI_CALL layer_GetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice physical,
        const VkPhysicalDeviceImageFormatInfo2 *info, VkImageFormatProperties2 *properties) {
    if ((info->flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT) && depth_or_stencil(info->format))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return instance_of(physical)->format2(physical, info, properties);
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name);

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name) {
#define OURS(fn) if (!strcmp(name, "vk" #fn)) return (PFN_vkVoidFunction)layer_##fn
    OURS(CreateInstance);
    OURS(DestroyInstance);
    OURS(CreateDevice);
    OURS(DestroyDevice);
    OURS(AllocateMemory);
    OURS(GetPhysicalDeviceSparseImageFormatProperties);
    OURS(GetPhysicalDeviceSparseImageFormatProperties2);
    OURS(GetPhysicalDeviceImageFormatProperties);
    OURS(GetPhysicalDeviceImageFormatProperties2);
    if (!strcmp(name, "vkGetPhysicalDeviceSparseImageFormatProperties2KHR"))
        return (PFN_vkVoidFunction)layer_GetPhysicalDeviceSparseImageFormatProperties2;
    if (!strcmp(name, "vkGetPhysicalDeviceImageFormatProperties2KHR"))
        return (PFN_vkVoidFunction)layer_GetPhysicalDeviceImageFormatProperties2;
    if (!strcmp(name, "vkGetInstanceProcAddr"))
        return (PFN_vkVoidFunction)vkGetInstanceProcAddr;
    if (!strcmp(name, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction)vkGetDeviceProcAddr;
    if (!instance)
        return NULL;
    struct instance *i = instance_of(instance);
    return i ? i->gipa(instance, name) : NULL;
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name) {
    OURS(DestroyDevice);
    OURS(AllocateMemory);
    if (!strcmp(name, "vkGetDeviceProcAddr"))
        return (PFN_vkVoidFunction)vkGetDeviceProcAddr;
    struct device *d = device_of(device);
    return d ? d->gdpa(device, name) : NULL;
#undef OURS
}
