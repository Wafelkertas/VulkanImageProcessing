//
// Created by Shidqi Akram on 20/08/25.
//

#pragma once

#include <android/native_window.h>
#include <android/asset_manager.h>
#include <vulkan/vulkan.h>
#include <vector>
#include <cstdint>

class VulkanRenderer {
public:
    VulkanRenderer(ANativeWindow* win, AAssetManager* mgr);
    ~VulkanRenderer();

    // lifecycle
    void initVulkan(int surfaceWidth = 0, int surfaceHeight = 0);
    void onResize(int w, int h);
    void setBrightness(float v);
    void uploadRGBA(int w, int h, const void* data); // data is RGBA8, row-major
    void renderFrame();
    void cleanup();

private:
    // basic handles
    ANativeWindow* window;
    AAssetManager* assets;

    // swapchain + device
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamilyIndex = 0;

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchainImageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D swapchainExtent{0,0};
    std::vector<VkImage> swapchainImages;
    std::vector<VkImageView> swapchainImageViews;

    // renderpass / framebuffers
    VkRenderPass renderPass = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> framebuffers;

    // command pool & buffers
    VkCommandPool commandPool = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> commandBuffers;

    // sync
    VkSemaphore imageAvailableSemaphore = VK_NULL_HANDLE;
    VkSemaphore renderFinishedSemaphore = VK_NULL_HANDLE;
    VkFence inFlightFence = VK_NULL_HANDLE;

    // compute resources
    VkDescriptorSetLayout computeDescLayout = VK_NULL_HANDLE;
    VkPipelineLayout computePipelineLayout = VK_NULL_HANDLE;
    VkPipeline computePipeline = VK_NULL_HANDLE;

    // graphics resources
    VkDescriptorSetLayout graphicsDescLayout = VK_NULL_HANDLE;
    VkPipelineLayout graphicsPipelineLayout = VK_NULL_HANDLE;
    VkPipeline graphicsPipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;

    // descriptors
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet computeDescriptorSet = VK_NULL_HANDLE;
    VkDescriptorSet graphicsDescriptorSet = VK_NULL_HANDLE;

    // images used for compute/graphics
    VkImage inputImage = VK_NULL_HANDLE;
    VkDeviceMemory inputImageMemory = VK_NULL_HANDLE;
    VkImageView inputImageView = VK_NULL_HANDLE;

    VkImage processedImage = VK_NULL_HANDLE;
    VkDeviceMemory processedImageMemory = VK_NULL_HANDLE;
    VkImageView processedImageView = VK_NULL_HANDLE;

    // state
    int width = 0;
    int height = 0;
    float brightness = 1.0f;

    // helpers
    void createInstance();
    void createSurface();
    void pickPhysicalDevice();
    void createLogicalDevice();
    void createSwapchainAndViews(int surfaceWidth, int surfaceHeight);
    void createRenderPassAndFramebuffers();
    void createCommandPoolAndSync();
    void createDescriptorAndPipelines();
    void createImageResources(uint32_t w, uint32_t h);
    void recordCommandBuffers();
    void cleanupSwapchain();
    void recreateSwapchain(int w, int h);

    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props);
    VkCommandBuffer beginOneTimeCommands();
    void endOneTimeCommands(VkCommandBuffer cb);

    // shader helpers
    std::vector<char> loadAssetAsVector(const char* name);
    VkShaderModule createShaderModuleFromAsset(const char* assetName);
};