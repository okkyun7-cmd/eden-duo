// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "common/fs/file.h"
#include "common/fs/fs.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "common/settings.h"
#include "video_core/host_shaders/vulkan_fg_stable_diff_comp_spv.h"
#include "video_core/host_shaders/vulkan_fg_stable_luma_comp_spv.h"
#include "video_core/renderer_vulkan/present/frame_gen.h"
#include "video_core/renderer_vulkan/present/util.h"
#include "video_core/renderer_vulkan/vk_present_manager.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {

namespace {

constexpr size_t COLOR_CHANNELS = 4;
constexpr u64 LSFG_REQUIRED_FRAMES = 2;
constexpr u32 LSFG_RECURRENCE_FRAMES = 2;
constexpr u32 STABLE_MODE_ID = 1;
constexpr u32 STABLE_EXIT_CALM_FRAMES = 3;
constexpr size_t STABLE_DX_COUNT = 13; // -6 .. +6
constexpr size_t STABLE_DY_COUNT = 5;  // -2 .. +2
constexpr size_t STABLE_CAND_COUNT = STABLE_DX_COUNT * STABLE_DY_COUNT; // 65
constexpr size_t STABLE_ZERO_IDX = 2 * STABLE_DX_COUNT + 6;             // dx=0, dy=0 -> 32
constexpr f64 STABLE_TRUST_RATIO = 0.7;
constexpr f64 STABLE_STATIC_SAD_MIN = 0.002;
constexpr VkDeviceSize STABLE_SLOT_BYTES = STABLE_CAND_COUNT * 8; // 520 bytes
constexpr VkDeviceSize STABLE_SLOT_STRIDE = 768;                  // 256-byte aligned

struct StablePushConstants {
    u32 grid_w;
    u32 grid_h;
    u32 pad0;
    u32 pad1;
};

struct StableCandidateData {
    u32 sad_sum;
    u32 overlap_cnt;
};

[[nodiscard]] f32 ManualFlowScale() {
    return static_cast<f32>(Settings::values.frame_gen_flow_scale.GetValue()) / 100.0f;
}

[[nodiscard]] f32 ConfiguredFlowScale(VkExtent2D guest_extent, VkExtent2D presented_extent) {
    if (!Settings::values.frame_gen_flow_scale_auto.GetValue()) {
        return ManualFlowScale();
    }
    if (guest_extent.width == 0 || presented_extent.width == 0) {
        return 1.0f;
    }

    const f32 rendered_width = static_cast<f32>(guest_extent.width) *
                               Settings::values.resolution_info.up_factor;
    const f32 ratio = rendered_width / static_cast<f32>(presented_extent.width);

    constexpr f32 FLOW_SCALE_STEPS = 20.0f;
    const f32 stepped = std::ceil(ratio * FLOW_SCALE_STEPS) / FLOW_SCALE_STEPS;
    return std::clamp(stepped, 0.25f, 1.0f);
}

bool IsBlueFirst(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
}

VkDeviceSize BytesPerTexel(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM:
        return 1;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        return 8;
    default:
        return COLOR_CHANNELS;
    }
}

void WritePortablePixmap(const std::filesystem::path& path, const std::string& magic,
                         VkExtent2D extent, std::span<const u8> pixels) {
    Common::FS::IOFile file{path, Common::FS::FileAccessMode::Write,
                            Common::FS::FileType::BinaryFile};
    if (!file.IsOpen()) {
        return;
    }

    const std::string header = magic + "\n" + std::to_string(extent.width) + " " +
                               std::to_string(extent.height) + "\n255\n";
    if (file.Write(header) != header.size()) {
        return;
    }

    void(file.Write(pixels));
    void(file.Flush());
}

void WriteGrayscalePgm(const std::filesystem::path& path, VkExtent2D extent,
                       std::span<const u8> pixels) {
    const size_t expected = static_cast<size_t>(extent.width) * extent.height;
    WritePortablePixmap(path, "P5", extent, pixels.subspan(0, std::min(expected, pixels.size())));
}

