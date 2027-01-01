#pragma once

#include <QString>
#include <QVector>

#include <atomic>
#include <functional>

#include "Core/Types.h"

namespace Sn {

// ============================================================ 快照数据模型
// 版本号随字段变化递增；加载时版本不匹配只提示，不静默猜测。
constexpr int kSnapshotVersion = 1;

struct SnapshotMeta {
    int version = kSnapshotVersion;
    QString takenAtIso;      // 采集时间（ISO 8601，本地时区带偏移）
    QString machine;
    QString user;
    bool elevated = false;
    bool readOnlyMode = true;    // 采集时所处的运行模式
    QString selfIntegrity;       // 自身完整性级别文本
    bool redacted = false;       // 是否启用了脱敏
};

struct SnapshotProcess {
    quint32 pid = 0;
    quint32 ppid = 0;
    QString name;
    QString path;              // 打不开时为「拒绝访问」，绝不填 0 或空
    QString commandLine;       // 读不到为空，不伪造
    QString user;
    QString integrity;         // 完整性级别文本
    QString protection;        // 保护分类文本
    int threadCount = 0;       // Toolhelp 线程快照统计
    int handleCount = 0;
    bool handleCountKnown = false;
    quint64 workingSetBytes = 0;
    int moduleCount = 0;       // 模块摘要（数量），不做全量模块表
    bool moduleCountKnown = false;
    bool accessDenied = false;
    QString signature;         // 已签名 / 未签名 / 未校验 / 拒绝访问
};

struct SnapshotDriver {
    QString name;
    quint64 baseAddress = 0;
    quint64 imageSize = 0;
    QString signature;
};

struct SnapshotService {
    QString name;
    QString displayName;
    QString state;             // 运行中 / 已停止 / 已暂停…
    quint32 pid = 0;           // 服务进程 PID（共享宿主时为宿主 PID）
};

struct SnapshotStartup {
    QString scope;             // 用户 / 机器 / 启动文件夹
    QString name;
    QString command;
    QString signature;
};

struct SnapshotEndpoint {
    QString protocol;          // TCPv4 / TCPv6
    QString local;
    QString remote;
    QString state;             // 监听 / 已建立…
    quint32 pid = 0;
    QString processName;
};

struct SnapshotWindow {
    quintptr handle = 0;
    quint32 pid = 0;
    QString processName;
    QString title;
    QString className;
    QString stateText;
    bool visible = false;
};

struct Snapshot {
    SnapshotMeta meta;
    QVector<SnapshotProcess> processes;
    QVector<SnapshotDriver> drivers;
    QVector<SnapshotService> services;
    QVector<SnapshotStartup> startupItems;
    QVector<SnapshotEndpoint> endpoints;
    QVector<SnapshotWindow> windows;

    int listenerCount() const;      // 监听端口条数（diff 只看监听）
    int deniedProcessCount() const;
    bool isEmpty() const { return processes.isEmpty() && drivers.isEmpty() && services.isEmpty(); }
};

// ============================================================ 采集
struct SnapshotOptions {
    bool redact = false;               // 路径 / 用户名 / 窗口标题打码
    bool includeSignatures = true;     // Authenticode 校验（有缓存与上限）
    int signatureLimit = 150;          // 最多校验多少个不同路径，避免采集过慢
    bool includeWindows = true;
    bool includeServices = true;
    bool includeStartup = true;
    bool includeEndpoints = true;
};

// 采集进度回调：percent 0–100，stage 供状态栏显示。会在采集线程里调用。
using SnapshotProgress = std::function<void(int percent, const QString& stage)>;

// 全部只读采集。cancel 非空时可随时取消（已采集的部分丢弃并返回空快照）。
// 失败时 error 给出原因；能部分完成的字段保持「拒绝访问 / 未知」，不编造。
Snapshot captureSnapshot(const SnapshotOptions& options, const SnapshotProgress& progress,
                         std::atomic<bool>* cancel, QString* error);

// ============================================================ 序列化（JSONL）
QString defaultSnapshotDirectory();

bool saveSnapshot(const Snapshot& snapshot, const QString& path, QString* error);
bool loadSnapshot(const QString& path, Snapshot* out, QString* error);

QString snapshotSummaryText(const Snapshot& snapshot);

// 脱敏工具（导出、体检报告共用）
QString maskPath(const QString& path);
QString maskUser(const QString& user);

} // namespace Sn
