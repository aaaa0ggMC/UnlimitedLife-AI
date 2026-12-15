#define VMA_IMPLEMENTATION
#ifdef __ANDROID__
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#endif

#include <vk_mem_alloc.h>

#include <ave0/render/device.h>

namespace ave0::internal {

VmaAllocatorHandle create_vma_allocator(
    const Instance& instance,
    const PhysicalDevice& physical_device,
    VkDevice device,
    Reporter rep
) {
    VmaAllocatorCreateInfo ci {};
    ci.instance         = instance.handle();
    ci.physicalDevice   = physical_device.handle();
    ci.device           = device;
    ci.vulkanApiVersion = instance.api_version().to_vk();
    if (instance.context()) {
        ci.pAllocationCallbacks = instance.context()->vk_allocator();
    }

#ifdef __ANDROID__
    VmaVulkanFunctions funcs {};
    funcs.vkGetInstanceProcAddr = &vkGetInstanceProcAddr;
    funcs.vkGetDeviceProcAddr   = &vkGetDeviceProcAddr;
    ci.pVulkanFunctions = &funcs;
#endif

    VmaAllocator allocator = VK_NULL_HANDLE;
    const VkResult res = vmaCreateAllocator(&ci, &allocator);
    if (res != VK_SUCCESS) {
        rep.report(ErrorAve::VkCreateDevice,
            "vmaCreateAllocator failed (VkResult={})", static_cast<i32>(res));
        return nullptr;
    }
    return allocator;
}

void destroy_vma_allocator(VmaAllocatorHandle allocator) noexcept {
    if (allocator) {
        vmaDestroyAllocator(allocator);
    }
}

} // namespace ave0::internal
