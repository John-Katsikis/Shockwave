// The physical sky and volumetric clouds (M3; docs/Sky.md).
//
// When the scene's Environment has sky_mode atmosphere, Shaders/sky_atmosphere.comp makes
// three small tables (Shaders/atmosphere.glsl): transmittance and multiple scattering when
// the air changes, the sky view from the camera every frame. With cloud_quality on and some
// cloud coverage, Shaders/sky_clouds.comp ray-marches a layer of clouds into a panorama of
// the upper sky. sky.frag draws both behind the scene, with the sun's disc; the environment
// cube (RendererEnvironment.cpp) bakes them in when the sun or the air changes, so
// reflections and ambient light follow the sky. Directional lights are tinted by the air
// they cross, so a low sun turns orange by itself.
//
// sky_mode classic (the default) and none of this exists: no images, no pipelines, no
// passes. Its images keep their own barriers, like bloom's: only this pass writes them.
#include "RendererImpl.h"

namespace shockwave {

namespace {

constexpr VkFormat kSkyFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkExtent2D kTransmittanceSize{256, 64};
constexpr VkExtent2D kMultiScatterSize{32, 32};
constexpr VkImageLayout kGeneral = VK_IMAGE_LAYOUT_GENERAL;

// Must match Shaders/sky_atmosphere.comp.
struct SkyAtmospherePushConstants {
    glm::vec3 sunDirection;
    uint32_t mode;
    glm::uvec2 size;
    float density;
    float haze;
    float altitude;
    uint32_t transmittance;
    uint32_t multiScatter;
    uint32_t steps;
};
static_assert(sizeof(SkyAtmospherePushConstants) == 48, "must match Shaders/sky_atmosphere.comp");

// Must match Shaders/sky_clouds.comp.
struct SkyCloudsPushConstants {
    glm::vec3 sunDirection;
    uint32_t steps;
    glm::vec3 sunRadiance;
    float coverage;
    glm::uvec2 size;
    glm::vec2 wind;
    float density;
    float base;
    float thickness;
    float altitude;
    uint32_t skyView;
    uint32_t transmittance;
    float atmosphereDensity;
    float atmosphereHaze;
};
static_assert(sizeof(SkyCloudsPushConstants) == 80, "must match Shaders/sky_clouds.comp");

VkExtent2D skyViewSize(SkyQuality quality) {
    return quality == SkyQuality::High ? VkExtent2D{192, 108} : VkExtent2D{96, 54};
}
uint32_t skyViewSteps(SkyQuality quality) { return quality == SkyQuality::High ? 30 : 14; }
VkExtent2D cloudSize(CloudQuality quality) {
    switch (quality) {
    case CloudQuality::Low: return {256, 128};
    case CloudQuality::Medium: return {512, 256};
    case CloudQuality::High: return {1024, 512};
    default: return {0, 0};
    }
}

void skyBarrier(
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

VkPipeline skyCompute(VkDevice device, VkPipelineLayout layout, const std::string& shader) {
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

// The same air as atmosphere.glsl, on the CPU: how much of a light's colour reaches the
// camera through it (Rayleigh, Mie and ozone, 32 steps to the top of the atmosphere).
glm::vec3 airTransmittance(float altitudeMetres, glm::vec3 towardLight, float density, float haze) {
    constexpr float kGround = 6.360f, kTop = 6.460f;
    const glm::vec3 rayleighBase(5.802f, 13.558f, 33.1f), ozoneBase(0.650f, 1.881f, 0.085f);
    const glm::vec3 origin(0.0f, kGround + std::max(altitudeMetres, 0.0f) * 1e-6f + 0.0002f, 0.0f);
    const glm::vec3 d = glm::normalize(towardLight);
    // Below the horizon the planet is in the way, but a light just under it still glows
    // a deep red through the longest path: clamp to the horizon instead of cutting it off.
    glm::vec3 dir = d;
    if (dir.y < 0.0f) dir = glm::normalize(glm::vec3(dir.x, 0.0f, dir.z) + glm::vec3(0.0f, 1e-4f, 0.0f));
    const float b = glm::dot(origin, dir), c = glm::dot(origin, origin) - kTop * kTop;
    const float tMax = -b + std::sqrt(std::max(b * b - c, 0.0f));
    glm::vec3 depth(0.0f);
    constexpr int kSteps = 32;
    float t = 0.0f;
    for (int i = 0; i < kSteps; ++i) {
        const float next = (static_cast<float>(i) + 0.3f) / kSteps * tMax;
        const float dt = next - t;
        t = next;
        const float altitude = (glm::length(origin + dir * t) - kGround) * 1000.0f;
        const float rayleigh = std::exp(-altitude / 8.0f) * density;
        const float mie = std::exp(-altitude / 1.2f) * haze;
        const float ozone = std::max(0.0f, 1.0f - std::abs(altitude - 25.0f) / 15.0f) * density;
        depth += (rayleighBase * rayleigh + glm::vec3((3.996f + 4.4f) * mie) + ozoneBase * ozone) * dt;
    }
    return glm::exp(-depth);
}

}   // namespace

void VulkanRenderer::Impl::createSky() {
    VkDevice device = context->device();
    for (uint32_t i = 0; i < 4; ++i) skySlots[i] = bindlessSlots() - 38 - i;
    static_assert(kInternalTextureSlots == 43, "the sky's four slots (38-41) sit below GI's");

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    vk::check(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &skySetLayout), "vkCreateDescriptorSetLayout");
    const VkDescriptorSetLayout sets[2] = {bindlessLayout, skySetLayout};
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SkyCloudsPushConstants)};
    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 2;
    pipelineLayoutInfo.pSetLayouts = sets;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &range;
    vk::check(
        vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &skyComputeLayout), "vkCreatePipelineLayout");
}

