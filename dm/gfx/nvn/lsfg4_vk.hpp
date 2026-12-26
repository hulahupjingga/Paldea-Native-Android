#pragma once

// LSFG 4.0 compute backend embedded in Paldea's existing Vulkan device and command queue.
// No Vulkan instance/device/session is created here.
#include "lsfg4_graph.hpp"
#include <vulkan/vulkan_core.h>
#include <cstddef>
#include <cstdint>

struct LSFG4VkApi {
    PFN_vkGetPhysicalDeviceMemoryProperties getMemoryProperties;
    PFN_vkGetPhysicalDeviceProperties getProperties;
    PFN_vkGetPhysicalDeviceFormatProperties getFormatProperties;
    PFN_vkCreateImage createImage;
    PFN_vkDestroyImage destroyImage;
    PFN_vkGetImageMemoryRequirements getImageMemoryRequirements;
    PFN_vkAllocateMemory allocateMemory;
    PFN_vkFreeMemory freeMemory;
    PFN_vkBindImageMemory bindImageMemory;
    PFN_vkCreateImageView createImageView;
    PFN_vkDestroyImageView destroyImageView;
    PFN_vkCreateSampler createSampler;
    PFN_vkDestroySampler destroySampler;
    PFN_vkCreateBuffer createBuffer;
    PFN_vkDestroyBuffer destroyBuffer;
    PFN_vkGetBufferMemoryRequirements getBufferMemoryRequirements;
    PFN_vkBindBufferMemory bindBufferMemory;
    PFN_vkMapMemory mapMemory;
    PFN_vkUnmapMemory unmapMemory;
    PFN_vkCreateDescriptorSetLayout createDescriptorSetLayout;
    PFN_vkDestroyDescriptorSetLayout destroyDescriptorSetLayout;
    PFN_vkCreatePipelineLayout createPipelineLayout;
    PFN_vkDestroyPipelineLayout destroyPipelineLayout;
    PFN_vkCreateShaderModule createShaderModule;
    PFN_vkDestroyShaderModule destroyShaderModule;
    PFN_vkCreateComputePipelines createComputePipelines;
    PFN_vkDestroyPipeline destroyPipeline;
    PFN_vkCreateDescriptorPool createDescriptorPool;
    PFN_vkDestroyDescriptorPool destroyDescriptorPool;
    PFN_vkAllocateDescriptorSets allocateDescriptorSets;
    PFN_vkUpdateDescriptorSets updateDescriptorSets;
    PFN_vkCmdPipelineBarrier cmdPipelineBarrier;
    PFN_vkCmdCopyImage cmdCopyImage;
    PFN_vkCmdClearColorImage cmdClearColorImage;
    PFN_vkCmdBindPipeline cmdBindPipeline;
    PFN_vkCmdBindDescriptorSets cmdBindDescriptorSets;
    PFN_vkCmdDispatch cmdDispatch;
};

struct LSFG4VkContext;
LSFG4VkContext* lsfg4_vk_create(const LSFG4VkApi* api, VkDevice device,
    VkPhysicalDevice physicalDevice, VkFormat frameFormat, uint32_t width,
    uint32_t height, float flowScale, const char* shaderDirectory,
    char* error, size_t errorSize);
void lsfg4_vk_destroy(LSFG4VkContext* context);
void lsfg4_vk_ingest(LSFG4VkContext* context, VkCommandBuffer commandBuffer,
    VkImage source, uint32_t historySlot);
VkImage lsfg4_vk_generate(LSFG4VkContext* context, VkCommandBuffer commandBuffer,
    uint32_t historySlot, uint32_t count, uint32_t generation);
VkImageView lsfg4_vk_generate_view(LSFG4VkContext* context,
    uint32_t count, uint32_t generation);
