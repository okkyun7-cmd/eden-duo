// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "zerofg/zerofg.h"   // Eden Duo: ZeroFG (externals/zerofg, Apache-2.0 OR GPL-2.0-or-later); first, before X11's Status macro (desktop Linux)

#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "common/frame_gen_input.h"
#include "common/fs/file.h"
#include "common/fs/fs.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "common/settings.h"
#include "video_core/frame_gen/lossless_dll.h"
#include "video_core/renderer_vulkan/present/frame_gen.h"
#include "video_core/renderer_vulkan/present/util.h"
#include "video_core/renderer_vulkan/vk_present_manager.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/vulkan_common/vulkan_device.h"

#ifdef Status   // Xlib (desktop Linux) defines Status as int, which ZeroFG's zerofg::Status would read as
#undef Status
#endif

namespace Vulkan {

namespace {

constexpr size_t COLOR_CHANNELS = 4;
constexpr u64 LSFG_REQUIRED_FRAMES = 2;
constexpr u32 LSFG_RECURRENCE_FRAMES = 2;
constexpr u32 STABLE_MODE_ID = 1;
constexpr u32 ZEROFG_BACKEND_ID = 1;
// one ZeroFG frame context per present frame: a frame is drawn again only after its present_done fence (vk_present_manager.cpp)
constexpr u32 ZEROFG_CONTEXTS = static_cast<u32>(LSFG_MAX_TARGETS);
static_assert(ZEROFG_CONTEXTS <= 8, "ZeroFG allows 8 frame contexts");

static constexpr u32 DEPTH_PACK_SPV[] = {
    0x07230203u, 0x00010000u, 0x000d000au, 0x000000b4u, 0x00000000u, 0x00020011u, 0x00000001u, 0x00020011u,
    0x00000032u, 0x0006000bu, 0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0x00000000u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0006000fu, 0x00000005u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x0000000du,
    0x00060010u, 0x00000004u, 0x00000011u, 0x00000010u, 0x00000010u, 0x00000001u, 0x00040047u, 0x0000000du,
    0x0000000bu, 0x0000001cu, 0x00040047u, 0x00000016u, 0x00000022u, 0x00000000u, 0x00040047u, 0x00000016u,
    0x00000021u, 0x00000001u, 0x00050048u, 0x00000035u, 0x00000000u, 0x00000023u, 0x00000000u, 0x00050048u,
    0x00000035u, 0x00000001u, 0x00000023u, 0x00000010u, 0x00030047u, 0x00000035u, 0x00000002u, 0x00040047u,
    0x0000006du, 0x00000022u, 0x00000000u, 0x00040047u, 0x0000006du, 0x00000021u, 0x00000000u, 0x00040047u,
    0x0000009du, 0x0000000bu, 0x00000019u, 0x00020013u, 0x00000002u, 0x00030021u, 0x00000003u, 0x00000002u,
    0x00040015u, 0x00000006u, 0x00000020u, 0x00000001u, 0x00040017u, 0x00000007u, 0x00000006u, 0x00000002u,
    0x00040015u, 0x0000000au, 0x00000020u, 0x00000000u, 0x00040017u, 0x0000000bu, 0x0000000au, 0x00000003u,
    0x00040020u, 0x0000000cu, 0x00000001u, 0x0000000bu, 0x0004003bu, 0x0000000cu, 0x0000000du, 0x00000001u,
    0x00040017u, 0x0000000eu, 0x0000000au, 0x00000002u, 0x00030016u, 0x00000013u, 0x00000020u, 0x00090019u,
    0x00000014u, 0x00000013u, 0x00000001u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000002u, 0x00000004u,
    0x00040020u, 0x00000015u, 0x00000000u, 0x00000014u, 0x0004003bu, 0x00000015u, 0x00000016u, 0x00000000u,
    0x00020014u, 0x0000001bu, 0x00040017u, 0x0000001cu, 0x0000001bu, 0x00000002u, 0x00040017u, 0x00000022u,
    0x00000013u, 0x00000004u, 0x00040017u, 0x00000028u, 0x00000013u, 0x00000002u, 0x0004002bu, 0x00000013u,
    0x0000002du, 0x3f000000u, 0x0004001eu, 0x00000035u, 0x00000022u, 0x00000013u, 0x00040020u, 0x00000036u,
    0x00000009u, 0x00000035u, 0x0004003bu, 0x00000036u, 0x00000037u, 0x00000009u, 0x0004002bu, 0x00000006u,
    0x00000038u, 0x00000000u, 0x00040020u, 0x00000039u, 0x00000009u, 0x00000022u, 0x0004002bu, 0x00000013u,
    0x00000043u, 0x00000000u, 0x0005002cu, 0x00000028u, 0x00000044u, 0x00000043u, 0x00000043u, 0x0004002bu,
    0x00000013u, 0x0000004bu, 0x3f800000u, 0x0005002cu, 0x00000028u, 0x0000004cu, 0x0000004bu, 0x0000004bu,
    0x0004002bu, 0x00000006u, 0x0000005cu, 0x00000001u, 0x00040020u, 0x0000005du, 0x00000009u, 0x00000013u,
    0x0004002bu, 0x0000000au, 0x00000063u, 0x00000001u, 0x00090019u, 0x0000006au, 0x00000013u, 0x00000001u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000001u, 0x00000000u, 0x0003001bu, 0x0000006bu, 0x0000006au,
    0x00040020u, 0x0000006cu, 0x00000000u, 0x0000006bu, 0x0004003bu, 0x0000006cu, 0x0000006du, 0x00000000u,
    0x0004002bu, 0x0000000au, 0x00000071u, 0x00000000u, 0x0004002bu, 0x00000013u, 0x0000007au, 0x40000000u,
    0x0004002bu, 0x00000013u, 0x0000007du, 0x33d6bf95u, 0x0004002bu, 0x00000013u, 0x0000007fu, 0x3e800000u,
    0x0004002bu, 0x00000013u, 0x0000008cu, 0x437e0000u, 0x0004002bu, 0x0000000au, 0x0000009cu, 0x00000010u,
    0x0006002cu, 0x0000000bu, 0x0000009du, 0x0000009cu, 0x0000009cu, 0x00000063u, 0x0005002cu, 0x00000028u,
    0x000000abu, 0x0000002du, 0x0000002du, 0x0004002bu, 0x00000013u, 0x000000adu, 0x3b808081u, 0x0004002bu,
    0x00000013u, 0x000000aeu, 0xbf000000u, 0x00050036u, 0x00000002u, 0x00000004u, 0x00000000u, 0x00000003u,
    0x000200f8u, 0x00000005u, 0x000300f7u, 0x0000009eu, 0x00000000u, 0x000300fbu, 0x00000071u, 0x0000009fu,
    0x000200f8u, 0x0000009fu, 0x0004003du, 0x0000000bu, 0x0000000fu, 0x0000000du, 0x0007004fu, 0x0000000eu,
    0x00000010u, 0x0000000fu, 0x0000000fu, 0x00000000u, 0x00000001u, 0x0004007cu, 0x00000007u, 0x00000011u,
    0x00000010u, 0x0004003du, 0x00000014u, 0x00000017u, 0x00000016u, 0x00040068u, 0x00000007u, 0x00000018u,
    0x00000017u, 0x000500afu, 0x0000001cu, 0x0000001du, 0x00000011u, 0x00000018u, 0x0004009au, 0x0000001bu,
    0x0000001eu, 0x0000001du, 0x000300f7u, 0x00000020u, 0x00000000u, 0x000400fau, 0x0000001eu, 0x0000001fu,
    0x00000020u, 0x000200f8u, 0x0000001fu, 0x000200f9u, 0x0000009eu, 0x000200f8u, 0x00000020u, 0x0004003du,
    0x00000014u, 0x00000025u, 0x00000016u, 0x00050062u, 0x00000022u, 0x00000027u, 0x00000025u, 0x00000011u,
    0x0004006fu, 0x00000028u, 0x0000002cu, 0x00000011u, 0x00050081u, 0x00000028u, 0x0000002fu, 0x0000002cu,
    0x000000abu, 0x0004006fu, 0x00000028u, 0x00000031u, 0x00000018u, 0x00050088u, 0x00000028u, 0x00000032u,
    0x0000002fu, 0x00000031u, 0x00050041u, 0x00000039u, 0x0000003au, 0x00000037u, 0x00000038u, 0x0004003du,
    0x00000022u, 0x0000003bu, 0x0000003au, 0x0007004fu, 0x00000028u, 0x0000003cu, 0x0000003bu, 0x0000003bu,
    0x00000000u, 0x00000001u, 0x00050083u, 0x00000028u, 0x0000003du, 0x00000032u, 0x0000003cu, 0x0007004fu,
    0x00000028u, 0x00000040u, 0x0000003bu, 0x0000003bu, 0x00000002u, 0x00000003u, 0x00050085u, 0x00000028u,
    0x00000041u, 0x0000003du, 0x00000040u, 0x000500b8u, 0x0000001cu, 0x00000045u, 0x00000041u, 0x00000044u,
    0x0004009au, 0x0000001bu, 0x00000046u, 0x00000045u, 0x000400a8u, 0x0000001bu, 0x00000047u, 0x00000046u,
    0x000300f7u, 0x00000049u, 0x00000000u, 0x000400fau, 0x00000047u, 0x00000048u, 0x00000049u, 0x000200f8u,
    0x00000048u, 0x000500bau, 0x0000001cu, 0x0000004du, 0x00000041u, 0x0000004cu, 0x0004009au, 0x0000001bu,
    0x0000004eu, 0x0000004du, 0x000200f9u, 0x00000049u, 0x000200f8u, 0x00000049u, 0x000700f5u, 0x0000001bu,
    0x0000004fu, 0x00000046u, 0x00000020u, 0x0000004eu, 0x00000048u, 0x000300f7u, 0x00000051u, 0x00000000u,
    0x000400fau, 0x0000004fu, 0x00000050u, 0x00000051u, 0x000200f8u, 0x00000050u, 0x0004003du, 0x00000014u,
    0x00000052u, 0x00000016u, 0x00050051u, 0x00000013u, 0x00000057u, 0x00000027u, 0x00000000u, 0x00050051u,
    0x00000013u, 0x00000058u, 0x00000027u, 0x00000001u, 0x00050051u, 0x00000013u, 0x00000059u, 0x00000027u,
    0x00000002u, 0x00070050u, 0x00000022u, 0x0000005au, 0x00000057u, 0x00000058u, 0x00000059u, 0x00000043u,
    0x00040063u, 0x00000052u, 0x00000011u, 0x0000005au, 0x000200f9u, 0x0000009eu, 0x000200f8u, 0x00000051u,
    0x00050041u, 0x0000005du, 0x0000005eu, 0x00000037u, 0x0000005cu, 0x0004003du, 0x00000013u, 0x0000005fu,
    0x0000005eu, 0x000500bau, 0x0000001bu, 0x00000060u, 0x0000005fu, 0x0000002du, 0x000300f7u, 0x00000062u,
    0x00000000u, 0x000400fau, 0x00000060u, 0x00000061u, 0x00000062u, 0x000200f8u, 0x00000061u, 0x00050051u,
    0x00000013u, 0x00000066u, 0x00000041u, 0x00000001u, 0x00050083u, 0x00000013u, 0x00000067u, 0x0000004bu,
    0x00000066u, 0x00060052u, 0x00000028u, 0x000000b1u, 0x00000067u, 0x00000041u, 0x00000001u, 0x000200f9u,
    0x00000062u, 0x000200f8u, 0x00000062u, 0x000700f5u, 0x00000028u, 0x000000b3u, 0x00000041u, 0x00000051u,
    0x000000b1u, 0x00000061u, 0x0004003du, 0x0000006bu, 0x0000006eu, 0x0000006du, 0x00070058u, 0x00000022u,
    0x00000070u, 0x0000006eu, 0x000000b3u, 0x00000002u, 0x00000043u, 0x00050051u, 0x00000013u, 0x00000072u,
    0x00000070u, 0x00000000u, 0x0008000cu, 0x00000013u, 0x00000073u, 0x00000001u, 0x0000002bu, 0x00000072u,
    0x00000043u, 0x0000004bu, 0x000500b8u, 0x0000001bu, 0x00000076u, 0x00000073u, 0x0000002du, 0x000300f7u,
    0x00000079u, 0x00000000u, 0x000400fau, 0x00000076u, 0x00000078u, 0x00000082u, 0x000200f8u, 0x00000078u,
    0x00050085u, 0x00000013u, 0x0000007cu, 0x0000007au, 0x00000073u, 0x0007000cu, 0x00000013u, 0x0000007eu,
    0x00000001u, 0x00000028u, 0x0000007cu, 0x0000007du, 0x0007000cu, 0x00000013u, 0x00000080u, 0x00000001u,
    0x0000001au, 0x0000007eu, 0x0000007fu, 0x00050085u, 0x00000013u, 0x00000081u, 0x0000002du, 0x00000080u,
    0x000200f9u, 0x00000079u, 0x000200f8u, 0x00000082u, 0x00050083u, 0x00000013u, 0x00000084u, 0x0000004bu,
    0x00000073u, 0x00050085u, 0x00000013u, 0x00000085u, 0x0000007au, 0x00000084u, 0x0007000cu, 0x00000013u,
    0x00000086u, 0x00000001u, 0x00000028u, 0x00000085u, 0x0000007du, 0x0007000cu, 0x00000013u, 0x00000087u,
    0x00000001u, 0x0000001au, 0x00000086u, 0x0000007fu, 0x0008000cu, 0x00000013u, 0x00000089u, 0x00000001u,
    0x00000032u, 0x000000aeu, 0x00000087u, 0x0000004bu, 0x000200f9u, 0x00000079u, 0x000200f8u, 0x00000079u,
    0x000700f5u, 0x00000013u, 0x000000a4u, 0x00000081u, 0x00000078u, 0x00000089u, 0x00000082u, 0x0008000cu,
    0x00000013u, 0x0000008eu, 0x00000001u, 0x0000002bu, 0x000000a4u, 0x00000043u, 0x0000004bu, 0x0008000cu,
    0x00000013u, 0x00000090u, 0x00000001u, 0x00000032u, 0x0000008cu, 0x0000008eu, 0x0000004bu, 0x00050085u,
    0x00000013u, 0x00000092u, 0x00000090u, 0x000000adu, 0x0004003du, 0x00000014u, 0x00000093u, 0x00000016u,
    0x00050051u, 0x00000013u, 0x00000098u, 0x00000027u, 0x00000000u, 0x00050051u, 0x00000013u, 0x00000099u,
    0x00000027u, 0x00000001u, 0x00050051u, 0x00000013u, 0x0000009au, 0x00000027u, 0x00000002u, 0x00070050u,
    0x00000022u, 0x0000009bu, 0x00000098u, 0x00000099u, 0x0000009au, 0x00000092u, 0x00040063u, 0x00000093u,
    0x00000011u, 0x0000009bu, 0x000200f9u, 0x0000009eu, 0x000200f8u, 0x0000009eu, 0x000100fdu, 0x00010038u,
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

static const uint32_t DEPTH_POST_SPV[] = {
    0x07230203u, 0x00010000u, 0x000d000au, 0x0000015du, 0x00000000u, 0x00020011u, 0x00000001u, 0x00020011u,
    0x00000032u, 0x0006000bu, 0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0x00000000u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0006000fu, 0x00000005u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x00000014u,
    0x00060010u, 0x00000004u, 0x00000011u, 0x00000010u, 0x00000010u, 0x00000001u, 0x00040047u, 0x0000000du,
    0x00000022u, 0x00000000u, 0x00040047u, 0x0000000du, 0x00000021u, 0x00000002u, 0x00040047u, 0x00000014u,
    0x0000000bu, 0x0000001cu, 0x00040047u, 0x00000044u, 0x00000022u, 0x00000000u, 0x00040047u, 0x00000044u,
    0x00000021u, 0x00000000u, 0x00040047u, 0x0000004au, 0x00000022u, 0x00000000u, 0x00040047u, 0x0000004au,
    0x00000021u, 0x00000001u, 0x00040047u, 0x00000139u, 0x0000000bu, 0x00000019u, 0x00020013u, 0x00000002u,
    0x00030021u, 0x00000003u, 0x00000002u, 0x00040015u, 0x00000006u, 0x00000020u, 0x00000001u, 0x00040017u,
    0x00000007u, 0x00000006u, 0x00000002u, 0x00030016u, 0x0000000au, 0x00000020u, 0x00090019u, 0x0000000bu,
    0x0000000au, 0x00000001u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000002u, 0x00000004u, 0x00040020u,
    0x0000000cu, 0x00000000u, 0x0000000bu, 0x0004003bu, 0x0000000cu, 0x0000000du, 0x00000000u, 0x00040015u,
    0x00000011u, 0x00000020u, 0x00000000u, 0x00040017u, 0x00000012u, 0x00000011u, 0x00000003u, 0x00040020u,
    0x00000013u, 0x00000001u, 0x00000012u, 0x0004003bu, 0x00000013u, 0x00000014u, 0x00000001u, 0x00040017u,
    0x00000015u, 0x00000011u, 0x00000002u, 0x00020014u, 0x00000019u, 0x0004002bu, 0x00000011u, 0x0000001au,
    0x00000000u, 0x0004002bu, 0x00000011u, 0x00000024u, 0x00000001u, 0x00040017u, 0x0000002eu, 0x0000000au,
    0x00000002u, 0x0004002bu, 0x0000000au, 0x00000031u, 0x3f800000u, 0x0004002bu, 0x0000000au, 0x00000039u,
    0x3f000000u, 0x00040017u, 0x0000003eu, 0x0000000au, 0x00000004u, 0x00090019u, 0x00000041u, 0x0000000au,
    0x00000001u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000001u, 0x00000000u, 0x0003001bu, 0x00000042u,
    0x00000041u, 0x00040020u, 0x00000043u, 0x00000000u, 0x00000042u, 0x0004003bu, 0x00000043u, 0x00000044u,
    0x00000000u, 0x0004002bu, 0x0000000au, 0x00000047u, 0x00000000u, 0x0004003bu, 0x00000043u, 0x0000004au,
    0x00000000u, 0x0004002bu, 0x0000000au, 0x00000052u, 0x3ba3d70au, 0x0004002bu, 0x0000000au, 0x00000064u,
    0x3d23d70au, 0x00040017u, 0x0000006au, 0x0000000au, 0x00000003u, 0x0004002bu, 0x0000000au, 0x0000007cu,
    0x3e109091u, 0x0004002bu, 0x0000000au, 0x00000082u, 0x40400000u, 0x0004002bu, 0x0000000au, 0x0000011bu,
    0x3eaaaaabu, 0x0006002cu, 0x0000006au, 0x0000011cu, 0x0000011bu, 0x0000011bu, 0x0000011bu, 0x0004002bu,
    0x0000000au, 0x00000120u, 0x3d008081u, 0x0004002bu, 0x0000000au, 0x00000126u, 0x3a83126fu, 0x0004002bu,
    0x00000011u, 0x00000138u, 0x00000010u, 0x0006002cu, 0x00000012u, 0x00000139u, 0x00000138u, 0x00000138u,
    0x00000024u, 0x0005002cu, 0x0000002eu, 0x0000015au, 0x00000031u, 0x00000031u, 0x0005002cu, 0x0000002eu,
    0x0000015bu, 0x00000039u, 0x00000039u, 0x0004002bu, 0x0000000au, 0x0000015cu, 0x417effffu, 0x00050036u,
    0x00000002u, 0x00000004u, 0x00000000u, 0x00000003u, 0x000200f8u, 0x00000005u, 0x000300f7u, 0x0000013au,
    0x00000000u, 0x000300fbu, 0x0000001au, 0x0000013bu, 0x000200f8u, 0x0000013bu, 0x0004003du, 0x0000000bu,
    0x0000000eu, 0x0000000du, 0x00040068u, 0x00000007u, 0x0000000fu, 0x0000000eu, 0x0004003du, 0x00000012u,
    0x00000016u, 0x00000014u, 0x0007004fu, 0x00000015u, 0x00000017u, 0x00000016u, 0x00000016u, 0x00000000u,
    0x00000001u, 0x0004007cu, 0x00000007u, 0x00000018u, 0x00000017u, 0x00050051u, 0x00000006u, 0x0000001du,
    0x00000018u, 0x00000000u, 0x00050051u, 0x00000006u, 0x0000001fu, 0x0000000fu, 0x00000000u, 0x000500afu,
    0x00000019u, 0x00000020u, 0x0000001du, 0x0000001fu, 0x000400a8u, 0x00000019u, 0x00000021u, 0x00000020u,
    0x000300f7u, 0x00000023u, 0x00000000u, 0x000400fau, 0x00000021u, 0x00000022u, 0x00000023u, 0x000200f8u,
    0x00000022u, 0x00050051u, 0x00000006u, 0x00000026u, 0x00000018u, 0x00000001u, 0x00050051u, 0x00000006u,
    0x00000028u, 0x0000000fu, 0x00000001u, 0x000500afu, 0x00000019u, 0x00000029u, 0x00000026u, 0x00000028u,
    0x000200f9u, 0x00000023u, 0x000200f8u, 0x00000023u, 0x000700f5u, 0x00000019u, 0x0000002au, 0x00000020u,
    0x0000013bu, 0x00000029u, 0x00000022u, 0x000300f7u, 0x0000002cu, 0x00000000u, 0x000400fau, 0x0000002au,
    0x0000002bu, 0x0000002cu, 0x000200f8u, 0x0000002bu, 0x000200f9u, 0x0000013au, 0x000200f8u, 0x0000002cu,
    0x0004006fu, 0x0000002eu, 0x00000033u, 0x0000000fu, 0x00050088u, 0x0000002eu, 0x00000035u, 0x0000015au,
    0x00000033u, 0x0004006fu, 0x0000002eu, 0x00000038u, 0x00000018u, 0x00050081u, 0x0000002eu, 0x0000003bu,
    0x00000038u, 0x0000015bu, 0x00050085u, 0x0000002eu, 0x0000003du, 0x0000003bu, 0x00000035u, 0x0004003du,
    0x00000042u, 0x00000045u, 0x00000044u, 0x00070058u, 0x0000003eu, 0x00000048u, 0x00000045u, 0x0000003du,
    0x00000002u, 0x00000047u, 0x0004003du, 0x00000042u, 0x0000004bu, 0x0000004au, 0x00070058u, 0x0000003eu,
    0x0000004du, 0x0000004bu, 0x0000003du, 0x00000002u, 0x00000047u, 0x00050051u, 0x0000000au, 0x00000051u,
    0x00000048u, 0x00000003u, 0x000500b8u, 0x00000019u, 0x00000053u, 0x00000051u, 0x00000052u, 0x000400a8u,
    0x00000019u, 0x00000054u, 0x00000053u, 0x000300f7u, 0x00000056u, 0x00000000u, 0x000400fau, 0x00000054u,
    0x00000055u, 0x00000056u, 0x000200f8u, 0x00000055u, 0x00050051u, 0x0000000au, 0x00000058u, 0x0000004du,
    0x00000003u, 0x000500b8u, 0x00000019u, 0x00000059u, 0x00000058u, 0x00000052u, 0x000200f9u, 0x00000056u,
    0x000200f8u, 0x00000056u, 0x000700f5u, 0x00000019u, 0x0000005au, 0x00000053u, 0x0000002cu, 0x00000059u,
    0x00000055u, 0x000400a8u, 0x00000019u, 0x0000005bu, 0x0000005au, 0x000300f7u, 0x0000005du, 0x00000000u,
    0x000400fau, 0x0000005bu, 0x0000005cu, 0x0000005du, 0x000200f8u, 0x0000005cu, 0x00050051u, 0x0000000au,
    0x00000061u, 0x0000004du, 0x00000003u, 0x00050083u, 0x0000000au, 0x00000062u, 0x00000051u, 0x00000061u,
    0x0006000cu, 0x0000000au, 0x00000063u, 0x00000001u, 0x00000004u, 0x00000062u, 0x000500beu, 0x00000019u,
    0x00000065u, 0x00000063u, 0x00000064u, 0x000200f9u, 0x0000005du, 0x000200f8u, 0x0000005du, 0x000700f5u,
    0x00000019u, 0x00000066u, 0x0000005au, 0x00000056u, 0x00000065u, 0x0000005cu, 0x000300f7u, 0x00000068u,
    0x00000000u, 0x000400fau, 0x00000066u, 0x00000067u, 0x00000068u, 0x000200f8u, 0x00000067u, 0x000200f9u,
    0x0000013au, 0x000200f8u, 0x00000068u, 0x0008004fu, 0x0000006au, 0x0000006eu, 0x00000048u, 0x00000048u,
    0x00000000u, 0x00000001u, 0x00000002u, 0x0008004fu, 0x0000006au, 0x00000070u, 0x0000004du, 0x0000004du,
    0x00000000u, 0x00000001u, 0x00000002u, 0x00050083u, 0x0000006au, 0x00000071u, 0x0000006eu, 0x00000070u,
    0x0006000cu, 0x0000006au, 0x00000072u, 0x00000001u, 0x00000004u, 0x00000071u, 0x00050051u, 0x0000000au,
    0x00000074u, 0x00000072u, 0x00000000u, 0x00050051u, 0x0000000au, 0x00000076u, 0x00000072u, 0x00000001u,
    0x00050081u, 0x0000000au, 0x00000077u, 0x00000074u, 0x00000076u, 0x00050051u, 0x0000000au, 0x0000007au,
    0x00000072u, 0x00000002u, 0x00050081u, 0x0000000au, 0x0000007bu, 0x00000077u, 0x0000007au, 0x000500beu,
    0x00000019u, 0x0000007du, 0x0000007bu, 0x0000007cu, 0x000300f7u, 0x0000007fu, 0x00000000u, 0x000400fau,
    0x0000007du, 0x0000007eu, 0x0000007fu, 0x000200f8u, 0x0000007eu, 0x000200f9u, 0x0000013au, 0x000200f8u,
    0x0000007fu, 0x0005008eu, 0x0000002eu, 0x00000084u, 0x00000035u, 0x00000082u, 0x00050051u, 0x0000000au,
    0x00000089u, 0x00000084u, 0x00000000u, 0x0004007fu, 0x0000000au, 0x0000008au, 0x00000089u, 0x00050050u,
    0x0000002eu, 0x0000008bu, 0x0000008au, 0x00000047u, 0x0008000cu, 0x0000002eu, 0x0000008cu, 0x00000001u,
    0x00000032u, 0x0000003bu, 0x00000035u, 0x0000008bu, 0x00070058u, 0x0000003eu, 0x0000008du, 0x00000045u,
    0x0000008cu, 0x00000002u, 0x00000047u, 0x00050051u, 0x0000000au, 0x0000008eu, 0x0000008du, 0x00000003u,
    0x00050050u, 0x0000002eu, 0x00000094u, 0x00000089u, 0x00000047u, 0x0008000cu, 0x0000002eu, 0x00000095u,
    0x00000001u, 0x00000032u, 0x0000003bu, 0x00000035u, 0x00000094u, 0x00070058u, 0x0000003eu, 0x00000096u,
    0x00000045u, 0x00000095u, 0x00000002u, 0x00000047u, 0x00050051u, 0x0000000au, 0x00000097u, 0x00000096u,
    0x00000003u, 0x00050051u, 0x0000000au, 0x0000009cu, 0x00000084u, 0x00000001u, 0x0004007fu, 0x0000000au,
    0x0000009du, 0x0000009cu, 0x00050050u, 0x0000002eu, 0x0000009eu, 0x00000047u, 0x0000009du, 0x0008000cu,
    0x0000002eu, 0x0000009fu, 0x00000001u, 0x00000032u, 0x0000003bu, 0x00000035u, 0x0000009eu, 0x00070058u,
    0x0000003eu, 0x000000a0u, 0x00000045u, 0x0000009fu, 0x00000002u, 0x00000047u, 0x00050051u, 0x0000000au,
    0x000000a1u, 0x000000a0u, 0x00000003u, 0x00050050u, 0x0000002eu, 0x000000a7u, 0x00000047u, 0x0000009cu,
    0x0008000cu, 0x0000002eu, 0x000000a8u, 0x00000001u, 0x00000032u, 0x0000003bu, 0x00000035u, 0x000000a7u,
    0x00070058u, 0x0000003eu, 0x000000a9u, 0x00000045u, 0x000000a8u, 0x00000002u, 0x00000047u, 0x00050051u,
    0x0000000au, 0x000000aau, 0x000000a9u, 0x00000003u, 0x00050050u, 0x0000002eu, 0x000000b4u, 0x0000008au,
    0x0000009du, 0x0008000cu, 0x0000002eu, 0x000000b5u, 0x00000001u, 0x00000032u, 0x0000003bu, 0x00000035u,
    0x000000b4u, 0x00070058u, 0x0000003eu, 0x000000b6u, 0x00000045u, 0x000000b5u, 0x00000002u, 0x00000047u,
    0x00050051u, 0x0000000au, 0x000000b7u, 0x000000b6u, 0x00000003u, 0x00050050u, 0x0000002eu, 0x000000c0u,
    0x00000089u, 0x0000009du, 0x0008000cu, 0x0000002eu, 0x000000c1u, 0x00000001u, 0x00000032u, 0x0000003bu,
    0x00000035u, 0x000000c0u, 0x00070058u, 0x0000003eu, 0x000000c2u, 0x00000045u, 0x000000c1u, 0x00000002u,
    0x00000047u, 0x00050051u, 0x0000000au, 0x000000c3u, 0x000000c2u, 0x00000003u, 0x00050050u, 0x0000002eu,
    0x000000ccu, 0x0000008au, 0x0000009cu, 0x0008000cu, 0x0000002eu, 0x000000cdu, 0x00000001u, 0x00000032u,
    0x0000003bu, 0x00000035u, 0x000000ccu, 0x00070058u, 0x0000003eu, 0x000000ceu, 0x00000045u, 0x000000cdu,
    0x00000002u, 0x00000047u, 0x00050051u, 0x0000000au, 0x000000cfu, 0x000000ceu, 0x00000003u, 0x0008000cu,
    0x0000002eu, 0x000000d8u, 0x00000001u, 0x00000032u, 0x0000003bu, 0x00000035u, 0x00000084u, 0x00070058u,
    0x0000003eu, 0x000000d9u, 0x00000045u, 0x000000d8u, 0x00000002u, 0x00000047u, 0x00050051u, 0x0000000au,
    0x000000dau, 0x000000d9u, 0x00000003u, 0x0007000cu, 0x0000000au, 0x000000deu, 0x00000001u, 0x00000028u,
    0x0000008eu, 0x00000097u, 0x0007000cu, 0x0000000au, 0x000000e1u, 0x00000001u, 0x00000028u, 0x000000a1u,
    0x000000aau, 0x0007000cu, 0x0000000au, 0x000000e2u, 0x00000001u, 0x00000028u, 0x000000deu, 0x000000e1u,
    0x0007000cu, 0x0000000au, 0x000000e5u, 0x00000001u, 0x00000028u, 0x000000b7u, 0x000000c3u, 0x0007000cu,
    0x0000000au, 0x000000e8u, 0x00000001u, 0x00000028u, 0x000000cfu, 0x000000dau, 0x0007000cu, 0x0000000au,
    0x000000e9u, 0x00000001u, 0x00000028u, 0x000000e5u, 0x000000e8u, 0x0007000cu, 0x0000000au, 0x000000eau,
    0x00000001u, 0x00000028u, 0x000000e2u, 0x000000e9u, 0x0007000cu, 0x0000000au, 0x000000eeu, 0x00000001u,
    0x00000025u, 0x0000008eu, 0x00000097u, 0x0007000cu, 0x0000000au, 0x000000f1u, 0x00000001u, 0x00000025u,
    0x000000a1u, 0x000000aau, 0x0007000cu, 0x0000000au, 0x000000f2u, 0x00000001u, 0x00000025u, 0x000000eeu,
    0x000000f1u, 0x0007000cu, 0x0000000au, 0x000000f5u, 0x00000001u, 0x00000025u, 0x000000b7u, 0x000000c3u,
    0x0007000cu, 0x0000000au, 0x000000f8u, 0x00000001u, 0x00000025u, 0x000000cfu, 0x000000dau, 0x0007000cu,
    0x0000000au, 0x000000f9u, 0x00000001u, 0x00000025u, 0x000000f5u, 0x000000f8u, 0x0007000cu, 0x0000000au,
    0x000000fau, 0x00000001u, 0x00000025u, 0x000000f2u, 0x000000f9u, 0x00050083u, 0x0000000au, 0x000000ffu,
    0x000000eau, 0x00000051u, 0x00050083u, 0x0000000au, 0x00000103u, 0x00000051u, 0x000000fau, 0x0007000cu,
    0x0000000au, 0x00000104u, 0x00000001u, 0x00000028u, 0x000000ffu, 0x00000103u, 0x000500bcu, 0x00000019u,
    0x00000106u, 0x00000104u, 0x00000064u, 0x000300f7u, 0x00000108u, 0x00000000u, 0x000400fau, 0x00000106u,
    0x00000107u, 0x00000108u, 0x000200f8u, 0x00000107u, 0x000200f9u, 0x0000013au, 0x000200f8u, 0x00000108u,
    0x0004003du, 0x0000000bu, 0x0000010bu, 0x0000000du, 0x00050062u, 0x0000003eu, 0x0000010du, 0x0000010bu,
    0x00000018u, 0x00050081u, 0x0000006au, 0x00000113u, 0x0000006eu, 0x00000070u, 0x0005008eu, 0x0000006au,
    0x00000114u, 0x00000113u, 0x00000039u, 0x0008004fu, 0x0000006au, 0x00000117u, 0x0000010du, 0x0000010du,
    0x00000000u, 0x00000001u, 0x00000002u, 0x00050083u, 0x0000006au, 0x00000119u, 0x00000117u, 0x00000114u,
    0x0006000cu, 0x0000006au, 0x0000011au, 0x00000001u, 0x00000004u, 0x00000119u, 0x00050094u, 0x0000000au,
    0x0000011du, 0x0000011au, 0x0000011cu, 0x00050083u, 0x0000000au, 0x00000121u, 0x0000011du, 0x00000120u,
    0x00050085u, 0x0000000au, 0x00000123u, 0x00000121u, 0x0000015cu, 0x0008000cu, 0x0000000au, 0x00000124u,
    0x00000001u, 0x0000002bu, 0x00000123u, 0x00000047u, 0x00000031u, 0x000500bau, 0x00000019u, 0x00000127u,
    0x00000124u, 0x00000126u, 0x000300f7u, 0x00000129u, 0x00000000u, 0x000400fau, 0x00000127u, 0x00000128u,
    0x00000129u, 0x000200f8u, 0x00000128u, 0x0004003du, 0x0000000bu, 0x0000012au, 0x0000000du, 0x00060050u,
    0x0000006au, 0x00000130u, 0x00000124u, 0x00000124u, 0x00000124u, 0x0008000cu, 0x0000006au, 0x00000131u,
    0x00000001u, 0x0000002eu, 0x00000117u, 0x00000114u, 0x00000130u, 0x00050051u, 0x0000000au, 0x00000133u,
    0x0000010du, 0x00000003u, 0x00050051u, 0x0000000au, 0x00000134u, 0x00000131u, 0x00000000u, 0x00050051u,
    0x0000000au, 0x00000135u, 0x00000131u, 0x00000001u, 0x00050051u, 0x0000000au, 0x00000136u, 0x00000131u,
    0x00000002u, 0x00070050u, 0x0000003eu, 0x00000137u, 0x00000134u, 0x00000135u, 0x00000136u, 0x00000133u,
    0x00040063u, 0x0000012au, 0x00000018u, 0x00000137u, 0x000200f9u, 0x00000129u, 0x000200f8u, 0x00000129u,
    0x000200f9u, 0x0000013au, 0x000200f8u, 0x0000013au, 0x000100fdu, 0x00010038u,
};

FrameGen::FrameGen(MemoryAllocator& memory_allocator_, Scheduler& scheduler_)
    : memory_allocator{memory_allocator_}, scheduler{scheduler_} {}

FrameGen::~FrameGen() = default;

void FrameGen::InitDuoExtensions(const Device& device) {
    if (duo_ext_inited) {
        return;
    }
    duo_ext_inited = true;
#ifdef __ANDROID__
    struct stat st {};
    duo_depth_on =
        (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_depth_on", &st) == 0);
    duo_depth_post_on =
        (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_depth_post_on", &st) == 0);
    duo_depth_dump_on =
        (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_depth_dump_on", &st) == 0);
    duo_gpu_time_on =
        (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_gpu_time_log_on", &st) == 0);
#endif
    const auto& dld = device.GetLogical();
    if ((duo_depth_on || duo_depth_post_on || duo_depth_dump_on) && !depth_pack_pipe) {
        const std::array bindings{
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                         VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
                                         VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        depth_pack_dsl = dld.CreateDescriptorSetLayout({
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .bindingCount = static_cast<u32>(bindings.size()),
            .pBindings = bindings.data(),
        });
        const VkPushConstantRange pcr{
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .offset = 0,
            .size = 20,
        };
        const VkDescriptorSetLayout dsl_h = *depth_pack_dsl;
        depth_pack_layout = dld.CreatePipelineLayout({
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .setLayoutCount = 1,
            .pSetLayouts = &dsl_h,
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &pcr,
        });
        auto mod = dld.CreateShaderModule({
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .codeSize = sizeof(DEPTH_PACK_SPV),
            .pCode = DEPTH_PACK_SPV,
        });
        depth_pack_pipe = dld.CreateComputePipeline({
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .pNext = nullptr,
                      .flags = 0,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                      .module = *mod,
                      .pName = "main",
                      .pSpecializationInfo = nullptr},
            .layout = *depth_pack_layout,
            .basePipelineHandle = VK_NULL_HANDLE,
            .basePipelineIndex = 0,
        });
        const std::array psizes{
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4},
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4},
        };
        depth_pack_pool = dld.CreateDescriptorPool({
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .maxSets = 4,
            .poolSizeCount = static_cast<u32>(psizes.size()),
            .pPoolSizes = psizes.data(),
        });
        const std::array<VkDescriptorSetLayout, 4> dsls{dsl_h, dsl_h, dsl_h, dsl_h};
        auto sets = depth_pack_pool.Allocate({
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .pNext = nullptr,
            .descriptorPool = *depth_pack_pool,
            .descriptorSetCount = 4,
            .pSetLayouts = dsls.data(),
        });
        for (size_t i = 0; i < 4; ++i) {
            depth_pack_sets[i] = sets[i];
        }
        depth_pack_sampler = dld.CreateSampler({
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .magFilter = VK_FILTER_NEAREST,
            .minFilter = VK_FILTER_NEAREST,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .mipLodBias = 0.0f,
            .anisotropyEnable = VK_FALSE,
            .maxAnisotropy = 1.0f,
            .compareEnable = VK_FALSE,
            .compareOp = VK_COMPARE_OP_ALWAYS,
            .minLod = 0.0f,
            .maxLod = 0.0f,
            .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
            .unnormalizedCoordinates = VK_FALSE,
        });
    }
    if (duo_depth_post_on && !depth_post_pipe) {
        const std::array pbindings{
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                         VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                         VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
                                         VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        depth_post_dsl = dld.CreateDescriptorSetLayout({
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .bindingCount = static_cast<u32>(pbindings.size()),
            .pBindings = pbindings.data(),
        });
        const VkDescriptorSetLayout pdsl_h = *depth_post_dsl;
        depth_post_layout = dld.CreatePipelineLayout({
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .setLayoutCount = 1,
            .pSetLayouts = &pdsl_h,
            .pushConstantRangeCount = 0,
            .pPushConstantRanges = nullptr,
        });
        auto pmod = dld.CreateShaderModule({
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .codeSize = sizeof(DEPTH_POST_SPV),
            .pCode = DEPTH_POST_SPV,
        });
        depth_post_pipe = dld.CreateComputePipeline({
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .pNext = nullptr,
                      .flags = 0,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                      .module = *pmod,
                      .pName = "main",
                      .pSpecializationInfo = nullptr},
            .layout = *depth_post_layout,
            .basePipelineHandle = VK_NULL_HANDLE,
            .basePipelineIndex = 0,
        });
        const std::array ppsizes{
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16},
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8},
        };
        depth_post_pool = dld.CreateDescriptorPool({
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .maxSets = 8,
            .poolSizeCount = static_cast<u32>(ppsizes.size()),
            .pPoolSizes = ppsizes.data(),
        });
        const std::array<VkDescriptorSetLayout, 8> pdsls{
            pdsl_h, pdsl_h, pdsl_h, pdsl_h, pdsl_h, pdsl_h, pdsl_h, pdsl_h};
        auto psets = depth_post_pool.Allocate({
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .pNext = nullptr,
            .descriptorPool = *depth_post_pool,
            .descriptorSetCount = 8,
            .pSetLayouts = pdsls.data(),
        });
        for (size_t i = 0; i < 8; ++i) {
            depth_post_sets[i] = psets[i];
        }
    }
    if (duo_gpu_time_on && !gpu_ts_pool) {
        if (device.GetDispatchLoader().vkGetDeviceProcAddr) {
            pfn_write_ts = reinterpret_cast<PFN_vkCmdWriteTimestamp>(
                device.GetDispatchLoader().vkGetDeviceProcAddr(*device.GetLogical(),
                                                               "vkCmdWriteTimestamp"));
        }
        gpu_ts_pool = dld.CreateQueryPool({
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = 4,
            .pipelineStatistics = 0,
        });
    }
}

void FrameGen::PackDepthIntoInput(const Device& device, vk::CommandBuffer cmdbuf, LsfgImage& input,
                                  VkImageView depth_view, std::array<f32, 4> depth_rect) {
    const VkDescriptorSet dset = depth_pack_sets[depth_pack_slot++ % depth_pack_sets.size()];
    if (!depth_pack_pipe || dset == VK_NULL_HANDLE || depth_view == VK_NULL_HANDLE) {
        return;
    }
    const VkDescriptorImageInfo di0{
        .sampler = *depth_pack_sampler,
        .imageView = depth_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    const VkDescriptorImageInfo di1{
        .sampler = VK_NULL_HANDLE,
        .imageView = input.View(),
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    const std::array writes{
        VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dset, 0, 0,
                             1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di0, nullptr, nullptr},
        VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dset, 1, 0,
                             1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &di1, nullptr, nullptr},
    };
    device.GetLogical().UpdateDescriptorSets(writes, {});
    const VkImageMemoryBarrier pre = MakeTransitionBarrier(
        input.Handle(), VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
        VK_IMAGE_LAYOUT_GENERAL);
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, {}, {}, pre);
    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *depth_pack_pipe);
    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, *depth_pack_layout, 0, dset, {});
    const std::array<f32, 5> pc{depth_rect[0], depth_rect[1], depth_rect[2], depth_rect[3], 0.0f};
    cmdbuf.PushConstants(*depth_pack_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc.data());
    const VkExtent2D ext = input.Extent();
    cmdbuf.Dispatch((ext.width + 15u) / 16u, (ext.height + 15u) / 16u, 1u);
    const VkImageMemoryBarrier post = MakeTransitionBarrier(
        input.Handle(), VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, {}, {}, post);
}

