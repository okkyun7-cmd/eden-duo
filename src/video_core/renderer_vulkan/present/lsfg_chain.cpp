// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2025 lsfg-vk
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#ifdef ANDROID
#include <android/log.h>
#endif

#include "video_core/frame_gen/lossless_dll.h"
#include "video_core/renderer_vulkan/present/lsfg_chain.h"
#include "video_core/renderer_vulkan/present/lsfg_shaders.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {

namespace {

constexpr u32 FIXED_DESCRIPTOR_SETS = 64;
constexpr u32 DESCRIPTOR_SETS_PER_SLOT = 112;
constexpr size_t FIRST_DELTA_LEVEL = 4;

} // Anonymous namespace

LsfgChain::LsfgChain(const Device& device, MemoryAllocator& memory_allocator,
                     const LsfgShaders& shaders, VkExtent2D extent, VkFormat format,
                     f32 flow_scale, bool depth_valid, u64 skip_mask_)
    : resources{device, memory_allocator, flow_scale},
      descriptor_pool{CreateLsfgDescriptorPool(
          device, FIXED_DESCRIPTOR_SETS +
                      DESCRIPTOR_SETS_PER_SLOT * static_cast<u32>(LSFG_GENERATION_SLOTS))},
      skip_mask{skip_mask_} {
    using namespace VideoCore::FrameGen;
    const bool alias_a1 = (skip_mask & LSFG_SKIP_ALIAS_ALPHA1) != 0;
    const bool alias_b13 = (skip_mask & LSFG_SKIP_ALIAS_BETA13) != 0;
    const bool skip_d78 = (skip_mask & LSFG_SKIP_DELTA78) != 0;
    const bool skip_d0 = (skip_mask & LSFG_SKIP_DELTA_L0) != 0;
    const bool skip_d1 = (skip_mask & LSFG_SKIP_DELTA_L1) != 0;
    const bool skip_ac = (skip_mask & LSFG_SKIP_ALPHA_COARSE) != 0;

    resources.SetDepthValid(depth_valid);
    for (auto& image : frames) {
        image = LsfgImage(device, memory_allocator, extent, format);
    }

    mipmaps = LsfgMipmaps(device, memory_allocator, shaders, resources, descriptor_pool, frames,
                          flow_scale);

    alpha_passes = LsfgAlphaPasses(device, shaders);
    for (size_t i = 0; i < LSFG_MIP_LEVELS; ++i) {
        alpha[i] = LsfgAlpha(device, memory_allocator, alpha_passes, resources, descriptor_pool,
                             mipmaps.Output(i), alias_a1);
    }

    beta = LsfgBeta(device, memory_allocator, shaders, resources, descriptor_pool,
                    alpha[0].Outputs(), alias_b13);

    for (size_t i = 0; i < LSFG_MIP_LEVELS; ++i) {
        const size_t level = LSFG_MIP_LEVELS - 1 - i;
        gamma[i] = LsfgGamma(device, memory_allocator, shaders, resources, descriptor_pool,
                             alpha[level].Outputs(),
                             beta.Output(std::min(level, LSFG_BETA_OUTPUTS - 1)),
                             i == 0 ? nullptr : &gamma[i - 1].Output());

        if (i < FIRST_DELTA_LEVEL) {
            continue;
        }

        const size_t index = i - FIRST_DELTA_LEVEL;
        delta[index] = LsfgDelta(
            device, memory_allocator, shaders, resources, descriptor_pool, alpha[level].Outputs(),
            beta.Output(level), i == FIRST_DELTA_LEVEL ? nullptr : &gamma[i - 1].Output(),
            i == FIRST_DELTA_LEVEL ? nullptr : &delta[index - 1].Output1(),
            i == FIRST_DELTA_LEVEL ? nullptr : &delta[index - 1].Output2(), skip_d78);
    }

    generate = LsfgGenerate(device, shaders, resources, descriptor_pool, frames,
                            gamma[LSFG_MIP_LEVELS - 1].Output(),
                            delta[LSFG_DELTA_INSTANCES - 1].Output1(),
                            delta[LSFG_DELTA_INSTANCES - 1].Output2());
#ifdef ANDROID
    const int n_alpha_lvl = skip_ac ? 4 : static_cast<int>(LSFG_MIP_LEVELS);
    const int n_alpha_stg = alias_a1 ? 3 : 4;
    const int n_beta = alias_b13 ? 2 : 5;
    const int n_delta_lvl = 3 - (skip_d0 ? 1 : 0) - (skip_d1 ? 1 : 0);
    const int n_delta_stg = skip_d78 ? 8 : 10;
    const int tot_disp = 1 + n_alpha_lvl * n_alpha_stg + n_beta +
                         static_cast<int>(LSFG_MIP_LEVELS) * 5 + n_delta_lvl * n_delta_stg + 1;
    const int tot_bar = 1 + n_alpha_stg + n_beta + static_cast<int>(LSFG_MIP_LEVELS) * 5 +
                        n_delta_lvl * n_delta_stg + 1;
    __android_log_print(ANDROID_LOG_ERROR, "LsfgSkipPass",
                        "chain %ux%u flow=%.2f skip_mask=0x%llx dispatches=%d barriers=%d",
                        extent.width, extent.height, flow_scale,
                        static_cast<unsigned long long>(skip_mask), tot_disp, tot_bar);
#endif
}