void VulkanRenderer::Impl::destroySky() {
    VkDevice device = context->device();
    destroySkyTargets(skyTargets);
    skyBusy = false;
    for (VkPipeline* p : {&skyAtmospherePipeline, &skyCloudsPipeline}) {
        if (*p) vkDestroyPipeline(device, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    vkDestroyPipelineLayout(device, skyComputeLayout, nullptr);
    vkDestroyDescriptorSetLayout(device, skySetLayout, nullptr);
}

bool VulkanRenderer::Impl::skyWanted() const { return lighting.atmosphere; }

CloudQuality VulkanRenderer::Impl::effectiveCloudQuality() const {
    return lighting.atmosphere && lighting.cloudCoverage > 0.0f ? lookSettings.clouds : CloudQuality::Off;
}

void VulkanRenderer::Impl::destroySkyTargets(SkyTargets& targets) {
    if (targets.pool) vkDestroyDescriptorPool(context->device(), targets.pool, nullptr);
    for (vk::Image* image : {&targets.transmittance, &targets.multiScatter, &targets.view, &targets.clouds})
        destroyImage(*image);
    targets = {};
}

void VulkanRenderer::Impl::updateSkyTargets() {
    VkDevice device = context->device();
    const bool want = skyWanted();
    const SkyQuality quality = lookSettings.sky;
    const CloudQuality clouds = effectiveCloudQuality();
    if (skyTargets.valid() && (!want || skyTargets.quality != quality || skyTargets.cloudQuality != clouds)) {
        skyBusy = true;
        retire([this, old = skyTargets]() mutable {
            destroySkyTargets(old);
            skyBusy = false;
        });
        skyTargets = {};
        skyAir = {};
    }
    if (!want || skyTargets.valid() || skyBusy) return;

    SkyTargets t;
    t.quality = quality;
    t.cloudQuality = clouds;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    t.transmittance = createImage(kTransmittanceSize, kSkyFormat, usage, VK_IMAGE_ASPECT_COLOR_BIT, 1, false);
    t.multiScatter = createImage(kMultiScatterSize, kSkyFormat, usage, VK_IMAGE_ASPECT_COLOR_BIT, 1, false);
    t.view = createImage(skyViewSize(quality), kSkyFormat, usage, VK_IMAGE_ASPECT_COLOR_BIT, 1, false);
    if (clouds != CloudQuality::Off)
        t.clouds = createImage(cloudSize(clouds), kSkyFormat, usage, VK_IMAGE_ASPECT_COLOR_BIT, 1, false);
    const vk::Image* images[4] = {&t.transmittance, &t.multiScatter, &t.view, &t.clouds};
    const uint32_t count = t.clouds.image ? 4 : 3;

    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 4;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    vk::check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &t.pool), "vkCreateDescriptorPool");
    std::lock_guard lock(descriptorMutex);
    for (uint32_t i = 0; i < count; ++i) {
        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = t.pool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &skySetLayout;
        vk::check(vkAllocateDescriptorSets(device, &allocInfo, &t.sets[i]), "vkAllocateDescriptorSets");
        const VkDescriptorImageInfo info{VK_NULL_HANDLE, images[i]->view, kGeneral};
        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = t.sets[i];
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[0].pImageInfo = &info;
        writes[1].dstSet = bindlessSet;
        writes[1].dstArrayElement = skySlots[i];
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        writes[1].pImageInfo = &info;
        vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
    }
    immediateSubmit([&](VkCommandBuffer cmd) {
        VkImageMemoryBarrier2 barriers[4]{};
        for (uint32_t i = 0; i < count; ++i) {
            VkImageMemoryBarrier2& b = barriers[i];
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = kGeneral;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = images[i]->image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        }
        VkDependencyInfo dependency{};
        dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dependency.imageMemoryBarrierCount = count;
        dependency.pImageMemoryBarriers = barriers;
        vkCmdPipelineBarrier2(cmd, &dependency);
    });
    for (uint32_t i = 0; i < count; ++i)
        if (images[i]->allocation) {
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(context->allocator(), images[i]->allocation, &info);
            t.bytes += info.size;
        }
    skyTargets = t;
    skyAir = {};
}

