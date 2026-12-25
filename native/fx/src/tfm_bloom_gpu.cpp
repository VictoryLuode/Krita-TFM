#include "tfm_bloom_gpu.h"
#include "bloom_algorithm.h"
#include "tfm_processing.h"
#include "tfm_vulkan.h"
#include "tfm_bloom_legacy_spv.h"
#include "tfm_bloom_legacy_float_spv.h"
#include "tfm_bloom_dispatch.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace tfm_bloom_gpu {
namespace {

struct LegacyShaderParameters {
    std::int32_t sourceW, sourceH, outputX, outputY, outputW, outputH, radius, step;
    float threshold, strength;
};
static_assert(sizeof(LegacyShaderParameters) == 40, "Bloom legacy shader parameter layout mismatch");

TfmVulkan &vulkanInstance()
{
    static TfmVulkan *instance = new TfmVulkan();
    return *instance;
}

bool disabled(QString &reason)
{
    if (qEnvironmentVariableIntValue("TFM_VULKAN_DISABLE") != 0) {
        reason = QStringLiteral("Vulkan disabled by TFM_VULKAN_DISABLE");
        return true;
    }
    return false;
}

TfmVulkan::Dispatch gridFor(int width, int height)
{
    TfmVulkan::Dispatch dispatch;
    dispatch.parametersBinding = 2;
    dispatch.groupsX = (std::uint32_t(width) + 15u) / 16u;
    dispatch.groupsY = (std::uint32_t(height) + 15u) / 16u;
    return dispatch;
}

bool dispatchOne(const std::vector<std::uint32_t> &spirv, const void *input, std::size_t inputBytes,
                 const void *params, std::size_t paramsBytes, std::size_t outputBytes,
                 TfmVulkan::Dispatch dispatch, std::vector<std::uint8_t> &output, QString &reason,
                 const std::function<bool()> &cancelled)
{
    dispatch.cancelled = cancelled;
    const auto outcome = vulkanInstance().dispatchResult(spirv, input, inputBytes, params,
                                                         paramsBytes, outputBytes, dispatch, output);
    if (!outcome) {
        reason = QString::fromStdString(outcome.message);
        return false;
    }
    if (output.size() != outputBytes) {
        reason = QStringLiteral("Bloom GPU returned an incomplete buffer");
        return false;
    }
    return true;
}

bool diffusePipeline(const void *source, std::size_t sourceBytes, bool isFloat, int width, int height,
                     double threshold, int radius, double strength, double softness, double warmth,
                     std::vector<std::uint8_t> &output, QString &reason,
                     const std::function<bool()> &cancelled)
{
    const std::uint64_t pixels = std::uint64_t(width) * height;
    const std::uint64_t lightBytes = pixels * 3u * sizeof(float);
    const std::uint64_t imageBytes = isFloat ? pixels * 4u * sizeof(float) : pixels * sizeof(std::uint32_t);
    const std::uint64_t memoryBudget = tfm::gpuMemoryBudgetBytes();
    if (pixels == 0 || lightBytes * 3u + imageBytes * 2u + 4096u > memoryBudget) {
        reason = tfm::gpuMemoryBudgetExceeded(QStringLiteral("Bloom diffusion buffers"));
        return false;
    }
    threshold = std::clamp(threshold, 0., 1.);
    const auto transmission = tfm::bloom::warmTransmission(warmth, strength);
    DiffusionJob job{width, height, int(isFloat), {}, float(threshold), float(std::clamp(softness, 0., 1.)),
                     float(1. / std::max(.001, 1.-threshold)), float(strength), transmission.green, transmission.blue};
    static_assert(tfm::bloom::blurPasses == 3);
    for (int i=0; i<3; ++i) job.radii[i] = tfm::bloom::levelRadius(radius, i);
    auto dispatch = gridFor(width, height);
    dispatch.bloomDiffusion = true;
    return dispatchOne({}, source, sourceBytes, &job, sizeof(job), imageBytes, dispatch, output, reason, cancelled);
}
} // namespace

