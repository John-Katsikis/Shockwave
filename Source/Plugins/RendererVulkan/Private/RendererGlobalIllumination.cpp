// Global illumination (M2b; docs/GlobalIllumination.md): light that bounces off the scene,
// from probes on a grid through the scene's GiVolume, updated every frame.
//
// Every few frames (globalIlluminationFieldInterval) the volume's opaque geometry is drawn
// from three sides into three small 3D images at one pixel a cell (Shaders/gi_voxel.*): each
// fragment marks its cell solid, with its colour, normal and glow. Jump flooding
// (Shaders/gi_field.comp) turns the solid cells into a distance field, and probes buried in
// geometry are moved out of it, or switched off. Every frame each probe sends rays in evenly
// spread directions, turned at random, and sphere-traces them through the field
// (Shaders/gi_trace.comp): a hit takes its surface's colour times the light reaching it (every
// light, shadowed through the field, plus last frame's probes, so light bounces more than
// once), a miss the sky's. Shaders/gi_update.comp folds them into two atlases of octahedral
// tiles, irradiance and distance, keeping most of what they held so the light settles
// smoothly. mesh.glsl reads them through the bindless table (Shaders/gi.glsl).
//
// global_illumination off, or no GiVolume, and none of this exists: no images, no pipelines,
// no passes. Its images keep their own barriers, like bloom's: only these passes write them.
#include "RendererImpl.h"

#include <glm/gtc/matrix_transform.hpp>

#include <initializer_list>

