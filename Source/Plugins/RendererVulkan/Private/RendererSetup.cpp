#include "RendererImpl.h"

namespace shockwave {

VulkanRenderer::Impl::Impl(Window& w, JobSystem& j, bool vsync, const std::string& pipelineCacheFolder)
    : window(w), jobs(j) {
    context = std::make_unique<vk::Context>(window.handle());
    openPipelineCache(pipelineCacheFolder);   // before the first pipeline
    swapchain = std::make_unique<vk::Swapchain>(*context, window.pixelWidth(), window.pixelHeight(), vsync);
    drawLists.resize(jobs.threadCount());
    textures = std::make_unique<vk::Image[]>(context->maxBindlessTextures());
    // Each texture id starts in its own slot; the spares wait for replacements.
    textureSlots = std::make_unique<std::atomic<uint32_t>[]>(textureCapacity());
    for (uint32_t id = 0; id < textureCapacity(); ++id) textureSlots[id].store(id, std::memory_order_relaxed);
    for (uint32_t slot = textureCapacity() + spareTextureSlots(); slot-- > textureCapacity();)
        freeTextureSlots.push_back(slot);
    cubeSlots = std::make_unique<std::atomic<uint32_t>[]>(textureCapacity());
    for (uint32_t id = 0; id < textureCapacity(); ++id) cubeSlots[id].store(kNoSlot, std::memory_order_relaxed);
    for (uint32_t slot = kReflectionCubeSlots; slot-- > 0;) freeCubeSlots.push_back(slot);

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = context->graphicsQueueFamily();
    vk::check(vkCreateCommandPool(context->device(), &poolInfo, nullptr, &uploadPool), "vkCreateCommandPool");

    checkBlitSupport();
    createFrames();
    createRenderFinishedSemaphores();
    createBindless();
    createPipelines();

    const uint8_t white[4] = {255, 255, 255, 255};
    createTexture({0}, 1, 1, white, false);   // slot 0: the default texture
    sceneSlot = bindlessSlots() - 1;
    shadowSlots[0][0] = bindlessSlots() - 2;
    shadowSlots[0][1] = bindlessSlots() - 3;
    shadowSlots[1][0] = bindlessSlots() - 7;
    shadowSlots[1][1] = bindlessSlots() - 8;
    cascadeSlot = shadowSlots[0][0];
    localSlot = shadowSlots[0][1];
    brdfSlot = bindlessSlots() - 4;
    bloomSlots[0] = bindlessSlots() - 5;
    bloomSlots[1] = bindlessSlots() - 6;
    aoSlots[0] = bindlessSlots() - 9;
    aoSlots[1] = bindlessSlots() - 10;
    decalSlots[0][0] = bindlessSlots() - 11;
    decalSlots[0][1] = bindlessSlots() - 12;
    decalSlots[1][0] = bindlessSlots() - 13;
    decalSlots[1][1] = bindlessSlots() - 14;
    sceneDepthSlot = bindlessSlots() - 15;
    // The polish pass: after SSGI's (-42, -43), the decal normal and emissive pairs.
    decalDetailSlots[0][0] = bindlessSlots() - 44;
    decalDetailSlots[0][1] = bindlessSlots() - 45;
    decalDetailSlots[1][0] = bindlessSlots() - 46;
    decalDetailSlots[1][1] = bindlessSlots() - 47;
    particleBackgroundSlots[0] = bindlessSlots() - 16;
    particleBackgroundSlots[1] = bindlessSlots() - 17;
    // PT7b: after the screen effects' (-26 to -29), the half-resolution particles'.
    particleHalfSlots[0][0] = bindlessSlots() - 30;
    particleHalfSlots[0][1] = bindlessSlots() - 31;
    particleHalfSlots[1][0] = bindlessSlots() - 32;
    particleHalfSlots[1][1] = bindlessSlots() - 33;
    createRenderTargets();
    createShadowMaps();
    createEnvironment();
}

VulkanRenderer::Impl::~Impl() {
    VkDevice device = context->device();
    VmaAllocator allocator = context->allocator();
    vkDeviceWaitIdle(device);
    closePipelineCache();   // saves what this run compiled; the pipelines made from it stay valid
    if (guiEnabled) shutdownGui();
    for (uint32_t i = 0; i < kMaxMeshes; ++i) {
        if (!meshReady[i].load()) continue;
        vmaDestroyBuffer(allocator, meshes[i].vertices.buffer, meshes[i].vertices.allocation);
        vmaDestroyBuffer(allocator, meshes[i].indices.buffer, meshes[i].indices.allocation);
        vmaDestroyBuffer(allocator, meshes[i].lodIndices.buffer, meshes[i].lodIndices.allocation);   // null is fine
        vmaDestroyBuffer(allocator, meshes[i].uv1.buffer, meshes[i].uv1.allocation);
        vmaDestroyBuffer(allocator, meshes[i].lightmapUv.buffer, meshes[i].lightmapUv.allocation);
    }
    for (uint32_t i = 0; i < textureCapacity(); ++i) destroyImage(textures[i]);
    for (TextureSwap& swap : textureSwaps) destroyImage(swap.image);
    vkDestroyCommandPool(device, uploadPool, nullptr);
    destroyParticles();
    destroySkinning();
    collectRetired(true);
    destroyBloomTargets();
    destroyBloomPipeline();
    destroyAaTarget(aaTarget);
    destroyAntiAliasingPipeline();
    destroyDecalTargets(decalTargets);
    destroyAoTargets(aoTargets);
    destroyTemporalTargets(temporalTargets);
    destroyParticleBackground(particleBackground);
    destroyParticleHalf(particleHalf);
    destroyTemporalPipelines();
    destroyClusters();
    destroyPostProcess();
    destroyShadingPipelines();
    destroyScreenEffects();
    destroyGlobalIllumination();
    destroySky();
    destroyCullingPipelines();
    destroyDecalPipeline();
    destroyAmbientOcclusionPipeline();
    destroyImage(sceneColor);
    destroyImage(sceneDepth);
    destroyDisplayUiView();
    destroyImage(displayColor);
    destroyShadowMaps();
    destroyEnvironment();
    destroyUiPipeline();
    for (Frame& f : frames) destroyUiBuffers(f);
    vkDestroyPipeline(device, shadowPipeline, nullptr);
    vkDestroyPipeline(device, shadowDepthOnlyPipeline, nullptr);
    vkDestroyPipelineLayout(device, shadowLayout, nullptr);
    vkDestroySampler(device, shadowSampler, nullptr);
    vkDestroyPipeline(device, tonemapPipeline, nullptr);
    vkDestroyPipelineLayout(device, tonemapLayout, nullptr);
    for (auto pipeline : mirroredPipelines) vkDestroyPipeline(device, pipeline, nullptr);
    for (auto pipeline : solidPipelines) vkDestroyPipeline(device, pipeline, nullptr);
    destroySurfaceShaders();
    vkDestroyPipeline(device, meshPipeline, nullptr);
    vkDestroyPipeline(device, meshDoubleSidedPipeline, nullptr);
    vkDestroyPipeline(device, meshBlendPipeline, nullptr);
    vkDestroyPipeline(device, meshBlendDoubleSidedPipeline, nullptr);
    vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
    vkDestroyPipeline(device, gridPipeline, nullptr);
    vkDestroyPipelineLayout(device, gridLayout, nullptr);
    vkDestroySampler(device, linearSampler, nullptr);
    destroySamplers();
    vkDestroyDescriptorPool(device, bindlessPool, nullptr);
    vkDestroyDescriptorSetLayout(device, bindlessLayout, nullptr);
    destroyRenderFinishedSemaphores();
    vkDestroySemaphore(device, frameTimeline, nullptr);
    for (Frame& f : frames) {
        vmaDestroyBuffer(allocator, f.drawBuffer.buffer, f.drawBuffer.allocation);
        if (f.layerBuffer.buffer) vmaDestroyBuffer(allocator, f.layerBuffer.buffer, f.layerBuffer.allocation);
        if (f.probeBuffer.buffer) vmaDestroyBuffer(allocator, f.probeBuffer.buffer, f.probeBuffer.allocation);
        if (f.terrainBuffer.buffer) vmaDestroyBuffer(allocator, f.terrainBuffer.buffer, f.terrainBuffer.allocation);
        if (f.graphBuffer.buffer) vmaDestroyBuffer(allocator, f.graphBuffer.buffer, f.graphBuffer.allocation);
        if (f.shadingBuffer.buffer) vmaDestroyBuffer(allocator, f.shadingBuffer.buffer, f.shadingBuffer.allocation);
        vmaDestroyBuffer(allocator, f.frameBuffer.buffer, f.frameBuffer.allocation);
        vkDestroySemaphore(device, f.imageAcquired, nullptr);
        vkDestroyQueryPool(device, f.timestamps, nullptr);
        vkDestroyCommandPool(device, f.pool, nullptr);
    }
    swapchain.reset();
    context.reset();
}

void VulkanRenderer::Impl::checkBlitSupport() {
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(context->physicalDevice(), swapchain->format(), &props);
    if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
        throw std::runtime_error("The swapchain format can't be a blit target on this GPU");
    }
}

