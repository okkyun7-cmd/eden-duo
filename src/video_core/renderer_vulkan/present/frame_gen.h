// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <memory>
#include <optional>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/present/frame_gen_pacer.h"
#include "video_core/renderer_vulkan/present/lsfg_chain.h"
#include "video_core/renderer_vulkan/present/lsfg_shaders.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"

namespace zerofg {
class Interpolator;
}

namespace Vulkan {

class Device;
class Scheduler;
struct Frame;

class FrameGen {
public:
    explicit FrameGen(MemoryAllocator& memory_allocator, Scheduler& scheduler);
    ~FrameGen();

    void Process(const Device& device, Frame* frame, VkFormat format, VkExtent2D guest_extent,
                 VkImageView depth_view = VK_NULL_HANDLE,
                 std::array<f32, 4> depth_rect = {0.0f, 0.0f, 1.0f, 1.0f});

    [[nodiscard]] size_t WantedGenerations(size_t capacity, f64 acquire_wait_s = 0.0,
                                           bool reset_interval = false);

    [[nodiscard]] size_t GeneratedFrameCount() const;

    [[nodiscard]] u64 RecommendedHoldNs() const noexcept;

    void GenerateInto(const Device& device, Frame* destination, size_t generation,
                      VkFormat destination_format);

private:
    void Rebuild(const Device& device, VkExtent2D extent, VkFormat format, f32 flow_scale);
    void InitDuoExtensions(const Device& device);
    void PackDepthIntoInput(const Device& device, vk::CommandBuffer cmdbuf, LsfgImage& input,
                            VkImageView depth_view, std::array<f32, 4> depth_rect);
    void DumpDepthPair(u64 count, LsfgImage& input);
    void PollGpuTimestamps(const Device& device);
    void UpdateStableStickState();
    void DumpDebugImages(u64 count);

    // Eden Duo: ZeroFG (externals/zerofg), the frame generator that needs no Lossless.dll (Settings frame_gen_backend 1)
    [[nodiscard]] bool UseZeroFg() const;
    bool BuildZeroFg(const Device& device, VkExtent2D extent, VkFormat format);
    void FreeZeroFg();
    void ProcessZeroFg(const Device& device, Frame* frame, VkFormat format);
    void GenerateZeroFg(Frame* destination, size_t generation, VkFormat destination_format);

    MemoryAllocator& memory_allocator;
    Scheduler& scheduler;

    std::optional<LsfgShaders> shaders;
    std::optional<LsfgChain> chain;
    FrameGenPacer pacer;
    FrameGenPlan plan{};
    VkExtent2D peak_guest_extent{};
    VkExtent2D built_extent{};
    VkFormat built_format{VK_FORMAT_UNDEFINED};
    f32 built_flow_scale{};
    u64 frame_count{};
    u64 last_count{};
    size_t last_generations{};
    u32 warm_streak{};
    bool generated{};
    bool unavailable{};
    bool dumped{};

    bool stable_fallback_active{};
    bool stable_release_started{};
    bool logged_copy_mismatch{};
    std::chrono::steady_clock::time_point stable_release_start{};
    u64 stat_frames{};
    u64 stat_fallbacks{};
    f64 stat_stick_sum{};

    bool duo_ext_inited{};
    bool duo_depth_on{};
    bool duo_depth_post_on{};
    bool duo_depth_dump_on{};
    bool duo_depth_valid_this_frame{};
    bool duo_gpu_time_on{};
    u32 duo_depth_dumped{};
    u32 depth_pack_slot{};
    u32 depth_post_slot{};
    vk::DescriptorSetLayout depth_pack_dsl;
    vk::PipelineLayout depth_pack_layout;
    vk::Pipeline depth_pack_pipe;
    vk::DescriptorPool depth_pack_pool;
    vk::Sampler depth_pack_sampler;
    std::array<VkDescriptorSet, 4> depth_pack_sets{};
    vk::DescriptorSetLayout depth_post_dsl;
    vk::PipelineLayout depth_post_layout;
    vk::Pipeline depth_post_pipe;
    vk::DescriptorPool depth_post_pool;
    std::array<VkDescriptorSet, 8> depth_post_sets{};
    vk::QueryPool gpu_ts_pool;
    PFN_vkCmdWriteTimestamp pfn_write_ts{};
    bool gpu_ts_pending{};
    u32 gpu_ts_samples{};
    f64 gpu_ts_shared_sum_ms{};
    f64 gpu_ts_gen_sum_ms{};

    std::unique_ptr<zerofg::Interpolator> zfg;
    std::array<std::optional<LsfgImage>, 2> zfg_inputs;
    VkExtent2D zfg_extent{};
    VkFormat zfg_format{VK_FORMAT_UNDEFINED};
    VkFormat zfg_out_format{VK_FORMAT_UNDEFINED};
    bool zfg_failed{};
    bool zfg_logged_fail{};
};

} // namespace Vulkan