void VulkanRenderer::Impl::prepareSky(
    FrameData& header, LightData* lights, uint32_t directionalCount, float sunSourceSize) {
    LookStats& stats = lastLookStats;
    stats.atmosphere = stats.clouds = false;
    stats.atmosphereReason = stats.cloudReason = "";
    stats.atmosphereBytes = skyTargets.bytes;
    stats.cloudBytes = 0;
    skyThisFrame = skyTablesThisFrame = cloudsThisFrame = false;
    header.skyMode = 0;
    header.skyTransmittance = header.skyMultiScatter = header.skyView = header.cloudTexture = 0;
    if (!skyWanted()) return;
    const float density = std::isfinite(lighting.atmosphereDensity) ? lighting.atmosphereDensity : 1.0f;
    const float haze = std::isfinite(lighting.atmosphereHaze) ? lighting.atmosphereHaze : 1.0f;
    const float altitude = std::max(cameraPosition.y, 0.0f);
    // The sun is the first directional light; the air tints every directional light by what
    // it crosses to reach the camera.
    skySun = glm::vec3(0.0f, 1.0f, 0.0f);
    skySunColor = glm::vec3(0.0f);
    for (uint32_t i = 0; i < directionalCount; ++i) {
        const glm::vec3 toward = -lights[i].direction;
        if (i == 0) {
            skySun = toward;
            skySunColor = lights[i].color;
        }
        lights[i].color *= airTransmittance(altitude, toward, density, haze);
    }
    if (!skyTargets.valid()) {
        stats.atmosphereReason = "pending: its tables are made at the next frame";
        return;
    }
    VkDevice device = context->device();
    if (!skyAtmospherePipeline)
        skyAtmospherePipeline = skyCompute(device, skyComputeLayout, shaderPath("sky_atmosphere.comp"));
    skyThisFrame = true;
    const SkyAirKey air{density, haze};
    skyTablesThisFrame = !(air == skyAir);
    skyAir = air;
    stats.atmosphere = true;

    const float skyIntensity = std::isfinite(lighting.skyIntensity) ? lighting.skyIntensity : 1.0f;
    header.skyMode = 1;
    header.sunDirection = skySun;
    header.sunIlluminance = skySunColor * 3.14159265f * skyIntensity;
    header.skyTransmittance = skySlots[0];
    header.skyMultiScatter = skySlots[1];
    header.skyView = skySlots[2];
    header.skyIntensity = skyIntensity;
    header.atmosphereDensity = density;
    header.atmosphereHaze = haze;
    header.cameraAltitude = altitude;
    // Light::source_size is the sun's angular diameter; unset, twice the real sun's, which
    // reads better on screen.
    header.sunAngularRadius = sunSourceSize > 0.0f ? std::clamp(sunSourceSize * 0.5f, 0.001f, 0.2f) : 0.0093f;

    const CloudQuality clouds = effectiveCloudQuality();
    if (lookSettings.clouds != CloudQuality::Off) {
        if (lighting.cloudCoverage <= 0.0f)
            stats.cloudReason = "the Environment has no cloud_coverage";
        else if (!skyTargets.clouds.image || skyTargets.cloudQuality != clouds)
            stats.cloudReason = "pending: its panorama is made at the next frame";
        else {
            if (!skyCloudsPipeline)
                skyCloudsPipeline = skyCompute(device, skyComputeLayout, shaderPath("sky_clouds.comp"));
            cloudsThisFrame = true;
            header.cloudTexture = skySlots[3];
            stats.clouds = true;
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(context->allocator(), skyTargets.clouds.allocation, &info);
            stats.cloudBytes = info.size;
        }
    }
}

