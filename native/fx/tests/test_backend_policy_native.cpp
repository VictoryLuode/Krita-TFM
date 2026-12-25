#include "tfm_processing.h"
#include <QCoreApplication>
#include <iostream>
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    qputenv("TFM_THREADS","3");
    if (tfm::inferenceThreadCount() != 3) return 8;
    qputenv("TFM_THREADS","256");
    if (tfm::inferenceThreadCount() != 32) return 9;
    qputenv("TFM_BACKEND","auto");
    if (tfm::gpuRequested("tfm_vibrance", 64 * 64)) return 1;
    if (!tfm::gpuRequested("tfm_vibrance", 1024 * 1024) || !tfm::gpuRequested("tfm_bloom", 1)) return 1;
    if (tfm::gpuRequested("tfm_filmgrain", 4096LL * 4096, true) ||
        !tfm::gpuRequested("tfm_filmgrain", 4096LL * 4096) ||
        !tfm::gpuRequested("tfm_filmgrain", 4096LL * 4096 + 1, true)) return 4;
    if (tfm::preferCpuDiffusion(1024) || !tfm::preferCpuDiffusion(3840LL * 2160)) return 6;
    if (!tfm::preferCpuDiffusion(128 * 128, true) || tfm::preferCpuDiffusion(0, true)) return 10;
    qputenv("TFM_BACKEND","gpu");
    if (tfm::preferCpuDiffusion(3840LL * 2160) || tfm::preferCpuDiffusion(128 * 128, true)) return 7;
    if (!tfm::gpuRequested("tfm_filmgrain", 4096LL * 4096, true)) return 5;
    if(!tfm::gpuRequested("tfm_vibrance",1) || !tfm::gpuRequested("tfm_filmgrain",1)) return 2;
    qputenv("TFM_BACKEND","cpu");
    if(tfm::gpuRequested("tfm_vibrance",5120LL*5120) || tfm::gpuRequested("tfm_bloom",1)) return 3;
    std::cout<<"Auto prefers GPU with CPU override PASS\n";
}
