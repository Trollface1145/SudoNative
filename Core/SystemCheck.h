#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>

namespace Sn {

// ============================================================ 系统体检 / 一键诊断快照
// 全部只读：只输出「风险点 + 证据 + 建议」，不自动清理、不自动杀进程、不改任何配置。

enum class CheckSeverity {
    Info = 0,
    Warning = 1,
    High = 2
};

QString checkSeverityText(CheckSeverity severity);

struct CheckFinding {
    QString id;                 // 稳定标识（规则页与报告引用）
    QString category;           // 启动项 / 服务 / 驱动 / 计划任务 / 端口 / 代理 / 模块 / 权限 / 进程 …
    QString title;
    QString evidence;           // 具体证据（路径、PID、数值）
    QString advice;             // 建议（人工判断，不自动执行）
    CheckSeverity severity = CheckSeverity::Info;
};

struct SystemCheckOptions {
    bool redact = false;              // 路径 / 用户名打码
    bool includeUnsignedModules = true;
    bool includeScheduledTasks = true;
    bool includeHostsProxy = true;
    bool compareBaseline = true;      // 与最近一次基线快照对比句柄/线程增长
    int signatureLimit = 120;         // 快照阶段最多校验多少个不同路径
    int moduleScanProcessLimit = 24;  // 只扫前 N 个能打开的进程（如实写进报告）
    int moduleSignatureLimit = 60;    // 最多校验多少个不同模块路径
    int maxFindings = 400;            // 上限，避免列表爆炸
};

struct SystemCheckResult {
    bool ok = false;
    QString error;
    QString startedAtIso;
    QString machine;
    QString user;
    bool elevated = false;
    bool redacted = false;

    int scannedProcesses = 0;
    int scannedModules = 0;
    int scannedServices = 0;
    int scannedStartup = 0;
    int scannedTasks = 0;
    int listenerCount = 0;
    QString baselinePath;

    QVector<CheckFinding> findings;
    QStringList notes;               // 能力边界说明（扫了多少、跳过了什么）

    int highCount() const;
    int warningCount() const;
    int infoCount() const;
};

SystemCheckResult runSystemCheck(const SystemCheckOptions& options, const std::atomic_bool* cancel = nullptr);

QString systemCheckToText(const SystemCheckResult& result);
QString systemCheckToHtml(const SystemCheckResult& result);
QString systemCheckToJson(const SystemCheckResult& result);
bool saveSystemCheckReport(const SystemCheckResult& result, const QString& path, QString* error);

QString defaultCheckDirectory();

} // namespace Sn
