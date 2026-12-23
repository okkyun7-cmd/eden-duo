// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <vector>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Layout {
struct FramebufferLayout;
}

namespace Vulkan {

class Device;
class Scheduler;

class Swapchain {
public:
    explicit Swapchain(
        VkSurfaceKHR_T* surface,
        const Device& device,
        Scheduler& scheduler,
        u32 width,
        u32 height,
        bool dsmod_aux = false);
    ~Swapchain();

    /// Creates (or recreates) the swapchain with a given size.
    void Create(
        VkSurfaceKHR_T* surface,
        u32 width,
        u32 height);

    /// Acquires the next image in the swapchain, waits as needed.
    bool AcquireNextImage();

    /// Presents the rendered image to the swapchain.
    void Present(VkSemaphore render_semaphore, u64 fg_hold_ns = 0);

    [[nodiscard]] f64 ConsumeLastAcquireWaitS() noexcept {
        return last_acquire_wait_s.exchange(0.0, std::memory_order_relaxed);
    }

    [[nodiscard]] bool ConsumeFgPacerReset() noexcept {
        return fg_pacer_reset_req.exchange(false, std::memory_order_relaxed);
    }

    /// Returns true when the swapchain needs to be recreated.
    bool NeedsRecreation() const {
        return IsSubOptimal() || NeedsPresentModeUpdate();
    }

    /// Returns true when the swapchain is outdated.
    bool IsOutDated() const {
        return is_outdated;
    }

    /// Returns true when the swapchain is suboptimal.
    bool IsSubOptimal() const {
        return is_suboptimal;
    }

    VkExtent2D GetSize() const {
        return extent;
    }

    std::size_t GetImageCount() const {
        return image_count;
    }

    std::size_t GetImageIndex() const {
        return image_index;
    }

    std::size_t GetFrameIndex() const {
        return frame_index;
    }

    VkImage GetImageIndex(std::size_t index) const {
        return images[index];
    }

    VkImage CurrentImage() const {
        return images[image_index];
    }

    VkFormat GetImageViewFormat() const {
        return image_view_format;
    }

    VkFormat GetImageFormat() const {
        return surface_format.format;
    }

    VkSemaphore CurrentPresentSemaphore() const {
        return *present_semaphores[frame_index];
    }

    VkSemaphore CurrentRenderSemaphore() const {
        return *render_semaphores[image_index];
    }

    u32 GetWidth() const {
        return width;
    }

    u32 GetHeight() const {
        return height;
    }

    VkExtent2D GetExtent() const {
        return extent;
    }

private:
    void CreateSwapchain(const VkSurfaceCapabilitiesKHR& capabilities);

    /// The DSMod second screen: stamp every present slightly ahead (see Present).
    bool explicit_present_time{};
    u32 present_id{};
    bool fg_timing_inited{};
    bool fg_timing_log_on{};
    bool fg_timing_force_off{};
    bool fg_timing_force_on{};
    bool fg_timing_auto_off{};
    u64 fg_refresh_ns{8'333'333ULL};
    u64 fg_last_desired_ns{};
    u64 fg_last_actual_ns{};
    u64 fg_auto_win_start_ns{};
    u64 fg_auto_win_sum_ns{};
    u32 fg_auto_win_n{};
    u32 fg_auto_win_late{};
    u32 fg_auto_win_b25{};
    u64 fg_auto_good_start_ns{};
    u64 fg_auto_last_on_ns{};
    u64 fg_auto_recover_ns{2'000'000'000ULL};
    std::atomic<f64> last_acquire_wait_s{0.0};
    std::atomic<bool> fg_pacer_reset_req{false};
    u32 fg_stat_n{};
    u32 fg_stat_b8{};
    u32 fg_stat_b16{};
    u32 fg_stat_b25{};
    u32 fg_stat_late{};
    u64 fg_stat_sum_ns{};
    PFN_vkGetRefreshCycleDurationGOOGLE pfn_get_refresh_cycle{};
    PFN_vkGetPastPresentationTimingGOOGLE pfn_get_past_timing{};
    void InitFgDisplayTiming();
    void PollFgPastTimings();
    void CreateSemaphores();
    void CreateImageViews();

    void Destroy();

    bool NeedsPresentModeUpdate() const;

    VkSurfaceKHR_T* surface;

    const Device& device;
    Scheduler& scheduler;

    vk::SwapchainKHR swapchain;

    std::size_t image_count{};
    std::vector<VkImage> images;
    std::vector<u64> resource_ticks;
    std::vector<vk::Semaphore> present_semaphores;
    std::vector<vk::Semaphore> render_semaphores;

    u32 width;
    u32 height;

    u32 image_index{};
    u32 frame_index{};

    VkFormat image_view_format{};
    VkExtent2D extent{};
    VkPresentModeKHR present_mode{};
    VkSurfaceFormatKHR surface_format{};
    bool has_imm{false};
    bool has_mailbox{false};
    bool has_fifo_relaxed{false};

    bool is_outdated{};
    bool is_suboptimal{};
};

} // namespace Vulkan
