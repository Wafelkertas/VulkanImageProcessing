//
// Created by Shidqi Akram on 20/08/25.
//

#include "VulkanRenderer.h"
#include <android/log.h>
#include <android/native_window_jni.h>
#include <android/asset_manager_jni.h>
#include <cstring>
#include <stdexcept>
#include <algorithm>
#include <vulkan/vulkan_android.h>

// --- back-compat name mappings -------------------------------------------------
// Some code variants use camelCase names (swapChain, swapChainImageViews, etc).
// Map those to the member names used in this project to avoid "undeclared identifier".
#ifndef swapChain
#define swapChain swapchain
#endif

#ifndef swapChainImageViews
#define swapChainImageViews swapchainImageViews
#endif

#ifndef swapChainFramebuffers
#define swapChainFramebuffers swapchainFramebuffers
#endif

// If your header uses graphicsPipelineLayout but some code expects pipelineLayout:
#ifndef pipelineLayout
#define pipelineLayout graphicsPipelineLayout
#endif
// -------------------------------------------------------------------------------

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "VulkanRenderer", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "VulkanRenderer", __VA_ARGS__)

// JNI bridge names (match Kotlin NativeBridge)
//extern "C" {
//JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_initRenderer(JNIEnv* env, jclass, jobject surface, jobject assetManager);
//JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_onSurfaceChanged(JNIEnv* env, jclass, jint w, jint h);
//JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_setBrightness(JNIEnv* env, jclass, jfloat v);
//JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_uploadRGBA(JNIEnv* env, jclass, jint w, jint h, jobject buffer);
//JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_drawFrame(JNIEnv* env, jclass);
//JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_destroy(JNIEnv* env, jclass);
//}

// Forward-declared global pointer to renderer instance (simple single-instance approach)
static VulkanRenderer* g_renderer = nullptr;

// ----------------- Helper functions for shader asset loading -----------------
std::vector<char> VulkanRenderer::loadAssetAsVector(const char* name) {
    if (!assets) return {};
    AAsset* a = AAssetManager_open(assets, name, AASSET_MODE_STREAMING);
    if (!a) {
        LOGE("Asset not found: %s", name);
        return {};
    }
    off_t size = AAsset_getLength(a);
    std::vector<char> data((size_t)size);
    int r = AAsset_read(a, data.data(), (size_t)size);
    (void)r;
    AAsset_close(a);
    return data;
}

VkShaderModule VulkanRenderer::createShaderModuleFromAsset(const char* assetName) {
    LOGI("AssetName was => %s", assetName);
    auto data = loadAssetAsVector(assetName);
    if (data.empty()) return VK_NULL_HANDLE;
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = data.size();
    info.pCode = reinterpret_cast<const uint32_t*>(data.data());
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS) {
        LOGE("Failed to create shader module from asset %s", assetName);
        return VK_NULL_HANDLE;
    }
    return module;
}

// ----------------- Constructor / Destructor -----------------
VulkanRenderer::VulkanRenderer(ANativeWindow* win, AAssetManager* mgr)
        : window(win), assets(mgr) {
    LOGI("VulkanRenderer created");
}

VulkanRenderer::~VulkanRenderer() {
    LOGI("VulkanRenderer destroyed");
}

// ----------------- findMemoryType -----------------
uint32_t VulkanRenderer::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    throw std::runtime_error("failed to find memory type");
}

// ----------------- One-time command helpers -----------------
VkCommandBuffer VulkanRenderer::beginOneTimeCommands() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandPool = commandPool;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb;
    vkAllocateCommandBuffers(device, &ai, &cb);

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &bi);
    return cb;
}

void VulkanRenderer::endOneTimeCommands(VkCommandBuffer cb) {
    vkEndCommandBuffer(cb);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue);
    vkFreeCommandBuffers(device, commandPool, 1, &cb);
}

// ----------------- Instance, Surface, Device selection -----------------
void VulkanRenderer::createInstance() {
    const std::vector<const char*> requiredExtensions = {
            VK_KHR_SURFACE_EXTENSION_NAME,
            VK_KHR_ANDROID_SURFACE_EXTENSION_NAME
    };

    const char* validationLayers[] = {
            "VK_LAYER_KHRONOS_validation"
    };

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(requiredExtensions.size());
    createInfo.ppEnabledExtensionNames = requiredExtensions.data();
    createInfo.enabledLayerCount = 1;
    createInfo.ppEnabledLayerNames = validationLayers;

    VkResult result = vkCreateInstance(&createInfo, nullptr, &instance);
    if (result != VK_SUCCESS) {
        LOGE("Failed to create Vulkan instance: %d", result);
        throw std::runtime_error("vkCreateInstance failed");
    }
    LOGI("Vulkan instance created");
}