vk::Image VulkanRenderer::Impl::createImage(
    VkExtent2D extent, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, uint32_t mipLevels,
    bool dedicated, VkImageCreateFlags flags) {
    vk::Image image;
    image.extent = extent;
    image.format = format;

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.flags = flags;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = {extent.width, extent.height, 1};
    imageInfo.mipLevels = mipLevels;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (dedicated) allocInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    vk::check(
        vmaCreateImage(context->allocator(), &imageInfo, &allocInfo, &image.image, &image.allocation, nullptr),
        "vmaCreateImage");

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = image.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange = {aspect, 0, mipLevels, 0, 1};
    vk::check(vkCreateImageView(context->device(), &viewInfo, nullptr, &image.view), "vkCreateImageView");
    return image;
}

void VulkanRenderer::Impl::destroyImage(vk::Image& image) {
    if (image.view) vkDestroyImageView(context->device(), image.view, nullptr);
    if (image.image) vmaDestroyImage(context->allocator(), image.image, image.allocation);
    image = {};
}

void VulkanRenderer::Impl::createRenderTargets() {
    const VkExtent2D out = outputExtent();
    const VkExtent2D extent{
        std::max(1u, static_cast<uint32_t>(std::lround(out.width * renderScale))),
        std::max(1u, static_cast<uint32_t>(std::lround(out.height * renderScale))),
    };
    sceneColor = createImage(
        extent, kSceneColorFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, 1, true);
    sceneDepth = createImage(
        extent, kDepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT, 1, true);
    displayColor = createImage(
        out, kDisplayFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, 1, true, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT);
    createDisplayUiView();
    createBloomTargets();   // the GPU is idle, so a slot is free
    if (antiAliasing == AntiAliasing::Fxaa) createAaTarget();
    if (effectiveAmbientOcclusion() != AmbientOcclusion::Off || temporalWanted() || screenPrepassWanted())
        createAoTargets();
    if (temporalWanted()) createTemporalTargets();
    sceneColorState = sceneDepthState = displayState = {};   // new images start undefined

    // The tonemap pass reads the scene through the bindless table like any texture.
    std::lock_guard lock(descriptorMutex);
    VkDescriptorImageInfo imageInfo{};
    imageInfo.imageView = sceneColor.view;
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = bindlessSet;
    write.dstBinding = 0;
    write.dstArrayElement = sceneSlot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(context->device(), 1, &write, 0, nullptr);
    writeSceneDepthSlot();
    registerGuiSceneTexture();
}