namespace shockwave {

namespace {

constexpr uint32_t kGiIrradianceTexels = 6, kGiDepthTexels = 14;   // inside a tile's one-texel border
constexpr uint32_t kGiMaxRays = 128;   // gi_update.comp's shared array
constexpr VkImageLayout kGeneral = VK_IMAGE_LAYOUT_GENERAL;
constexpr VkFormat kAlbedoFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kEmissiveFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kSeedFormat = VK_FORMAT_R32_UINT;
constexpr VkFormat kFieldFormat = VK_FORMAT_R32_SFLOAT;
constexpr VkFormat kAtlasFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

// Must match the push constants in Shaders/gi_voxel.vert and gi_voxel.frag.
struct GiVoxelPushConstants {
    VkDeviceAddress drawBuffer;
    glm::uvec2 pad;
    glm::mat4 viewProjection;
    glm::vec3 origin;
    float voxelSize;
    glm::uvec3 voxels;
    uint32_t axis;
};
static_assert(sizeof(GiVoxelPushConstants) == 112, "GiVoxelPushConstants must match Shaders/gi_voxel.vert");

// Must match Shaders/gi_field.comp.
struct GiFieldPushConstants {
    VkDeviceAddress offsets;
    uint32_t mode;
    uint32_t source;
    glm::uvec3 voxels;
    int32_t stepSize;
    glm::vec3 origin;
    float voxelSize;
    glm::uvec3 probes;
    float pad0;
    glm::vec3 probeOrigin;
    float pad1;
    glm::vec3 probeSpacing;
    float pad2;
};
static_assert(sizeof(GiFieldPushConstants) == 96, "GiFieldPushConstants must match Shaders/gi_field.comp");

// Must match Shaders/gi_trace.comp (scalar layout: a mat3 is three packed vec3 columns).
struct GiTracePushConstants {
    VkDeviceAddress frame;
    VkDeviceAddress rayBuffer;
    float rotation[9];
    uint32_t rayCount;
    glm::vec3 fieldOrigin;
    float voxelSize;
    glm::uvec3 voxels;
    uint32_t finalSeeds;
    float skyIntensity;
    float maxDistance;
    uint32_t bounce;
    float pad;
};
static_assert(sizeof(GiTracePushConstants) == 104, "GiTracePushConstants must match Shaders/gi_trace.comp");

// Must match Shaders/gi_update.comp.
struct GiUpdatePushConstants {
    VkDeviceAddress rayBuffer;
    VkDeviceAddress offsets;
    float rotation[9];
    uint32_t rayCount;
    uint32_t tilesX;
    float hysteresis;
    float maxDistance;
    float pad;   // the shader's block ends before it
};
static_assert(sizeof(GiUpdatePushConstants) == 72, "GiUpdatePushConstants must match Shaders/gi_update.comp");

constexpr uint32_t kGiPushSize = 112;   // the largest of them

// Every GI image stays in the general layout: one memory barrier orders each step.
void memoryBarrier(
    VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
    VkAccessFlags2 dstAccess) {
    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

constexpr VkPipelineStageFlags2 kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr VkPipelineStageFlags2 kFragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr VkPipelineStageFlags2 kTransfer = VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT;
constexpr VkAccessFlags2 kRead = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
constexpr VkAccessFlags2 kWrite = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
constexpr VkAccessFlags2 kReadWrite = kRead | kWrite;

VkPipeline createGiCompute(VkDevice device, VkPipelineLayout layout, const std::string& shader) {
    VkShaderModule module = vk::loadShaderModule(device, shader);
    VkComputePipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName = "main";
    info.layout = layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult result = vkCreateComputePipelines(device, vk::pipelineCache(), 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    vk::check(result, "vkCreateComputePipelines");
    vk::notePipelineCreated();
    return pipeline;
}

uint64_t allocationBytes(VmaAllocator allocator, VmaAllocation allocation) {
    if (!allocation) return 0;
    VmaAllocationInfo info{};
    vmaGetAllocationInfo(allocator, allocation, &info);
    return info.size;
}

bool formatSupports(VkPhysicalDevice gpu, VkFormat format, VkFormatFeatureFlags need) {
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(gpu, format, &props);
    return (props.optimalTilingFeatures & need) == need;
}

// The orthographic view down one axis of the field, one pixel a cell across the other two.
glm::mat4 axisProjection(uint32_t axis, glm::vec3 origin, glm::vec3 extent) {
    const uint32_t u = (axis + 1) % 3, v = (axis + 2) % 3;
    glm::mat4 m(0.0f);
    m[u][0] = 2.0f / extent[u];
    m[3][0] = -2.0f * origin[u] / extent[u] - 1.0f;
    m[v][1] = 2.0f / extent[v];
    m[3][1] = -2.0f * origin[v] / extent[v] - 1.0f;
    m[3][2] = 0.5f;
    m[3][3] = 1.0f;
    return m;
}

// A random rotation (uniform enough for turning a ray pattern), from a xorshift state.
glm::mat3 randomRotation(uint32_t& state) {
    auto next = [&state] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<float>(state & 0xFFFFFFu) / 16777216.0f;
    };
    const float u1 = next(), u2 = next(), u3 = next();
    // Shoemake's uniform random quaternion.
    const float a = std::sqrt(1.0f - u1), b = std::sqrt(u1);
    const glm::quat q(
        b * std::cos(6.2831853f * u3), a * std::sin(6.2831853f * u2), a * std::cos(6.2831853f * u2),
        b * std::sin(6.2831853f * u3));
    return glm::mat3_cast(glm::normalize(q));
}

}   // namespace

void VulkanRenderer::Impl::createGlobalIllumination() {
    VkDevice device = context->device();
    for (uint32_t pair = 0; pair < 2; ++pair) {
        giSlots[pair][0] = bindlessSlots() - 34 - 2 * pair;
        giSlots[pair][1] = bindlessSlots() - 35 - 2 * pair;
    }
    static_assert(kInternalTextureSlots == 43, "GI's four slots (34-37) sit below the half-resolution particles'");

    // The field is read filtered where the GPU can, else nearest (a little blockier).
    const bool linear =
        formatSupports(context->physicalDevice(), kFieldFormat, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = samplerInfo.minFilter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vk::check(vkCreateSampler(device, &samplerInfo, nullptr, &giFieldSampler), "vkCreateSampler");

    // Set 1: 0-2 the voxels (colour, normal, glow), 3 the two seed images, 4 the field to
    // write, 5 the field to sample, 6-7 the probe atlases.
    VkDescriptorSetLayoutBinding bindings[8]{};
    for (uint32_t i = 0; i < 8; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType =
            i == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        bindings[i].descriptorCount = i == 3 ? 2 : 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[i].pImmutableSamplers = i == 5 ? &giFieldSampler : nullptr;
    }
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 8;
    layoutInfo.pBindings = bindings;
    vk::check(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &giSetLayout), "vkCreateDescriptorSetLayout");

    const VkDescriptorSetLayout sets[2] = {bindlessLayout, giSetLayout};
    VkPushConstantRange computeRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, kGiPushSize};
    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 2;
    pipelineLayoutInfo.pSetLayouts = sets;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &computeRange;
    vk::check(vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &giComputeLayout), "vkCreatePipelineLayout");
    VkPushConstantRange voxelRange{
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GiVoxelPushConstants)};
    pipelineLayoutInfo.pPushConstantRanges = &voxelRange;
    vk::check(vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &giVoxelLayout), "vkCreatePipelineLayout");
}

