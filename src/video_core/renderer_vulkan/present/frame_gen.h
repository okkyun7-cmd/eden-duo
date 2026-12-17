// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <optional>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/present/frame_gen_pacer.h"
#include "video_core/renderer_vulkan/present/lsfg_chain.h"
#include "video_core/renderer_vulkan/present/lsfg_shaders.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"

namespace Vulkan {

class Device;
class Scheduler;
struct Frame;

class FrameGen {
public:
    explicit FrameGen(MemoryAllocator& memory_allocator, Scheduler& scheduler);
    ~FrameGen();

    void Process(const Device& device, Frame* frame, VkFormat format, VkExtent2D guest_extent);

    [[nodiscard]] size_t WantedGenerations(size_t capacity);

    [[nodiscard]] size_t GeneratedFrameCount() const;

    void GenerateInto(const Device& device, Frame* destination, size_t generation,
                      VkFormat destination_format);

private:
    static constexpr size_t STABLE_RING_SLOTS = 3;

    struct StableDetector {
        vk::Sampler sampler;
        LsfgImage prev_luma;
        LsfgImage cur_luma;
        VkExtent2D grid_extent{};
        vk::ShaderModule luma_shader;
        vk::ShaderModule diff_shader;
        vk::DescriptorSetLayout luma_set_layout;
        vk::DescriptorSetLayout diff_set_layout;
        vk::PipelineLayout luma_pipeline_layout;
        vk::PipelineLayout diff_pipeline_layout;
        vk::Pipeline luma_pipeline;
        vk::Pipeline diff_pipeline;
        vk::DescriptorPool descriptor_pool;
        vk::DescriptorSets luma_sets;
        vk::DescriptorSets diff_sets;
        vk::Buffer metrics_buffer;
        vk::QueryPool timestamp_pool;
        f64 timestamp_period_ns{};
        std::array<u64, STABLE_RING_SLOTS> slot_ticks{};
        std::array<bool, STABLE_RING_SLOTS> slot_pending{};
        u64 next_poll_seq{};
        u64 next_dispatch_seq{};
    };

    void Rebuild(const Device& device, VkExtent2D extent, VkFormat format, f32 flow_scale);
    void InitStableDetector(const Device& device);
    void PollStableMetrics(const Device& device);
    void DispatchStableDiff(vk::CommandBuffer cmdbuf, u64 count, size_t slot, VkExtent2D extent);
    void DumpDebugImages(u64 count);

    MemoryAllocator& memory_allocator;
    Scheduler& scheduler;

    std::optional<LsfgShaders> shaders;
    std::optional<LsfgChain> chain;
    std::optional<StableDetector> stable;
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
    bool logged_copy_mismatch{};
    u32 stable_calm_streak{};
    u64 stat_frames{};
    u64 stat_fallbacks{};
    u64 stat_edge_hits{};
    f64 stat_abs_dx_sum{};
    f64 stat_abs_dy_sum{};
    f64 stat_move_pct_sum{};
    f64 stat_ratio_sum{};
    f64 stat_gpu_ms_sum{};
    u64 stat_gpu_samples{};
};

} // namespace Vulkan