void VulkanRenderer::Impl::writeSceneDepthSlot() {
    // Soft particles and distortion read scene depth through the bindless table, in the
    // read-only depth layout the particle pass keeps it in. Called with descriptorMutex held.
    VkDescriptorImageInfo imageInfo{};
    imageInfo.imageView = sceneDepth.view;
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = bindlessSet;
    write.dstBinding = 0;
    write.dstArrayElement = sceneDepthSlot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &imageInfo;
    vkUpdateDescriptorSets(context->device(), 1, &write, 0, nullptr);
}

void VulkanRenderer::Impl::registerGuiSceneTexture() {
    if (!guiEnabled) return;
    if (guiSceneTexture) ImGui_ImplVulkan_RemoveTexture(guiSceneTexture);
    guiSceneTexture = ImGui_ImplVulkan_AddTexture(displayColor.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void VulkanRenderer::Impl::recreateSceneTargets() {
    vkDeviceWaitIdle(context->device());
    collectRetired(true);
    destroyBloomTargets();
    destroyAaTarget(aaTarget);
    destroyDecalTargets(decalTargets);
    destroyAoTargets(aoTargets);
    destroyTemporalTargets(temporalTargets);
    destroyParticleBackground(particleBackground);
    destroyParticleHalf(particleHalf);
    destroyTransmissionBackground(transmissionBackground);
    destroySkinTargets(skinTargets);
    destroyHzb(hzb);
    destroyScreenEffectTargets();   // made again at the next frame boundary
    destroyImage(sceneColor);
    destroyImage(sceneDepth);
    destroyDisplayUiView();
    destroyImage(displayColor);
    createRenderTargets();
    needsSceneResize = false;
}

}   // namespace shockwave
