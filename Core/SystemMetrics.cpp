#include "Core/SystemMetrics.h"

#include <QDateTime>
#include <QThread>

#include <windows.h>
#include <iphlpapi.h>
#include <psapi.h>

namespace Sn {

namespace {

constexpr ULONG kSystemProcessorPerformanceInformation = 8;
constexpr ULONG kSystemPerformanceInformation = 2;

struct SnProcessorPerformance {
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG InterruptCount;
};

// SYSTEM_PERFORMANCE_INFORMATION 的前四个 LARGE_INTEGER 字段（其余字段本程序不使用）
struct SnPerformanceInformation {
    LARGE_INTEGER IdleProcessTime;
    LARGE_INTEGER IoReadTransferCount;
    LARGE_INTEGER IoWriteTransferCount;
    LARGE_INTEGER IoOtherTransferCount;
};

using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

NtQuerySystemInformationFn ntQuerySystemInformation()
{
    static NtQuerySystemInformationFn fn = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll)
            fn = reinterpret_cast<NtQuerySystemInformationFn>(
                reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQuerySystemInformation")));
    }
    return fn;
}

qint64 largeToI64(const LARGE_INTEGER& value)
{
    return static_cast<qint64>(value.QuadPart);
}

} // namespace

ResourceSample SystemMetrics::sample()
{
    ResourceSample out;

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const double elapsedSec = m_lastStampMs > 0
                                  ? static_cast<double>(nowMs - m_lastStampMs) / 1000.0
                                  : 0.0;

    // ---------------- 内存 ----------------
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        out.physTotalBytes = memory.ullTotalPhys;
        out.physAvailBytes = memory.ullAvailPhys;
        out.physUsedBytes = memory.ullTotalPhys - memory.ullAvailPhys;
        if (out.physTotalBytes > 0)
            out.physPercent = static_cast<double>(out.physUsedBytes) * 100.0
                              / static_cast<double>(out.physTotalBytes);
    }

    PERFORMANCE_INFORMATION perf{};
    perf.cb = sizeof(perf);
    if (GetPerformanceInfo(&perf, sizeof(perf))) {
        const quint64 pageSize = perf.PageSize;
        out.commitTotalBytes = static_cast<quint64>(perf.CommitTotal) * pageSize;
        out.commitLimitBytes = static_cast<quint64>(perf.CommitLimit) * pageSize;
        out.cacheBytes = static_cast<quint64>(perf.SystemCache) * pageSize;
        out.kernelPagedBytes = static_cast<quint64>(perf.KernelPaged) * pageSize;
        out.kernelNonPagedBytes = static_cast<quint64>(perf.KernelNonpaged) * pageSize;
        out.processCount = perf.ProcessCount;
        out.threadCount = perf.ThreadCount;
        out.handleCount = perf.HandleCount;
    }

    // ---------------- 每核 CPU ----------------
    const NtQuerySystemInformationFn query = ntQuerySystemInformation();
    if (query) {
        const int cores = qMax(1, static_cast<int>(QThread::idealThreadCount()));
        QVector<SnProcessorPerformance> buffer(cores);
        ULONG returned = 0;
        const LONG status = query(kSystemProcessorPerformanceInformation, buffer.data(),
                                  static_cast<ULONG>(buffer.size() * sizeof(SnProcessorPerformance)),
                                  &returned);
        if (status == 0) {
            const int count = static_cast<int>(returned / sizeof(SnProcessorPerformance));
            double totalBusy = 0.0;
            int totalCounted = 0;
            for (int i = 0; i < count; ++i) {
                const qint64 idle = largeToI64(buffer.at(i).IdleTime);
                const qint64 kernel = largeToI64(buffer.at(i).KernelTime);
                const qint64 user = largeToI64(buffer.at(i).UserTime);

                double percent = -1.0;
                if (m_prevIdle.size() > i) {
                    const qint64 idleDelta = idle - m_prevIdle.at(i);
                    const qint64 busyDelta = (kernel - m_prevKernel.at(i)) + (user - m_prevUser.at(i));
                    if (busyDelta > 0) {
                        const double idleFraction = static_cast<double>(idleDelta) / static_cast<double>(busyDelta);
                        percent = qBound(0.0, (1.0 - idleFraction) * 100.0, 100.0);
                    }
                }
                out.corePercents.append(percent);
                if (percent >= 0.0) {
                    totalBusy += percent;
                    ++totalCounted;
                }
            }
            if (totalCounted > 0) {
                out.cpuTotalPercent = totalBusy / static_cast<double>(totalCounted);
                out.cpuKnown = true;
            }

            m_prevIdle.clear();
            m_prevKernel.clear();
            m_prevUser.clear();
            for (int i = 0; i < count; ++i) {
                m_prevIdle.append(largeToI64(buffer.at(i).IdleTime));
                m_prevKernel.append(largeToI64(buffer.at(i).KernelTime));
                m_prevUser.append(largeToI64(buffer.at(i).UserTime));
            }
        }
    }

    // ---------------- 磁盘吞吐 ----------------
    if (query) {
        // class 2 要求缓冲区覆盖完整的 SYSTEM_PERFORMANCE_INFORMATION（约 312 字节），
        // 只给前 4 个字段会返回 STATUS_INFO_LENGTH_MISMATCH。
        QByteArray buffer(1024, 0);
        SnPerformanceInformation info{};
        ULONG returned = 0;
        if (query(kSystemPerformanceInformation, buffer.data(), static_cast<ULONG>(buffer.size()), &returned) == 0) {
            memcpy(&info, buffer.constData(), sizeof(info));
            const quint64 readBytes = static_cast<quint64>(info.IoReadTransferCount.QuadPart);
            const quint64 writeBytes = static_cast<quint64>(info.IoWriteTransferCount.QuadPart);
            if (m_prevDiskValid && elapsedSec > 0.001) {
                out.diskReadBytesPerSec = static_cast<quint64>(
                    static_cast<double>(readBytes - m_prevDiskRead) / elapsedSec);
                out.diskWriteBytesPerSec = static_cast<quint64>(
                    static_cast<double>(writeBytes - m_prevDiskWrite) / elapsedSec);
                out.diskKnown = true;
            }
            m_prevDiskRead = readBytes;
            m_prevDiskWrite = writeBytes;
            m_prevDiskValid = true;
        }
    }

    // ---------------- 网络吞吐 ----------------
    // 说明：本机 SDK 不含 netioapi.h（GetIfTable2 不可用），改用 iphlpapi 的 GetIfTable，
    // 计数器为 32 位，按“差值 + 取模”处理回绕。
    {
        DWORD size = 0;
        GetIfTable(nullptr, &size, FALSE);
        if (size > 0) {
            QByteArray buffer(static_cast<int>(size), 0);
            auto* table = reinterpret_cast<MIB_IFTABLE*>(buffer.data());
            if (GetIfTable(table, &size, FALSE) == NO_ERROR) {
                quint64 recv = 0;
                quint64 send = 0;
                for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                    const MIB_IFROW& row = table->table[i];
                    if (row.dwType == IF_TYPE_SOFTWARE_LOOPBACK)
                        continue;
                    recv += row.dwInOctets;
                    send += row.dwOutOctets;
                }

                if (m_prevNetValid && elapsedSec > 0.001) {
                    const quint64 recvDelta = (recv >= m_prevNetRecv)
                                                  ? recv - m_prevNetRecv
                                                  : (0x100000000ULL - m_prevNetRecv + recv);
                    const quint64 sendDelta = (send >= m_prevNetSend)
                                                  ? send - m_prevNetSend
                                                  : (0x100000000ULL - m_prevNetSend + send);
                    out.netRecvBytesPerSec = static_cast<quint64>(
                        static_cast<double>(recvDelta) / elapsedSec);
                    out.netSendBytesPerSec = static_cast<quint64>(
                        static_cast<double>(sendDelta) / elapsedSec);
                    out.netKnown = true;
                }
                m_prevNetRecv = recv;
                m_prevNetSend = send;
                m_prevNetValid = true;
            }
        }
    }

    // ---------------- 运行时间 ----------------
    out.uptimeSec = static_cast<qint64>(GetTickCount64() / 1000ULL);
    out.valid = out.physTotalBytes > 0;

    m_lastStampMs = nowMs;
    m_started = true;
    return out;
}

} // namespace Sn
