#pragma once
#include <cstdint>

namespace tfm_bloom_gpu {
// One request for the whole diffusion chain. Intermediate images stay in the worker.
struct DiffusionJob {
    std::int32_t width, height, floating, radii[3];
    float threshold, softness, invDenom, strength, green, blue;
};
static_assert(sizeof(DiffusionJob) == 48);
}