void VulkanRenderer::createSurface() {
    if (!instance || !window) return;
    VkAndroidSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    sci.window = window;
    auto fp = (PFN_vkCreateAndroidSurfaceKHR)vkGetInstanceProcAddr(instance, "vkCreateAndroidSurfaceKHR");
    if (!fp || fp(instance, &sci, nullptr, &surface) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateAndroidSurfaceKHR failed");
    }
    LOGI("Android surface created");
}

void VulkanRenderer::pickPhysicalDevice() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    if (count == 0) throw std::runtime_error("No Vulkan physical devices");
    std::vector<VkPhysicalDevice> pds(count);
    vkEnumeratePhysicalDevices(instance, &count, pds.data());
    // choose the first device which supports surface and graphics
    for (auto &pd : pds) {
        uint32_t qCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> qprops(qCount);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, qprops.data());
        for (uint32_t i = 0; i < qCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface, &present);
            if ((qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                physicalDevice = pd;
                queueFamilyIndex = i;
                LOGI("Selected physical device with queueFamilyIndex %u", queueFamilyIndex);
                return;
            }
        }
    }
    throw std::runtime_error("No suitable physical device found");
}

void VulkanRenderer::createLogicalDevice() {
    float prio = 1.0f;
    VkDeviceQueueCreateInfo dqci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    dqci.queueFamilyIndex = queueFamilyIndex;
    dqci.queueCount = 1;
    dqci.pQueuePriorities = &prio;

    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &dqci;

    // enable required device extensions: swapchain
    const char* deviceExts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_MAINTENANCE1_EXTENSION_NAME };
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = deviceExts;

    if (vkCreateDevice(physicalDevice, &dci, nullptr, &device) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateDevice failed");
    }
    vkGetDeviceQueue(device, queueFamilyIndex, 0, &queue);
    LOGI("Logical device and queue created");
}

// ----------------- Swapchain, views, renderpass, framebuffers, command pool, sync -----------------
static VkSurfaceFormatKHR chooseSwapSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& available) {
    for (const auto &f : available) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            return f;
    }
    return available[0];
}

static VkPresentModeKHR chooseSwapPresentMode(const std::vector<VkPresentModeKHR>& available) {
    for (auto &p : available) if (p == VK_PRESENT_MODE_MAILBOX_KHR) return p;
    return VK_PRESENT_MODE_FIFO_KHR;
}

static VkExtent2D chooseSwapExtent(const VkSurfaceCapabilitiesKHR& caps, int w, int h) {
    if (caps.currentExtent.width != UINT32_MAX) return caps.currentExtent;
    VkExtent2D actual{(uint32_t)w, (uint32_t)h};
    actual.width = std::max(caps.minImageExtent.width, std::min(caps.maxImageExtent.width, actual.width));
    actual.height = std::max(caps.minImageExtent.height, std::min(caps.maxImageExtent.height, actual.height));
    return actual;
}

void VulkanRenderer::createSwapchainAndViews(int surfaceWidth, int surfaceHeight) {
    // query formats
    uint32_t fmtCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fmtCount, nullptr);
    if (fmtCount == 0) throw std::runtime_error("No surface formats");
    std::vector<VkSurfaceFormatKHR> formats(fmtCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &fmtCount, formats.data());

    uint32_t pmCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &pmCount, nullptr);
    std::vector<VkPresentModeKHR> pm(pmCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &pmCount, pm.data());

    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &caps);

    VkSurfaceFormatKHR surfaceFormat = chooseSwapSurfaceFormat(formats);
    VkPresentModeKHR presentMode = chooseSwapPresentMode(pm);
    VkExtent2D extent = chooseSwapExtent(caps, surfaceWidth, surfaceHeight);

    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;

    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sc.surface = surface;
    sc.minImageCount = imageCount;
    sc.imageFormat = surfaceFormat.format;
    sc.imageColorSpace = surfaceFormat.colorSpace;
    sc.imageExtent = extent;
    sc.imageArrayLayers = 1;
    sc.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sc.preTransform = caps.currentTransform;
    sc.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sc.presentMode = presentMode;
    sc.clipped = VK_TRUE;
    sc.oldSwapchain = swapchain;

    if (vkCreateSwapchainKHR(device, &sc, nullptr, &swapchain) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateSwapchainKHR failed");
    }

    // images
    uint32_t count = 0;
    vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
    swapchainImages.resize(count);
    vkGetSwapchainImagesKHR(device, swapchain, &count, swapchainImages.data());
    swapchainImageFormat = surfaceFormat.format;
    swapchainExtent = extent;

    // image views
    swapchainImageViews.resize(swapchainImages.size());
    for (size_t i = 0; i < swapchainImages.size(); ++i) {
        VkImageViewCreateInfo iv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        iv.image = swapchainImages[i];
        iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
        iv.format = swapchainImageFormat;
        iv.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        iv.subresourceRange.baseMipLevel = 0; iv.subresourceRange.levelCount = 1;
        iv.subresourceRange.baseArrayLayer = 0; iv.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device, &iv, nullptr, &swapchainImageViews[i]) != VK_SUCCESS) {
            throw std::runtime_error("vkCreateImageView failed");
        }
    }
    LOGI("Swapchain created: %u images, extent %ux%u", (uint32_t)swapchainImages.size(), swapchainExtent.width, swapchainExtent.height);
}

