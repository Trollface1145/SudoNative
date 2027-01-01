#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

#include "Core/KernelLink.h"

namespace Sn {

// ---------------------------------------------------------------------------
// 三个可选内核模块的统一安装/启停（与 SudoNativeCore 同一套服务注册方式）
// ---------------------------------------------------------------------------
enum class SideDriverState {
    Missing = 0,   // 程序目录里没有 .sys
    NotInstalled,  // 文件在，但服务未注册
    Stopped,       // 服务已注册、未运行
    Running,       // 服务运行且设备可打开
};

struct SideDriverStatus {
    QString id;
    QString displayName;
    QString serviceName;
    QString fileName;
    QString sysPath;
    QString devicePath;
    bool fileExists = false;
    bool serviceExists = false;
    bool serviceRunning = false;
    bool deviceOpen = false;
    SideDriverState state = SideDriverState::Missing;
    QString capability;   // 能力边界说明（如实展示）
    QString detail;
};

QVector<QString> sideDriverIds();
SideDriverStatus querySideDriver(const QString& id);
KernelAction enableSideDriver(const QString& id);
KernelAction disableSideDriver(const QString& id);

// ---------------------------------------------------------------------------
// SnStable.sys —— 稳定性压测
// ---------------------------------------------------------------------------
struct StablePoolResult {
    bool ok = false;
    QString message;
    quint32 rounds = 0;
    quint64 allocations = 0;
    quint64 frees = 0;
    quint64 failedAllocations = 0;
    quint64 peakBytes = 0;
    quint64 elapsedMs = 0;
};

struct StableSpinResult {
    bool ok = false;
    QString message;
    quint32 threads = 0;
    quint64 acquires = 0;
    quint64 contentions = 0;
    quint64 elapsedMs = 0;
};

StablePoolResult runStablePoolStress(quint32 durationMs, quint32 chunks, quint32 chunkSize);
StableSpinResult runStableSpinStress(quint32 threads, quint32 durationMs);

// ---------------------------------------------------------------------------
// SnFlow.sys —— 规则阻断
// ---------------------------------------------------------------------------
struct FlowRule {
    quint32 protocol = 6;   // 6 TCP / 17 UDP / 0 任意
    quint32 port = 0;       // 0 任意
    bool block = true;
};

struct FlowStatus {
    bool ok = false;
    QString message;
    bool enabled = false;
    quint32 ruleCount = 0;
    quint64 evaluated = 0;
    quint64 blocked = 0;
};

FlowStatus setFlowRules(const QVector<FlowRule>& rules, bool enabled);
FlowStatus clearFlowRules();
FlowStatus queryFlowStatus();

// ---------------------------------------------------------------------------
// SnCapture.sys —— 流级抓包
// ---------------------------------------------------------------------------
struct CaptureEvent {
    quint64 timestamp = 0;
    quint32 protocol = 0;
    quint32 processId = 0;
    quint32 localPort = 0;
    quint32 remotePort = 0;
    QString localAddress;
    QString remoteAddress;
};

struct CaptureStatus {
    bool ok = false;
    QString message;
    bool running = false;
    quint32 buffered = 0;
    quint64 captured = 0;
    quint64 dropped = 0;
};

CaptureStatus startCapture();
CaptureStatus stopCapture();
CaptureStatus resetCapture();
CaptureStatus queryCaptureStatus();
QVector<CaptureEvent> fetchCaptureEvents(CaptureStatus* status);

} // namespace Sn