void LsfgChain::DispatchShared(vk::CommandBuffer cmdbuf, u64 frame_count) {
    using namespace VideoCore::FrameGen;
    const bool alias_a1 = (skip_mask & LSFG_SKIP_ALIAS_ALPHA1) != 0;
    const size_t alpha_lvls = (skip_mask & LSFG_SKIP_ALPHA_COARSE) ? 4 : LSFG_MIP_LEVELS;

    mipmaps.Dispatch(cmdbuf, frame_count);

    for (size_t stage = 0; stage < LSFG_ALPHA_STAGES; ++stage) {
        if (stage == 1 && alias_a1) {
            continue;
        }
        LsfgBarriers barriers(cmdbuf);
        for (size_t l = 0; l < alpha_lvls; ++l) {
            alpha[l].PushBarriers(barriers, frame_count, stage);
        }
        barriers.Build();

        alpha_passes.Get(stage).BindPipeline(cmdbuf);
        for (size_t l = 0; l < alpha_lvls; ++l) {
            alpha[l].DispatchStage(cmdbuf, frame_count, stage);
        }
    }

    beta.Dispatch(cmdbuf, frame_count);
}

void LsfgChain::DispatchGeneration(vk::CommandBuffer cmdbuf, u64 frame_count,
                                   size_t generation_count, size_t generation, u32 target,
                                   VkImage image, VkExtent2D extent) {
    using namespace VideoCore::FrameGen;
    const bool skip_d0 = (skip_mask & LSFG_SKIP_DELTA_L0) != 0;
    const bool skip_d1 = (skip_mask & LSFG_SKIP_DELTA_L1) != 0;
    const size_t slot = LsfgGenerationSlot(generation_count, generation);
    for (size_t i = 0; i < LSFG_MIP_LEVELS; ++i) {
        gamma[i].Dispatch(cmdbuf, frame_count, slot);
        if (i >= FIRST_DELTA_LEVEL) {
            if (i == FIRST_DELTA_LEVEL && skip_d0) {
                continue;
            }
            if (i == FIRST_DELTA_LEVEL + 1 && skip_d1) {
                continue;
            }
            delta[i - FIRST_DELTA_LEVEL].Dispatch(cmdbuf, frame_count, slot);
        }
    }
    generate.Dispatch(cmdbuf, frame_count, slot, target, image, extent);
}

} // namespace Vulkan