bool renderLegacy(const QImage &source, const QRect &outputRect, double threshold,
                  int radius, double strength, QImage &output, QString &reason,
                  QString &deviceName, const std::function<bool()> &cancelled)
{
    reason.clear();
    deviceName.clear();
    if (disabled(reason)) return false;
    if (source.isNull() || source.format() != QImage::Format_ARGB32 || source.isNull()
        || outputRect.isEmpty() || outputRect.x() < 0 || outputRect.y() < 0
        || outputRect.right() >= source.width() || outputRect.bottom() >= source.height()
        || radius < 1 || radius > 64 || !std::isfinite(threshold) || !std::isfinite(strength)) {
        reason = QStringLiteral("Bloom legacy GPU requires a dense ARGB32 source and bounded output");
        return false;
    }
    LegacyShaderParameters params{};
    params.sourceW = source.width(); params.sourceH = source.height();
    params.outputX = outputRect.x(); params.outputY = outputRect.y();
    params.outputW = outputRect.width(); params.outputH = outputRect.height();
    params.radius = radius; params.step = std::max(1, radius / 8);
    params.threshold = float(threshold); params.strength = float(strength);
    const std::size_t inputBytes = std::size_t(source.width()) * source.height() * sizeof(std::uint32_t);
    const std::size_t outputBytes = std::size_t(outputRect.width()) * outputRect.height() * sizeof(std::uint32_t);
    try {
        std::vector<std::uint8_t> result;
        auto dispatch = gridFor(outputRect.width(), outputRect.height());
        if (!dispatchOne(std::vector<std::uint32_t>(std::begin(kBloomLegacySpv), std::end(kBloomLegacySpv)),
                         source.constBits(), inputBytes, &params, sizeof(params), outputBytes,
                         dispatch, result, reason, cancelled)) {
            return false;
        }
        output = QImage(outputRect.size(), QImage::Format_ARGB32);
        if (output.isNull()) {
            reason = QStringLiteral("Bloom output allocation failed");
            return false;
        }
        std::memcpy(output.bits(), result.data(), outputBytes);
        deviceName = QString::fromStdString(vulkanInstance().deviceName());
        return true;
    } catch (const std::bad_alloc &) {
        reason = QStringLiteral("Bloom GPU buffer allocation failed");
        return false;
    }
}

bool renderLegacyFloat(const tfm::EncodedRgbaImage &source, const QRect &outputRect,
                       double threshold, int radius, double strength,
                       tfm::EncodedRgbaImage &output, QString &reason, QString &deviceName,
                       const std::function<bool()> &cancelled)
{
    reason.clear();
    deviceName.clear();
    if (disabled(reason)) return false;
    Q_UNUSED(outputRect);
    if (source.isNull() || radius < 1 || radius > 64 || !std::isfinite(threshold) || !std::isfinite(strength)) {
        reason = QStringLiteral("Bloom legacy float GPU requires a dense EncodedRgbaImage");
        return false;
    }
    const std::uint64_t inputBytes = std::uint64_t(source.width) * source.height * 4ull * sizeof(float);
    const std::uint64_t outputBytes = inputBytes;
    const std::uint64_t memoryBudget = tfm::gpuMemoryBudgetBytes();
    if (inputBytes == 0 || inputBytes > memoryBudget || inputBytes * 2 + sizeof(LegacyShaderParameters) > memoryBudget) {
        reason = tfm::gpuMemoryBudgetExceeded(QStringLiteral("Bloom float buffers"));
        return false;
    }
    LegacyShaderParameters params{};
    params.sourceW = source.width; params.sourceH = source.height;
    params.outputX = 0; params.outputY = 0;
    params.outputW = source.width; params.outputH = source.height;
    params.radius = radius; params.step = std::max(1, radius / 8);
    params.threshold = float(threshold); params.strength = float(strength);
    try {
        std::vector<std::uint8_t> result;
        auto dispatch = gridFor(source.width, source.height);
        if (!dispatchOne(std::vector<std::uint32_t>(std::begin(kBloomLegacyFloatSpv), std::end(kBloomLegacyFloatSpv)),
                         source.pixels.constData(), std::size_t(inputBytes), &params, sizeof(params),
                         std::size_t(outputBytes), dispatch, result, reason, cancelled)) {
            return false;
        }
        tfm::EncodedRgbaImage out;
        out.width = source.width;
        out.height = source.height;
        out.pixels.resize(int(outputBytes / sizeof(float)));
        std::memcpy(out.pixels.data(), result.data(), std::size_t(outputBytes));
        output = std::move(out);
        deviceName = QString::fromStdString(vulkanInstance().deviceName());
        return true;
    } catch (const std::bad_alloc &) {
        reason = QStringLiteral("Bloom float GPU buffer allocation failed");
        return false;
    }
}