void VulkanRenderer::createRenderPassAndFramebuffers() {
    VkAttachmentDescription colorA{};
    colorA.format = swapchainImageFormat;
    colorA.samples = VK_SAMPLE_COUNT_1_BIT;
    colorA.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorA.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorA.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorA.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &colorRef;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = 0;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rci.attachmentCount = 1;
    rci.pAttachments = &colorA;
    rci.subpassCount = 1;
    rci.pSubpasses = &sub;
    rci.dependencyCount = 1;
    rci.pDependencies = &dep;

    if (vkCreateRenderPass(device, &rci, nullptr, &renderPass) != VK_SUCCESS) {
        throw std::runtime_error("vkCreateRenderPass failed");
    }

    // framebuffers
    framebuffers.resize(swapchainImageViews.size());
    for (size_t i = 0; i < swapchainImageViews.size(); ++i) {
        VkImageView atts[] = { swapchainImageViews[i] };
        VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = renderPass;
        fci.attachmentCount = 1;
        fci.pAttachments = atts;
        fci.width = swapchainExtent.width;
        fci.height = swapchainExtent.height;
        fci.layers = 1;
        if (vkCreateFramebuffer(device, &fci, nullptr, &framebuffers[i]) != VK_SUCCESS) {
            throw std::runtime_error("vkCreateFramebuffer failed");
        }
    }
    LOGI("RenderPass & Framebuffers created");
}

void VulkanRenderer::createCommandPoolAndSync() {
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queueFamilyIndex;
    if (vkCreateCommandPool(device, &pci, nullptr, &commandPool) != VK_SUCCESS)
        throw std::runtime_error("vkCreateCommandPool failed");

    // allocate command buffers, one per framebuffer
    commandBuffers.resize(framebuffers.size());
    VkCommandBufferAllocateInfo abi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    abi.commandPool = commandPool;
    abi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    abi.commandBufferCount = (uint32_t)commandBuffers.size();
    if (vkAllocateCommandBuffers(device, &abi, commandBuffers.data()) != VK_SUCCESS)
        throw std::runtime_error("vkAllocateCommandBuffers failed");

    VkSemaphoreCreateInfo ssi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vkCreateSemaphore(device, &ssi, nullptr, &imageAvailableSemaphore);
    vkCreateSemaphore(device, &ssi, nullptr, &renderFinishedSemaphore);

    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device, &fi, nullptr, &inFlightFence) != VK_SUCCESS)
        throw std::runtime_error("vkCreateFence failed");
}

