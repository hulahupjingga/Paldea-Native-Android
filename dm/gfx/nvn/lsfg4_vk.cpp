#include "lsfg4_vk.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace LSFG_4_0;
struct Image {
    VkImage image{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    VkDeviceMemory memory{VK_NULL_HANDLE};
    uint32_t width{}, height{};
};
struct Constants {
    int32_t inputOffset[2]{};
    uint32_t advancedColorKind{};
    uint32_t hdr{};
    float inverseFlowScale{};
    float timestamp{};
    uint32_t padding[2]{};
};
static_assert(sizeof(Constants) == 32);

VkFormat imageFormat(ImageFormat f) {
    switch (f) {
        case ImageFormat::Rgba8: return VK_FORMAT_R8G8B8A8_UNORM;
        case ImageFormat::R8: return VK_FORMAT_R8_UNORM;
        case ImageFormat::R16f: return VK_FORMAT_R16_SFLOAT;
        case ImageFormat::Rg16f: return VK_FORMAT_R16G16_SFLOAT;
        case ImageFormat::Rgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
    }
    throw std::runtime_error("LSFG4: unknown image format");
}
uint32_t memoryType(const LSFG4VkApi& a, VkPhysicalDevice pd,
                    uint32_t bits, VkMemoryPropertyFlags required) {
    VkPhysicalDeviceMemoryProperties p{};
    a.getMemoryProperties(pd, &p);
    for (uint32_t i = 0; i < p.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & required) == required)
            return i;
    throw std::runtime_error("LSFG4: no compatible Vulkan memory type");
}
void checkFormat(const LSFG4VkApi& a, VkPhysicalDevice pd, VkFormat format) {
    VkFormatProperties p{};
    a.getFormatProperties(pd, format, &p);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
        | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT
        | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((p.optimalTilingFeatures & need) != need)
        throw std::runtime_error("LSFG4: required sampled/storage/linear format support is missing for format "
            + std::to_string(static_cast<int>(format)));
}
void checkFrameFormat(const LSFG4VkApi& a, VkPhysicalDevice pd, VkFormat format) {
    VkFormatProperties p{};
    a.getFormatProperties(pd, format, &p);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
        | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((p.optimalTilingFeatures & need) != need)
        throw std::runtime_error("LSFG4: the game frame format cannot be sampled with linear filtering");
}
void makeImage(const LSFG4VkApi& a, VkDevice dev, VkPhysicalDevice pd,
               Image& out, uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage) {
    out.width = w; out.height = h;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = format;
    ci.extent = {w, h, 1}; ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (a.createImage(dev, &ci, nullptr, &out.image) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: vkCreateImage failed");
    VkMemoryRequirements req{}; a.getImageMemoryRequirements(dev, out.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memoryType(a, pd, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (a.allocateMemory(dev, &ai, nullptr, &out.memory) != VK_SUCCESS
        || a.bindImageMemory(dev, out.image, out.memory, 0) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: image memory allocation failed");
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (a.createImageView(dev, &vi, nullptr, &out.view) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: vkCreateImageView failed");
}
void destroyImage(const LSFG4VkApi& a, VkDevice dev, Image& im) {
    if (im.view) a.destroyImageView(dev, im.view, nullptr);
    if (im.image) a.destroyImage(dev, im.image, nullptr);
    if (im.memory) a.freeMemory(dev, im.memory, nullptr);
    im = {};
}
struct Step { Pass pass; VkDescriptorSet set{VK_NULL_HANDLE}; uint32_t dynamicOffset{}; };
}

struct LSFG4VkContext {
    const LSFG4VkApi* api{};
    VkDevice device{};
    VkPhysicalDevice physical{};
    VkFormat frameFormat{};
    uint32_t width{}, height{};
    float flowScale{};
    Graph graph;
    std::vector<Image> images;
    std::array<Image, 2> frames;
    std::array<std::array<Image, 3>, 3> outputs;
    Image dummy;
    std::array<Image, 16> dummyOutputs;
    VkSampler borderSampler{VK_NULL_HANDLE}, edgeSampler{VK_NULL_HANDLE};
    VkDescriptorPool descriptorPool{VK_NULL_HANDLE};
    std::array<VkDescriptorSetLayout, kShaderCount> setLayouts{};
    std::array<VkPipelineLayout, kShaderCount> pipelineLayouts{};
    std::array<VkPipeline, kShaderCount> pipelines{};
    VkBuffer constantsBuffer{VK_NULL_HANDLE};
    VkDeviceMemory constantsMemory{VK_NULL_HANDLE};
    uint8_t* constantsMap{};
    uint32_t constantStride{};
    std::array<std::vector<Step>, 2> analysis;
    std::array<std::array<std::array<Step, 3>, 3>, 2> generation;
    bool initialized{false};
};

namespace {
VkImageView inputView(LSFG4VkContext& c, ImageRef ref, uint32_t slot) {
    if (ref == kNone) return c.dummy.view;
    if (ref == kFrame) return c.frames.at(slot).view;
    return c.images.at(static_cast<size_t>(ref)).view;
}
VkImageView outputView(LSFG4VkContext& c, ImageRef ref, uint32_t slot,
                       uint32_t count, uint32_t gen, uint32_t outputSlot) {
    (void)slot;
    if (ref == kNone) return c.dummyOutputs.at(outputSlot).view;
    if (ref == kOutput) return c.outputs.at(count - 1).at(gen).view;
    return c.images.at(static_cast<size_t>(ref)).view;
}
void barrier(LSFG4VkContext& c, VkCommandBuffer cb, VkPipelineStageFlags src,
             VkPipelineStageFlags dst, VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = srcAccess; mb.dstAccessMask = dstAccess;
    c.api->cmdPipelineBarrier(cb, src, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
}
void dispatch(LSFG4VkContext& c, VkCommandBuffer cb, const Step& step) {
    barrier(c, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    const uint32_t ix = step.pass.shader - kFirstShader;
    c.api->cmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipelines.at(ix));
    const uint32_t count = shaderLayout(step.pass.shader).constants ? 1u : 0u;
    c.api->cmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE,
        c.pipelineLayouts.at(ix), 0, 1, &step.set, count, count ? &step.dynamicOffset : nullptr);
    c.api->cmdDispatch(cb, step.pass.groupsX, step.pass.groupsY, 1);
}
VkDescriptorSet makeSet(LSFG4VkContext& c, const Pass& pass, uint32_t slot,
                        uint32_t count, uint32_t gen) {
    const auto& layout = shaderLayout(pass.shader);
    const uint32_t ix = pass.shader - kFirstShader;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = c.descriptorPool; ai.descriptorSetCount = 1;
    ai.pSetLayouts = &c.setLayouts.at(ix);
    VkDescriptorSet set{};
    if (c.api->allocateDescriptorSets(c.device, &ai, &set) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: descriptor set allocation failed");
    std::array<VkWriteDescriptorSet, 20> writes{};
    std::array<VkDescriptorImageInfo, 16> imageInfos{};
    VkDescriptorBufferInfo bufferInfo{c.constantsBuffer, 0, sizeof(Constants)};
    uint32_t binding = 0, writeCount = 0, imageCount = 0;
    auto writeImage = [&](VkDescriptorType type, VkDescriptorImageInfo info) {
        imageInfos[imageCount] = info;
        writes[writeCount] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[writeCount].dstSet = set; writes[writeCount].dstBinding = binding++;
        writes[writeCount].descriptorCount = 1; writes[writeCount].descriptorType = type;
        writes[writeCount].pImageInfo = &imageInfos[imageCount]; ++imageCount; ++writeCount;
    };
    if (layout.constants) {
        writes[writeCount] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[writeCount].dstSet = set; writes[writeCount].dstBinding = binding++;
        writes[writeCount].descriptorCount = 1; writes[writeCount].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[writeCount].pBufferInfo = &bufferInfo; ++writeCount;
    }
    if (layout.borderSampler)
        writeImage(VK_DESCRIPTOR_TYPE_SAMPLER, {c.borderSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
    if (layout.edgeSampler)
        writeImage(VK_DESCRIPTOR_TYPE_SAMPLER, {c.edgeSampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
    for (ImageRef ref : pass.inputs)
        writeImage(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, {VK_NULL_HANDLE, inputView(c, ref, slot), VK_IMAGE_LAYOUT_GENERAL});
    for (size_t i = 0; i < pass.outputs.size(); ++i)
        writeImage(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, {VK_NULL_HANDLE, outputView(c, pass.outputs[i], slot, count, gen, static_cast<uint32_t>(i)), VK_IMAGE_LAYOUT_GENERAL});
    c.api->updateDescriptorSets(c.device, writeCount, writes.data(), 0, nullptr);
    return set;
}
Step makeStep(LSFG4VkContext& c, const Pass& pass, uint32_t slot,
              uint32_t count, uint32_t gen) {
    Step step; step.pass = pass;
    step.set = makeSet(c, pass, slot, count, gen);
    if (shaderLayout(pass.shader).constants) {
        const uint32_t block = pass.shader == 401 ? 0u : 1u + (count - 1u) * count / 2u + gen;
        step.dynamicOffset = block * c.constantStride;
    }
    return step;
}
void createPipelineObjects(LSFG4VkContext& c, const char* directory) {
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = VK_FILTER_LINEAR; si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK; si.maxLod = 0;
    if (c.api->createSampler(c.device, &si, nullptr, &c.borderSampler) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: border sampler creation failed");
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (c.api->createSampler(c.device, &si, nullptr, &c.edgeSampler) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: edge sampler creation failed");
    for (uint32_t id = kFirstShader; id <= kLastShader; ++id) {
        const uint32_t ix = id - kFirstShader;
        const auto& l = shaderLayout(id);
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        if (l.constants) bindings.push_back({static_cast<uint32_t>(bindings.size()),
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        if (l.borderSampler) bindings.push_back({static_cast<uint32_t>(bindings.size()),
            VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        if (l.edgeSampler) bindings.push_back({static_cast<uint32_t>(bindings.size()),
            VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        for (uint32_t i = 0; i < l.inputs; ++i) bindings.push_back({static_cast<uint32_t>(bindings.size()),
            VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        for (uint32_t i = 0; i < l.outputs; ++i) bindings.push_back({static_cast<uint32_t>(bindings.size()),
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dli.bindingCount = static_cast<uint32_t>(bindings.size()); dli.pBindings = bindings.data();
        if (c.api->createDescriptorSetLayout(c.device, &dli, nullptr, &c.setLayouts[ix]) != VK_SUCCESS)
            throw std::runtime_error("LSFG4: descriptor layout creation failed");
        VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pli.setLayoutCount = 1; pli.pSetLayouts = &c.setLayouts[ix];
        if (c.api->createPipelineLayout(c.device, &pli, nullptr, &c.pipelineLayouts[ix]) != VK_SUCCESS)
            throw std::runtime_error("LSFG4: pipeline layout creation failed");
        const std::string path = std::string(directory) + "/lsfg40/" + std::to_string(id) + ".spv";
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) throw std::runtime_error("LSFG4: missing shader " + std::to_string(id));
        const auto size = file.tellg();
        if (size < 20 || (static_cast<size_t>(size) & 3u))
            throw std::runtime_error("LSFG4: invalid shader " + std::to_string(id));
        std::vector<uint32_t> words(static_cast<size_t>(size) / 4);
        file.seekg(0); file.read(reinterpret_cast<char*>(words.data()), size);
        if (!file || words[0] != 0x07230203u)
            throw std::runtime_error("LSFG4: corrupt shader " + std::to_string(id));
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = static_cast<size_t>(size); mi.pCode = words.data();
        VkShaderModule module{};
        if (c.api->createShaderModule(c.device, &mi, nullptr, &module) != VK_SUCCESS)
            throw std::runtime_error("LSFG4: shader module creation failed");
        VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pi.layout = c.pipelineLayouts[ix];
        pi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pi.stage.module = module; pi.stage.pName = "main";
        const VkResult result = c.api->createComputePipelines(c.device, VK_NULL_HANDLE, 1, &pi, nullptr, &c.pipelines[ix]);
        c.api->destroyShaderModule(c.device, module, nullptr);
        if (result != VK_SUCCESS) throw std::runtime_error("LSFG4: compute pipeline creation failed");
    }
    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 512},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 1024},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 8192},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8192},
    };
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 2048; dpi.poolSizeCount = 4; dpi.pPoolSizes = sizes;
    if (c.api->createDescriptorPool(c.device, &dpi, nullptr, &c.descriptorPool) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: descriptor pool creation failed");
}
void createConstants(LSFG4VkContext& c) {
    VkPhysicalDeviceProperties properties{}; c.api->getProperties(c.physical, &properties);
    const VkDeviceSize alignment = std::max<VkDeviceSize>(properties.limits.minUniformBufferOffsetAlignment, 16);
    c.constantStride = static_cast<uint32_t>((sizeof(Constants) + alignment - 1) / alignment * alignment);
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = static_cast<VkDeviceSize>(7) * c.constantStride;
    bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (c.api->createBuffer(c.device, &bi, nullptr, &c.constantsBuffer) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: constants buffer creation failed");
    VkMemoryRequirements req{}; c.api->getBufferMemoryRequirements(c.device, c.constantsBuffer, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = memoryType(*c.api, c.physical, req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (c.api->allocateMemory(c.device, &ai, nullptr, &c.constantsMemory) != VK_SUCCESS
        || c.api->bindBufferMemory(c.device, c.constantsBuffer, c.constantsMemory, 0) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: constants memory allocation failed");
    void* mapped{};
    if (c.api->mapMemory(c.device, c.constantsMemory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
        throw std::runtime_error("LSFG4: constants mapping failed");
    c.constantsMap = static_cast<uint8_t*>(mapped);
    for (uint32_t block = 0; block < 7; ++block) {
        const uint32_t count = block == 0 ? 1u : block < 2 ? 1u : block < 4 ? 2u : 3u;
        const uint32_t gen = block == 0 ? 0u : block - 1u - (count - 1u) * count / 2u;
        Constants k{}; const bool hdr = c.frameFormat == VK_FORMAT_R16G16B16A16_SFLOAT;
        k.advancedColorKind = hdr ? 2u : 0u; k.hdr = hdr ? 1u : 0u;
        k.inverseFlowScale = 1.0f / c.flowScale;
        k.timestamp = block == 0 ? 0.0f : static_cast<float>(gen + 1u) / static_cast<float>(count + 1u);
        std::memcpy(c.constantsMap + static_cast<size_t>(block) * c.constantStride, &k, sizeof(k));
    }
}
void buildSteps(LSFG4VkContext& c) {
    for (uint32_t slot = 0; slot < 2; ++slot) {
        for (const Pass& pass : c.graph.slots[slot].analysis)
            c.analysis[slot].push_back(makeStep(c, pass, slot, 1, 0));
        const Pass& pass = c.graph.slots[slot].generate.front();
        for (uint32_t count = 1; count <= 3; ++count)
            for (uint32_t gen = 0; gen < count; ++gen)
                c.generation[slot][count - 1][gen] = makeStep(c, pass, slot, count, gen);
    }
}
void cleanup(LSFG4VkContext& c) {
    if (c.constantsMap) c.api->unmapMemory(c.device, c.constantsMemory);
    if (c.constantsBuffer) c.api->destroyBuffer(c.device, c.constantsBuffer, nullptr);
    if (c.constantsMemory) c.api->freeMemory(c.device, c.constantsMemory, nullptr);
    if (c.descriptorPool) c.api->destroyDescriptorPool(c.device, c.descriptorPool, nullptr);
    for (size_t i = 0; i < kShaderCount; ++i) {
        if (c.pipelines[i]) c.api->destroyPipeline(c.device, c.pipelines[i], nullptr);
        if (c.pipelineLayouts[i]) c.api->destroyPipelineLayout(c.device, c.pipelineLayouts[i], nullptr);
        if (c.setLayouts[i]) c.api->destroyDescriptorSetLayout(c.device, c.setLayouts[i], nullptr);
    }
    if (c.borderSampler) c.api->destroySampler(c.device, c.borderSampler, nullptr);
    if (c.edgeSampler) c.api->destroySampler(c.device, c.edgeSampler, nullptr);
    for (auto& im : c.images) destroyImage(*c.api, c.device, im);
    for (auto& im : c.frames) destroyImage(*c.api, c.device, im);
    for (auto& row : c.outputs) for (auto& im : row) destroyImage(*c.api, c.device, im);
    destroyImage(*c.api, c.device, c.dummy);
    for (auto& im : c.dummyOutputs) destroyImage(*c.api, c.device, im);
}
}

LSFG4VkContext* lsfg4_vk_create(const LSFG4VkApi* api, VkDevice device,
    VkPhysicalDevice physicalDevice, VkFormat frameFormat, uint32_t width,
    uint32_t height, float flowScale, const char* shaderDirectory,
    char* error, size_t errorSize) {
    LSFG4VkContext* c = nullptr;
    try {
        if (!api || !shaderDirectory || width < 64 || height < 64)
            throw std::runtime_error("LSFG4: invalid initialization arguments");
        c = new LSFG4VkContext{}; c->api = api; c->device = device; c->physical = physicalDevice;
        c->frameFormat = frameFormat; c->width = width; c->height = height; c->flowScale = flowScale;
        if (frameFormat != VK_FORMAT_R8G8B8A8_UNORM
            && frameFormat != VK_FORMAT_B8G8R8A8_UNORM
            && frameFormat != VK_FORMAT_R8G8B8A8_SRGB
            && frameFormat != VK_FORMAT_B8G8R8A8_SRGB
            && frameFormat != VK_FORMAT_R16G16B16A16_SFLOAT)
            throw std::runtime_error("LSFG4: this frame format is not supported by the SDR/HDR colour path");
        checkFormat(*api, physicalDevice, VK_FORMAT_R8G8B8A8_UNORM);
        checkFormat(*api, physicalDevice, VK_FORMAT_R8_UNORM);
        checkFormat(*api, physicalDevice, VK_FORMAT_R16_SFLOAT);
        checkFormat(*api, physicalDevice, VK_FORMAT_R16G16_SFLOAT);
        checkFormat(*api, physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT);
        checkFrameFormat(*api, physicalDevice, frameFormat);
        c->graph = buildGraph(width, height, flowScale, frameFormat == VK_FORMAT_R16G16B16A16_SFLOAT);
        createPipelineObjects(*c, shaderDirectory);
        createConstants(*c);
        const VkImageUsageFlags workUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        c->images.resize(c->graph.images.size());
        for (size_t i = 0; i < c->images.size(); ++i) {
            const auto& d = c->graph.images[i];
            makeImage(*api, device, physicalDevice, c->images[i], d.width, d.height,
                imageFormat(d.format), workUsage);
        }
        const VkImageUsageFlags frameUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        for (auto& im : c->frames) makeImage(*api, device, physicalDevice, im, width, height, frameFormat, frameUsage);
        const VkFormat outFormat = frameFormat == VK_FORMAT_R16G16B16A16_SFLOAT
            ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
        for (auto& row : c->outputs) for (auto& im : row)
            makeImage(*api, device, physicalDevice, im, width, height, outFormat,
                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        makeImage(*api, device, physicalDevice, c->dummy, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, workUsage);
        for (auto& im : c->dummyOutputs) makeImage(*api, device, physicalDevice, im, 1, 1,
            VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        buildSteps(*c);
        return c;
    } catch (const std::exception& e) {
        if (error && errorSize) std::snprintf(error, errorSize, "%s", e.what());
        if (c) { cleanup(*c); delete c; }
        return nullptr;
    }
}
void lsfg4_vk_destroy(LSFG4VkContext* c) {
    if (!c) return;
    cleanup(*c); delete c;
}
void lsfg4_vk_ingest(LSFG4VkContext* c, VkCommandBuffer cb, VkImage source, int32_t sourceX, int32_t sourceY, uint32_t slot) {
    if (!c || slot > 1) return;
    // Histories and reusable transient images are shared by both graph slots. Order the prior
    // frame's reads as well as writes before this frame reuses them.
    barrier(*c, cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    if (!c->initialized) {
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        const VkClearColorValue zero{{0, 0, 0, 0}};
        auto clear = [&](Image& im) {
            VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ib.image = im.image; ib.subresourceRange = range;
            c->api->cmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &ib);
            c->api->cmdClearColorImage(cb, im.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
        };
        for (auto& im : c->images) clear(im);
        for (auto& im : c->frames) clear(im);
        for (auto& row : c->outputs) for (auto& im : row) clear(im);
        clear(c->dummy);
        for (auto& im : c->dummyOutputs) clear(im);
        barrier(*c, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        barrier(*c, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        c->initialized = true;
    }
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.srcOffset = {sourceX, sourceY, 0};
    copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.extent = {c->width, c->height, 1};
    c->api->cmdCopyImage(cb, source, VK_IMAGE_LAYOUT_GENERAL,
        c->frames[slot].image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    barrier(*c, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    for (const Step& step : c->analysis[slot]) dispatch(*c, cb, step);
}
VkImage lsfg4_vk_generate(LSFG4VkContext* c, VkCommandBuffer cb,
    uint32_t slot, uint32_t count, uint32_t generation) {
    if (!c || slot > 1 || count < 1 || count > 3 || generation >= count) return VK_NULL_HANDLE;
    dispatch(*c, cb, c->generation[slot][count - 1][generation]);
    barrier(*c, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
    return c->outputs[count - 1][generation].image;
}
VkImageView lsfg4_vk_generate_view(LSFG4VkContext* c, uint32_t count, uint32_t generation) {
    if (!c || count < 1 || count > 3 || generation >= count) return VK_NULL_HANDLE;
    return c->outputs[count - 1][generation].view;
}