void VulkanRenderer::Impl::recordSkyTables(VkCommandBuffer cmd) {
    const SkyTargets& t = skyTargets;
    const VkPipelineStageFlags2 readers =
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkAccessFlags2 read = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    const VkAccessFlags2 write = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    skyBarrier(cmd, readers, read, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, write);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, skyAtmospherePipeline);
    SkyAtmospherePushConstants push{};
    push.sunDirection = skySun;
    push.density = skyAir.density;
    push.haze = skyAir.haze;
    push.altitude = std::max(cameraPosition.y, 0.0f);
    push.transmittance = skySlots[0];
    push.multiScatter = skySlots[1];
    push.steps = skyViewSteps(t.quality);
    auto run = [&](uint32_t mode, const vk::Image& image) {
        const VkDescriptorSet sets[2] = {bindlessSet, t.sets[mode]};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, skyComputeLayout, 0, 2, sets, 0, nullptr);
        push.mode = mode;
        push.size = {image.extent.width, image.extent.height};
        vkCmdPushConstants(cmd, skyComputeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        vkCmdDispatch(cmd, (image.extent.width + 7) / 8, (image.extent.height + 7) / 8, 1);
        skyBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, write, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, read);
    };
    if (skyTablesThisFrame) {
        run(0, t.transmittance);
        run(1, t.multiScatter);
    }
    run(2, t.view);
    if (cloudsThisFrame) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, skyCloudsPipeline);
        const VkDescriptorSet sets[2] = {bindlessSet, t.sets[3]};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, skyComputeLayout, 0, 2, sets, 0, nullptr);
        SkyCloudsPushConstants c{};
        c.sunDirection = skySun;
        c.steps = cloudSteps(t.cloudQuality);
        c.sunRadiance =
            skySunColor * 3.14159265f * (std::isfinite(lighting.skyIntensity) ? lighting.skyIntensity : 1.0f);
        c.coverage = std::clamp(lighting.cloudCoverage, 0.0f, 1.0f);
        c.size = {t.clouds.extent.width, t.clouds.extent.height};
        c.wind = lighting.cloudWind * lighting.time;
        c.density = lighting.cloudDensity;
        c.base = lighting.cloudHeight;
        c.thickness = lighting.cloudThickness;
        c.altitude = push.altitude;
        c.skyView = skySlots[2];
        c.transmittance = skySlots[0];
        c.atmosphereDensity = skyAir.density;
        c.atmosphereHaze = skyAir.haze;
        vkCmdPushConstants(cmd, skyComputeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c), &c);
        vkCmdDispatch(cmd, (c.size.x + 7) / 8, (c.size.y + 7) / 8, 1);
    }
    skyBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, write, readers, read);
}

}   // namespace shockwave
