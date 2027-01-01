#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>

namespace Sn {

// ============================================================ Not my fault 故障实验室
// 红线：每种故障都在独立子进程、独立任务目录里发生；宿主只观测与记录，不注入任何其它进程。
// 报告必须明确写「故意故障，不代表 SudoNative 自身崩溃」。

enum class FaultKind {
    NullPointer = 0,
    IllegalInstruction,
    HeapOverflow,
    StackOverflow,
    MemoryLeak,
    HandleLeak,
    ThreadLeak,
    DeadlockWait,
    DivideByZero
};

QString faultKindText(FaultKind kind);
QString faultKindKey(FaultKind kind);        // 传给子进程的参数（与 Tools/fault_child.cpp 一致）
QString faultKindExpectation(FaultKind kind); // 预期现象：用于列表里先讲清楚会发生什么
QVector<FaultKind> allFaultKinds();

struct NmfOptions {
    FaultKind kind = FaultKind::NullPointer;
    int timeoutMs = 8000;        // 超时按「卡死」处理并终止子进程
    bool captureDump = true;     // 崩溃时让子进程写自己的 minidump
    QString workRoot;            // 为空用 defaultNmfDirectory()
};

struct NmfRunResult {
    bool ok = false;             // 流程本身跑完即为 true（崩溃 / 超时也算跑完）
    QString error;
    FaultKind kind = FaultKind::NullPointer;
    QString childPath;
    QString runDirectory;
    quint32 pid = 0;

    quint32 exitCode = 0;
    bool crashed = false;        // 退出码是异常码（>= 0xC0000000 一类）
    bool timedOut = false;

    quint32 exceptionCode = 0;
    quint64 exceptionAddress = 0;
    QString exceptionModule;
    quint64 exceptionModuleBase = 0;
    quint64 exceptionModuleOffset = 0;
    QString dumpPath;

    quint64 peakWorkingSetBytes = 0;
    quint32 peakHandleCount = 0;
    quint32 peakThreadCount = 0;
    double cpuSeconds = 0.0;
    qint64 durationMs = 0;

    QStringList evidence;        // 逐条证据（时间点 / 读数 / 文件路径）
    QString message;             // 一句话结论

    bool leaked() const { return !crashed && !timedOut; }
};

// 跑一次隔离故障；cancel 非空时可中途终止子进程
NmfRunResult runFaultIsolated(const NmfOptions& options, const std::atomic_bool* cancel = nullptr);

struct NmfReport {
    bool ok = false;
    QString error;
    QString generatedAtIso;
    QString machine;
    QString workRoot;
    bool elevated = false;
    QVector<NmfRunResult> runs;

    int crashedCount() const;
    int leakedCount() const;
    int timeoutCount() const;
};

QString nmfReportToText(const NmfReport& report);
QString nmfReportToHtml(const NmfReport& report, bool redact = false);
QString nmfReportToJson(const NmfReport& report, bool redact = false);
bool saveNmfReport(const NmfReport& report, const QString& path, bool redact, QString* error);

QString defaultNmfDirectory();
QString faultChildExecutablePath();
bool faultChildAvailable();

} // namespace Sn