void WriteRaw(const std::filesystem::path& path, std::span<const u8> pixels) {
    Common::FS::IOFile file{path, Common::FS::FileAccessMode::Write,
                            Common::FS::FileType::BinaryFile};
    if (!file.IsOpen()) {
        return;
    }
    void(file.Write(pixels));
    void(file.Flush());
}

void WriteColorPpm(const std::filesystem::path& path, VkExtent2D extent,
                   std::span<const u8> pixels, bool blue_first) {
    const size_t pixel_count = static_cast<size_t>(extent.width) * extent.height;
    if (pixels.size() < pixel_count * COLOR_CHANNELS) {
        return;
    }

    std::vector<u8> rgb(pixel_count * 3);
    for (size_t i = 0; i < pixel_count; ++i) {
        const u8 first = pixels[i * COLOR_CHANNELS];
        const u8 green = pixels[i * COLOR_CHANNELS + 1];
        const u8 third = pixels[i * COLOR_CHANNELS + 2];
        rgb[i * 3] = blue_first ? third : first;
        rgb[i * 3 + 1] = green;
        rgb[i * 3 + 2] = blue_first ? first : third;
    }

    WritePortablePixmap(path, "P6", extent, rgb);
}

VkImageMemoryBarrier MakeTransitionBarrier(VkImage image, VkAccessFlags src_access,
                                           VkAccessFlags dst_access, VkImageLayout old_layout,
                                           VkImageLayout new_layout) {
    return VkImageMemoryBarrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange{
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
}

VkImageCopy MakeCopyRegion(VkExtent2D extent) {
    return VkImageCopy{
        .srcSubresource{
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .srcOffset = {},
        .dstSubresource{
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .dstOffset = {},
        .extent = {.width = extent.width, .height = extent.height, .depth = 1},
    };
}

void CopyPresentedFrame(vk::CommandBuffer cmdbuf, VkImage source, LsfgImage& destination,
                        VkExtent2D extent) {
    const auto make_barrier = MakeTransitionBarrier;

    const std::array before{
        make_barrier(source, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                     VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL),
        make_barrier(destination.Handle(), VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                     destination.Layout(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, {}, {}, before);

    cmdbuf.CopyImage(source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination.Handle(),
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, MakeCopyRegion(extent));

    const std::array after{
        make_barrier(source, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL),
        make_barrier(destination.Handle(), VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL),
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, {}, {}, after);

    destination.SetLayout(VK_IMAGE_LAYOUT_GENERAL);
}

void CopyRealFrameToTarget(vk::CommandBuffer cmdbuf, VkImage source, VkImage destination,
                           VkExtent2D extent) {
    const std::array before{
        MakeTransitionBarrier(source, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                              VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL),
        MakeTransitionBarrier(destination, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                              VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL),
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, {}, {}, before);

    cmdbuf.CopyImage(source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, MakeCopyRegion(extent));

    const std::array after{
        MakeTransitionBarrier(source, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL),
        MakeTransitionBarrier(destination, VK_ACCESS_TRANSFER_WRITE_BIT,
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL),
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0, {}, {}, after);
}

} // Anonymous namespace

FrameGen::FrameGen(MemoryAllocator& memory_allocator_, Scheduler& scheduler_)
    : memory_allocator{memory_allocator_}, scheduler{scheduler_} {}

FrameGen::~FrameGen() = default;

void FrameGen::Process(const Device& device, Frame* frame, VkFormat format,
                       VkExtent2D guest_extent) {
    generated = false;

    if (!shaders) {
        shaders.emplace(device);
    }

    if (unavailable || !Settings::values.frame_gen.GetValue()) {
        if (chain || stable) {
            scheduler.Finish();
            stable.reset();
            chain.reset();
        }
        warm_streak = 0;
        stable_fallback_active = false;
        stable_calm_streak = 0;
        return;
    }

    if (!shaders->IsValid()) {
        unavailable = true;
        return;
    }

    if (!frame->storage_view) {
        warm_streak = 0;
        return;
    }

    peak_guest_extent.width = std::max(peak_guest_extent.width, guest_extent.width);
    peak_guest_extent.height = std::max(peak_guest_extent.height, guest_extent.height);

    const VkExtent2D extent{.width = frame->width, .height = frame->height};
    const f32 flow_scale = ConfiguredFlowScale(peak_guest_extent, extent);
    if (!chain || built_extent.width != extent.width || built_extent.height != extent.height ||
        built_format != format || built_flow_scale != flow_scale) {
        Rebuild(device, extent, format, flow_scale);
    }

    const u64 count = frame_count++;
    last_count = count;
    last_generations = plan.generations;

    const bool warm = plan.warm && count + 1 >= LSFG_REQUIRED_FRAMES;
    warm_streak = warm ? warm_streak + 1 : 0;
    generated = warm && warm_streak >= LSFG_RECURRENCE_FRAMES && plan.generations > 0;

    const bool stable_mode = Settings::values.frame_gen_mode.GetValue() == STABLE_MODE_ID;
    size_t stable_slot = 0;
    bool run_stable = false;
    if (stable_mode) {
        if (!stable) {
            InitStableDetector(device);
        }
        PollStableMetrics(device);
        if (warm && stable) {
            stable_slot = static_cast<size_t>(stable->next_dispatch_seq % STABLE_RING_SLOTS);
            if (!stable->slot_pending[stable_slot]) {
                run_stable = true;
            }
        }
    } else {
        stable_fallback_active = false;
        stable_calm_streak = 0;
    }

    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([this, source = *frame->image, extent, count, dispatch = warm, run_stable,
                      stable_slot](vk::CommandBuffer cmdbuf) {
        CopyPresentedFrame(cmdbuf, source, chain->Input(count), extent);
        if (run_stable) {
            DispatchStableDiff(cmdbuf, count, stable_slot, extent);
        }
        if (dispatch) {
            chain->DispatchShared(cmdbuf, count);
        }
    });
    if (run_stable && stable) {
        stable->slot_ticks[stable_slot] = scheduler.CurrentTick();
        stable->slot_pending[stable_slot] = true;
        ++stable->next_dispatch_seq;
    }

    const bool dump_requested = generated && Settings::values.frame_gen_dump_flow.GetValue();
    if (!dump_requested) {
        dumped = false;
    } else if (!dumped) {
        DumpDebugImages(count);
        dumped = true;
    }
}

size_t FrameGen::WantedGenerations(size_t capacity) {
    if (unavailable) {
        plan = {};
        return 0;
    }
    plan = pacer.Plan(capacity);
    return plan.generations;
}

size_t FrameGen::GeneratedFrameCount() const {
    return generated ? last_generations : 0;
}

void FrameGen::GenerateInto(const Device& device, Frame* destination, size_t generation,
                            VkFormat destination_format) {
    const VkExtent2D extent{.width = destination->width, .height = destination->height};
    const bool use_stable_fallback =
        Settings::values.frame_gen_mode.GetValue() == STABLE_MODE_ID && stable_fallback_active;

    if (use_stable_fallback) {
        const LsfgImage& src = chain->Input(last_count);
        const VkExtent2D src_extent = src.Extent();
        const bool copy_compatible = src_extent.width == extent.width &&
                                     src_extent.height == extent.height &&
                                     src.Format() == destination_format;
        if (copy_compatible) {
            scheduler.RequestOutsideRenderPassOperationContext();
            scheduler.Record([this, count = last_count, image = *destination->image,
                              extent](vk::CommandBuffer cmdbuf) {
                CopyRealFrameToTarget(cmdbuf, chain->Input(count).Handle(), image, extent);
            });
            return;
        }
        if (!logged_copy_mismatch) {
            LOG_WARNING(Render_Vulkan,
                        "FG_STABLE CopyRealFrameToTarget skipped due to mismatch "
                        "(src={}x{} fmt={}, dst={}x{} fmt={}); falling back to LSFG",
                        src_extent.width, src_extent.height, static_cast<u32>(src.Format()),
                        extent.width, extent.height, static_cast<u32>(destination_format));
            logged_copy_mismatch = true;
        }
    }

    chain->SetTarget(device, last_generations, generation, destination->index,
                     *destination->storage_view);

    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([this, count = last_count, generation_count = last_generations, generation,
                      target = destination->index, image = *destination->image,
                      extent](vk::CommandBuffer cmdbuf) {
        chain->DispatchGeneration(cmdbuf, count, generation_count, generation, target, image,
                                  extent);
    });
}

void FrameGen::Rebuild(const Device& device, VkExtent2D extent, VkFormat format, f32 flow_scale) {
    scheduler.Finish();
    stable.reset();
    chain.reset();

    built_flow_scale = flow_scale;

    chain.emplace(device, memory_allocator, *shaders, extent, format, built_flow_scale);
    built_extent = extent;
    built_format = format;
    frame_count = 0;
    warm_streak = 0;
    generated = false;
    stable_fallback_active = false;
    stable_calm_streak = 0;
}

void FrameGen::InitStableDetector(const Device& device) {
    if (!chain) {
        return;
    }
    StableDetector d{};
    d.sampler = CreateWrappedSampler(device, VK_FILTER_LINEAR);
    d.grid_extent = VkExtent2D{
        .width = std::max(1u, built_extent.width / 8u),
        .height = std::max(1u, built_extent.height / 8u),
    };
    d.prev_luma = LsfgImage(device, memory_allocator, d.grid_extent, VK_FORMAT_R8_UNORM);
    d.cur_luma = LsfgImage(device, memory_allocator, d.grid_extent, VK_FORMAT_R8_UNORM);

    d.luma_shader = CreateWrappedShaderModule(device, VULKAN_FG_STABLE_LUMA_COMP_SPV);
    d.diff_shader = CreateWrappedShaderModule(device, VULKAN_FG_STABLE_DIFF_COMP_SPV);

    const std::array<VkDescriptorType, 4> luma_types{
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    };
    d.luma_set_layout =
        CreateWrappedDescriptorSetLayout(device, luma_types, VK_SHADER_STAGE_COMPUTE_BIT);

    const std::array<VkDescriptorType, 3> diff_types{
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    };
    d.diff_set_layout =
        CreateWrappedDescriptorSetLayout(device, diff_types, VK_SHADER_STAGE_COMPUTE_BIT);

    const VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = sizeof(StablePushConstants),
    };
    const VkDescriptorSetLayout luma_layout_h = *d.luma_set_layout;
    d.luma_pipeline_layout = device.GetLogical().CreatePipelineLayout(VkPipelineLayoutCreateInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .setLayoutCount = 1,
        .pSetLayouts = &luma_layout_h,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    });
    d.luma_pipeline = CreateWrappedComputePipeline(device, d.luma_pipeline_layout, *d.luma_shader);

    const VkDescriptorSetLayout diff_layout_h = *d.diff_set_layout;
    d.diff_pipeline_layout = device.GetLogical().CreatePipelineLayout(VkPipelineLayoutCreateInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .setLayoutCount = 1,
        .pSetLayouts = &diff_layout_h,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    });
    d.diff_pipeline = CreateWrappedComputePipeline(device, d.diff_pipeline_layout, *d.diff_shader);

    constexpr size_t total_sets = 2 + STABLE_RING_SLOTS;
    d.descriptor_pool = CreateWrappedDescriptorPool(
        device, 2 * 4 + STABLE_RING_SLOTS * 3, total_sets,
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
         VK_DESCRIPTOR_TYPE_STORAGE_BUFFER});
    const std::vector<VkDescriptorSetLayout> luma_layouts(2, *d.luma_set_layout);
    d.luma_sets = CreateWrappedDescriptorSets(d.descriptor_pool, luma_layouts);
    const std::vector<VkDescriptorSetLayout> diff_layouts(STABLE_RING_SLOTS, *d.diff_set_layout);
    d.diff_sets = CreateWrappedDescriptorSets(d.descriptor_pool, diff_layouts);

    const VkBufferCreateInfo buf_ci{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .size = STABLE_SLOT_STRIDE * STABLE_RING_SLOTS,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
    };
    d.metrics_buffer = memory_allocator.CreateBuffer(buf_ci, MemoryUsage::Download);

    const VkDescriptorImageInfo prev_luma_info{
        .sampler = VK_NULL_HANDLE,
        .imageView = d.prev_luma.View(),
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    const VkDescriptorImageInfo cur_luma_info{
        .sampler = VK_NULL_HANDLE,
        .imageView = d.cur_luma.View(),
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
    };

    for (size_t parity = 0; parity < 2; ++parity) {
        const VkDescriptorSet set = d.luma_sets[parity];
        const VkDescriptorImageInfo prev_info{
            .sampler = *d.sampler,
            .imageView = chain->Input(1 - parity).View(),
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        const VkDescriptorImageInfo cur_info{
            .sampler = *d.sampler,
            .imageView = chain->Input(parity).View(),
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        const std::array<VkWriteDescriptorSet, 4> writes{{
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = set,
                .dstBinding = 0,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &prev_info,
                .pBufferInfo = nullptr,
                .pTexelBufferView = nullptr,
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = set,
                .dstBinding = 1,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &cur_info,
                .pBufferInfo = nullptr,
                .pTexelBufferView = nullptr,
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = set,
                .dstBinding = 2,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .pImageInfo = &prev_luma_info,
                .pBufferInfo = nullptr,
                .pTexelBufferView = nullptr,
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = set,
                .dstBinding = 3,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .pImageInfo = &cur_luma_info,
                .pBufferInfo = nullptr,
                .pTexelBufferView = nullptr,
            },
        }};
        device.GetLogical().UpdateDescriptorSets(writes, {});
    }

    for (size_t slot = 0; slot < STABLE_RING_SLOTS; ++slot) {
        const VkDescriptorSet set = d.diff_sets[slot];
        const VkDescriptorBufferInfo buf_info{
            .buffer = *d.metrics_buffer,
            .offset = STABLE_SLOT_STRIDE * slot,
            .range = STABLE_SLOT_BYTES,
        };
        const std::array<VkWriteDescriptorSet, 3> writes{{
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = set,
                .dstBinding = 0,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .pImageInfo = &prev_luma_info,
                .pBufferInfo = nullptr,
                .pTexelBufferView = nullptr,
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = set,
                .dstBinding = 1,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .pImageInfo = &cur_luma_info,
                .pBufferInfo = nullptr,
                .pTexelBufferView = nullptr,
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = set,
                .dstBinding = 2,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pImageInfo = nullptr,
                .pBufferInfo = &buf_info,
                .pTexelBufferView = nullptr,
            },
        }};
        device.GetLogical().UpdateDescriptorSets(writes, {});
    }

    const auto limits = device.GetPhysical().GetProperties().limits;
    const auto qf_props = device.GetPhysical().GetQueueFamilyProperties();
    const u32 gfx_family = device.GetGraphicsFamily();
    const bool ts_valid = gfx_family < qf_props.size() && qf_props[gfx_family].timestampValidBits > 0;
    d.timestamp_period_ns = static_cast<f64>(limits.timestampPeriod);
    if (ts_valid && d.timestamp_period_ns > 0.0) {
        d.timestamp_pool = device.GetLogical().CreateQueryPool(VkQueryPoolCreateInfo{
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = static_cast<u32>(STABLE_RING_SLOTS * 2),
            .pipelineStatistics = 0,
        });
    }

    stable.emplace(std::move(d));
}

void FrameGen::PollStableMetrics(const Device& device) {
    if (!stable) {
        return;
    }
    while (stable->next_poll_seq < stable->next_dispatch_seq) {
        const size_t slot = static_cast<size_t>(stable->next_poll_seq % STABLE_RING_SLOTS);
        if (!stable->slot_pending[slot] || !scheduler.IsFree(stable->slot_ticks[slot])) {
            break;
        }
        stable->slot_pending[slot] = false;
        ++stable->next_poll_seq;

        stable->metrics_buffer.Invalidate();
        const std::span<u8> mapped = stable->metrics_buffer.Mapped();
        const size_t byte_off = static_cast<size_t>(STABLE_SLOT_STRIDE * slot);
        if (mapped.size() < byte_off + STABLE_SLOT_BYTES) {
            continue;
        }
        std::array<StableCandidateData, STABLE_CAND_COUNT> cands{};
        std::memcpy(cands.data(), mapped.data() + byte_off, STABLE_SLOT_BYTES);

        if (cands[STABLE_ZERO_IDX].overlap_cnt == 0) {
            continue;
        }
        const f64 sad0 = static_cast<f64>(cands[STABLE_ZERO_IDX].sad_sum) /
                         (static_cast<f64>(cands[STABLE_ZERO_IDX].overlap_cnt) * 16384.0);

        size_t best_idx = STABLE_ZERO_IDX;
        f64 best_sad = sad0;
        for (size_t k = 0; k < STABLE_CAND_COUNT; ++k) {
            if (cands[k].overlap_cnt == 0) {
                continue;
            }
            const f64 s = static_cast<f64>(cands[k].sad_sum) /
                          (static_cast<f64>(cands[k].overlap_cnt) * 16384.0);
            if (s < best_sad) {
                best_sad = s;
                best_idx = k;
            }
        }

        const int best_dx = static_cast<int>(best_idx % STABLE_DX_COUNT) - 6;
        const int best_dy = static_cast<int>(best_idx / STABLE_DX_COUNT) - 2;
        const bool at_edge = (std::abs(best_dx) == 6 || std::abs(best_dy) == 2);
        const f64 ratio = (sad0 > 1e-6) ? (best_sad / sad0) : 1.0;
        const f64 grid_w = static_cast<f64>(std::max(1u, stable->grid_extent.width));
        const f64 move_pct = (std::hypot(static_cast<f64>(best_dx), static_cast<f64>(best_dy)) /
                              grid_w) *
                             100.0;
        const u32 motion_limit = Settings::values.frame_gen_stable_motion_pct.GetValue();

        bool trigger = false;
        if (sad0 >= STABLE_STATIC_SAD_MIN) {
            if (at_edge) {
                // a. Best hit search boundary -> fast motion
                trigger = true;
            } else if (ratio <= STABLE_TRUST_RATIO && move_pct >= static_cast<f64>(motion_limit)) {
                // b. Trusted shift exceeding screen-width motion limit
                trigger = true;
            }
            // c. Low confidence (forward/zoom/clutter) -> do not trigger
        }

        if (trigger) {
            stable_fallback_active = true;
            stable_calm_streak = 0;
        } else if (stable_fallback_active) {
            if (++stable_calm_streak >= STABLE_EXIT_CALM_FRAMES) {
                stable_fallback_active = false;
                stable_calm_streak = 0;
            }
        }

        if (stable->timestamp_pool) {
            std::array<u64, 2> ts{};
            const VkResult res = device.GetLogical().GetQueryResults(
                *stable->timestamp_pool, static_cast<u32>(slot * 2), 2, sizeof(ts), ts.data(),
                sizeof(u64), VK_QUERY_RESULT_64_BIT);
            if (res == VK_SUCCESS && ts[1] >= ts[0]) {
                stat_gpu_ms_sum +=
                    static_cast<f64>(ts[1] - ts[0]) * stable->timestamp_period_ns * 1e-6;
                ++stat_gpu_samples;
            }
        }

        ++stat_frames;
        if (stable_fallback_active) {
            ++stat_fallbacks;
        }
        if (at_edge && sad0 >= STABLE_STATIC_SAD_MIN) {
            ++stat_edge_hits;
        }
        stat_abs_dx_sum += static_cast<f64>(std::abs(best_dx));
        stat_abs_dy_sum += static_cast<f64>(std::abs(best_dy));
        stat_move_pct_sum += move_pct;
        stat_ratio_sum += ratio;

        if (stat_frames >= 60) {
            const f64 n = static_cast<f64>(stat_frames);
            const f64 fb_pct = (static_cast<f64>(stat_fallbacks) / n) * 100.0;
            const f64 edge_pct = (static_cast<f64>(stat_edge_hits) / n) * 100.0;
            const f64 avg_dx = stat_abs_dx_sum / n;
            const f64 avg_dy = stat_abs_dy_sum / n;
            const f64 avg_move = stat_move_pct_sum / n;
            const f64 avg_ratio = stat_ratio_sum / n;
            const f64 avg_gpu = stat_gpu_samples > 0
                                    ? (stat_gpu_ms_sum / static_cast<f64>(stat_gpu_samples))
                                    : 0.0;
            LOG_WARNING(Render_Vulkan,
                        "FG_STABLE frames={} fallback={:.1f}% dx={:.2f} dy={:.2f} move={:.2f}% "
                        "ratio={:.2f} edge={:.1f}% limit={}% gpu_ms={:.3f} active={}",
                        stat_frames, fb_pct, avg_dx, avg_dy, avg_move, avg_ratio, edge_pct,
                        motion_limit, avg_gpu, stable_fallback_active ? 1 : 0);
            stat_frames = 0;
            stat_fallbacks = 0;
            stat_edge_hits = 0;
            stat_abs_dx_sum = 0.0;
            stat_abs_dy_sum = 0.0;
            stat_move_pct_sum = 0.0;
            stat_ratio_sum = 0.0;
            stat_gpu_ms_sum = 0.0;
            stat_gpu_samples = 0;
        }
    }
}

void FrameGen::DispatchStableDiff(vk::CommandBuffer cmdbuf, u64 count, size_t slot,
                                  VkExtent2D extent) {
    if (!stable) {
        return;
    }
    const u32 grid_w = stable->grid_extent.width;
    const u32 grid_h = stable->grid_extent.height;
    const VkDeviceSize byte_off = STABLE_SLOT_STRIDE * slot;

    // Transition 1/8 luma images to GENERAL for compute write
    const std::array luma_init_barriers{
        MakeTransitionBarrier(stable->prev_luma.Handle(), 0, VK_ACCESS_SHADER_WRITE_BIT,
                              stable->prev_luma.Layout(), VK_IMAGE_LAYOUT_GENERAL),
        MakeTransitionBarrier(stable->cur_luma.Handle(), 0, VK_ACCESS_SHADER_WRITE_BIT,
                              stable->cur_luma.Layout(), VK_IMAGE_LAYOUT_GENERAL),
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, {}, {}, luma_init_barriers);
    stable->prev_luma.SetLayout(VK_IMAGE_LAYOUT_GENERAL);
    stable->cur_luma.SetLayout(VK_IMAGE_LAYOUT_GENERAL);

    cmdbuf.FillBuffer(*stable->metrics_buffer, byte_off, STABLE_SLOT_BYTES, 0);

    const VkBufferMemoryBarrier fill_barrier{
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = *stable->metrics_buffer,
        .offset = byte_off,
        .size = STABLE_SLOT_BYTES,
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                           {}, fill_barrier, {});

    if (stable->timestamp_pool) {
        cmdbuf.ResetQueryPool(*stable->timestamp_pool, static_cast<u32>(slot * 2), 2);
        cmdbuf.WriteTimestamp(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, *stable->timestamp_pool,
                              static_cast<u32>(slot * 2));
    }

    const StablePushConstants push{
        .grid_w = grid_w,
        .grid_h = grid_h,
        .pad0 = 0,
        .pad1 = 0,
    };
    const u32 gx = (grid_w + 15u) / 16u;
    const u32 gy = (grid_h + 15u) / 16u;

    // Pass 1: 1/8 luma (4-point average per block)
    const size_t parity = static_cast<size_t>(count % 2);
    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *stable->luma_pipeline);
    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, *stable->luma_pipeline_layout, 0,
                              stable->luma_sets[parity], {});
    cmdbuf.PushConstants(*stable->luma_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                         sizeof(push), &push);
    cmdbuf.Dispatch(gx, gy, 1u);

    const std::array luma_read_barriers{
        MakeTransitionBarrier(stable->prev_luma.Handle(), VK_ACCESS_SHADER_WRITE_BIT,
                              VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                              VK_IMAGE_LAYOUT_GENERAL),
        MakeTransitionBarrier(stable->cur_luma.Handle(), VK_ACCESS_SHADER_WRITE_BIT,
                              VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
                              VK_IMAGE_LAYOUT_GENERAL),
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, {}, {}, luma_read_barriers);

    // Pass 2: 65 global shift candidates (dx in [-6..+6], dy in [-2..+2])
    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *stable->diff_pipeline);
    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, *stable->diff_pipeline_layout, 0,
                              stable->diff_sets[slot], {});
    cmdbuf.PushConstants(*stable->diff_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                         sizeof(push), &push);
    cmdbuf.Dispatch(gx, gy, static_cast<u32>(STABLE_CAND_COUNT));

    if (stable->timestamp_pool) {
        cmdbuf.WriteTimestamp(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, *stable->timestamp_pool,
                              static_cast<u32>(slot * 2 + 1));
    }

    const VkBufferMemoryBarrier host_barrier{
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = *stable->metrics_buffer,
        .offset = byte_off,
        .size = STABLE_SLOT_BYTES,
    };
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, {},
                           host_barrier, {});
}

