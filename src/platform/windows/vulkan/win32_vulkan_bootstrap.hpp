#pragma once

#include <Windows.h>
#include "vulkan_surface_source.hpp"
#include "vulkan_context.hpp"
#include "vulkan_renderer_2d.hpp"
#include <memory>
#include <string>
#include <vector>

namespace helengine::windows {
    /// Owns the native Win32 surface for the shared Helengine Vulkan renderer.
    /// The hidden frame harness uses the same off-screen color target without creating a swapchain.
    class Win32VulkanBootstrap final : public vulkan::VulkanSurfaceSource {
    public:
        /// Creates the context after the window and destroys it after the two Core managers.
        Win32VulkanBootstrap(HWND window, int width, int height, const std::string& shaders, bool offscreen, bool uncapped);
        ~Win32VulkanBootstrap() override;
        Win32VulkanBootstrap(const Win32VulkanBootstrap&) = delete;
        Win32VulkanBootstrap& operator=(const Win32VulkanBootstrap&) = delete;

        /// Creates a surface for device selection on this window.
        VkSurfaceKHR Create(VkInstance instance) override;
        /// Retires the surface after all device resources, while the instance still exists.
        void Destroy(VkInstance instance, VkSurfaceKHR surface) noexcept override;
        /// Borrows the same render target for the 2D and 3D Core managers.
        vulkan::VulkanRenderer2D& GetRenderer() const { return *Renderer; }
        /// Returns the actual rendered width in pixels.
        int GetWidth() const { return static_cast<int>(Renderer->GetWidth()); }
        /// Returns the actual rendered height in pixels.
        int GetHeight() const { return static_cast<int>(Renderer->GetHeight()); }
        /// Returns the driver-reported device name selected for this window.
        const char* GetDeviceName() const { return Context->GetProperties().deviceName; }
        /// Copies only a completed game color image on an explicit request. No simulation or draw occurs.
        std::vector<uint8_t> ReadBgra(int& width, int& height);
        /// Returns true only for a frame submitted successfully to the window's presentation queue.
        bool Present();

    private:
        /// Records the blit after the final overlay in the same submission. The window loop still owns presentation.
        void FinishOutput(VkCommandBuffer commands);
        /// Resizes the presentable images to the actual surface extent. Returns false for a minimized window.
        bool Recreate();
        /// Frees the swapchain and its image-specific completion semaphores after queue retirement.
        void ReleaseSwapchain() noexcept;
        /// Selects the requested mode from the physical device's surface capabilities.
        VkPresentModeKHR ChoosePresentMode() const;

        HWND Window;
        bool Uncapped;
        std::unique_ptr<vulkan::VulkanContext> Context;
        std::unique_ptr<vulkan::VulkanRenderer2D> Renderer;
        VkSwapchainKHR Swapchain = VK_NULL_HANDLE;
        VkExtent2D Extent {};
        VkSemaphore Acquired = VK_NULL_HANDLE;
        /// Tracks whether the final output already consumed its commands, including a resize without a present.
        enum class PendingFrame { None, Ready, Resized };
        PendingFrame Prepared = PendingFrame::None;
        uint32_t PreparedImage = 0;
        bool RecreateAfterPresent = false;
        std::vector<VkImage> Images;
        std::vector<VkSemaphore> Ready;
    };
}
