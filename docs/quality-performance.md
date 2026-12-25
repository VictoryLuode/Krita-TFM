# Quality performance evidence

These are offline production-code measurements on one workstation, not live Krita UI acceptance. The saved starting snapshot is the comparison baseline. All generated evidence remains under `build/test-results/`.

## Asset library

Fixture: 1000 mixed PNG/JPEG assets, two corrupt images, large 4K images and 120 nested directories; 800 x 600 offscreen Qt5 panel. Separate processes used the same fixture. Cold means empty application cache; the OS file cache was not forcibly cleared. Ten alternating directory switches were recorded.

| Metric | Before | After |
|---|---:|---:|
| Panel construction | 1381.8 ms | 68.6 ms |
| First visible folder | 296.4 ms | 122.9 ms |
| Directory switch median | 411.7 ms | 80.2 ms |
| Directory switch P95 | 654.0 ms | 141.0 ms |
| GUI heartbeat gap P95 | 551.3 ms | 12.2 ms |
| Peak process working set | 134.1 MiB | 55.1 MiB |

Ready means visible thumbnails, not all hidden assets. The new implementation intentionally defers offscreen decoding. P95 uses nearest-rank; nine switch samples mean P95 is the maximum. Timing/memory include fixture-specific Qt behaviour and should not be generalized to every storage device.

## Worker cache

GPU: NVIDIA GeForce RTX 5090. CPU: AMD64 Family 25 Model 97 Stepping 2, AuthenticAMD. Same current production shaders were sent to preserved/current worker binaries; shader/binary hashes and per-request outputs are in `gpu-cache-benchmark.json`. All 32 alternating shader/size outputs were byte-identical. Seven warmed samples follow the first request for each size.

| Request | Before median / P95 | After median / P95 |
|---|---:|---:|
| pointwise-512 | 6.265 / 6.864 ms | 5.124 / 5.601 ms |
| motion-64 | 1.783 / 2.503 ms | 0.893 / 1.092 ms |
| pointwise-128 | 1.377 / 1.600 ms | 0.482 / 0.624 ms |
| pointwise-1024 | 24.064 / 25.275 ms | 21.691 / 21.887 ms |

Peak worker working set: 92.1 -> 91.9 MiB. Startup varied between runs; this single paired startup sample is not evidence of a startup speedup. The client now retires an idle worker after thirty seconds by default (`TFM_VULKAN_IDLE_MS`); the lifecycle fixture pins two seconds.

## Auto backend calibration

Actual U8 paint devices, standard sRGB, real filters/conversions/IPC, one CPU thread. Each row has three fresh-worker samples and twelve warmed samples. Values below are medians; all samples are retained in `backend-benchmark*/backend-benchmark.json`. CPU/GPU output maximum error was at most one U8 code value.

| Filter / side | CPU warm | GPU cold | GPU warm |
|---|---:|---:|---:|
| tfm_vibrance / 64 | 0.1 ms | 223.5 ms | 0.3 ms |
| tfm_vibrance / 2048 | 176.2 ms | 343.6 ms | 113.9 ms |
| tfm_color_temperature / 64 | 0.1 ms | 222.4 ms | 0.4 ms |
| tfm_color_temperature / 2048 | 82.1 ms | 341.8 ms | 113.1 ms |
| tfm_filmgrain / 64 | 0.0 ms | 234.9 ms | 0.4 ms |
| tfm_filmgrain / 2048 | 51.0 ms | 350.7 ms | 112.8 ms |
| tfm_vignette / 64 | 0.1 ms | 233.2 ms | 0.3 ms |
| tfm_vignette / 2048 | 81.4 ms | 342.0 ms | 114.2 ms |
| tfm_vibrance / 4096 | 653.7 ms | 666.3 ms | 437.7 ms |
| tfm_color_temperature / 4096 | 311.5 ms | 677.2 ms | 441.8 ms |
| tfm_filmgrain / 4096 | 197.9 ms | 662.2 ms | 442.5 ms |
| tfm_vignette / 4096 | 284.8 ms | 691.8 ms | 440.5 ms |
| tfm_vibrance / 5120 | 1069.2 ms | 923.7 ms | 716.5 ms |
| tfm_color_temperature / 5120 | 507.2 ms | 922.6 ms | 731.2 ms |
| tfm_filmgrain / 5120 | 333.1 ms | 943.6 ms | 724.3 ms |
| tfm_vignette / 5120 | 536.4 ms | 949.6 ms | 725.1 ms |

On the same workstation with eight CPU threads and a 4096 × 4096 U8 image, twelve warm samples gave median CPU/GPU times of 164.1/475.3 ms for film grain and 517.7/454.7 ms for vibrance. The maximum CPU/GPU difference was one U8 code value for each. Set `TFM_BENCH_THREADS=8` to repeat this calibration.

Auto prefers CPU for U8 film grain through 16,777,216 pixels. Other lightweight paths use CPU through 65,536 pixels when the Vulkan worker is cold. Explicit GPU bypasses both rules. A rejected GPU job can still fall back to CPU.

Run `scripts/benchmark_assets.py`, `scripts/benchmark_gpu_worker.py`, and the compiled `native/fx/tests/benchmark_backend_native.cpp` to refresh evidence after relevant hardware or processing changes. The latter uses `TFM_BENCH_LARGE=1` for 4096 and `=2` for 5120.

## Bloom diffusion

A finite-canvas test on one RTX 5090 workstation used eight CPU threads, an RGBA U8 sRGB image with a bright central rectangle and a radius of 12. The timer covered the native filter operation and its transaction. Three alternating CPU and Vulkan renders per size produced identical output bytes. These are medians in milliseconds for whole images. Interactive tiles and different hardware can have different costs.

| Canvas | CPU | Vulkan |
| --- | ---: | ---: |
| 128 × 128 | 6 | 11 |
| 512 × 512 | 43 | 227 |
| 1024 × 1024 | 173 | 633 |
| 1920 × 1080 | 331 | 1136 |
| 2560 × 1440 | 463 | 1595 |
| 3840 × 2160 | 983 | 3460 |

Auto now prefers CPU for new diffusion filters on the standard U8 sRGB path. The floating-point processing path retains the 8,294,400 pixel threshold. Explicit GPU and legacy color handling are unchanged.

## Final structure/scroll regression measurement

The asset column above uses `assets-final.json`, rerun after responsibility splits and scroll restoration. The earlier implementation checkpoint is retained in `assets-after.json`; the baseline is unchanged.

Colour-range mask was additionally calibrated with the same end-to-end method: CPU/GPU bytes were identical at all five sizes. CPU warm / GPU cold / GPU warm medians were 0.04 / 228.60 / 0.29 ms at 64, 56.35 / 335.65 / 114.17 ms at 2048, and 310.81 / 897.11 / 678.52 ms at 5120. The current Auto policy applies the same small-region cold-start rule to the mask. See `backend-benchmark-mask*/backend-benchmark.json` for all samples.