void FrameGen::DumpDepthPair(u64 count, LsfgImage& input) {
    const std::filesystem::path dir =
        Common::FS::GetEdenPath(Common::FS::EdenPath::LosslessDir) / "fg_depth_dump";
    if (!Common::FS::CreateDirs(dir)) {
        return;
    }
    const VkExtent2D ext = input.Extent();
    const VkDeviceSize size = static_cast<VkDeviceSize>(ext.width) * ext.height * COLOR_CHANNELS;
    vk::Buffer buffer = CreateWrappedBuffer(memory_allocator, size, MemoryUsage::Download);
    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([handle = input.Handle(), dst = *buffer, ext](vk::CommandBuffer cmdbuf) {
        DownloadColorImage(cmdbuf, handle, dst, VkExtent3D{ext.width, ext.height, 1});
    });
    scheduler.Finish();
    buffer.Invalidate();
    const std::span<u8> mapped = buffer.Mapped();
    const size_t n = static_cast<size_t>(ext.width) * ext.height;
    if (mapped.size() < n * 4) {
        return;
    }
    std::vector<u8> depth_gray(n);
    u32 dmin = 255, dmax = 0, nz = 0;
    u64 dsum = 0;
    for (size_t i = 0; i < n; ++i) {
        const u8 a = mapped[i * 4 + 3];
        depth_gray[i] = a;
        if (a > 0) {
            ++nz;
            dmin = std::min<u32>(dmin, a);
            dmax = std::max<u32>(dmax, a);
            dsum += a;
        }
    }
    const std::string stem = "frame_" + std::to_string(count);
    WriteColorPpm(dir / (stem + "_rgb.ppm"), ext, mapped, IsBlueFirst(input.Format()));
    WriteGrayscalePgm(dir / (stem + "_depth.pgm"), ext, depth_gray);
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_ERROR, "EdenFG",
                        "FG_DEPTH frame=%llu ext=%ux%u min=%u max=%u mean=%.1f nonzero=%.1f%%",
                        static_cast<unsigned long long>(count), ext.width, ext.height,
                        nz ? dmin : 0u, dmax, nz ? static_cast<double>(dsum) / nz : 0.0,
                        100.0 * static_cast<double>(nz) / static_cast<double>(n));
