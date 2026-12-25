#include "win32_vulkan_bootstrap.hpp"
#include "vulkan_frame_trace_scope.hpp"
#include <vulkan/vulkan_win32.h>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace helengine::windows {
    using vulkan::VulkanContext;

    Win32VulkanBootstrap::Win32VulkanBootstrap(HWND window, int width, int height, const std::string& shaders, bool offscreen, bool uncapped)
        : Window(window), Uncapped(uncapped) {
        if (!window || width <= 0 || height <= 0) {
            throw std::invalid_argument("Vulkan requires a valid Win32 window and positive dimensions.");
        }
        const std::array<const char*, 2> extensions { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
        const auto requested = offscreen ? std::span<const char* const>{} : std::span<const char* const>{extensions};
        Context = std::make_unique<VulkanContext>(requested, false, VK_API_VERSION_1_2, offscreen ? nullptr : this);
        Renderer = std::make_unique<vulkan::VulkanRenderer2D>(*Context, width, height, shaders);
        if (!offscreen) {
            Renderer->SetFinalOutputSubmission([this](VkCommandBuffer commands) { FinishOutput(commands); });
            VkSemaphoreCreateInfo info { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
            VulkanContext::Require(vkCreateSemaphore(Context->GetDevice(), &info, nullptr, &Acquired), "vkCreateSemaphore(acquire)");
        }
    }

    Win32VulkanBootstrap::~Win32VulkanBootstrap() {
        vkDeviceWaitIdle(Context->GetDevice());
        ReleaseSwapchain();
        if (Acquired) { vkDestroySemaphore(Context->GetDevice(), Acquired, nullptr); }
    }

    VkSurfaceKHR Win32VulkanBootstrap::Create(VkInstance instance) {
        VkWin32SurfaceCreateInfoKHR info { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
        info.hwnd = Window;
        info.hinstance = GetModuleHandleW(nullptr);
        VkSurfaceKHR surface {};
        VulkanContext::Require(vkCreateWin32SurfaceKHR(instance, &info, nullptr, &surface), "vkCreateWin32SurfaceKHR");
        return surface;
    }

    void Win32VulkanBootstrap::Destroy(VkInstance instance, VkSurfaceKHR surface) noexcept {
        vkDestroySurfaceKHR(instance, surface, nullptr);
    }

    void Win32VulkanBootstrap::ReleaseSwapchain() noexcept {
        for (VkSemaphore semaphore : Ready) {
            if (semaphore) { vkDestroySemaphore(Context->GetDevice(), semaphore, nullptr); }
        }
        Ready.clear();
        Images.clear();
        if (Swapchain) { vkDestroySwapchainKHR(Context->GetDevice(), Swapchain, nullptr); }
        Swapchain = VK_NULL_HANDLE;
        Extent = {};
    }

    VkPresentModeKHR Win32VulkanBootstrap::ChoosePresentMode() const {
        if (!Uncapped) { return VK_PRESENT_MODE_FIFO_KHR; }
        uint32_t count = 0;
        VulkanContext::Require(vkGetPhysicalDeviceSurfacePresentModesKHR(Context->GetPhysicalDevice(), Context->GetSurface(), &count, nullptr), "vkGetPhysicalDeviceSurfacePresentModesKHR(count)");
        std::vector<VkPresentModeKHR> modes(count);
        VulkanContext::Require(vkGetPhysicalDeviceSurfacePresentModesKHR(Context->GetPhysicalDevice(), Context->GetSurface(), &count, modes.data()), "vkGetPhysicalDeviceSurfacePresentModesKHR");
        for (VkPresentModeKHR requested : { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR }) {
            if (std::find(modes.begin(), modes.end(), requested) != modes.end()) { return requested; }
        }
        throw std::runtime_error("Uncapped Vulkan presentation requested, but the Win32 surface exposes neither immediate nor mailbox mode.");
    }

    bool Win32VulkanBootstrap::Recreate() {
        const VkPhysicalDevice physical = Context->GetPhysicalDevice();
        const VkSurfaceKHR surface = Context->GetSurface();
        VkSurfaceCapabilitiesKHR caps {};
        VulkanContext::Require(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps), "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)) {
            throw std::runtime_error("Win32 Vulkan presentation requires an opaque transfer destination.");
        }
        VkExtent2D size = caps.currentExtent;
        if (size.width == UINT32_MAX) {
            size.width = std::clamp(Renderer->GetWidth(), caps.minImageExtent.width, caps.maxImageExtent.width);
            size.height = std::clamp(Renderer->GetHeight(), caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (!size.width || !size.height || size.width != Renderer->GetWidth() || size.height != Renderer->GetHeight()) { return false; }
        uint32_t count = 0;
        VulkanContext::Require(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr), "vkGetPhysicalDeviceSurfaceFormatsKHR(count)");
        std::vector<VkSurfaceFormatKHR> formats(count);
        VulkanContext::Require(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()), "vkGetPhysicalDeviceSurfaceFormatsKHR");
        const auto selected = std::find_if(formats.begin(), formats.end(), [](const VkSurfaceFormatKHR& format) {
            return format.format == VK_FORMAT_B8G8R8A8_UNORM && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        });
        if (selected == formats.end()) { throw std::runtime_error("No BGRA8_UNORM/sRGB Vulkan surface on this Windows device."); }
        VkFormatProperties target {}, source {};
        vkGetPhysicalDeviceFormatProperties(physical, selected->format, &target);
        vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8G8B8A8_UNORM, &source);
        if (!(target.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) || !(source.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT)) {
            throw std::runtime_error("Win32 Vulkan device cannot blit the native RGBA game target to BGRA presentation.");
        }
        VkSwapchainCreateInfoKHR create { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
        create.surface = surface;
        create.minImageCount = caps.minImageCount + 1;
        if (caps.maxImageCount) { create.minImageCount = std::min(create.minImageCount, caps.maxImageCount); }
        create.imageFormat = selected->format;
        create.imageColorSpace = selected->colorSpace;
        create.imageExtent = size;
        create.imageArrayLayers = 1;
        create.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        create.preTransform = caps.currentTransform;
        create.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        create.presentMode = ChoosePresentMode();
        create.clipped = VK_TRUE;
        create.oldSwapchain = Swapchain;
        const uint32_t queues[] = { Context->GetQueueFamily(), Context->GetPresentQueueFamily() };
        if (queues[0] != queues[1]) {
            create.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
            create.queueFamilyIndexCount = 2;
            create.pQueueFamilyIndices = queues;
        }
        VkDevice device = Context->GetDevice();
        VulkanContext::Require(vkDeviceWaitIdle(device), "vkDeviceWaitIdle(resize)");
        VkSwapchainKHR replacement {};
        VulkanContext::Require(vkCreateSwapchainKHR(device, &create, nullptr, &replacement), "vkCreateSwapchainKHR");
        ReleaseSwapchain();
        Swapchain = replacement;
        Extent = size;
        VulkanContext::Require(vkGetSwapchainImagesKHR(device, Swapchain, &count, nullptr), "vkGetSwapchainImagesKHR(count)");
        Images.resize(count);
        VulkanContext::Require(vkGetSwapchainImagesKHR(device, Swapchain, &count, Images.data()), "vkGetSwapchainImagesKHR");
        // A present wait semaphore can be reused only after acquiring that same image again.
        Ready.resize(count, VK_NULL_HANDLE);
        VkSemaphoreCreateInfo info { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        for (auto& semaphore : Ready) {
            VulkanContext::Require(vkCreateSemaphore(device, &info, nullptr, &semaphore), "vkCreateSemaphore(present)");
        }
        return true;
    }

    void Win32VulkanBootstrap::FinishOutput(VkCommandBuffer commands) {
        if (Prepared != PendingFrame::None) { throw std::logic_error("Vulkan output was finalized twice before presentation."); }
        if (!Swapchain || Extent.width != Renderer->GetWidth() || Extent.height != Renderer->GetHeight()) {
            if (!Recreate()) {
                Context->SubmitAndWait(commands);
                Prepared = PendingFrame::Resized;
                return;
            }
        }
        uint32_t index = 0;
        vulkan::VulkanFrameTraceScope acquireTrace("Host.AcquireImage");
        const auto acquired = vkAcquireNextImageKHR(Context->GetDevice(), Swapchain, UINT64_MAX, Acquired, VK_NULL_HANDLE, &index);
        acquireTrace.Finish();
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
            Context->SubmitAndWait(commands);
            Recreate();
            Prepared = PendingFrame::Resized;
            return;
        }
        if (acquired != VK_SUBOPTIMAL_KHR) { VulkanContext::Require(acquired, "vkAcquireNextImageKHR"); }
        VkImageMemoryBarrier barrier { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = Images.at(index);
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkImageBlit blit {};
        blit.srcSubresource = blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        blit.srcOffsets[1] = blit.dstOffsets[1] = { GetWidth(), GetHeight(), 1 };
        vkCmdBlitImage(commands, Renderer->GetOutputImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Images[index],
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        Context->SubmitAndWait(commands, Acquired, Ready[index]);
        PreparedImage = index;
        RecreateAfterPresent = acquired == VK_SUBOPTIMAL_KHR;
        Prepared = PendingFrame::Ready;
    }

    bool Win32VulkanBootstrap::Present() {
        if (!Context->GetSurface()) { throw std::logic_error("Offscreen Vulkan frames cannot count as presentations."); }
        if (Prepared == PendingFrame::None) { FinishOutput(Context->BeginCommands()); }
        const auto submitted = Prepared;
        Prepared = PendingFrame::None;
        if (submitted == PendingFrame::Resized) { return false; }
        const uint32_t index = PreparedImage;
        VkPresentInfoKHR present { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &Ready[index];
        present.swapchainCount = 1;
        present.pSwapchains = &Swapchain;
        present.pImageIndices = &index;
        vulkan::VulkanFrameTraceScope presentTrace("Host.QueuePresent");
        const auto result = vkQueuePresentKHR(Context->GetPresentQueue(), &present);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) { Recreate(); return false; }
        if (result != VK_SUBOPTIMAL_KHR) { VulkanContext::Require(result, "vkQueuePresentKHR"); }
        if (result == VK_SUBOPTIMAL_KHR || RecreateAfterPresent) { Recreate(); }
        return true;
    }

    std::vector<uint8_t> Win32VulkanBootstrap::ReadBgra(int& width, int& height) {
        width = GetWidth();
        height = GetHeight();
        const size_t bytes = static_cast<size_t>(width) * height * 4;
        std::vector<uint8_t> pixels(bytes);
        vulkan::GpuBuffer readback(*Context, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkBufferImageCopy copy {};
        copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copy.imageExtent = { Renderer->GetWidth(), Renderer->GetHeight(), 1 };
        VkCommandBuffer commands = Context->BeginCommands();
        vkCmdCopyImageToBuffer(commands, Renderer->GetOutputImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.Get(), 1, &copy);
        Context->SubmitAndWait(commands);
        const auto* rgba = static_cast<const uint8_t*>(readback.Map());
        for (size_t i = 0; i < bytes; i += 4) {
            pixels[i] = rgba[i+2];
            pixels[i+1] = rgba[i+1];
            pixels[i+2] = rgba[i];
            pixels[i+3] = rgba[i+3];
        }
        readback.Unmap();
        return pixels;
    }
}
