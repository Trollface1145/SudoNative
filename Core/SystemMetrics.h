#pragma once

#include <QVector>

namespace Sn {

// 一次「系统资源」明细采样
struct ResourceSample {
    bool valid = false;

    double cpuTotalPercent = 0.0;
    bool cpuKnown = false;
    QVector<double> corePercents;          // 每个逻辑核 0~100，未知为 -1

    quint64 physTotalBytes = 0;
    quint64 physAvailBytes = 0;
    quint64 physUsedBytes = 0;
    double physPercent = 0.0;

    quint64 commitTotalBytes = 0;          // 已提交
    quint64 commitLimitBytes = 0;          // 提交上限
    quint64 cacheBytes = 0;                // 系统缓存
    quint64 kernelPagedBytes = 0;
    quint64 kernelNonPagedBytes = 0;

    quint64 diskReadBytesPerSec = 0;
    quint64 diskWriteBytesPerSec = 0;
    bool diskKnown = false;

    quint64 netRecvBytesPerSec = 0;
    quint64 netSendBytesPerSec = 0;
    bool netKnown = false;

    quint32 processCount = 0;
    quint32 threadCount = 0;
    quint32 handleCount = 0;

    qint64 uptimeSec = 0;
};

// 有状态的采样器：内部保存上一次的累计值以计算速率
class SystemMetrics
{
public:
    ResourceSample sample();

private:
    bool m_started = false;
    qint64 m_lastStampMs = 0;

    QVector<qint64> m_prevIdle;
    QVector<qint64> m_prevKernel;
    QVector<qint64> m_prevUser;

    quint64 m_prevDiskRead = 0;
    quint64 m_prevDiskWrite = 0;
    bool m_prevDiskValid = false;

    quint64 m_prevNetRecv = 0;
    quint64 m_prevNetSend = 0;
    bool m_prevNetValid = false;
};

} // namespace Sn