#endif
}

void FrameGen::PollGpuTimestamps(const Device& device) {
    if (!duo_gpu_time_on || !gpu_ts_pool || !gpu_ts_pending) {
        return;
    }
    std::array<u64, 4> ts{};
    const auto& dld = device.GetDispatchLoader();
    if (!dld.vkGetQueryPoolResults) {
        return;
    }
    const VkResult res = dld.vkGetQueryPoolResults(
        *device.GetLogical(), *gpu_ts_pool, 0, 4, sizeof(ts), ts.data(), sizeof(u64),
        VK_QUERY_RESULT_64_BIT);
    if (res != VK_SUCCESS) {
        return;
    }
    gpu_ts_pending = false;
    const f64 period_ms = static_cast<f64>(device.GetPhysical().GetProperties().limits.timestampPeriod) * 1e-6;
    if (ts[1] > ts[0]) {
        gpu_ts_shared_sum_ms += static_cast<f64>(ts[1] - ts[0]) * period_ms;
    }
    if (ts[3] > ts[2]) {
        gpu_ts_gen_sum_ms += static_cast<f64>(ts[3] - ts[2]) * period_ms;
    }
    ++gpu_ts_samples;
#ifdef __ANDROID__
    if (gpu_ts_samples >= 120) {
        const f64 sm = gpu_ts_shared_sum_ms / gpu_ts_samples;
        const f64 gm = gpu_ts_gen_sum_ms / gpu_ts_samples;
        __android_log_print(ANDROID_LOG_ERROR, "EdenFG",
                            "FG_GPUTIME n=%u shared=%.3fms gen=%.3fms total=%.3fms",
                            gpu_ts_samples, sm, gm, sm + gm);
        gpu_ts_samples = 0;
        gpu_ts_shared_sum_ms = 0.0;
        gpu_ts_gen_sum_ms = 0.0;
    }
#endif
}

