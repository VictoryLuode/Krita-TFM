// Process that owns the Vulkan device for TFM filters. The Krita process
// launches this and speaks tfm_vulkan_ipc.h. When this process exits,
// the Vulkan driver state exits with it and cannot stick to the canvas.

#include "tfm_vulkan.h"
#include "tfm_vulkan_ipc.h"
#include "tfm_gpu_budget.h"
#include "tfm_bloom_dispatch.h"
#include "tfm_bloom_extract_spv.h"
#include "tfm_bloom_extract_float_spv.h"
#include "tfm_bloom_box_spv.h"
#include "tfm_bloom_box_float_spv.h"
#include "tfm_bloom_composite_spv.h"
#include "tfm_bloom_composite_float_spv.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct Io {
    HANDLE in;
    HANDLE out;
    bool read(void *data, std::size_t size, std::size_t &moved) const
    {
        DWORD got = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20));
        if (!ReadFile(in, data, chunk, &got, nullptr)) return false;
        moved = got;
        return true;
    }
    bool write(const void *data, std::size_t size, std::size_t &moved) const
    {
        DWORD put = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20));
        if (!WriteFile(out, data, chunk, &put, nullptr)) return false;
        moved = put;
        return true;
    }
};

bool writeHello(const Io &io, bool ok, bool float64, const std::string &name, const std::string &error)
{
    auto write = [&](const void *data, std::size_t size, std::size_t &moved) { return io.write(data, size, moved); };
    if (!tfm_vulkan_ipc::writeMagic(write) || !tfm_vulkan_ipc::writeU32(write, tfm_vulkan_ipc::kHello)) return false;
    if (!tfm_vulkan_ipc::writeU32(write, ok ? 1u : 0u) || !tfm_vulkan_ipc::writeU32(write, float64 ? 1u : 0u)) return false;
    if (!tfm_vulkan_ipc::writeBytes(write, name.data(), static_cast<std::uint32_t>(name.size()))) return false;
    return tfm_vulkan_ipc::writeBytes(write, error.data(), static_cast<std::uint32_t>(error.size()));
}

struct ExtractParameters {
    std::int32_t width, height, padding;
    float threshold, softness, invDenom;
};
static_assert(sizeof(ExtractParameters) == 24, "Bloom extract parameter layout mismatch");

struct BoxParameters {
    std::int32_t width, height, radius, horizontal;
};
static_assert(sizeof(BoxParameters) == 16, "Bloom box parameter layout mismatch");

struct CompositeAuxHeader {
    std::int32_t width, height;
    float strength, green, blue;
};
static_assert(sizeof(CompositeAuxHeader) == 20, "Bloom composite header layout mismatch");

using Bytes = std::vector<std::uint8_t>;

bool diffuse(TfmVulkan &vk, const Bytes &image, const Bytes &parameters, std::size_t outputBytes,
             TfmVulkan::Dispatch grid, Bytes &output, std::string &error)
{
    tfm_bloom_gpu::DiffusionJob job{};
    error = "Invalid Bloom diffusion request";
    if (parameters.size() != sizeof(job)) return false;
    std::memcpy(&job, parameters.data(), sizeof(job));
    const auto w = job.width, h = job.height;
    if (w <= 0 || h <= 0 || w > 65535*16 || h > 65535*16 || job.floating < 0 || job.floating > 1) return false;
    const std::uint64_t pixels = std::uint64_t(w)*h;
    const auto bytes = pixels * (job.floating ? 16 : 4);
    const auto lightBytes = pixels * 12;
    if (image.size()!=bytes || outputBytes!=bytes || 3*lightBytes+2*bytes+4096 > tfm::gpuMemoryBudgetBytesFromEnv()) return false;
    for (int r : job.radii) if (r<1 || r>64) return false;
    grid = {};
    grid.groupsX = (w+15)/16; grid.groupsY = (h+15)/16; grid.parametersBinding = 2;
    auto shader = [](const auto &code) { return std::vector<std::uint32_t>(std::begin(code), std::end(code)); };
    const auto extract = job.floating ? shader(kBloomExtractFloatSpv) : shader(kBloomExtractSpv);
    const auto box = job.floating ? shader(kBloomBoxFloatSpv) : shader(kBloomBoxSpv);
    const auto composite = job.floating ? shader(kBloomCompositeFloatSpv) : shader(kBloomCompositeSpv);
    const ExtractParameters params{w,h,0,job.threshold,job.softness,job.invDenom};
    Bytes light, temp;
    if (!vk.dispatch(extract,image.data(),bytes,&params,sizeof(params),lightBytes,grid,light,&error)) return false;
    const CompositeAuxHeader header{w,h,job.strength,job.green,job.blue};
    std::vector<float> aux((sizeof(header)+lightBytes)/sizeof(float),0.f);
    std::memcpy(aux.data(), &header, sizeof(header));
    constexpr float weights[] = {.45f,.35f,.20f};
    for (int i=0; i<3; ++i) {
        const BoxParameters horizontal{w,h,job.radii[i],1}, vertical{w,h,job.radii[i],0};
        if (!vk.dispatch(box,light.data(),lightBytes,&horizontal,sizeof(horizontal),lightBytes,grid,temp,&error) ||
            !vk.dispatch(box,temp.data(),lightBytes,&vertical,sizeof(vertical),lightBytes,grid,light,&error)) return false;
        for (std::size_t k=0; k<pixels*3; ++k) {
            float sample;
            std::memcpy(&sample, light.data()+k*sizeof(float), sizeof(sample));
            aux[sizeof(header)/sizeof(float)+k] += sample * weights[i];
        }
    }
    return vk.dispatch(composite,image.data(),bytes,aux.data(),sizeof(header)+lightBytes,bytes,grid,output,&error);
}