// ----------------- Descriptor sets & pipelines -----------------
void VulkanRenderer::createDescriptorAndPipelines() {
    // Compute: binding 0 = input sampled image, binding 1 = storage image (processed)
    VkDescriptorSetLayoutBinding b0{};
    b0.binding = 0; b0.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; b0.descriptorCount = 1; b0.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding b1{};
    b1.binding = 1; b1.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; b1.descriptorCount = 1; b1.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding bindingsC[] = { b0, b1 };

    VkDescriptorSetLayoutCreateInfo dsli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsli.bindingCount = 2; dsli.pBindings = bindingsC;
    if (vkCreateDescriptorSetLayout(device, &dsli, nullptr, &computeDescLayout) != VK_SUCCESS)
        throw std::runtime_error("vkCreateDescriptorSetLayout compute failed");

    // compute pipeline layout with push constant for brightness (float)
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(float)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1; plci.pSetLayouts = &computeDescLayout;
    plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(device, &plci, nullptr, &computePipelineLayout) != VK_SUCCESS)
        throw std::runtime_error("vkCreatePipelineLayout compute failed");

    // Descriptor pool (keep small)
    VkDescriptorPoolSize poolSizes[2];
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; poolSizes[0].descriptorCount = 2;
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; poolSizes[1].descriptorCount = 2;
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 2;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = poolSizes;
    if (vkCreateDescriptorPool(device, &dpci, nullptr, &descriptorPool) != VK_SUCCESS)
        throw std::runtime_error("vkCreateDescriptorPool failed");

    // Allocate compute descriptor set
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = descriptorPool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &computeDescLayout;
    if (vkAllocateDescriptorSets(device, &dsai, &computeDescriptorSet) != VK_SUCCESS)
        throw std::runtime_error("vkAllocateDescriptorSets compute failed");

    // Sampler for input sampling and graphics
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR; sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device, &sci, nullptr, &sampler) != VK_SUCCESS)
        throw std::runtime_error("vkCreateSampler failed");

    // Create compute pipeline
    VkShaderModule comp = createShaderModuleFromAsset("brightness.comp.spv");
    if (comp == VK_NULL_HANDLE) throw std::runtime_error("compute SPV missing");
    VkPipelineShaderStageCreateInfo compStage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    compStage.stage = VK_SHADER_STAGE_COMPUTE_BIT; compStage.module = comp; compStage.pName = "main";

    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = compStage; cpci.layout = computePipelineLayout;
    if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpci, nullptr, &computePipeline) != VK_SUCCESS)
        throw std::runtime_error("vkCreateComputePipelines failed");
    vkDestroyShaderModule(device, comp, nullptr);

    // Graphics descriptor layout (processed image sampler)
    VkDescriptorSetLayoutBinding gb0{};
    gb0.binding = 0; gb0.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; gb0.descriptorCount = 1; gb0.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo gdli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    gdli.bindingCount = 1; gdli.pBindings = &gb0;
    if (vkCreateDescriptorSetLayout(device, &gdli, nullptr, &graphicsDescLayout) != VK_SUCCESS)
        throw std::runtime_error("vkCreateDescriptorSetLayout graphics failed");

    VkPipelineLayoutCreateInfo gplci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    gplci.setLayoutCount = 1; gplci.pSetLayouts = &graphicsDescLayout;
    if (vkCreatePipelineLayout(device, &gplci, nullptr, &graphicsPipelineLayout) != VK_SUCCESS)
        throw std::runtime_error("vkCreatePipelineLayout graphics failed");

    // Create graphics pipeline (fullscreen blit)
    VkShaderModule vs = createShaderModuleFromAsset("fullscreen.vert.spv");
    VkShaderModule fs = createShaderModuleFromAsset("fullscreen.frag.spv");
    if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE) throw std::runtime_error("graphics SPV missing");

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};

    VkPipelineVertexInputStateCreateInfo vis{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ias{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ias.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    ias.primitiveRestartEnable = VK_FALSE;

    VkViewport vp{0.0f, 0.0f, (float)swapchainExtent.width, (float)swapchainExtent.height, 0.0f, 1.0f};
    VkRect2D sc{{0,0}, swapchainExtent};
    VkPipelineViewportStateCreateInfo vpci{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vpci.viewportCount = 1; vpci.pViewports = &vp; vpci.scissorCount = 1; vpci.pScissors = &sc;

    VkPipelineRasterizationStateCreateInfo rsi{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rsi.depthClampEnable = VK_FALSE;
    rsi.rasterizerDiscardEnable = VK_FALSE;
    rsi.polygonMode = VK_POLYGON_MODE_FILL;
    rsi.lineWidth = 1.0f;
    rsi.cullMode = VK_CULL_MODE_NONE;
    rsi.frontFace = VK_FRONT_FACE_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo msi{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    msi.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState cbatt{};
    cbatt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
    cbatt.blendEnable = VK_FALSE;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1; cb.pAttachments = &cbatt;

    VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vis;
    gpci.pInputAssemblyState = &ias;
    gpci.pViewportState = &vpci;
    gpci.pRasterizationState = &rsi;
    gpci.pMultisampleState = &msi;
    gpci.pColorBlendState = &cb;
    gpci.layout = graphicsPipelineLayout;
    gpci.renderPass = renderPass;
    gpci.subpass = 0;

    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpci, nullptr, &graphicsPipeline) != VK_SUCCESS)
        throw std::runtime_error("vkCreateGraphicsPipelines failed");

    vkDestroyShaderModule(device, vs, nullptr);
    vkDestroyShaderModule(device, fs, nullptr);

    LOGI("Descriptor sets and pipelines created");
}

// ----------------- Image resources (input & processed) -----------------
void VulkanRenderer::createImageResources(uint32_t w, uint32_t h) {
    // helper for image creation
    auto createImage = [&](VkImage& img, VkDeviceMemory& mem, VkImageView& view, VkImageUsageFlags usage) {
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.extent = { w, h, 1 };
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        ici.usage = usage;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        if (vkCreateImage(device, &ici, nullptr, &img) != VK_SUCCESS) throw std::runtime_error("vkCreateImage failed");
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(device, img, &mr);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (vkAllocateMemory(device, &mai, nullptr, &mem) != VK_SUCCESS) throw std::runtime_error("vkAllocateMemory failed");
        vkBindImageMemory(device, img, mem, 0);

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = ici.format;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.baseMipLevel = 0; ivci.subresourceRange.levelCount = 1;
        ivci.subresourceRange.baseArrayLayer = 0; ivci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device, &ivci, nullptr, &view) != VK_SUCCESS) throw std::runtime_error("vkCreateImageView failed");
    };

    // create input (sampled) and processed (storage) images
    createImage(inputImage, inputImageMemory, inputImageView, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    createImage(processedImage, processedImageMemory, processedImageView, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);

    // Update compute descriptor set: input sampler & processed storage image
    VkDescriptorImageInfo inInfo{};
    inInfo.sampler = sampler;
    inInfo.imageView = inputImageView;
    inInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo procInfo{};
    procInfo.imageView = processedImageView;
    procInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkWriteDescriptorSet writes[2]{};

    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = computeDescriptorSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &inInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = computeDescriptorSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo = &procInfo;

    vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);

    // allocate graphics descriptor set and bind processed image sampler
    VkDescriptorSetAllocateInfo gdsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    gdsai.descriptorPool = descriptorPool;
    gdsai.descriptorSetCount = 1;
    gdsai.pSetLayouts = &graphicsDescLayout;
    if (vkAllocateDescriptorSets(device, &gdsai, &graphicsDescriptorSet) != VK_SUCCESS) throw std::runtime_error("vkAllocateDescriptorSets graphics failed");

    VkDescriptorImageInfo gInfo{};
    gInfo.sampler = sampler;
    gInfo.imageView = processedImageView;
    gInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet gw{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    gw.dstSet = graphicsDescriptorSet;
    gw.dstBinding = 0;
    gw.descriptorCount = 1;
    gw.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    gw.pImageInfo = &gInfo;
    vkUpdateDescriptorSets(device, 1, &gw, 0, nullptr);

    LOGI("Image resources created (%u x %u)", w, h);
}

// ----------------- Command buffer recording (compute -> barrier -> render) -----------------
void VulkanRenderer::recordCommandBuffers() {
    for (size_t i = 0; i < commandBuffers.size(); ++i) {
        VkCommandBuffer cb = commandBuffers[i];

        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
        vkBeginCommandBuffer(cb, &bi);

        // 1) Bind compute pipeline and descriptor, push constant brightness, dispatch
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, computePipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, computePipelineLayout, 0, 1, &computeDescriptorSet, 0, nullptr);
        vkCmdPushConstants(cb, computePipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(float), &brightness);
        uint32_t gx = (swapchainExtent.width + 15) / 16;
        uint32_t gy = (swapchainExtent.height + 15) / 16;
        vkCmdDispatch(cb, std::max(1u, gx), std::max(1u, gy), 1);

        // Barrier: make processedImage available for fragment shader sampling
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = processedImage;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = 0; barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.baseArrayLayer = 0; barrier.subresourceRange.layerCount = 1;

        vkCmdPipelineBarrier(cb,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);

        // 2) Render pass using the framebuffer i
        VkClearValue clear{};
        clear.color = {{1.0f, 0.0f, 0.0f, 1.0f}};
        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = renderPass;
        rpbi.framebuffer = framebuffers[i];
        rpbi.renderArea.offset = {0,0};
        rpbi.renderArea.extent = swapchainExtent;
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clear;

        vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipelineLayout, 0, 1, &graphicsDescriptorSet, 0, nullptr);
        vkCmdDraw(cb, 3, 1, 0, 0); // fullscreen triangle
        vkCmdEndRenderPass(cb);

        if (vkEndCommandBuffer(cb) != VK_SUCCESS) {
            LOGE("Failed to record command buffer %zu", i);
        }
    }
    LOGI("Command buffers recorded");
}