u64 FrameGen::RecommendedHoldNs() const noexcept {
    if (!generated || last_generations == 0) {
        return 0;
    }
    const f32 iv_s = pacer.SmoothedInterval();
    const f64 base_s = (iv_s >= 0.010f && iv_s <= 0.100f) ? static_cast<f64>(iv_s) : (1.0 / 30.0);
    const f64 hold_s = base_s / static_cast<f64>(last_generations + 1);
    return static_cast<u64>(std::clamp(hold_s * 1e9, 8'000'000.0, 34'000'000.0));
}

void FrameGen::Process(const Device& device, Frame* frame, VkFormat format,
                       VkExtent2D guest_extent, VkImageView depth_view,
                       std::array<f32, 4> depth_rect) {
    generated = false;

    if (!shaders) {
        shaders.emplace(device);
    }
    InitDuoExtensions(device);
    PollGpuTimestamps(device);

    if (!Settings::values.frame_gen.GetValue() || (unavailable && !UseZeroFg())) {
        if (chain || zfg) {
            scheduler.Finish();
            chain.reset();
            FreeZeroFg();
        }
        zfg_failed = false;   // (a later on tries ZeroFG again)
        zfg_logged_fail = false;
        warm_streak = 0;
        stable_fallback_active = false;
        stable_release_started = false;
        return;
    }

    if (UseZeroFg()) {   // Eden Duo: ZeroFG needs no Lossless.dll shaders
        if (chain) {
            scheduler.Finish();
            chain.reset();
        }
        ProcessZeroFg(device, frame, format);
        return;
    }
    if (zfg) {
        scheduler.Finish();
        FreeZeroFg();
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

    if (Settings::values.frame_gen_mode.GetValue() == STABLE_MODE_ID) {
        UpdateStableStickState();
    } else {
        stable_fallback_active = false;
        stable_release_started = false;
    }

    const bool is_duo_dll = VideoCore::FrameGen::IsDuoDropinDll();
#ifdef __ANDROID__
    if ((count % 30u) == 0u && !duo_depth_dump_on) {
        struct stat st {};
        if (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_depth_dump_now", &st) == 0) {
            duo_depth_dump_on = true;
            duo_depth_dumped = 0;
            if (!depth_pack_pipe) {
                duo_ext_inited = false;
                InitDuoExtensions(device);
            }
        }
    }
#endif
    const bool pack_depth =
        depth_view != VK_NULL_HANDLE &&
        ((duo_depth_on && is_duo_dll) || duo_depth_post_on || duo_depth_dump_on);
    duo_depth_valid_this_frame = pack_depth;
    const bool want_gpu_ts = duo_gpu_time_on && gpu_ts_pool && !gpu_ts_pending && warm;

    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([this, &device, source = *frame->image, extent, count, dispatch = warm,
                      pack_depth, depth_view, depth_rect, want_gpu_ts](vk::CommandBuffer cmdbuf) {
        CopyPresentedFrame(cmdbuf, source, chain->Input(count), extent);
        if (pack_depth) {
            PackDepthIntoInput(device, cmdbuf, chain->Input(count), depth_view, depth_rect);
        }
        if (want_gpu_ts && pfn_write_ts) {
            cmdbuf.ResetQueryPool(*gpu_ts_pool, 0, 4);
            pfn_write_ts(*cmdbuf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, *gpu_ts_pool, 0);
        }
        if (dispatch) {
            chain->DispatchShared(cmdbuf, count);
        }
        if (want_gpu_ts && pfn_write_ts) {
            pfn_write_ts(*cmdbuf, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, *gpu_ts_pool, 1);
        }
    });
    if (want_gpu_ts) {
        gpu_ts_pending = true;
    }

    if (duo_depth_dump_on && pack_depth && duo_depth_dumped < 10) {
        DumpDepthPair(count, chain->Input(count));
        ++duo_depth_dumped;
        if (duo_depth_dumped >= 10) {
            duo_depth_dump_on = false;
#ifdef __ANDROID__
            unlink("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_depth_dump_now");
#endif
        }
    }

    const bool dump_requested = generated && Settings::values.frame_gen_dump_flow.GetValue();
    if (!dump_requested) {
        dumped = false;
    } else if (!dumped) {
        DumpDebugImages(count);
        dumped = true;
    }
}

size_t FrameGen::WantedGenerations(size_t capacity, f64 acquire_wait_s, bool reset_interval) {
    if (UseZeroFg() ? zfg_failed : unavailable) {
        plan = {};
        return 0;
    }
    if (reset_interval) {
        pacer.ResetIntervalToDefault();
    }
    plan = pacer.Plan(capacity, acquire_wait_s);
    return plan.generations;
}

size_t FrameGen::GeneratedFrameCount() const {
    return generated ? last_generations : 0;
}

void FrameGen::GenerateInto(const Device& device, Frame* destination, size_t generation,
                            VkFormat destination_format) {
    if (zfg) {
        GenerateZeroFg(destination, generation, destination_format);
        return;
    }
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

    const bool want_depth_post =
        duo_depth_post_on && duo_depth_valid_this_frame && depth_post_pipe && last_count >= 1;
    VkDescriptorSet post_dset = VK_NULL_HANDLE;
    if (want_depth_post) {
        post_dset = depth_post_sets[depth_post_slot++ % depth_post_sets.size()];
        const VkDescriptorImageInfo pA{
            .sampler = *depth_pack_sampler,
            .imageView = chain->Input(last_count - 1).View(),
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        const VkDescriptorImageInfo pB{
            .sampler = *depth_pack_sampler,
            .imageView = chain->Input(last_count).View(),
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        const VkDescriptorImageInfo pO{
            .sampler = VK_NULL_HANDLE,
            .imageView = *destination->storage_view,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        const std::array pwrites{
            VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, post_dset, 0, 0,
                                 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &pA, nullptr,
                                 nullptr},
            VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, post_dset, 1, 0,
                                 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &pB, nullptr,
                                 nullptr},
            VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, post_dset, 2, 0,
                                 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &pO, nullptr, nullptr},
        };
        device.GetLogical().UpdateDescriptorSets(pwrites, {});
    }

    const bool want_gen_ts = duo_gpu_time_on && gpu_ts_pool && gpu_ts_pending && generation == 0;
    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([this, count = last_count, generation_count = last_generations,
                      generation, target = destination->index, image = *destination->image, extent,
                      want_gen_ts, want_depth_post, post_dset](vk::CommandBuffer cmdbuf) {
        if (want_gen_ts && pfn_write_ts) {
            pfn_write_ts(*cmdbuf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, *gpu_ts_pool, 2);
        }
        chain->DispatchGeneration(cmdbuf, count, generation_count, generation, target, image,
                                  extent);
        if (want_depth_post && post_dset != VK_NULL_HANDLE) {
            const VkImageMemoryBarrier pre_p = MakeTransitionBarrier(
                image, VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL,
                VK_IMAGE_LAYOUT_GENERAL);
            cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, {}, {}, pre_p);
            cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *depth_post_pipe);
            cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, *depth_post_layout, 0,
                                      post_dset, {});
            cmdbuf.Dispatch((extent.width + 15u) / 16u, (extent.height + 15u) / 16u, 1u);
            const VkImageMemoryBarrier post_p = MakeTransitionBarrier(
                image, VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
            cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                       VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   0, {}, {}, post_p);
        }
        if (want_gen_ts && pfn_write_ts) {
            pfn_write_ts(*cmdbuf, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, *gpu_ts_pool, 3);
        }
    });
}

