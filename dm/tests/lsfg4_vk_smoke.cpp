#include "../gfx/nvn/lsfg4_vk.h"
#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed: " + std::to_string(result));
}
uint32_t findMemoryType(VkPhysicalDevice physical, uint32_t bits, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties p{}; vkGetPhysicalDeviceMemoryProperties(physical, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & flags) == flags) return i;
    throw std::runtime_error("no compatible memory type for source image");
}
LSFG4VkApi makeApi() {
    LSFG4VkApi a{};
    a.getMemoryProperties = vkGetPhysicalDeviceMemoryProperties;
    a.getProperties = vkGetPhysicalDeviceProperties;
    a.getFormatProperties = vkGetPhysicalDeviceFormatProperties;
    a.createImage = vkCreateImage; a.destroyImage = vkDestroyImage;
    a.getImageMemoryRequirements = vkGetImageMemoryRequirements;
    a.allocateMemory = vkAllocateMemory; a.freeMemory = vkFreeMemory;
    a.bindImageMemory = vkBindImageMemory; a.createImageView = vkCreateImageView;
    a.destroyImageView = vkDestroyImageView; a.createSampler = vkCreateSampler;
    a.destroySampler = vkDestroySampler; a.createBuffer = vkCreateBuffer;
    a.destroyBuffer = vkDestroyBuffer; a.getBufferMemoryRequirements = vkGetBufferMemoryRequirements;
    a.bindBufferMemory = vkBindBufferMemory; a.mapMemory = vkMapMemory; a.unmapMemory = vkUnmapMemory;
    a.createDescriptorSetLayout = vkCreateDescriptorSetLayout;
    a.destroyDescriptorSetLayout = vkDestroyDescriptorSetLayout;
    a.createPipelineLayout = vkCreatePipelineLayout; a.destroyPipelineLayout = vkDestroyPipelineLayout;
    a.createShaderModule = vkCreateShaderModule; a.destroyShaderModule = vkDestroyShaderModule;
    a.createComputePipelines = vkCreateComputePipelines; a.destroyPipeline = vkDestroyPipeline;
    a.createDescriptorPool = vkCreateDescriptorPool; a.destroyDescriptorPool = vkDestroyDescriptorPool;
    a.allocateDescriptorSets = vkAllocateDescriptorSets; a.updateDescriptorSets = vkUpdateDescriptorSets;
    a.cmdPipelineBarrier = vkCmdPipelineBarrier; a.cmdCopyImage = vkCmdCopyImage;
    a.cmdClearColorImage = vkCmdClearColorImage; a.cmdBindPipeline = vkCmdBindPipeline;
    a.cmdBindDescriptorSets = vkCmdBindDescriptorSets; a.cmdDispatch = vkCmdDispatch;
    return a;
}
}

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: lsfg4-vk-smoke <shader-directory>\n"); return 2; }
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkImage source = VK_NULL_HANDLE;
    VkDeviceMemory sourceMemory = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    LSFG4VkContext* context = nullptr;
    try {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "Paldea LSFG4 Vulkan smoke test";
        app.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
        check(vkCreateInstance(&ici, nullptr, &instance), "vkCreateInstance");
        uint32_t physicalCount = 0;
        check(vkEnumeratePhysicalDevices(instance, &physicalCount, nullptr), "vkEnumeratePhysicalDevices");
        if (!physicalCount) throw std::runtime_error("no Vulkan physical device");
        std::vector<VkPhysicalDevice> physicals(physicalCount);
        check(vkEnumeratePhysicalDevices(instance, &physicalCount, physicals.data()), "vkEnumeratePhysicalDevices");
        VkPhysicalDevice physical = physicals.front();
        uint32_t queueCount = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical, &queueCount, nullptr);
        std::vector<VkQueueFamilyProperties> queues(queueCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &queueCount, queues.data());
        uint32_t family = UINT32_MAX;
        for (uint32_t i = 0; i < queueCount; ++i)
            if (queues[i].queueCount && (queues[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) { family = i; break; }
        if (family == UINT32_MAX) throw std::runtime_error("no Vulkan compute queue");
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = family; qci.queueCount = 1; qci.pQueuePriorities = &priority;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
        check(vkCreateDevice(physical, &dci, nullptr, &device), "vkCreateDevice");
        VkQueue queue{}; vkGetDeviceQueue(device, family, 0, &queue);

        constexpr uint32_t width = 640, height = 360;
        VkImageCreateInfo sci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        sci.imageType = VK_IMAGE_TYPE_2D; sci.format = VK_FORMAT_R8G8B8A8_UNORM;
        sci.extent = {width, height, 1}; sci.mipLevels = 1; sci.arrayLayers = 1;
        sci.samples = VK_SAMPLE_COUNT_1_BIT; sci.tiling = VK_IMAGE_TILING_OPTIMAL;
        sci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT; sci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateImage(device, &sci, nullptr, &source), "vkCreateImage(source)");
        VkMemoryRequirements req{}; vkGetImageMemoryRequirements(device, source, &req);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = findMemoryType(physical, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device, &mai, nullptr, &sourceMemory), "vkAllocateMemory(source)");
        check(vkBindImageMemory(device, source, sourceMemory, 0), "vkBindImageMemory(source)");

        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.queueFamilyIndex = family; pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        check(vkCreateCommandPool(device, &pci, nullptr, &pool), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1;
        VkCommandBuffer cb{}; check(vkAllocateCommandBuffers(device, &cai, &cb), "vkAllocateCommandBuffers");

        LSFG4VkApi api = makeApi();
        char error[256]{};
        context = lsfg4_vk_create(&api, device, physical, VK_FORMAT_R8G8B8A8_UNORM,
            width, height, 0.5f, argv[1], error, sizeof(error));
        if (!context) throw std::runtime_error(error[0] ? error : "LSFG4 context creation failed");

        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cb, &bi), "vkBeginCommandBuffer");
        VkImageMemoryBarrier srcBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        srcBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        srcBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; srcBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        srcBarrier.srcQueueFamilyIndex = srcBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        srcBarrier.image = source;
        srcBarrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &srcBarrier);

        lsfg4_vk_ingest(context, cb, source, 0, 0, 0);
        lsfg4_vk_ingest(context, cb, source, 0, 0, 1);
        for (uint32_t gen = 0; gen < 3; ++gen) {
            if (!lsfg4_vk_generate(context, cb, 1, 3, gen)
                || !lsfg4_vk_generate_view(context, 3, gen))
                throw std::runtime_error("LSFG4 generation output was not created");
        }
        lsfg4_vk_ingest(context, cb, source, 0, 0, 0);
        for (uint32_t gen = 0; gen < 2; ++gen)
            if (!lsfg4_vk_generate(context, cb, 0, 2, gen))
                throw std::runtime_error("LSFG4 reused output was not created");
        check(vkEndCommandBuffer(cb), "vkEndCommandBuffer");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1; submit.pCommandBuffers = &cb;
        check(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit");
        check(vkQueueWaitIdle(queue), "vkQueueWaitIdle");

        lsfg4_vk_destroy(context); context = nullptr;
        vkDestroyCommandPool(device, pool, nullptr); pool = VK_NULL_HANDLE;
        vkDestroyImage(device, source, nullptr); source = VK_NULL_HANDLE;
        vkFreeMemory(device, sourceMemory, nullptr); sourceMemory = VK_NULL_HANDLE;
        vkDestroyDevice(device, nullptr); device = VK_NULL_HANDLE;
        vkDestroyInstance(instance, nullptr); instance = VK_NULL_HANDLE;
        std::puts("LSFG4 Vulkan executor smoke test passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "LSFG4 Vulkan executor smoke test failed: %s\n", e.what());
        if (context && device) lsfg4_vk_destroy(context);
        if (device && pool) vkDestroyCommandPool(device, pool, nullptr);
        if (device && source) vkDestroyImage(device, source, nullptr);
        if (device && sourceMemory) vkFreeMemory(device, sourceMemory, nullptr);
        if (device) vkDestroyDevice(device, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        return 1;
    }
}