// ----------------- Staging upload -> inputImage -----------------
void VulkanRenderer::uploadRGBA(int w, int h, const void* data) {
    if (width <= 0 || height <= 0) {
        LOGE("Invalid image data: width=%d height=%d", width, height);
        return;
    }
    createImageResources(width, height);

    // Create images if not created yet or size mismatch
    if (inputImage == VK_NULL_HANDLE || (uint32_t)w != swapchainExtent.width || (uint32_t)h != swapchainExtent.height) {
        // If swapchain extent differs, create images sized to swapchainExtent
        // For simplicity, create images matching swapchain extent
        createImageResources(swapchainExtent.width, swapchainExtent.height);
        recordCommandBuffers(); // re-record to reference new images
    }

    VkDeviceSize imageSize = (VkDeviceSize)w * h * 4;

    // create staging buffer
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = imageSize;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer stagingBuffer;
    if (vkCreateBuffer(device, &bci, nullptr, &stagingBuffer) != VK_SUCCESS) {
        LOGE("Failed to create staging buffer");
        return;
    }
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(device, stagingBuffer, &mr);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory stagingMemory;
    if (vkAllocateMemory(device, &mai, nullptr, &stagingMemory) != VK_SUCCESS) {
        LOGE("Failed to allocate staging memory");
        vkDestroyBuffer(device, stagingBuffer, nullptr);
        return;
    }
    vkBindBufferMemory(device, stagingBuffer, stagingMemory, 0);

    void* dst = nullptr;
    vkMapMemory(device, stagingMemory, 0, imageSize, 0, &dst);
    memcpy(dst, data, (size_t)imageSize);
    vkUnmapMemory(device, stagingMemory);

    // Transition inputImage -> TRANSFER_DST, copy and then transition to SHADER_READ
    VkCommandBuffer cb = beginOneTimeCommands();

    // transition inputImage -> TRANSFER_DST_OPTIMAL
    VkImageMemoryBarrier b1{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b1.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b1.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b1.srcAccessMask = 0;
    b1.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b1.image = inputImage;
    b1.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b1.subresourceRange.baseMipLevel = 0; b1.subresourceRange.levelCount = 1;
    b1.subresourceRange.baseArrayLayer = 0; b1.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b1);

    // copy buffer -> image
    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0,0,0};
    region.imageExtent = { (uint32_t)w, (uint32_t)h, 1 };
    vkCmdCopyBufferToImage(cb, stagingBuffer, inputImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // transition inputImage -> SHADER_READ_ONLY_OPTIMAL
    VkImageMemoryBarrier b2{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b2.image = inputImage;
    b2.subresourceRange = b1.subresourceRange;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b2);

    endOneTimeCommands(cb);

    // cleanup staging
    vkDestroyBuffer(device, stagingBuffer, nullptr);
    vkFreeMemory(device, stagingMemory, nullptr);

    LOGI("uploaded RGBA %dx%d to GPU", w, h);
}