bool renderDiffuse(const QImage &source, double threshold, int radius, double strength,
                   double softness, double warmth, QImage &output, QString &reason, QString &deviceName,
                   const std::function<bool()> &cancelled)
{
    reason.clear();
    deviceName.clear();
    if (disabled(reason)) return false;
    const QImage dense = source.convertToFormat(QImage::Format_ARGB32);
    if (dense.isNull() || strength <= 0.0) {
        reason = QStringLiteral("Bloom diffusion GPU requires a dense ARGB32 source");
        return false;
    }
    const std::size_t inputBytes = std::size_t(dense.width()) * dense.height() * sizeof(std::uint32_t);
    try {
        std::vector<std::uint8_t> result;
        if (!diffusePipeline(dense.constBits(), inputBytes, false, dense.width(), dense.height(),
                             threshold, radius, strength, softness, warmth, result, reason, cancelled)) {
            return false;
        }
        output = QImage(dense.size(), QImage::Format_ARGB32);
        if (output.isNull()) {
            reason = QStringLiteral("Bloom output allocation failed");
            return false;
        }
        std::memcpy(output.bits(), result.data(), inputBytes);
        deviceName = QString::fromStdString(vulkanInstance().deviceName());
        return true;
    } catch (const std::bad_alloc &) {
        reason = QStringLiteral("Bloom diffusion GPU buffer allocation failed");
        return false;
    }
}

bool renderDiffuseFloat(const tfm::EncodedRgbaImage &source, double threshold, int radius,
                        double strength, double softness, double warmth, tfm::EncodedRgbaImage &output,
                        QString &reason, QString &deviceName,
                        const std::function<bool()> &cancelled)
{
    reason.clear();
    deviceName.clear();
    if (disabled(reason)) return false;
    if (source.isNull() || strength <= 0.0) {
        reason = QStringLiteral("Bloom diffusion float GPU requires a dense EncodedRgbaImage");
        return false;
    }
    const std::size_t inputBytes = std::size_t(source.width) * source.height * 4ull * sizeof(float);
    try {
        std::vector<std::uint8_t> result;
        if (!diffusePipeline(source.pixels.constData(), inputBytes, true, source.width, source.height,
                             threshold, radius, strength, softness, warmth, result, reason, cancelled)) {
            return false;
        }
        tfm::EncodedRgbaImage out;
        out.width = source.width;
        out.height = source.height;
        out.pixels.resize(source.pixels.size());
        std::memcpy(out.pixels.data(), result.data(), inputBytes);
        output = std::move(out);
        deviceName = QString::fromStdString(vulkanInstance().deviceName());
        return true;
    } catch (const std::bad_alloc &) {
        reason = QStringLiteral("Bloom diffusion float GPU buffer allocation failed");
        return false;
    }
}
} // namespace tfm_bloom_gpu
