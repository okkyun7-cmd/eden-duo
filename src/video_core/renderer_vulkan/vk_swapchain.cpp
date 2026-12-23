// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

#ifdef __ANDROID__
#include <android/api-level.h>
#include <android/log.h>
#include <sys/stat.h>
#endif

#include "common/logging.h"
#include "common/settings.h"
#include "common/settings_enums.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"
#include "vulkan/vulkan_core.h"

namespace Vulkan {

namespace {

VkSurfaceFormatKHR ChooseSwapSurfaceFormat(vk::Span<VkSurfaceFormatKHR> formats) {
    if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
        VkSurfaceFormatKHR format;
        format.format = VK_FORMAT_B8G8R8A8_UNORM;
        format.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        return format;
    }
    const auto& found = std::find_if(formats.begin(), formats.end(), [](const auto& format) {
        return format.format == VK_FORMAT_B8G8R8A8_UNORM &&
               format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    });
    return found != formats.end() ? *found : formats[0];
}

static VkPresentModeKHR ChooseSwapPresentMode(bool has_imm, bool has_mailbox,
                                              bool has_fifo_relaxed) {
    // Mailbox doesn't lock the application like FIFO (vsync)
    // FIFO present mode locks the framerate to the monitor's refresh rate
    Settings::VSyncMode setting = [has_imm, has_mailbox]() {
        // Choose Mailbox or Immediate if unlocked and those modes are supported
        const auto mode = Settings::values.vsync_mode.GetValue();
        if (Settings::values.frame_gen.GetValue()) {
            return mode == Settings::VSyncMode::FifoRelaxed ? mode : Settings::VSyncMode::Fifo;
        }
        if (Settings::values.use_speed_limit.GetValue() &&
            Settings::values.current_speed_mode.GetValue() != Settings::SpeedMode::Turbo) {
            return mode;
        }
        switch (mode) {
        case Settings::VSyncMode::Fifo:
        case Settings::VSyncMode::FifoRelaxed:
            if (has_mailbox) {
                return Settings::VSyncMode::Mailbox;
            } else if (has_imm) {
                return Settings::VSyncMode::Immediate;
            }
            [[fallthrough]];
        default:
            return mode;
        }
    }();
    if (setting == Settings::VSyncMode::Immediate && !has_imm) {
        setting = Settings::VSyncMode::Mailbox;
    }
    if ((setting == Settings::VSyncMode::Mailbox && !has_mailbox) ||
        (setting == Settings::VSyncMode::FifoRelaxed && !has_fifo_relaxed)) {
        setting = Settings::VSyncMode::Fifo;
    }

    switch (setting) {
    case Settings::VSyncMode::Immediate:
        return VK_PRESENT_MODE_IMMEDIATE_KHR;
    case Settings::VSyncMode::Mailbox:
        return VK_PRESENT_MODE_MAILBOX_KHR;
    case Settings::VSyncMode::Fifo:
        return VK_PRESENT_MODE_FIFO_KHR;
    case Settings::VSyncMode::FifoRelaxed:
        return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
    default:
        return VK_PRESENT_MODE_FIFO_KHR;
    }
}

VkExtent2D ChooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities, u32 width, u32 height) {
    constexpr auto undefined_size{(std::numeric_limits<u32>::max)()};
    if (capabilities.currentExtent.width != undefined_size) {
        return capabilities.currentExtent;
    }
    VkExtent2D extent;
    extent.width = (std::max)(capabilities.minImageExtent.width,
                            (std::min)(capabilities.maxImageExtent.width, width));
    extent.height = (std::max)(capabilities.minImageExtent.height,
                             (std::min)(capabilities.maxImageExtent.height, height));
    return extent;
}

VkCompositeAlphaFlagBitsKHR ChooseAlphaFlags(const VkSurfaceCapabilitiesKHR& capabilities) {
    if (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) {
        return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    } else if (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) {
        return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    } else {
        LOG_ERROR(Render_Vulkan, "Unknown composite alpha flags value {:#x}",
                  capabilities.supportedCompositeAlpha);
        return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    }
}

} // Anonymous namespace