// ----------------- Render / Present -----------------
void VulkanRenderer::renderFrame() {
    if (!device || swapchain == VK_NULL_HANDLE) return;

    vkWaitForFences(device, 1, &inFlightFence, VK_TRUE, UINT64_MAX);
    vkResetFences(device, 1, &inFlightFence);

    uint32_t imageIndex;
    VkResult r = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, imageAvailableSemaphore, VK_NULL_HANDLE, &imageIndex);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        recreateSwapchain(width, height);
        return;
    }

    // submit recorded command buffer for that image
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    VkSemaphore waitSemaphores[] = { imageAvailableSemaphore };
    VkPipelineStageFlags waitStages[] = { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = waitSemaphores;
    si.pWaitDstStageMask = waitStages;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &commandBuffers[imageIndex];
    VkSemaphore signalSemaphores[] = { renderFinishedSemaphore };
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = signalSemaphores;

    if (vkQueueSubmit(queue, 1, &si, inFlightFence) != VK_SUCCESS) {
        LOGE("vkQueueSubmit failed");
    }

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = signalSemaphores;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain;
    pi.pImageIndices = &imageIndex;
    VkResult pres = vkQueuePresentKHR(queue, &pi);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        recreateSwapchain(width, height);
    }
}

// ----------------- Swapchain recreation helpers -----------------
void VulkanRenderer::cleanupSwapchain() {
    // Ensure GPU is idle before destroying swapchain resources
    if (device) {
        vkDeviceWaitIdle(device);
    }

    // Destroy framebuffers
    for (VkFramebuffer fb : framebuffers) {
        if (fb != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, fb, nullptr);
        }
    }
    framebuffers.clear();

    // Destroy image views
    for (VkImageView iv : swapchainImageViews) {
        if (iv != VK_NULL_HANDLE) {
            vkDestroyImageView(device, iv, nullptr);
        }
    }
    swapchainImageViews.clear();

    // Destroy swapchain (if any)
    if (swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }

    // Destroy render pass if you recreate it on swapchain recreation
    if (renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device, renderPass, nullptr);
        renderPass = VK_NULL_HANDLE;
    }

    // Note: do not destroy device, logical device remains
}