void FrameGen::Rebuild(const Device& device, VkExtent2D extent, VkFormat format, f32 flow_scale) {
    scheduler.Finish();
    chain.reset();

    built_flow_scale = flow_scale;

    const bool depth_valid = duo_depth_on && VideoCore::FrameGen::IsDuoDropinDll();
    bool skip_on = true;
#ifdef ANDROID
    {
        struct stat st{};
        if (stat("/sdcard/Android/data/dev.igawa6.edenduo.rpduo/files/fg_skip_pass_off", &st) == 0) {
            skip_on = false;
        }
    }
#endif
    const u64 skip_mask = skip_on ? VideoCore::FrameGen::GetSkipPassMask() : 0ULL;
    chain.emplace(device, memory_allocator, *shaders, extent, format, built_flow_scale, depth_valid,
                  skip_mask);
    built_extent = extent;
    built_format = format;
    frame_count = 0;
    warm_streak = 0;
    generated = false;
    stable_fallback_active = false;
    stable_release_started = false;
}

void FrameGen::UpdateStableStickState() {
    const f32 mag = Common::GetPrimaryRightStickMagnitude();
    const u32 enter_pct = Settings::values.frame_gen_stable_stick_pct.GetValue();
    const u32 release_ms = Settings::values.frame_gen_stable_release_ms.GetValue();
    const f32 enter_thresh = static_cast<f32>(enter_pct) / 100.0f;
    const f32 exit_thresh = std::max(0.05f, enter_thresh - 0.20f);
    const auto now = std::chrono::steady_clock::now();

    if (mag >= enter_thresh) {
        stable_fallback_active = true;
        stable_release_started = false;
    } else if (stable_fallback_active) {
        if (mag < exit_thresh) {
            if (!stable_release_started) {
                stable_release_started = true;
                stable_release_start = now;
            }
            if (now - stable_release_start >= std::chrono::milliseconds(release_ms)) {
                stable_fallback_active = false;
                stable_release_started = false;
            }
        } else {
            stable_release_started = false;
        }
    }

    ++stat_frames;
    if (stable_fallback_active) {
        ++stat_fallbacks;
    }
    stat_stick_sum += static_cast<f64>(mag) * 100.0;

    if (stat_frames >= 60) {
        const f64 n = static_cast<f64>(stat_frames);
        const f64 fb_pct = (static_cast<f64>(stat_fallbacks) / n) * 100.0;
        const f64 avg_stick = stat_stick_sum / n;
        LOG_DEBUG(Render_Vulkan,
                  "FG_STABLE frames={} fallback={:.1f}% stick={:.1f}% enter={}% rel={}ms active={}",
                  stat_frames, fb_pct, avg_stick, enter_pct, release_ms,
                  stable_fallback_active ? 1 : 0);
        stat_frames = 0;
        stat_fallbacks = 0;
        stat_stick_sum = 0.0;
    }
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

// ---------- Eden Duo: ZeroFG ----------
// ZeroFG only records into the command buffer it is given (externals/zerofg/INTEGRATION.md): this keeps the copy of the presented frame, the pacing
// (FrameGenPacer, as LSFG), the frames and the submit. The last two game frames sit in zfg_inputs[count & 1] with sequence count + 1 (strictly increasing, never 0),
// so each pair continues the last one and ZeroFG reuses its work. Economy engine (ReallyZero), as Peanuts Native runs it on the Adreno 7xx class.

bool FrameGen::UseZeroFg() const {
    return Settings::values.frame_gen_backend.GetValue() == ZEROFG_BACKEND_ID;
}

void FrameGen::FreeZeroFg() {
    zfg.reset();
    for (auto& input : zfg_inputs) {
        input.reset();
    }
    zfg_extent = {};
    zfg_format = VK_FORMAT_UNDEFINED;
    zfg_out_format = VK_FORMAT_UNDEFINED;
}

bool FrameGen::BuildZeroFg(const Device& device, VkExtent2D extent, VkFormat format) {
    scheduler.Finish();
    FreeZeroFg();

    const u32 inst = device.InstanceApiVersion();
    const u32 app = inst >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : inst;
    const u32 api = std::min(app, device.ApiVersion());
    if (api < VK_API_VERSION_1_3 || !device.HasSynchronization2() ||
        !device.IsShaderStorageImageExtendedFormatsEnabled()) {
        LOG_ERROR(Render_Vulkan, "ZeroFG: this device lacks {} - frame generation stays off",
                  api < VK_API_VERSION_1_3 ? "Vulkan 1.3"
                  : !device.HasSynchronization2() ? "synchronization2"
                                                  : "shaderStorageImageExtendedFormats");
        zfg_failed = true;
        return false;
    }

    zerofg::CreateInfo info{};
    info.vulkan.instance = device.GetInstance();
    info.vulkan.physical_device = device.GetPhysical();
    info.vulkan.device = *device.GetLogical();
    info.vulkan.get_instance_proc_addr = device.GetDispatchLoader().vkGetInstanceProcAddr;
    info.mode = zerofg::Mode::kReallyZero;
    info.frame_context_count = ZEROFG_CONTEXTS;
    info.capabilities.effective_api_version = api;
    info.capabilities.synchronization2_enabled = true;
    info.capabilities.shader_storage_image_extended_formats_enabled = true;
    info.capabilities.shader_float16_enabled = device.IsFloat16Supported();
    info.capabilities.shader_float16_supported = device.IsFloat16Supported();
    info.capabilities.subgroup_size = device.GetSubgroupSize();
    info.capabilities.subgroup_min_size = device.GetMinSubgroupSize();
    info.capabilities.subgroup_max_size = device.GetMaxSubgroupSizeControl();
    info.capabilities.subgroup_supported_stages = device.GetSubgroupSupportedStages();
    info.capabilities.subgroup_supported_operations = device.GetSubgroupSupportedOperations();

    const auto t0 = std::chrono::steady_clock::now();
    zerofg::Status status = zerofg::Status::kSuccess;
    info.backend = zerofg::Backend::kAuto;
    zfg = zerofg::Interpolator::Create(info, &status);
    if (zfg) {
        status = zfg->Resize(extent.width, extent.height, format, format);
    }
    if (!zfg || status != zerofg::Status::kSuccess) {   // the portable backend, once (INTEGRATION.md, Create)
        zfg.reset();
        info.backend = zerofg::Backend::kCompat;
        zfg = zerofg::Interpolator::Create(info, &status);
        if (zfg) {
            status = zfg->Resize(extent.width, extent.height, format, format);
        }
    }
    if (!zfg || status != zerofg::Status::kSuccess) {
        LOG_ERROR(Render_Vulkan, "ZeroFG: could not be made for {}x{} format {} (status {}) - frame generation stays off",
                  extent.width, extent.height, static_cast<u32>(format), static_cast<int>(status));
        zfg.reset();
        zfg_failed = true;
        return false;
    }
    for (auto& input : zfg_inputs) {
        input.emplace(device, memory_allocator, extent, format);
    }
    zfg_extent = extent;
    zfg_format = format;
    zfg_out_format = format;
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    LOG_INFO(Render_Vulkan, "ZeroFG: {}x{} made in {:.1f} ms (Vulkan {}.{}, subgroups {} ({}..{}), float16 {})",
             extent.width, extent.height, ms, VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api),
             info.capabilities.subgroup_size, info.capabilities.subgroup_min_size,
             info.capabilities.subgroup_max_size, info.capabilities.shader_float16_enabled);

    frame_count = 0;
    warm_streak = 0;
    generated = false;
    stable_fallback_active = false;
    stable_release_started = false;
    return true;
}