void FrameGen::DumpDebugImages(u64 count) {
    const std::filesystem::path directory =
        Common::FS::GetEdenPath(Common::FS::EdenPath::LosslessDir) / "debug";
    if (!Common::FS::CreateDirs(directory)) {
        return;
    }

    const auto dump = [&](const std::string& name, LsfgImage& image) {
        const VkExtent2D extent = image.Extent();
        const VkFormat format = image.Format();
        const VkDeviceSize texel_size = BytesPerTexel(format);
        const VkDeviceSize size =
            static_cast<VkDeviceSize>(extent.width) * extent.height * texel_size;

        vk::Buffer buffer = CreateWrappedBuffer(memory_allocator, size, MemoryUsage::Download);

        scheduler.RequestOutsideRenderPassOperationContext();
        scheduler.Record(
            [handle = image.Handle(), dst = *buffer, extent](vk::CommandBuffer cmdbuf) {
                DownloadColorImage(
                    cmdbuf, handle, dst,
                    VkExtent3D{.width = extent.width, .height = extent.height, .depth = 1});
            });
        scheduler.Finish();

        buffer.Invalidate();
        const std::span<u8> mapped = buffer.Mapped();

        if (format == LSFG_FLOW_FORMAT) {
            WriteGrayscalePgm(directory / (name + ".pgm"), extent, mapped);
        } else if (texel_size == COLOR_CHANNELS) {
            WriteColorPpm(directory / (name + ".ppm"), extent, mapped, IsBlueFirst(format));
        } else {
            WriteRaw(directory / (name + "_" + std::to_string(extent.width) + "x" +
                                  std::to_string(extent.height) + ".f16"),
                     mapped.subspan(0, std::min<size_t>(size, mapped.size())));
        }
    };

    dump("in0", chain->Input(0));
    dump("in1", chain->Input(1));

    for (size_t level = 0; level < LSFG_MIP_LEVELS; ++level) {
        dump("flow_mip" + std::to_string(level), chain->FlowLevel(level));
    }
    for (size_t index = 0; index < 2; ++index) {
        dump("alpha0_" + std::to_string(index), chain->AlphaOutput(0, count, index));
        dump("alpha6_" + std::to_string(index), chain->AlphaOutput(LSFG_MIP_LEVELS - 1, count,
                                                                  index));
    }
    for (size_t level = 0; level < LSFG_BETA_OUTPUTS; ++level) {
        dump("beta_" + std::to_string(level), chain->BetaOutput(level));
    }

    dump("gamma0", chain->GammaOutput(0));
    dump("gamma6", chain->GammaOutput(LSFG_MIP_LEVELS - 1));
    dump("delta2_out1", chain->DeltaOutput1(LSFG_DELTA_INSTANCES - 1));
    dump("delta2_out2", chain->DeltaOutput2(LSFG_DELTA_INSTANCES - 1));
}

} // namespace Vulkan