void VulkanRenderer::recreateSwapchain(int newWidth, int newHeight) {
    // Guard against zero-size (common when app is backgrounded / not ready)
    if (newWidth <= 0 || newHeight <= 0) {
        // skip recreation until valid size
        LOGI("recreateSwapchain: invalid size %d x %d - skipping", newWidth, newHeight);
        return;
    }

    if (!device || !physicalDevice || surface == VK_NULL_HANDLE) {
        LOGE("recreateSwapchain: missing device/physicalDevice/surface");
        return;
    }

    // Wait for device idle to avoid resources in-use
    vkDeviceWaitIdle(device);

    // Clean up old swapchain-dependent resources
    cleanupSwapchain();

    // Now create swapchain + views + renderpass + framebuffers
    // You likely have helper functions like createSwapchainAndViews, createRenderPassAndFramebuffers.
    // Call them in the correct order. Example calls below — change names to match your code:
    createSwapchainAndViews(newWidth, newHeight);      // must fill swapchainImages/swapchainImageViews and swapchainExtent
    createRenderPassAndFramebuffers();                  // create renderPass and framebuffers (uses swapchainExtent)
    // Recreate or update pipelines that depend on renderPass/swapchainExtent if necessary
    // If your pipelines depend on renderPass, recreate them here (or call your existing function)
    // createDescriptorAndPipelines(); // only if needed

    // Recreate command pool/buffers or re-record existing ones to match new framebuffers
    if (commandPool == VK_NULL_HANDLE) {
        // create your command pool if not already present; otherwise just re-allocate buffers:
        createCommandPoolAndSync();
    } else {
        // free previous command buffers and re-allocate/record
        if (!commandBuffers.empty()) {
            vkFreeCommandBuffers(device, commandPool, static_cast<uint32_t>(commandBuffers.size()), commandBuffers.data());
            commandBuffers.clear();
        }
        // (Re)allocate command buffers sized to framebuffers
        VkCommandBufferAllocateInfo abi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        abi.commandPool = commandPool;
        abi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        abi.commandBufferCount = static_cast<uint32_t>(framebuffers.size());
        commandBuffers.resize(framebuffers.size());
        if (vkAllocateCommandBuffers(device, &abi, commandBuffers.data()) != VK_SUCCESS) {
            LOGE("recreateSwapchain: failed to allocate command buffers");
        }
    }

    // Re-record command buffers to reference new framebuffers
    recordCommandBuffers();

    // update stored width/height
    width = newWidth;
    height = newHeight;

    LOGI("recreateSwapchain: completed %d x %d", newWidth, newHeight);
}

// ----------------- Public control methods -----------------
void VulkanRenderer::onResize(int w, int h) {
    width = w; height = h;
    recreateSwapchain(w, h);
}

void VulkanRenderer::setBrightness(float v) {
    brightness = v;
    LOGI("Set brightness to %f", brightness);
}

// ----------------- Initialization entry -----------------
void VulkanRenderer::initVulkan(int surfaceWidth, int surfaceHeight) {
    // create instance, surface, pick device, create logical device and queue
    createInstance();
    createSurface();
    pickPhysicalDevice();
    createLogicalDevice();

    // create swapchain and views for the surface size
    createSwapchainAndViews(surfaceWidth > 0 ? surfaceWidth : 800, surfaceHeight > 0 ? surfaceHeight : 600);
    createRenderPassAndFramebuffers();
    createCommandPoolAndSync();

    // create descriptors, pipelines, and default image resources sized to swapchain extent
    createDescriptorAndPipelines();
    createImageResources(swapchainExtent.width, swapchainExtent.height);

    // record command buffers for current resources
    recordCommandBuffers();

    LOGI("Vulkan init complete");
}