int serve()
{
    const Io io{GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE)};
    auto read = [&](void *data, std::size_t size, std::size_t &moved) { return io.read(data, size, moved); };
    auto write = [&](const void *data, std::size_t size, std::size_t &moved) { return io.write(data, size, moved); };

    TfmVulkan vulkan;
    std::string error;
    const bool ready = vulkan.initialize(&error);
    if (!writeHello(io, ready, ready && vulkan.supportsShaderFloat64(), vulkan.deviceName(), error)) return 1;
    if (!ready) return 1;

    for (;;) {
        if (!tfm_vulkan_ipc::readMagic(read)) break;
        std::uint32_t kind = 0;
        if (!tfm_vulkan_ipc::readU32(read, kind)) return 1;
        if (kind == tfm_vulkan_ipc::kShutdown) break;
        const bool bloom = kind == tfm_vulkan_ipc::kBloomDiffusion;
        if (!bloom && kind != tfm_vulkan_ipc::kDispatch) return 1;

        std::uint32_t spirvBytes = 0, inputBytes = 0, paramBytes = 0, outputBytes = 0;
        std::uint32_t groups[3] = {}, bindings[3] = {};
        if (!tfm_vulkan_ipc::readU32(read, spirvBytes) || !tfm_vulkan_ipc::readU32(read, inputBytes)
            || !tfm_vulkan_ipc::readU32(read, paramBytes) || !tfm_vulkan_ipc::readU32(read, outputBytes)
            || !tfm_vulkan_ipc::readExact(read, groups, sizeof(groups))
            || !tfm_vulkan_ipc::readExact(read, bindings, sizeof(bindings))) return 1;
        const std::uint64_t budgetBytes = tfm::gpuMemoryBudgetBytesFromEnv();
        const std::uint32_t kBudget = std::uint32_t(std::min<std::uint64_t>(budgetBytes, 0xffffffffu));
        if ((spirvBytes == 0) != bloom || spirvBytes > kBudget || !tfm::fitsGpuBudget(budgetBytes, inputBytes, outputBytes, paramBytes)
            || outputBytes == 0 || outputBytes > kBudget || spirvBytes % sizeof(std::uint32_t) != 0) {
            return 1;
        }

        std::vector<std::uint8_t> spirvRaw, input, parameters;
        if (!tfm_vulkan_ipc::readBytes(read, spirvBytes, spirvRaw)
            || !tfm_vulkan_ipc::readBytes(read, inputBytes, input)
            || !tfm_vulkan_ipc::readBytes(read, paramBytes, parameters)) return 1;

        std::vector<std::uint32_t> spirv(spirvBytes / sizeof(std::uint32_t));
        if (!spirvRaw.empty()) std::memcpy(spirv.data(), spirvRaw.data(), spirvRaw.size());
        TfmVulkan::Dispatch dispatch;
        dispatch.groupsX = groups[0];
        dispatch.groupsY = groups[1];
        dispatch.groupsZ = groups[2];
        dispatch.inputBinding = bindings[0];
        dispatch.outputBinding = bindings[1];
        dispatch.parametersBinding = bindings[2];

        std::vector<std::uint8_t> output;
        std::string dispatchError;
        const bool ok = bloom ? diffuse(vulkan, input, parameters, outputBytes, dispatch, output, dispatchError)
                              : vulkan.dispatch(spirv,
                                        input.empty() ? nullptr : input.data(), input.size(),
                                        parameters.empty() ? nullptr : parameters.data(), parameters.size(),
                                        outputBytes, dispatch, output, &dispatchError);
        const std::string name = vulkan.deviceName();
        if (!tfm_vulkan_ipc::writeMagic(write) || !tfm_vulkan_ipc::writeU32(write, tfm_vulkan_ipc::kResult)
            || !tfm_vulkan_ipc::writeU32(write, ok ? 1u : 0u)) return 1;
        if (!tfm_vulkan_ipc::writeBytes(write, name.data(), static_cast<std::uint32_t>(name.size()))) return 1;
        if (!tfm_vulkan_ipc::writeBytes(write, dispatchError.data(), static_cast<std::uint32_t>(dispatchError.size()))) return 1;
        if (ok) {
            if (output.size() != outputBytes) return 1;
            if (!tfm_vulkan_ipc::writeExact(write, output.data(), output.size())) return 1;
        }
    }
    vulkan.shutdown();
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc > 1 && std::strcmp(argv[1], "--ping") == 0) {
        TfmVulkan vulkan;
        std::string error;
        if (!vulkan.initialize(&error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::fprintf(stdout, "%s\n", vulkan.deviceName().c_str());
        vulkan.shutdown();
        return 0;
    }
    return serve();
}
