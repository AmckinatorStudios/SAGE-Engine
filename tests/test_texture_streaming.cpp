#include "TestFramework.h"
#include "sage/render/TextureStreamer.h"
#include "sage/core/ImageDecodeBudget.h"
#include "sage/render/ResourceManager.h"
#include "sage/core/EngineContext.h"
#include "rhi/null/NullDevice.h"
#include "sage/assets/Pack.h"
#include "sage/core/Paths.h"
#include <atomic>
#include <thread>
#include <chrono>
#include <fstream>
#include <filesystem>
#include <new>
#include <cstdlib>
#include <stdexcept>

namespace {
const std::thread::id owner = std::this_thread::get_id();
std::atomic<int> fault{0};
std::atomic<size_t> faultSize{0};
std::atomic<bool> blockInput{false}, inputBlocked{false};
std::atomic<int> inputReads{0};
}
// Test-only fault injection into the real worker's input allocation, not a fake
// decode path. Publication must still succeed when this allocation throws.
void* operator new(size_t n) {
    if (std::this_thread::get_id() != owner && n == 66) {
        ++inputReads;
        if (blockInput) {
            inputBlocked = true;
            while (blockInput) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    if (std::this_thread::get_id() != owner && n == faultSize.load()) {
        int f = fault.exchange(0);
        if (f == 1) throw std::bad_alloc();
        if (f == 2) throw 123;
    }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete[](void* p, size_t) noexcept { ::operator delete(p); }

namespace {
using Stream = sage::render::TextureStreamer;
using Clock = std::chrono::steady_clock;
struct Image {
    std::filesystem::path Path;
    std::vector<uint8_t> Data;
    Image(const char* name = "sage_stream_test.tga", int w = 4, int h = 4) {
        Path = std::filesystem::temp_directory_path() / name;
        Data.resize(18 + size_t(w) * h * 3, 255);
        std::fill(Data.begin(), Data.begin() + 18, 0);
        Data[2] = 2; Data[12] = uint8_t(w); Data[13] = uint8_t(w >> 8);
        Data[14] = uint8_t(h); Data[15] = uint8_t(h >> 8); Data[16] = 24;
        Write();
    }
    void Write() { std::ofstream f(Path, std::ios::binary); f.write((char*)Data.data(), Data.size()); }
    ~Image() { std::error_code ec; std::filesystem::remove(Path, ec); }
    std::string File() const { return sage::PathToUtf8(Path); }
};
Stream::Limits Small() {
    Stream::Limits l;
    l.InputBytes = 128; l.DecodedBytes = 64; l.DecoderBytes = 2048;
    l.Requests = 8; l.CpuBytes = 8192; return l;
}
bool Ready(Stream& s, size_t n) {
    const auto until = Clock::now() + std::chrono::seconds(3);
    while (Clock::now() < until) {
        if (s.GetStats().Ready >= n) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
Stream::PumpBudget Pump(size_t bytes = 1024, size_t count = 64, double ms = 1000) {
    Stream::PumpBudget b; b.Bytes = bytes; b.Results = count; b.Milliseconds = ms; return b;
}
}
TEST(Streaming_bounds_memory_requests_and_preserves_budget_during_consume) {
    Image image; auto l = Small();
    const size_t workspace = 2*l.InputBytes + l.DecoderBytes + 4*l.DecodedBytes;
    l.CpuBytes = workspace + 64; Stream s(l);
    for (int i = 0; i < 8; ++i) CHECK_TRUE(s.Enqueue(std::to_string(i), image.File(), true));
    CHECK_FALSE(s.Enqueue("overflow", image.File(), false));
    CHECK_TRUE(Ready(s, 2));
    CHECK_TRUE(s.GetStats().CpuBytes <= l.CpuBytes);
    CHECK_TRUE(s.GetStats().PeakCpuBytes <= l.CpuBytes);
    CHECK_EQ(s.GetStats().Ready, size_t(2)); // worker blocked by memory, not VRAM
    int count = 0;
    CHECK_EQ(s.PumpReady(Pump(64, 1), [&](const Stream::Decoded& d) {
        CHECK_TRUE(d.Ok); CHECK_EQ(d.Pixels.size(), size_t(64));
        CHECK_TRUE(s.GetStats().CpuBytes >= d.Pixels.size()); ++count;
    }), size_t(1));
    CHECK_EQ(count, 1); CHECK_EQ(s.Pending(), 7);
    CHECK_TRUE(Ready(s, 2)); // releasing a result resumes the worker
    s.Stop(); CHECK_EQ(s.Pending(), 0); CHECK_EQ(s.GetStats().CpuBytes, size_t(0));
}
TEST(Streaming_pump_bounds_bytes_count_time_and_consumer_exceptions) {
    Image image; Stream s(Small());
    for (int i = 0; i < 8; ++i) CHECK_TRUE(s.Enqueue(std::to_string(i), image.File(), false));
    CHECK_TRUE(Ready(s, 8));
    auto noop = [](const Stream::Decoded& d) { CHECK_TRUE(d.Ok); };
    CHECK_EQ(s.PumpReady(Pump(63), noop), size_t(0));
    CHECK_EQ(s.PumpReady(Pump(128), noop), size_t(2)); CHECK_EQ(s.Pending(), 6);
    CHECK_EQ(s.PumpReady(Pump(1024, 1), noop), size_t(1));
    CHECK_EQ(s.PumpReady(Pump(1024, 64, 1), [](const Stream::Decoded&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }), size_t(1));
    CHECK_EQ(s.PumpReady(Pump(1024, 64, 0), noop), size_t(0));
    bool threw = false;
    try { s.PumpReady(Pump(), [](const Stream::Decoded&) { throw 42; }); } catch (int) { threw = true; }
    CHECK_TRUE(threw); CHECK_EQ(s.Pending(), 3);
    CHECK_EQ(s.PumpReady(Pump(), noop), size_t(3));
    CHECK_EQ(s.GetStats().CpuBytes, size_t(0));
}
TEST(Streaming_worker_bad_alloc_and_unknown_exception_become_failures_then_recover) {
    Image image; Stream s(Small());
    for (size_t allocation : {image.Data.size(), size_t(64)}) for (int kind : {1, 2}) {
        faultSize = allocation;
        fault = kind;
        CHECK_TRUE(s.Enqueue("fault", image.File(), false));
        CHECK_TRUE(Ready(s, 1)); CHECK_EQ(fault.load(), 0);
        CHECK_EQ(s.PumpReady(Pump(), [](const Stream::Decoded& d) {
            CHECK_FALSE(d.Ok); CHECK_TRUE(d.Pixels.empty()); CHECK_EQ(d.Width, 0);
        }), size_t(1));
        CHECK_TRUE(s.Enqueue("retry", image.File(), false)); CHECK_TRUE(Ready(s, 1));
        CHECK_EQ(s.PumpReady(Pump(), [](const Stream::Decoded& d) { CHECK_TRUE(d.Ok); }), size_t(1));
    }
    faultSize = 0;
}
TEST(Streaming_rejects_encoded_decoded_dimension_and_decoder_limits) {
    Image image;
    for (int kind = 0; kind < 4; ++kind) {
        auto l = Small();
        if (kind == 0) l.InputBytes = image.Data.size() - 1;
        if (kind == 1) l.DecodedBytes = 63;
        if (kind == 2) l.Dimension = 3;
        if (kind == 3) l.DecoderBytes = 1;
        Stream s(l); CHECK_TRUE(s.Enqueue("limited", image.File(), false)); CHECK_TRUE(Ready(s, 1));
        CHECK_EQ(s.PumpReady(Pump(), [](const Stream::Decoded& d) {
            CHECK_FALSE(d.Ok); CHECK_TRUE(d.Pixels.empty());
        }), size_t(1));
    }
    Stream s(Small()); CHECK_FALSE(s.Enqueue(std::string(4097, 'x'), image.File(), false));
    bool invalid = false; auto l = Small(); l.CpuBytes = 1;
    try { s.Configure(l); } catch (const std::invalid_argument&) { invalid = true; }
    CHECK_TRUE(invalid);
}
TEST(Streaming_stop_discards_large_backlog_and_restarts) {
    Image image; auto l = Small(); l.Requests = 4096;
    l.CpuBytes = 2*l.InputBytes + l.DecoderBytes + 4*l.DecodedBytes;
    Stream s(l);
    for (int i = 0; i < 4096; ++i) CHECK_TRUE(s.Enqueue(std::to_string(i), image.File(), false));
    CHECK_TRUE(Ready(s, 1)); CHECK_EQ(s.GetStats().Ready, size_t(1));
    auto start = Clock::now(); s.Stop();
    CHECK_TRUE(Clock::now() - start < std::chrono::milliseconds(500));
    CHECK_EQ(s.Pending(), 0);
    CHECK_TRUE(s.Enqueue("restart", image.File(), false)); CHECK_TRUE(Ready(s, 1));
    CHECK_EQ(s.PumpReady(Pump(), [](const Stream::Decoded& d) { CHECK_TRUE(d.Ok); }), size_t(1));
}
TEST(Streaming_stop_waits_only_for_active_decode_and_cancels_queued_jobs) {
    Image image; auto l = Small(); l.Requests = 4096; Stream s(l);
    const int before = inputReads;
    inputBlocked = false; blockInput = true;
    CHECK_TRUE(s.Enqueue("active", image.File(), false));
    auto until = Clock::now() + std::chrono::seconds(3);
    while (!inputBlocked && Clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK_TRUE(inputBlocked.load());
    for (int i = 1; i < 4096; ++i) CHECK_TRUE(s.Enqueue(std::to_string(i), image.File(), false));
    std::thread release([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20)); blockInput = false;
    });
    auto start = Clock::now(); s.Stop(); release.join();
    CHECK_TRUE(Clock::now() - start < std::chrono::milliseconds(500));
    CHECK_EQ(inputReads.load() - before, 1); CHECK_EQ(s.Pending(), 0);
}
TEST(Streaming_pack_checks_stored_and_expanded_input_before_read) {
    namespace vfs = sage::assets::vfs;
    Image image; auto pack = image.Path; pack += ".sagepak";
    sage::assets::PackWriter writer; writer.Add("image.tga", image.Data);
    writer.Add("large.bin", std::vector<uint8_t>(4096, 0)); CHECK_TRUE(writer.Save(pack));
    sage::assets::PackReader reader; CHECK_TRUE(reader.Open(pack));
    std::vector<uint8_t> bytes;
    CHECK_FALSE(reader.Read("large.bin", bytes, 128)); CHECK_TRUE(bytes.empty());
    CHECK_TRUE(reader.Read("image.tga", bytes, 128)); CHECK_EQ(bytes, image.Data);
    CHECK_TRUE(vfs::Mount(pack));
    struct Unmount { ~Unmount() { sage::assets::vfs::Unmount(); } } unmount;
    Stream s(Small()); CHECK_TRUE(s.Enqueue("packed", "image.tga", false)); CHECK_TRUE(Ready(s, 1));
    CHECK_EQ(s.PumpReady(Pump(), [](const Stream::Decoded& d) { CHECK_TRUE(d.Ok); }), size_t(1));
    CHECK_TRUE(s.Enqueue("too-big", "large.bin", false)); CHECK_TRUE(Ready(s, 1));
    CHECK_EQ(s.PumpReady(Pump(), [](const Stream::Decoded& d) { CHECK_FALSE(d.Ok); }), size_t(1));
    s.Stop(); vfs::Unmount(); std::filesystem::remove(pack);
}
TEST(Streaming_stb_allocator_bounds_realloc_and_releases_failed_allocation) {
    namespace mem = sage::image_memory;
    mem::Scope budget(128);
    void* p = mem::Allocate(32); CHECK_TRUE(p != nullptr);
    CHECK_TRUE(mem::Reallocate(p, 128) == nullptr); // old allocation survives
    CHECK_TRUE(budget.Local.Used <= 128);
    mem::Free(p); CHECK_EQ(budget.Local.Used, size_t(0));
    CHECK_TRUE(mem::Allocate(SIZE_MAX) == nullptr);
}
TEST(Streaming_resource_manager_limits_pump_and_retries_backpressure) {
    sage::ScopedEngineContext context;
    auto device = sage::rhi::GraphicsDevice::Create(sage::rhi::Backend::Null);
    device->Init(nullptr); sage::rhi::GraphicsDevice::SetCurrent(device.get());
    auto& rm = context.Get().Resources();
    auto l = Small(); l.Requests = 2; rm.ConfigureTextureStreaming(l, Pump(64, 1));
    Image a("sage_stream_rm_a.tga"), b("sage_stream_rm_b.tga"), c("sage_stream_rm_c.tga");
    auto ta = rm.GetTextureAsync(a.File()), tb = rm.GetTextureAsync(b.File());
    CHECK_TRUE(ta != nullptr); CHECK_TRUE(tb != nullptr);
    CHECK_TRUE(rm.GetTextureAsync(c.File()) == nullptr); CHECK_EQ(rm.PendingAsyncTextures(), 2);
    auto until = Clock::now() + std::chrono::seconds(3);
    while (rm.TextureStreamingStats().Ready < 2 && Clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK_EQ(rm.PumpAsyncUploads(), 1); CHECK_EQ(rm.PendingAsyncTextures(), 1);
    CHECK_EQ(rm.PumpAsyncUploads(), 1); CHECK_EQ(rm.PendingAsyncTextures(), 0);
    auto tc = rm.GetTextureAsync(c.File()); CHECK_TRUE(tc != nullptr);
    rm.Clear(); CHECK_EQ(rm.PendingAsyncTextures(), 0);
    ta.reset(); tb.reset(); tc.reset();
    sage::rhi::GraphicsDevice::SetCurrent(nullptr);
}

TEST(Streaming_resource_manager_upload_failure_preserves_placeholder_and_continues) {
    struct Device : sage::rhi::NullDevice {
        int Fail = 0;
        std::unique_ptr<sage::rhi::Texture2D> CreateTexture2D(
                const sage::rhi::Texture2DDesc& d, const void* p) override {
            if (Fail == 1) { Fail = 0; return nullptr; }
            if (Fail == 2) { Fail = 0; throw 77; }
            return NullDevice::CreateTexture2D(d, p);
        }
    } device;
    sage::ScopedEngineContext context;
    device.Init(nullptr); sage::rhi::GraphicsDevice::SetCurrent(&device);
    auto& rm = context->Resources();
    rm.ConfigureTextureStreaming(Small(), Pump(128, 2));
    Image a("sage_stream_fail_a.tga"), b("sage_stream_fail_b.tga");
    for (int failure : {1, 2}) {
        auto ta = rm.GetTextureAsync(a.File()), tb = rm.GetTextureAsync(b.File());
        CHECK_TRUE(ta != nullptr); CHECK_TRUE(tb != nullptr);
        const auto handle = ta->Handle();
        auto until = Clock::now() + std::chrono::seconds(3);
        while (rm.TextureStreamingStats().Ready < 2 && Clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        device.Fail = failure;
        CHECK_EQ(rm.PumpAsyncUploads(), 1); CHECK_EQ(rm.PendingAsyncTextures(), 0);
        CHECK_EQ(ta->Width(), 1); CHECK_EQ(ta->Handle(), handle); CHECK_EQ(tb->Width(), 4);
        rm.ForgetProjectAssets();
    }
    rm.Clear(); sage::rhi::GraphicsDevice::SetCurrent(nullptr);
}

TEST(Streaming_failed_placeholder_leaves_no_request_and_can_be_retried) {
    struct Device : sage::rhi::NullDevice {
        bool Fail = true;
        std::unique_ptr<sage::rhi::Texture2D> CreateTexture2D(
                const sage::rhi::Texture2DDesc& desc, const void* pixels) override {
            return Fail ? nullptr : NullDevice::CreateTexture2D(desc, pixels);
        }
    } device;
    sage::ScopedEngineContext context;
    device.Init(nullptr);
    sage::rhi::GraphicsDevice::SetCurrent(&device);
    auto& resources = context->Resources();
    resources.ConfigureTextureStreaming(Small(), Pump(64, 1));
    Image image("sage_stream_placeholder_retry.tga");
    CHECK_TRUE(resources.GetTextureAsync(image.File()) == nullptr);
    CHECK_EQ(resources.PendingAsyncTextures(), 0);
    CHECK_EQ(resources.GetStats().Textures, 0u);

    device.Fail = false;
    auto texture = resources.GetTextureAsync(image.File());
    CHECK_TRUE(texture != nullptr);
    CHECK_EQ(resources.PendingAsyncTextures(), 1);
    const auto until = Clock::now() + std::chrono::seconds(3);
    while (!resources.TextureStreamingStats().Ready && Clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK_EQ(resources.PumpAsyncUploads(), 1);
    if (texture) CHECK_EQ(texture->Width(), 4);
    resources.Clear();
    texture.reset();
    sage::rhi::GraphicsDevice::SetCurrent(nullptr);
}

TEST(Streaming_context_quiesce_cancels_pending_before_resource_release) {
    sage::ScopedEngineContext context;
    auto device = sage::rhi::GraphicsDevice::Create(sage::rhi::Backend::Null);
    device->Init(nullptr);
    sage::rhi::GraphicsDevice::SetCurrent(device.get());
    auto& rm = context->Resources();
    rm.ConfigureTextureStreaming(Small(), Pump(64, 1));
    Image image("sage_stream_quiesce.tga");
    auto texture = rm.GetTextureAsync(image.File());
    CHECK_TRUE(texture != nullptr);
    CHECK_EQ(rm.PendingAsyncTextures(), 1);
    context->Quiesce();
    CHECK_EQ(rm.PendingAsyncTextures(), 0);
    CHECK_EQ(rm.TextureStreamingStats().CpuBytes, 0u);
    CHECK_EQ(rm.GetStats().Textures, 1u);
    CHECK_TRUE(rm.GetTextureAsync(image.File()) == nullptr);
    CHECK_EQ(rm.PumpAsyncUploads(), 0);
    CHECK_EQ(texture->Width(), 1);
    context->ReleaseGpuResources();
    texture.reset();
    sage::rhi::GraphicsDevice::SetCurrent(nullptr);
}

TEST(Streaming_cached_materials_retry_admission_without_an_unbounded_queue) {
    sage::ScopedEngineContext context;
    auto device = sage::rhi::GraphicsDevice::Create(sage::rhi::Backend::Null);
    device->Init(nullptr); sage::rhi::GraphicsDevice::SetCurrent(device.get());
    auto& rm = context->Resources(); auto l = Small(); l.Requests = 1;
    rm.ConfigureTextureStreaming(l, Pump(64, 1)); rm.SetStreamMaterialTextures(true);
    Image a("sage_stream_mat_a.tga"), b("sage_stream_mat_b.tga"), c("sage_stream_mat_c.tga");
    auto ma = rm.MakeMaterial("stream-a"), mb = rm.MakeMaterial("stream-b"), mc = rm.MakeMaterial("stream-c");
    ma->TexturePath = a.File(); mb->TexturePath = b.File(); mc->TexturePath = c.File();
    rm.ResolveMaterialTextures(*ma); rm.ResolveMaterialTextures(*mb); rm.ResolveMaterialTextures(*mc);
    CHECK_TRUE(ma->AlbedoTex != nullptr); CHECK_TRUE(mb->AlbedoTex == nullptr); CHECK_TRUE(mc->AlbedoTex == nullptr);
    auto loaded = [&] {
        return ma->AlbedoTex && mb->AlbedoTex && mc->AlbedoTex && ma->AlbedoTex->Width() == 4 &&
            mb->AlbedoTex->Width() == 4 && mc->AlbedoTex->Width() == 4;
    };
    auto until = Clock::now() + std::chrono::seconds(3);
    while (!loaded() && Clock::now() < until) {
        CHECK_TRUE(rm.PumpAsyncUploads() <= 1);
        CHECK_TRUE(rm.PendingAsyncTextures() <= 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK_TRUE(loaded());
    rm.Clear(); ma.reset(); mb.reset(); mc.reset();
    sage::rhi::GraphicsDevice::SetCurrent(nullptr);
}
