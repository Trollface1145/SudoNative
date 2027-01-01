#pragma once

#include <QString>
#include <QVector>

namespace Sn {

struct GpuSample {
    bool valid = false;
    int index = 0;
    QString name;
    QString vendor;           // 厂商判定：Intel / NVIDIA / AMD / Microsoft
    unsigned int vendorId = 0;
    unsigned int luidLow = 0;
    long luidHigh = 0;
    unsigned long long dedicatedVideoBytes = 0;
    unsigned long long sharedSystemBytes = 0;
    unsigned long long budgetBytes = 0;      // 当前可用的显存预算（DXGI）
    unsigned long long usageBytes = 0;       // 当前进程组已用显存
    unsigned long long availableBytes = 0;   // 预算中尚未使用的部分
    bool budgetKnown = false;
    QString note;
};

// 通过 DXGI 枚举显示适配器并读取显存预算；无独立显卡时也能读到集显信息。
QVector<GpuSample> sampleGpus();

QString gpuVendorName(unsigned int vendorId);

} // namespace Sn
