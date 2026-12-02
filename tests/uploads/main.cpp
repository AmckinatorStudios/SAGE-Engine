#include "rhi/vulkan/VulkanDevice.h"
#include "rhi/vulkan/VulkanImage.h"
#include "sage/rhi/ResourceLedger.h"
#include <vk_mem_alloc.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace sage::rhi;
using Clock = std::chrono::steady_clock;

static void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static bool Upload(VulkanDevice& device, VulkanImage& image,
                   const std::vector<unsigned char>& pixels, bool batched) {
    if (batched) return image.UploadSampled(device, pixels.data(), pixels.size());
    if (!image.Upload(device, pixels.data(), pixels.size())) return false;
    if (image.Mips() > 1) image.GenerateMips(device);
    else image.TransitionNow(device, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return true;
}

// Copy every mip/layer/depth slice back. Read() handles non-coherent memory.
static std::vector<unsigned char> Readback(VulkanDevice& device, VulkanImage& image,
                                          const VulkanImageDesc& desc) {
    std::vector<VkBufferImageCopy> regions;
    size_t bytes = 0;
    for (uint32_t mip = 0; mip < desc.Mips; ++mip) {
        VkBufferImageCopy r{};
        r.bufferOffset = bytes;
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, desc.Layers};
        r.imageExtent = {uint32_t(std::max(1, desc.Width >> mip)),
                         uint32_t(std::max(1, desc.Height >> mip)),
                         uint32_t(std::max(1, desc.Depth >> mip))};
        bytes += size_t(r.imageExtent.width) * r.imageExtent.height * r.imageExtent.depth * desc.Layers * 4;
        regions.push_back(r);
    }
    VulkanBuffer buffer;
    Require(buffer.Create(device, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::GpuToCpu), "readback allocation");
    Require(device.SubmitImmediate([&](VkCommandBuffer cmd) {
        image.TransitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(cmd, image.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              buffer.Handle(), uint32_t(regions.size()), regions.data());
        VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.buffer = buffer.Handle();
        b.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 0, nullptr, 1, &b, 0, nullptr);
        image.TransitionTo(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }), "readback submit");
    std::vector<unsigned char> result(bytes);
    Require(buffer.Read(result.data(), bytes), "readback invalidate");
    Require(!buffer.Read(result.data(), 1, bytes + 1), "readback bounds");
    return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL RejectSubmit(VkQueue, uint32_t, const VkSubmitInfo*, VkFence) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

static void Verify(VulkanDevice& device) {
    const auto before = ResourceLedger::Snapshot();
    VmaTotalStatistics allocationsBefore{};
    vmaCalculateStatistics(device.Allocator(), &allocationsBefore);
    // Rectangular/non power of two, complete mip chains, six distinct faces,
    // volume slices, sRGB, and no-mip textures. Repeat to exercise allocation reuse.
    for (int repeat = 0; repeat < 8; ++repeat) {
        for (int kind = 0; kind < 6; ++kind) {
            VulkanImageDesc desc;
            desc.Width = kind == 2 ? 16 : 17;
            desc.Height = kind == 2 ? 16 : 9;
            desc.Depth = kind == 3 ? 3 : 1;
            desc.Layers = kind == 2 ? 6 : 1;
            desc.Cube = kind == 2;
            desc.Mips = kind < 2 ? MipCount(desc.Width, desc.Height) : 1;
            if (kind == 1) desc.Format = VK_FORMAT_R8G8B8A8_SRGB;
            if (kind == 4) desc.Format = VK_FORMAT_R32_SFLOAT;
            desc.Usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            const size_t bytes = size_t(desc.Width) * desc.Height * desc.Depth * desc.Layers * 4;
            std::vector<unsigned char> pixels(bytes);
            for (size_t i = 0; i < bytes; ++i) pixels[i] = kind == 0 ? 123 : uint8_t(i * 37 + repeat);
            VulkanImage oldImage, newImage;
            Require(oldImage.Create(device, desc) && newImage.Create(device, desc), "image allocation");
            Require(Upload(device, oldImage, pixels, false), "separate upload");
            device.ProfileImmediate(true);
            Require(Upload(device, newImage, pixels, true), "batched upload");
            Require(device.ImmediateTimings().Submissions == 1, "one submission per sampled upload");
            Require(newImage.Layout() == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "final layout");
            // Caller data is discarded immediately; the GPU must already own its copy.
            const auto expected = pixels;
            std::fill(pixels.begin(), pixels.end(), 0);
            const auto oldPixels = Readback(device, oldImage, desc);
            const auto newPixels = Readback(device, newImage, desc);
            Require(oldPixels == newPixels, "all mip/layer bytes differ between upload modes");
            Require(std::equal(expected.begin(), expected.end(), newPixels.begin()), "base pixels differ from CPU input");
            if (kind == 0) Require(std::all_of(newPixels.begin(), newPixels.end(), [](auto b) { return b == 123; }), "constant mip pixels");
        }
    }
    // Factories must use the batched path as well, including RGB expansion.
    for (bool mips : {false, true}) {
        Texture2DDesc desc;
        desc.Width = desc.Height = 16;
        desc.Channels = 3;
        desc.GenerateMipmaps = mips;
        std::vector<unsigned char> rgb(16 * 16 * 3, 87);
        device.ProfileImmediate(true);
        auto texture = device.CreateTexture2D(desc, rgb.data());
        Require(texture && texture->Handle().Valid(), "2D factory");
        Require(device.ImmediateTimings().Submissions == 1, "2D factory batch");
    }
    {
        Texture3DDesc desc;
        desc.Width = desc.Height = desc.Depth = 4;
        desc.Channels = 3;
        std::vector<float> pixels(4 * 4 * 4 * 3, 0.25f);
        device.ProfileImmediate(true);
        auto texture = device.CreateTexture3D(desc, pixels.data());
        Require(bool(texture), "3D factory");
        texture->Bind(3);
        Require(device.BoundTexture(3) != nullptr, "3D factory publication");
        Require(device.ImmediateTimings().Submissions == 1, "3D factory batch");
    }
    Require(device.BoundTexture(3) == nullptr, "3D texture teardown");
    {
        std::vector<unsigned char> pixels(16 * 16 * 3, 63);
        CubeFacePixels faces[6]{};
        for (auto& face : faces) {
            face.Width = face.Height = 16;
            face.Channels = 3;
            face.Pixels = pixels.data();
        }
        device.ProfileImmediate(true);
        auto texture = device.CreateTextureCube(faces);
        Require(bool(texture), "cube factory");
        texture->Bind(4);
        Require(device.BoundTexture(4) != nullptr, "cube factory publication");
        Require(device.ImmediateTimings().Submissions == 1, "cube factory batch");
    }
    Require(device.BoundTexture(4) == nullptr, "cube texture teardown");
    {
        VulkanImage image;
        VulkanImageDesc desc;
        desc.Width = desc.Height = 16;
        Require(image.Create(device, desc), "failure fixture allocation");
        std::vector<unsigned char> pixels(16 * 16 * 4, 87);
        struct SubmitOverride {
            PFN_vkQueueSubmit Previous = vkQueueSubmit;
            SubmitOverride() { vkQueueSubmit = RejectSubmit; }
            ~SubmitOverride() { vkQueueSubmit = Previous; }
        };
        {
            SubmitOverride failure;
            Require(!image.UploadSampled(device, pixels.data(), pixels.size()), "submit failure was ignored");
            Require(image.Layout() == VK_IMAGE_LAYOUT_UNDEFINED, "failed submit published layout");
            Texture2DDesc textureDesc;
            textureDesc.Width = textureDesc.Height = 16;
            textureDesc.Channels = 4;
            textureDesc.GenerateMipmaps = false;
            auto texture = device.CreateTexture2D(textureDesc, pixels.data());
            Require(!texture || !texture->Handle().Valid(), "failed factory published texture");
        }
        Require(image.UploadSampled(device, pixels.data(), pixels.size()), "retry after submit failure");
        Require(Readback(device, image, desc) == pixels, "retry content");
    }
    Require(ResourceLedger::Snapshot().LiveTotal() == before.LiveTotal(), "factory resource leak");
    VmaTotalStatistics allocationsAfter{};
    vmaCalculateStatistics(device.Allocator(), &allocationsAfter);
    Require(allocationsAfter.total.statistics.allocationCount == allocationsBefore.total.statistics.allocationCount &&
            allocationsAfter.total.statistics.allocationBytes == allocationsBefore.total.statistics.allocationBytes,
            "VMA image/staging/readback allocation leak");
    VulkanImage invalid;
    Require(!invalid.UploadSampled(device, nullptr, 0), "invalid upload accepted");
    std::cout << "PASS: 48 image roundtrips, all subresources, allocation reuse and factory lifetime\n";
}

static void Benchmark(VulkanDevice& device) {
    std::cout << "mode,side,textures,sample,total_ms,submissions,record_ms,submit_ms,wait_ms\n";
    for (int side : {64, 512, 2048}) {
        const int count = side == 2048 ? 8 : 64;
        std::vector<unsigned char> pixels(size_t(side) * side * 4, 123);
        for (int sample = -1; sample < 11; ++sample) {
            // Alternate which implementation goes first to reduce order/clock bias.
            for (int order = 0; order < 2; ++order) {
                const bool batched = ((sample + 1 + order) % 2) != 0;
                device.ProfileImmediate(true);
                const auto start = Clock::now();
                std::vector<VulkanImage> images(count);
                for (auto& image : images) {
                    VulkanImageDesc desc;
                    desc.Width = desc.Height = side;
                    desc.Mips = MipCount(side, side);
                    desc.Usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                    Require(image.Create(device, desc) && Upload(device, image, pixels, batched), "benchmark upload");
                }
                const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                const auto p = device.ImmediateTimings();
                if (sample >= 0) std::cout << (batched ? "batched," : "separate,") << side << ',' << count << ',' << sample << ',' << elapsed
                    << ',' << p.Submissions << ',' << p.RecordMs << ',' << p.SubmitMs << ',' << p.WaitMs << '\n';
            }
        }
    }
}

int main(int argc, char** argv) {
    try {
        if (!VulkanDevice::Available()) { std::cerr << "SKIP: no Vulkan device\n"; return 77; }
        int errors = 0;
        Log::SetSink([&](LogLevel level, const auto&, const auto&) { if (level == LogLevel::Error) ++errors; });
        struct SinkReset { ~SinkReset() { Log::SetSink(nullptr); } } reset;
        VulkanDevice device;
        device.Init(nullptr);
        if (!device.Ready()) return 1;
        std::cout << device.ApiVersion() << '\n';
#ifdef __VERSION__
        std::cout << "Compiler: " << __VERSION__ << '\n';
#elif defined(_MSC_VER)
        std::cout << "Compiler: MSVC " << _MSC_VER << '\n';
#endif
#ifdef NDEBUG
        std::cout << "Build: Release (NDEBUG)\n";
#else
        std::cout << "Build: Debug\n";
#endif
        Verify(device);
        Require(errors == 2, "unexpected backend/validation errors (two submit errors are injected)");
        if (argc == 1) Benchmark(device);
        else Require(argc == 2 && std::strcmp(argv[1], "--verify") == 0, "usage: sage_upload_benchmark [--verify]");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