void FrameGen::ProcessZeroFg(const Device& device, Frame* frame, VkFormat format) {
    if (zfg_failed) {
        return;
    }
    if (!frame->storage_view) {
        warm_streak = 0;
        return;
    }
    const VkExtent2D extent{.width = frame->width, .height = frame->height};
    if (!zfg || zfg_extent.width != extent.width || zfg_extent.height != extent.height ||
        zfg_format != format) {
        if (!BuildZeroFg(device, extent, format)) {
            return;
        }
    }

    const u64 count = frame_count++;
    last_count = count;
    last_generations = std::min<size_t>(plan.generations, LSFG_MAX_GENERATIONS);

    const bool warm = plan.warm && count + 1 >= LSFG_REQUIRED_FRAMES;
    warm_streak = warm ? warm_streak + 1 : 0;
    generated = warm && warm_streak >= LSFG_RECURRENCE_FRAMES && last_generations > 0;

    if (Settings::values.frame_gen_mode.GetValue() == STABLE_MODE_ID) {
        UpdateStableStickState();
    } else {
        stable_fallback_active = false;
        stable_release_started = false;
    }

    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([this, source = *frame->image, extent, count](vk::CommandBuffer cmdbuf) {
        CopyPresentedFrame(cmdbuf, source, *zfg_inputs[count & 1], extent);
    });
}