Swapchain::Swapchain(
    VkSurfaceKHR_T* surface_,
    const Device& device_,
    Scheduler& scheduler_,
    u32 width_,
    u32 height_,
    bool dsmod_aux)
    : surface(surface_)
    , device{device_}
    , scheduler{scheduler_}
{
#ifdef __ANDROID__
    explicit_present_time = dsmod_aux;
#else
    (void)dsmod_aux;
#endif
    Create(surface, width_, height_);
}

Swapchain::~Swapchain() = default;

void Swapchain::Create(
    VkSurfaceKHR_T* surface_,
    u32 width_,
    u32 height_)
{
    is_outdated = false;
    is_suboptimal = false;
    width = width_;
    height = height_;
    surface = surface_;

    const auto physical_device = device.GetPhysical();
    const auto capabilities{physical_device.GetSurfaceCapabilitiesKHR(VkSurfaceKHR(surface))};
    if (capabilities.maxImageExtent.width == 0 || capabilities.maxImageExtent.height == 0) {
        return;
    }

    Destroy();

    CreateSwapchain(capabilities);
    CreateSemaphores();

    resource_ticks.clear();
    resource_ticks.resize(image_count);
}

bool Swapchain::AcquireNextImage() {
    const auto acq_t0 = std::chrono::steady_clock::now();
    const VkResult result = device.GetLogical().AcquireNextImageKHR(
        *swapchain, (std::numeric_limits<u64>::max)(), *present_semaphores[frame_index],
        VK_NULL_HANDLE, &image_index);
    const f64 acq_s = std::chrono::duration<f64>(std::chrono::steady_clock::now() - acq_t0).count();
    last_acquire_wait_s.store(acq_s, std::memory_order_relaxed);
    switch (result) {
    case VK_SUCCESS:
        break;
    case VK_SUBOPTIMAL_KHR:
        is_suboptimal = true;
        break;
    case VK_ERROR_OUT_OF_DATE_KHR:
        is_outdated = true;
        break;
    case VK_ERROR_SURFACE_LOST_KHR:
        vk::Check(result);
        break;
    default:
        LOG_ERROR(Render_Vulkan, "vkAcquireNextImageKHR returned {}", string_VkResult(result));
        break;
    }

    // With async presentation this runs on the present thread. Scheduler::Wait flushes when the
    // tick has not been submitted yet, and flushing from here races with the GPU thread that is
    // recording into the same chunk. Only wait for ticks that have already been submitted.
    const u64 resource_tick = resource_ticks[image_index];
    const u64 wait_tick = resource_tick < scheduler.CurrentTick() ? resource_tick : 0;

    const auto wait_with_frame_pacing = [this, wait_tick] {
    switch (Settings::values.frame_pacing_mode.GetValue()) {
    case Settings::FramePacingMode::Target_Auto:
        scheduler.Wait(wait_tick);
        break;
    case Settings::FramePacingMode::Target_30:
        scheduler.Wait(wait_tick, 30.0);
        break;
    case Settings::FramePacingMode::Target_60:
        scheduler.Wait(wait_tick, 60.0);
        break;
    case Settings::FramePacingMode::Target_90:
        scheduler.Wait(wait_tick, 90.0);
        break;
    case Settings::FramePacingMode::Target_120:
        scheduler.Wait(wait_tick, 120.0);
        break;
    }
    };

#ifdef __ANDROID__
    if (android_get_device_api_level() >= 30) {
        scheduler.Wait(wait_tick);
    } else {
        wait_with_frame_pacing();
    }
#else
    wait_with_frame_pacing();
#endif

    resource_ticks[image_index] = scheduler.CurrentTick();

    return is_suboptimal || is_outdated;
}