void VulkanRenderer::cleanup() {
    vkDeviceWaitIdle(device);

    // destroy images & views
    if (inputImageView) vkDestroyImageView(device, inputImageView, nullptr);
    if (inputImage) vkDestroyImage(device, inputImage, nullptr);
    if (inputImageMemory) vkFreeMemory(device, inputImageMemory, nullptr);

    if (processedImageView) vkDestroyImageView(device, processedImageView, nullptr);
    if (processedImage) vkDestroyImage(device, processedImage, nullptr);
    if (processedImageMemory) vkFreeMemory(device, processedImageMemory, nullptr);

    if (graphicsPipeline) vkDestroyPipeline(device, graphicsPipeline, nullptr);
    if (graphicsPipelineLayout) vkDestroyPipelineLayout(device, graphicsPipelineLayout, nullptr);
    if (graphicsDescLayout) vkDestroyDescriptorSetLayout(device, graphicsDescLayout, nullptr);

    if (computePipeline) vkDestroyPipeline(device, computePipeline, nullptr);
    if (computePipelineLayout) vkDestroyPipelineLayout(device, computePipelineLayout, nullptr);
    if (computeDescLayout) vkDestroyDescriptorSetLayout(device, computeDescLayout, nullptr);

    if (sampler) vkDestroySampler(device, sampler, nullptr);

    if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);

    if (commandPool) vkDestroyCommandPool(device, commandPool, nullptr);

    cleanupSwapchain();

    if (imageAvailableSemaphore) vkDestroySemaphore(device, imageAvailableSemaphore, nullptr);
    if (renderFinishedSemaphore) vkDestroySemaphore(device, renderFinishedSemaphore, nullptr);
    if (inFlightFence) vkDestroyFence(device, inFlightFence, nullptr);

    if (device) vkDestroyDevice(device, nullptr);
    if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
    if (instance) vkDestroyInstance(instance, nullptr);

    if (window) {
        ANativeWindow_release(window);
        window = nullptr;
    }

    LOGI("Vulkan cleaned up");
}

// ----------------- JNI bridge functions -----------------
extern "C" JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_initRenderer(JNIEnv* env, jobject, jobject surface, jobject assetManager) {
    ANativeWindow* win = ANativeWindow_fromSurface(env, surface);
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManager);
    if (g_renderer) {
        g_renderer->cleanup();
        delete g_renderer;
        g_renderer = nullptr;
    }
    g_renderer = new VulkanRenderer(win, mgr);
    // we can't know surface size here reliably; use a default and rely on onSurfaceChanged to update.
    try {
        g_renderer->initVulkan(800, 600);
    } catch (const std::exception& ex) {
        LOGE("initVulkan exception: %s", ex.what());
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_onSurfaceChanged(JNIEnv* env, jobject, jint w, jint h) {
    if (g_renderer) {
        try { g_renderer->onResize((int)w, (int)h); } catch (const std::exception& ex) { LOGE("onResize exception: %s", ex.what()); }
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_setBrightness(JNIEnv* env, jobject, jfloat v) {
    if (g_renderer) g_renderer->setBrightness((float)v);
}

extern "C" JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_uploadRGBA(JNIEnv* env, jobject  , jint w, jint h, jobject buffer) {
    if (!g_renderer) return;
    void* ptr = env->GetDirectBufferAddress(buffer);
    if (!ptr) {
        LOGE("uploadRGBA: null direct buffer");
        return;
    }
    try { g_renderer->uploadRGBA(w, h, ptr); }
    catch (const std::exception& ex) { LOGE("uploadRGBA exception: %s", ex.what()); }
}

extern "C" JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_drawFrame(JNIEnv* env, jobject) {
    if (g_renderer) {
        try { g_renderer->renderFrame(); } catch (const std::exception& ex) { LOGE("drawFrame exception: %s", ex.what()); }
    }
}

extern "C" JNIEXPORT void JNICALL Java_com_shidqi_vulkanimageprocessing_NativeBridge_destroy(JNIEnv* env, jobject) {
    if (g_renderer) {
        g_renderer->cleanup();
        delete g_renderer;
        g_renderer = nullptr;
    }
}