void FrameGen::GenerateZeroFg(Frame* destination, size_t generation, VkFormat destination_format) {
    const VkExtent2D extent{.width = destination->width, .height = destination->height};
    LsfgImage& cur = *zfg_inputs[last_count & 1];
    LsfgImage& prev = *zfg_inputs[(last_count + 1) & 1];   // (count + 1) & 1 is (count - 1) & 1: the previous game frame
    const bool same = extent.width == zfg_extent.width && extent.height == zfg_extent.height &&
                      destination_format == zfg_out_format;
    const bool stable = Settings::values.frame_gen_mode.GetValue() == STABLE_MODE_ID &&
                        stable_fallback_active;

    if (stable || !same) {   // Stable mode during a fast turn, or a frame of another size: the game frame itself
        if (!same && !zfg_logged_fail) {
            LOG_WARNING(Render_Vulkan, "ZeroFG: present frame {}x{} format {} is not the {}x{} format {} it was made for: showing the game frame",
                        extent.width, extent.height, static_cast<u32>(destination_format), zfg_extent.width,
                        zfg_extent.height, static_cast<u32>(zfg_out_format));
            zfg_logged_fail = true;
        }
        if (cur.Extent().width == extent.width && cur.Extent().height == extent.height &&
            cur.Format() == destination_format) {
            scheduler.RequestOutsideRenderPassOperationContext();
            scheduler.Record([image = *destination->image, handle = cur.Handle(), extent](vk::CommandBuffer cmdbuf) {
                CopyRealFrameToTarget(cmdbuf, handle, image, extent);
            });
        }
        return;
    }

    constexpr VkImageUsageFlags FRAME_USAGE = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    constexpr VkImageUsageFlags INPUT_USAGE = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                              VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;   // lsfg_common.cpp CreateChainImage
    const auto wrap = [](VkImage image, VkImageView view, VkFormat format, VkExtent2D e,
                         VkImageUsageFlags usage, u64 sequence) {
        zerofg::Image o;
        o.image = image;
        o.view = view;
        o.layout = VK_IMAGE_LAYOUT_GENERAL;
        o.format = format;
        o.width = e.width;
        o.height = e.height;
        o.usage = usage;
        o.sequence = sequence;
        return o;
    };
    const zerofg::Image previous = wrap(prev.Handle(), prev.View(), zfg_format, zfg_extent, INPUT_USAGE, last_count);
    const zerofg::Image current = wrap(cur.Handle(), cur.View(), zfg_format, zfg_extent, INPUT_USAGE, last_count + 1);
    const zerofg::Image output = wrap(*destination->image, *destination->storage_view, destination_format, extent,
                                      FRAME_USAGE | (destination->storage_capable ? VK_IMAGE_USAGE_STORAGE_BIT : 0), 0);
    const float phase = static_cast<float>(generation + 1) / static_cast<float>(last_generations + 1);
    const u32 context = destination->index % ZEROFG_CONTEXTS;

    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([this, previous, current, output, phase, context, image = *destination->image,
                      handle = cur.Handle(), extent](vk::CommandBuffer cmdbuf) {
        const VkImageMemoryBarrier before = MakeTransitionBarrier(
            image, 0, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL);
        cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, {}, {},
                               before);
        const zerofg::Status st = zfg->Interpolate(*cmdbuf, context, previous, current, phase, output);
        if (st != zerofg::Status::kSuccess) {   // nothing was generated: the game frame instead of a blank one
            if (!zfg_logged_fail) {
                LOG_ERROR(Render_Vulkan, "ZeroFG: failed to record (status {}): showing the game frame",
                          static_cast<int>(st));
                zfg_logged_fail = true;
            }
            CopyRealFrameToTarget(cmdbuf, handle, image, extent);
            return;
        }
        const VkImageMemoryBarrier after = MakeTransitionBarrier(
            image, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL,
            VK_IMAGE_LAYOUT_GENERAL);
        cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                               {}, {}, after);
    });
}

} // namespace Vulkan