void Swapchain::InitFgDisplayTiming() {
    if (fg_timing_inited) {
        return;
    }
    fg_timing_inited = true;
    fg_last_desired_ns = 0;
    fg_last_actual_ns = 0;
    fg_auto_win_start_ns = 0;
    fg_auto_win_sum_ns = 0;
    fg_auto_win_n = fg_auto_win_late = fg_auto_win_b25 = 0;
    fg_auto_good_start_ns = 0;
    fg_auto_last_on_ns = 0;
    fg_auto_recover_ns = 2'000'000'000ULL;
    fg_timing_auto_off = false;
    fg_stat_n = fg_stat_b8 = fg_stat_b16 = fg_stat_b25 = fg_stat_late = 0;
    fg_stat_sum_ns = 0;
#ifdef __ANDROID__
    struct stat st {};
    fg_timing_log_on =
        (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_timing_log_on", &st) == 0);
    fg_timing_force_off =
        (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_timing_off", &st) == 0);
    fg_timing_force_on =
        (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_timing_on", &st) == 0);
#endif
    if (!device.IsGoogleDisplayTimingEnabled()) {
        return;
    }
    const auto& dld = device.GetDispatchLoader();
    const VkDevice vk_dev = *device.GetLogical();
    if (dld.vkGetDeviceProcAddr) {
        pfn_get_refresh_cycle = reinterpret_cast<PFN_vkGetRefreshCycleDurationGOOGLE>(
            dld.vkGetDeviceProcAddr(vk_dev, "vkGetRefreshCycleDurationGOOGLE"));
        pfn_get_past_timing = reinterpret_cast<PFN_vkGetPastPresentationTimingGOOGLE>(
            dld.vkGetDeviceProcAddr(vk_dev, "vkGetPastPresentationTimingGOOGLE"));
    }
    if (pfn_get_refresh_cycle && *swapchain) {
        VkRefreshCycleDurationGOOGLE rcd{};
        if (pfn_get_refresh_cycle(vk_dev, *swapchain, &rcd) == VK_SUCCESS &&
            rcd.refreshDuration >= 4'000'000ULL && rcd.refreshDuration <= 34'000'000ULL) {
            fg_refresh_ns = rcd.refreshDuration;
        }
    }
}

void Swapchain::PollFgPastTimings() {
    if (!pfn_get_past_timing || !*swapchain) {
        return;
    }
    VkPastPresentationTimingGOOGLE pt[16];
    u32 n = 16;
    if (pfn_get_past_timing(*device.GetLogical(), *swapchain, &n, pt) != VK_SUCCESS || n == 0) {
        return;
    }
    const u64 now_ns = static_cast<u64>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    if (fg_auto_win_start_ns == 0) {
        fg_auto_win_start_ns = now_ns;
    }
    for (u32 i = 0; i < n; ++i) {
        const u64 act = pt[i].actualPresentTime;
        const u64 des = pt[i].desiredPresentTime;
        if (des > 0 && act > des + fg_refresh_ns) {
            ++fg_stat_late;
            ++fg_auto_win_late;
        }
        if (fg_last_actual_ns > 0 && act > fg_last_actual_ns) {
            const u64 dt = act - fg_last_actual_ns;
            if (dt < 200'000'000ULL) {
                ++fg_stat_n;
                fg_stat_sum_ns += dt;
                ++fg_auto_win_n;
                fg_auto_win_sum_ns += dt;
                if (dt < 12'500'000ULL) {
                    ++fg_stat_b8;
                } else if (dt < 20'800'000ULL) {
                    ++fg_stat_b16;
                } else {
                    ++fg_stat_b25;
                    ++fg_auto_win_b25;
                }
            }
        }
        fg_last_actual_ns = act;
    }
    // Auto display-timing switch (0.5s window):
    // ON -> auto OFF when late >= 20% or b25+ >= 25%;
    // auto OFF -> ON after fg_auto_recover_ns (2s, escalated to 10s on quick re-trip) of avg <= 17.5ms & b25+ < 5%.
    if (!fg_timing_force_off && !fg_timing_force_on && fg_auto_win_n >= 16 &&
        now_ns >= fg_auto_win_start_ns + 500'000'000ULL) {
        if (!fg_timing_auto_off) {
            if (fg_auto_win_late * 5 >= fg_auto_win_n || fg_auto_win_b25 * 4 >= fg_auto_win_n) {
                fg_timing_auto_off = true;
                fg_last_desired_ns = 0;
                fg_auto_good_start_ns = 0;
                fg_pacer_reset_req.store(true, std::memory_order_relaxed);
                if (fg_auto_last_on_ns > 0 && now_ns - fg_auto_last_on_ns < 5'000'000'000ULL) {
                    fg_auto_recover_ns = 10'000'000'000ULL;
                } else {
                    fg_auto_recover_ns = 2'000'000'000ULL;
                }
#ifdef __ANDROID__
                if (fg_timing_log_on) {
                    const double inv = 100.0 / static_cast<double>(fg_auto_win_n);
                    __android_log_print(ANDROID_LOG_ERROR, "EdenFG",
                                        "FG_TIMING auto->OFF (late=%.1f%% b25+=%.1f%% recover=%.0fs)",
                                        fg_auto_win_late * inv, fg_auto_win_b25 * inv,
                                        static_cast<double>(fg_auto_recover_ns) / 1e9);
                }
#endif
            }
        } else {
            const u64 avg_ns = fg_auto_win_sum_ns / fg_auto_win_n;
            const bool stable = (avg_ns <= 17'500'000ULL) && (fg_auto_win_b25 * 20 < fg_auto_win_n);
            if (stable) {
                if (fg_auto_good_start_ns == 0) {
                    fg_auto_good_start_ns = now_ns;
                } else if (now_ns - fg_auto_good_start_ns >= fg_auto_recover_ns) {
                    fg_timing_auto_off = false;
                    fg_auto_last_on_ns = now_ns;
                    fg_last_desired_ns = 0;
                    fg_auto_good_start_ns = 0;
#ifdef __ANDROID__
                    if (fg_timing_log_on) {
                        const double inv = 100.0 / static_cast<double>(fg_auto_win_n);
                        __android_log_print(ANDROID_LOG_ERROR, "EdenFG",
                                            "FG_TIMING auto->ON (avg=%.2fms b25+=%.1f%%)",
                                            static_cast<double>(avg_ns) / 1e6,
                                            fg_auto_win_b25 * inv);
                    }
#endif
                }
            } else {
                fg_auto_good_start_ns = 0;
            }
        }
        fg_auto_win_start_ns = now_ns;
        fg_auto_win_sum_ns = 0;
        fg_auto_win_n = fg_auto_win_late = fg_auto_win_b25 = 0;
    }
#ifdef __ANDROID__
    if (fg_timing_log_on && fg_stat_n >= 120) {
        const double inv = 100.0 / static_cast<double>(fg_stat_n);
        const double avg_ms = static_cast<double>(fg_stat_sum_ns) / (static_cast<double>(fg_stat_n) * 1e6);
        const double fps = avg_ms > 0.0 ? 1000.0 / avg_ms : 0.0;
        __android_log_print(
            ANDROID_LOG_ERROR, "EdenFG",
            "FG_TIMING mode=%s n=%u fps=%.2f avg=%.2fms b8=%.1f%% b16=%.1f%% b25+=%.1f%% late=%u refresh=%.2fms",
            fg_timing_auto_off ? "auto-OFF" : (fg_timing_force_on ? "force-ON" : "ON"),
            fg_stat_n, fps, avg_ms, fg_stat_b8 * inv, fg_stat_b16 * inv, fg_stat_b25 * inv,
            fg_stat_late, static_cast<double>(fg_refresh_ns) / 1e6);
        fg_stat_n = fg_stat_b8 = fg_stat_b16 = fg_stat_b25 = fg_stat_late = 0;
        fg_stat_sum_ns = 0;
    }
#endif
}

void Swapchain::Present(VkSemaphore render_semaphore, u64 fg_hold_ns) {
    const auto present_queue{device.GetPresentQueue()};
    std::scoped_lock lock{scheduler.submit_mutex};
    VkPresentTimeGOOGLE present_time{};
    VkPresentTimesInfoGOOGLE present_times{};
    bool stamp = false;
    const bool use_fg_timing =
        !explicit_present_time && fg_hold_ns > 0 && device.IsGoogleDisplayTimingEnabled();
    if (use_fg_timing) {
        InitFgDisplayTiming();
    }
    const bool fg_timing_observe = use_fg_timing && !fg_timing_force_off;
    const bool fg_timing_active = fg_timing_observe && (fg_timing_force_on || !fg_timing_auto_off);

    if (explicit_present_time && device.IsGoogleDisplayTimingEnabled()) {
        stamp = true;
        present_time.presentID = ++present_id;
        present_time.desiredPresentTime = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                (std::chrono::steady_clock::now() + std::chrono::milliseconds{1})
                    .time_since_epoch())
                .count());
    } else if (fg_timing_active) {
        const u64 rns = fg_refresh_ns ? fg_refresh_ns : 8'333'333ULL;
        // Snap hold to whole panel refreshes (vka_fg_pace.h rule: e.g. 2 refreshes = 16.67ms @ 120Hz)
        double r = static_cast<double>(fg_hold_ns) / static_cast<double>(rns);
        double w = std::floor(r);
        double nr = std::round(r);
        u64 snapped = fg_hold_ns;
        if (w >= 1.0 && r - w <= 0.15) {
            snapped = static_cast<u64>(w) * rns;
        } else if (nr >= 1.0 && nr > r && nr - r <= 0.02) {
            snapped = static_cast<u64>(nr) * rns;
        } else if (nr >= 2.0) {
            snapped = static_cast<u64>(nr) * rns;
        }
        const u64 now_ns = static_cast<u64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        u64 want = fg_last_desired_ns ? (fg_last_desired_ns + snapped) : now_ns;
        if (want < now_ns) {
            want = now_ns;
        }
        // Anti-feedback-slowdown clamp: never let desired time drift > 2 holds ahead of wall clock
        if (want > now_ns + 2ULL * snapped) {
            want = now_ns + 2ULL * snapped;
        }
        fg_last_desired_ns = want;
        present_time.presentID = ++present_id;
        present_time.desiredPresentTime = want > (rns / 2) ? (want - rns / 2) : want;
        stamp = true;
    } else if (fg_timing_observe) {
        // Auto-OFF: do not hold frames (desiredPresentTime=0 -> immediate present),
        // but keep presentID stamped so PollFgPastTimings() can observe actual cadence for recovery.
        fg_last_desired_ns = 0;
        present_time.presentID = ++present_id;
        present_time.desiredPresentTime = 0;
        stamp = true;
    } else {
        fg_last_desired_ns = 0;
    }

    if (stamp) {
        present_times = VkPresentTimesInfoGOOGLE{
            .sType = VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE,
            .pNext = nullptr,
            .swapchainCount = 1,
            .pTimes = &present_time,
        };
    }
    const VkPresentInfoKHR present_info{
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .pNext = stamp ? &present_times : nullptr,
        .waitSemaphoreCount = render_semaphore ? 1U : 0U,
        .pWaitSemaphores = &render_semaphore,
        .swapchainCount = 1,
        .pSwapchains = swapchain.address(),
        .pImageIndices = &image_index,
        .pResults = nullptr,
    };
    switch (const VkResult result = present_queue.Present(present_info)) {
    case VK_SUCCESS:
        break;
    case VK_SUBOPTIMAL_KHR:
        LOG_DEBUG(Render_Vulkan, "Suboptimal swapchain");
        break;
    case VK_ERROR_OUT_OF_DATE_KHR:
        is_outdated = true;
        break;
    case VK_ERROR_SURFACE_LOST_KHR:
        vk::Check(result);
        break;
    default:
        LOG_CRITICAL(Render_Vulkan, "Failed to present with error {}", string_VkResult(result));
        break;
    }
    ++frame_index;
    if (frame_index >= image_count) {
        frame_index = 0;
    }
    if (fg_timing_observe) {
        PollFgPastTimings();
    }
}

void Swapchain::CreateSwapchain(const VkSurfaceCapabilitiesKHR& capabilities) {
    const auto physical_device{device.GetPhysical()};
    const auto formats{physical_device.GetSurfaceFormatsKHR(VkSurfaceKHR(surface))};
    const auto present_modes = physical_device.GetSurfacePresentModesKHR(VkSurfaceKHR(surface));

    has_mailbox = std::find(present_modes.begin(), present_modes.end(), VK_PRESENT_MODE_MAILBOX_KHR)
                  != present_modes.end();
    has_imm = std::find(present_modes.begin(), present_modes.end(),
                        VK_PRESENT_MODE_IMMEDIATE_KHR) != present_modes.end();
    has_fifo_relaxed = std::find(present_modes.begin(), present_modes.end(),
                                 VK_PRESENT_MODE_FIFO_RELAXED_KHR) != present_modes.end();

    const VkCompositeAlphaFlagBitsKHR alpha_flags{ChooseAlphaFlags(capabilities)};
    surface_format = ChooseSwapSurfaceFormat(formats);
    present_mode = ChooseSwapPresentMode(has_imm, has_mailbox, has_fifo_relaxed);

    u32 requested_image_count{capabilities.minImageCount + 1};
    // Ensure Triple buffering if possible.
    if (capabilities.maxImageCount > 0) {
        if (requested_image_count > capabilities.maxImageCount) {
            requested_image_count = capabilities.maxImageCount;
        } else {
            requested_image_count =
                (std::max)(requested_image_count, (std::min)(3U, capabilities.maxImageCount));
        }
    } else {
        requested_image_count = (std::max)(requested_image_count, 3U);
    }
    VkSwapchainCreateInfoKHR swapchain_ci{
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .pNext = nullptr,
        .flags = 0,
        .surface = VkSurfaceKHR(surface),
        .minImageCount = requested_image_count,
        .imageFormat = surface_format.format,
        .imageColorSpace = surface_format.colorSpace,
        .imageExtent = {},
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
#ifdef __ANDROID__
        // On Android, do not allow surface rotation to deviate from the frontend.
        .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
#else
        .preTransform = capabilities.currentTransform,
#endif
        .compositeAlpha = alpha_flags,
        .presentMode = present_mode,
        .clipped = VK_FALSE,
        .oldSwapchain = VkSwapchainKHR{},
    };
    const u32 graphics_family{device.GetGraphicsFamily()};
    const u32 present_family{device.GetPresentFamily()};
    const std::array<u32, 2> queue_indices{graphics_family, present_family};
    if (graphics_family != present_family) {
        swapchain_ci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        swapchain_ci.queueFamilyIndexCount = static_cast<u32>(queue_indices.size());
        swapchain_ci.pQueueFamilyIndices = queue_indices.data();
    }
    // According to Vulkan spec, when using VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR,
    // the base format (imageFormat) MUST be included in pViewFormats
    const std::array view_formats{
        swapchain_ci.imageFormat,  // Base format MUST be first
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_B8G8R8A8_SRGB,
#ifdef __ANDROID__
        VK_FORMAT_R8G8B8A8_UNORM,  // Android may use RGBA
        VK_FORMAT_R8G8B8A8_SRGB,
#endif
    };
    VkImageFormatListCreateInfo format_list{
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO_KHR,
        .pNext = nullptr,
        .viewFormatCount = static_cast<u32>(view_formats.size()),
        .pViewFormats = view_formats.data(),
    };
    if (device.IsKhrSwapchainMutableFormatEnabled()) {
        format_list.pNext = std::exchange(swapchain_ci.pNext, &format_list);
        swapchain_ci.flags |= VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
    }
    // Request the size again to reduce the possibility of a TOCTOU race condition.
    const auto updated_capabilities = physical_device.GetSurfaceCapabilitiesKHR(VkSurfaceKHR(surface));
    swapchain_ci.imageExtent = ChooseSwapExtent(updated_capabilities, width, height);
    // Don't add code within this and the swapchain creation.
    swapchain = device.GetLogical().CreateSwapchainKHR(swapchain_ci);

    extent = swapchain_ci.imageExtent;

    images = swapchain.GetImages();
    image_count = static_cast<u32>(images.size());
#ifdef __ANDROID__
    // Android is already ordered the same as Switch.
    image_view_format = VK_FORMAT_R8G8B8A8_UNORM;
#else
    image_view_format = VK_FORMAT_B8G8R8A8_UNORM;
#endif
}

void Swapchain::CreateSemaphores() {
    present_semaphores.resize(image_count);
    std::ranges::generate(present_semaphores,
                          [this] { return device.GetLogical().CreateSemaphore(); });
    render_semaphores.resize(image_count);
    std::ranges::generate(render_semaphores,
                          [this] { return device.GetLogical().CreateSemaphore(); });
}

void Swapchain::Destroy() {
    frame_index = 0;
    fg_timing_inited = false;
    fg_last_desired_ns = 0;
    fg_last_actual_ns = 0;
    present_semaphores.clear();
    render_semaphores.clear();
    swapchain.reset();
}

bool Swapchain::NeedsPresentModeUpdate() const {
    const auto requested_mode = ChooseSwapPresentMode(has_imm, has_mailbox, has_fifo_relaxed);
    return present_mode != requested_mode;
}

} // namespace Vulkan