void VulkanRenderer::Impl::destroyGlobalIllumination() {
    VkDevice device = context->device();
    destroyGiTargets(giTargets);
    giSlotBusy[0] = giSlotBusy[1] = false;
    for (VkPipeline* p : {&giFieldPipeline, &giTracePipeline, &giUpdatePipeline, &giVoxelPipeline}) {
        if (*p) vkDestroyPipeline(device, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    vkDestroyPipelineLayout(device, giComputeLayout, nullptr);
    vkDestroyPipelineLayout(device, giVoxelLayout, nullptr);
    vkDestroyDescriptorSetLayout(device, giSetLayout, nullptr);
    vkDestroySampler(device, giFieldSampler, nullptr);
}

bool VulkanRenderer::Impl::giWanted() const {
    return lookSettings.globalIllumination != GlobalIllumination::Off && giDesc.enabled &&
           context->fragmentStoresAndAtomics();
}

vk::Image VulkanRenderer::Impl::createVolume(glm::uvec3 size, VkFormat format, VkImageUsageFlags usage) {
    vk::Image image;
    image.extent = {size.x, size.y};
    image.format = format;
    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_3D;
    imageInfo.format = format;
    imageInfo.extent = {size.x, size.y, size.z};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;
    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    vk::check(
        vmaCreateImage(context->allocator(), &imageInfo, &allocInfo, &image.image, &image.allocation, nullptr),
        "vmaCreateImage");
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = image.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_3D;
    viewInfo.format = format;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk::check(vkCreateImageView(context->device(), &viewInfo, nullptr, &image.view), "vkCreateImageView");
    return image;
}

void VulkanRenderer::Impl::destroyGiTargets(GiTargets& targets) {
    VmaAllocator allocator = context->allocator();
    if (targets.pool) vkDestroyDescriptorPool(context->device(), targets.pool, nullptr);
    for (vk::Image* image :
         {&targets.albedo, &targets.normal, &targets.emissive, &targets.seeds[0], &targets.seeds[1], &targets.field,
          &targets.irradiance, &targets.depth})
        destroyImage(*image);
    for (vk::Buffer* buffer : {&targets.offsets, &targets.rays})
        if (buffer->buffer) vmaDestroyBuffer(allocator, buffer->buffer, buffer->allocation);
    targets = {};
}

void VulkanRenderer::Impl::updateGiTargets() {
    VkDevice device = context->device();
    const bool want = giWanted();
    const GiGrid grid = want ? giGrid(giDesc) : GiGrid{};
    const glm::vec3 center = giDesc.center, half = giDesc.halfExtents;
    const glm::vec3 probeOrigin = center - half;
    // Made again when the volume moves or its grid changes; intensity and the like don't.
    const bool same = giTargets.valid() && giTargets.grid.probes == grid.probes &&
                      giTargets.grid.voxels == grid.voxels && giTargets.grid.voxelSize == grid.voxelSize &&
                      giTargets.probeOrigin == probeOrigin && giTargets.grid.probeSpacing == grid.probeSpacing;
    if (giTargets.valid() && (!want || !same)) {
        const uint32_t pair = giTargets.pair;
        giSlotBusy[pair] = true;
        retire([this, old = giTargets, pair]() mutable {
            destroyGiTargets(old);
            giSlotBusy[pair] = false;
        });
        giTargets = {};
    }
    if (!want || giTargets.valid()) return;
    int pair = -1;
    for (int i = 0; i < 2 && pair < 0; ++i)
        if (!giSlotBusy[i]) pair = i;
    if (pair < 0) return;   // both in flight: next frame

    const VkPhysicalDevice gpu = context->physicalDevice();
    const VkFormatFeatureFlags storage = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    if (!formatSupports(gpu, kAlbedoFormat, storage) || !formatSupports(gpu, kEmissiveFormat, storage) ||
        !formatSupports(gpu, kSeedFormat, storage) ||
        !formatSupports(gpu, kFieldFormat, storage | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
        !formatSupports(gpu, kAtlasFormat, storage | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
        return;

    GiTargets t;
    t.grid = grid;
    t.pair = static_cast<uint32_t>(pair);
    t.probeOrigin = probeOrigin;
    t.fieldOrigin = center - glm::vec3(grid.voxels) * grid.voxelSize * 0.5f;
    t.probes = grid.probes.x * grid.probes.y * grid.probes.z;
    t.tilesX = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(t.probes))));
    const uint32_t rows = (t.probes + t.tilesX - 1) / t.tilesX;
    t.rayCapacity = kGiMaxRays;

    const VkImageUsageFlags volumeUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    t.albedo = createVolume(grid.voxels, kAlbedoFormat, volumeUsage);
    t.normal = createVolume(grid.voxels, kAlbedoFormat, volumeUsage);
    t.emissive = createVolume(grid.voxels, kEmissiveFormat, volumeUsage);
    for (vk::Image& seeds : t.seeds) seeds = createVolume(grid.voxels, kSeedFormat, VK_IMAGE_USAGE_STORAGE_BIT);
    t.field = createVolume(grid.voxels, kFieldFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    const VkImageUsageFlags atlasUsage =
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    t.irradiance = createImage(
        {t.tilesX * (kGiIrradianceTexels + 2), rows * (kGiIrradianceTexels + 2)}, kAtlasFormat, atlasUsage,
        VK_IMAGE_ASPECT_COLOR_BIT, 1, false);
    t.depth = createImage(
        {t.tilesX * (kGiDepthTexels + 2), rows * (kGiDepthTexels + 2)}, kAtlasFormat, atlasUsage,
        VK_IMAGE_ASPECT_COLOR_BIT, 1, false);
    const VkBufferUsageFlags bufferUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                           VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    t.offsets = createBuffer(static_cast<VkDeviceSize>(t.probes) * 16, bufferUsage, 0);
    t.rays = createBuffer(static_cast<VkDeviceSize>(t.probes) * t.rayCapacity * 8, bufferUsage, 0);
    t.offsetsAddress = bufferAddress(t.offsets.buffer);
    t.raysAddress = bufferAddress(t.rays.buffer);

    const VkDescriptorPoolSize sizes[2] = {
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = sizes;
    vk::check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &t.pool), "vkCreateDescriptorPool");
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = t.pool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &giSetLayout;
    vk::check(vkAllocateDescriptorSets(device, &allocInfo, &t.set), "vkAllocateDescriptorSets");
    const VkDescriptorImageInfo images[9] = {
        {VK_NULL_HANDLE, t.albedo.view, kGeneral},   {VK_NULL_HANDLE, t.normal.view, kGeneral},
        {VK_NULL_HANDLE, t.emissive.view, kGeneral}, {VK_NULL_HANDLE, t.seeds[0].view, kGeneral},
        {VK_NULL_HANDLE, t.seeds[1].view, kGeneral}, {VK_NULL_HANDLE, t.field.view, kGeneral},
        {VK_NULL_HANDLE, t.field.view, kGeneral},    {VK_NULL_HANDLE, t.irradiance.view, kGeneral},
        {VK_NULL_HANDLE, t.depth.view, kGeneral},
    };
    VkWriteDescriptorSet writes[8]{};
    const uint32_t firstImage[8] = {0, 1, 2, 3, 5, 6, 7, 8};
    for (uint32_t i = 0; i < 8; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = t.set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = i == 3 ? 2 : 1;
        writes[i].descriptorType =
            i == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[i].pImageInfo = &images[firstImage[i]];
    }
    vkUpdateDescriptorSets(device, 8, writes, 0, nullptr);
    {
        std::lock_guard lock(descriptorMutex);
        const VkDescriptorImageInfo atlasInfo[2] = {
            {VK_NULL_HANDLE, t.irradiance.view, kGeneral}, {VK_NULL_HANDLE, t.depth.view, kGeneral}};
        VkWriteDescriptorSet atlasWrites[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            atlasWrites[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            atlasWrites[i].dstSet = bindlessSet;
            atlasWrites[i].dstBinding = 0;
            atlasWrites[i].dstArrayElement = giSlots[pair][i];
            atlasWrites[i].descriptorCount = 1;
            atlasWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            atlasWrites[i].pImageInfo = &atlasInfo[i];
        }
        vkUpdateDescriptorSets(device, 2, atlasWrites, 0, nullptr);
    }
    // Every image into the general layout for good; the atlases start dark.
    immediateSubmit([&t](VkCommandBuffer cmd) {
        std::vector<VkImageMemoryBarrier2> barriers;
        for (const vk::Image* image :
             {&t.albedo, &t.normal, &t.emissive, &t.seeds[0], &t.seeds[1], &t.field, &t.irradiance, &t.depth}) {
            VkImageMemoryBarrier2 b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            b.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
            b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = kGeneral;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image->image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            barriers.push_back(b);
        }
        VkDependencyInfo dependency{};
        dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dependency.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dependency.pImageMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(cmd, &dependency);
        const VkClearColorValue zero{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, t.irradiance.image, kGeneral, &zero, 1, &range);
        vkCmdClearColorImage(cmd, t.depth.image, kGeneral, &zero, 1, &range);
        vkCmdFillBuffer(cmd, t.offsets.buffer, 0, VK_WHOLE_SIZE, 0);
        memoryBarrier(
            cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    });
    VmaAllocator allocator = context->allocator();
    for (const vk::Image* image :
         {&t.albedo, &t.normal, &t.emissive, &t.seeds[0], &t.seeds[1], &t.field, &t.irradiance, &t.depth})
        t.bytes += allocationBytes(allocator, image->allocation);
    t.bytes += allocationBytes(allocator, t.offsets.allocation) + allocationBytes(allocator, t.rays.allocation);
    giTargets = t;
    giFramesSinceField = 0;
}

void VulkanRenderer::Impl::prepareGlobalIllumination(FrameData& header) {
    LookStats& stats = lastLookStats;
    stats.globalIllumination = false;
    stats.giReason = "";
    stats.giProbes = stats.giRays = 0;
    stats.giVoxels = glm::uvec3(0);
    stats.giBytes = giTargets.bytes;
    stats.giFieldBuilds = giTargets.fieldBuilds;
    giThisFrame = giFieldThisFrame = false;
    giDraws.clear();
    header.giMode = 0;
    const GlobalIllumination quality = lookSettings.globalIllumination;
    if (quality == GlobalIllumination::Off) return;
    if (!giDesc.enabled) {
        stats.giReason = "no enabled GiVolume in the scene";
        return;
    }
    if (!context->fragmentStoresAndAtomics()) {
        stats.giReason = "the GPU can't write images from fragment shaders (fragmentStoresAndAtomics)";
        return;
    }
    // The scene names its GiVolume after the frame began: made now, before this frame's
    // commands are recorded, so the first frame already has bounced light.
    if (!giTargets.valid()) updateGiTargets();
    if (!giTargets.valid()) {
        stats.giReason = "pending: its images are made at the next frame";
        return;
    }
    VkDevice device = context->device();
    if (!giVoxelPipeline) {
        vk::GraphicsPipelineDesc desc;
        desc.vertexShader = shaderPath("gi_voxel.vert");
        desc.fragmentShader = shaderPath("gi_voxel.frag");
        desc.layout = giVoxelLayout;
        desc.cullMode = VK_CULL_MODE_NONE;
        giVoxelPipeline = vk::createGraphicsPipeline(device, desc);
    }
    if (!giFieldPipeline) giFieldPipeline = createGiCompute(device, giComputeLayout, shaderPath("gi_field.comp"));
    if (!giTracePipeline) giTracePipeline = createGiCompute(device, giComputeLayout, shaderPath("gi_trace.comp"));
    if (!giUpdatePipeline) giUpdatePipeline = createGiCompute(device, giComputeLayout, shaderPath("gi_update.comp"));

    const GiTargets& t = giTargets;
    giThisFrame = true;
    const uint32_t interval = std::max(globalIlluminationFieldInterval(quality), 1u);
    giFieldThisFrame = t.fieldBuilds == 0 || ++giFramesSinceField >= interval;
    if (giFieldThisFrame) {
        giFramesSinceField = 0;
        // The opaque draws that reach into the field: everything that blocks or bounces light.
        const glm::vec3 lo = t.fieldOrigin, hi = t.fieldOrigin + glm::vec3(t.grid.voxels) * t.grid.voxelSize;
        for (uint32_t i = 0; i < gatheredDraws.size(); ++i) {
            const DrawCommand& draw = gatheredDraws[i];
            if (draw.blend || !draw.castShadows) continue;
            const glm::vec3 c(draw.bounds);
            const glm::vec3 nearest = glm::clamp(c, lo, hi);
            const glm::vec3 d = c - nearest;
            if (glm::dot(d, d) <= draw.bounds.w * draw.bounds.w) giDraws.push_back(i);
        }
    }
    giRaysThisFrame = std::min(globalIlluminationRays(quality), t.rayCapacity);
    giRotation = randomRotation(giRandom);

    header.giMode = 1;
    header.giProbes = t.grid.probes;
    header.giOrigin = t.probeOrigin;
    header.giIntensity = std::isfinite(giDesc.intensity) ? std::clamp(giDesc.intensity, 0.0f, 16.0f) : 1.0f;
    header.giSpacing = t.grid.probeSpacing;
    header.giIrradiance = giSlots[t.pair][0];
    header.giDepth = giSlots[t.pair][1];
    header.giTilesX = t.tilesX;
    header.giNormalBias = 0.2f;
    header.giViewBias = 0.1f;
    header.giOffsets = glm::uvec2(
        static_cast<uint32_t>(t.offsetsAddress & 0xFFFFFFFFu), static_cast<uint32_t>(t.offsetsAddress >> 32));

    stats.globalIllumination = true;
    stats.giProbes = t.probes;
    stats.giRays = giRaysThisFrame;
    stats.giVoxels = t.grid.voxels;
}

void VulkanRenderer::Impl::recordGiField(VkCommandBuffer cmd, Frame& f) {
    GiTargets& t = giTargets;
    const glm::uvec3 voxels = t.grid.voxels;
    const glm::vec3 extent = glm::vec3(voxels) * t.grid.voxelSize;
    // Last rebuild's readers (rays, probes) are done before the voxels are cleared.
    memoryBarrier(cmd, kCompute | kFragment, kRead, kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkClearColorValue empty{};
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    for (const vk::Image* image : {&t.albedo, &t.normal, &t.emissive})
        vkCmdClearColorImage(cmd, image->image, kGeneral, &empty, 1, &range);
    memoryBarrier(cmd, kTransfer, VK_ACCESS_2_TRANSFER_WRITE_BIT, kFragment, kWrite);

    // ---- Voxels: the draws seen down each axis ----
    DrawStats scratch;   // kept out of the frame's draw counts
    const VkDescriptorSet sets[2] = {bindlessSet, t.set};
    for (uint32_t axis = 0; axis < 3 && !giDraws.empty(); ++axis) {
        const uint32_t u = (axis + 1) % 3, v = (axis + 2) % 3;
        const VkExtent2D size{voxels[u], voxels[v]};
        VkRenderingInfo rendering{};
        rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        rendering.renderArea = {{0, 0}, size};
        rendering.layerCount = 1;
        vkCmdBeginRendering(cmd, &rendering);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, giVoxelPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, giVoxelLayout, 0, 2, sets, 0, nullptr);
        const VkViewport viewport{0.0f, 0.0f, float(size.width), float(size.height), 0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, size};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        GiVoxelPushConstants push{};
        push.drawBuffer = f.drawAddress;
        push.viewProjection = axisProjection(axis, t.fieldOrigin, extent);
        push.origin = t.fieldOrigin;
        push.voxelSize = t.grid.voxelSize;
        push.voxels = voxels;
        push.axis = axis;
        vkCmdPushConstants(
            cmd, giVoxelLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
        {
            DrawBatcher batch(cmd, instancingActive(), scratch, giVoxelPipeline);
            for (uint32_t i : giDraws) batch.add(giVoxelPipeline, gatheredDraws[i]);
        }
        vkCmdEndRendering(cmd);
    }
    memoryBarrier(cmd, kFragment, kWrite, kCompute, kReadWrite);

    // ---- Distance field by jump flooding ----
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giFieldPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giComputeLayout, 0, 2, sets, 0, nullptr);
    GiFieldPushConstants push{};
    push.offsets = t.offsetsAddress;
    push.voxels = voxels;
    push.origin = t.fieldOrigin;
    push.voxelSize = t.grid.voxelSize;
    push.probes = t.grid.probes;
    push.probeOrigin = t.probeOrigin;
    push.probeSpacing = t.grid.probeSpacing;
    auto dispatch = [&](uint32_t mode, uint32_t source, int32_t step) {
        push.mode = mode;
        push.source = source;
        push.stepSize = step;
        vkCmdPushConstants(cmd, giComputeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        if (mode == 3)
            vkCmdDispatch(cmd, (t.probes + 63) / 64, 1, 1);
        else
            vkCmdDispatch(cmd, (voxels.x + 3) / 4, (voxels.y + 3) / 4, (voxels.z + 3) / 4);
        memoryBarrier(cmd, kCompute, kWrite, kCompute, kReadWrite);
    };
    dispatch(0, 0, 0);
    const uint32_t largest = std::max(voxels.x, std::max(voxels.y, voxels.z));
    uint32_t step = 1;
    while (step * 2 < largest) step *= 2;
    uint32_t source = 0;
    for (; step >= 1; step /= 2) {
        dispatch(1, source, static_cast<int32_t>(step));
        source = 1 - source;
    }
    dispatch(1, source, 1);   // one more step of one ("JFA+1") mends most of the misses
    source = 1 - source;
    dispatch(2, source, 0);
    dispatch(3, source, 0);
    t.finalSeeds = source;
    ++t.fieldBuilds;
}

void VulkanRenderer::Impl::recordGiProbes(VkCommandBuffer cmd, Frame& f) {
    GiTargets& t = giTargets;
    const VkDescriptorSet sets[2] = {bindlessSet, t.set};
    float rotation[9];
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) rotation[c * 3 + r] = giRotation[c][r];
    const glm::vec3 fieldExtent = glm::vec3(t.grid.voxels) * t.grid.voxelSize;
    // Last frame's surfaces and rays are done with the atlases and the ray buffer.
    memoryBarrier(cmd, kFragment | kCompute, kReadWrite, kCompute, kReadWrite);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giTracePipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giComputeLayout, 0, 2, sets, 0, nullptr);
    GiTracePushConstants trace{};
    trace.frame = f.frameAddress;
    trace.rayBuffer = t.raysAddress;
    std::memcpy(trace.rotation, rotation, sizeof(rotation));
    trace.rayCount = giRaysThisFrame;
    trace.fieldOrigin = t.fieldOrigin;
    trace.voxelSize = t.grid.voxelSize;
    trace.voxels = t.grid.voxels;
    trace.finalSeeds = t.finalSeeds;
    trace.skyIntensity = std::isfinite(giDesc.skyIntensity) ? std::clamp(giDesc.skyIntensity, 0.0f, 16.0f) : 1.0f;
    trace.maxDistance = glm::length(fieldExtent);
    trace.bounce = t.updates > 0 ? 1u : 0u;
    vkCmdPushConstants(cmd, giComputeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(trace), &trace);
    vkCmdDispatch(cmd, (giRaysThisFrame + 63) / 64, t.probes, 1);
    memoryBarrier(cmd, kCompute, kWrite, kCompute, kReadWrite);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giUpdatePipeline);
    GiUpdatePushConstants update{};
    update.rayBuffer = t.raysAddress;
    update.offsets = t.offsetsAddress;
    std::memcpy(update.rotation, rotation, sizeof(rotation));
    update.rayCount = giRaysThisFrame;
    update.tilesX = t.tilesX;
    const float hysteresis = std::isfinite(giDesc.hysteresis) ? std::clamp(giDesc.hysteresis, 0.0f, 0.995f) : 0.97f;
    update.hysteresis = t.updates == 0 ? 0.0f : hysteresis;
    update.maxDistance = 1.5f * glm::length(t.grid.probeSpacing);
    vkCmdPushConstants(cmd, giComputeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(update), &update);
    vkCmdDispatch(cmd, t.probes, 1, 1);
    memoryBarrier(cmd, kCompute, kWrite, kFragment | kCompute, kRead);
    ++t.updates;
}

}   // namespace shockwave
