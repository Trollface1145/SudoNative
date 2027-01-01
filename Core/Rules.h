#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include "Core/SystemCheck.h"
#include "Core/Snapshot.h"

namespace Sn {

// ============================================================ 只读规则监测
// 规则只做「告警 / 高亮 / 记录」，绝不自动处置：不杀进程、不禁用服务、不改配置。

enum class RuleKind {
    UnsignedModuleOutbound = 0,   // 未签名模块所在进程对外连接
    HandleGrowth,                 // 句柄持续增长
    OrphanProcess,                // 父进程已消失
    PortChange,                   // 监听端口变化
    StartupChange,                // 启动项变化
    ServiceChange                 // 服务集合变化
};

QString ruleKindText(RuleKind kind);
QString ruleKindKey(RuleKind kind);

struct RuleDefinition {
    QString id;
    QString name;
    QString description;
    RuleKind kind = RuleKind::OrphanProcess;
    bool enabled = true;
    int threshold = 0;            // 各规则含义不同：HandleGrowth 为句柄增量
    CheckSeverity severity = CheckSeverity::Info;
};

struct RuleSet {
    int version = 1;
    QVector<RuleDefinition> rules;

    const RuleDefinition* find(const QString& id) const;
    bool setEnabled(const QString& id, bool enabled);
    bool setThreshold(const QString& id, int threshold);
};

RuleSet defaultRuleSet();
QString rulesFilePath();
RuleSet loadRuleSet(QString* error = nullptr);
bool saveRuleSet(const RuleSet& rules, QString* error = nullptr);

struct RuleHit {
    QString ruleId;
    QString ruleName;
    CheckSeverity severity = CheckSeverity::Info;
    QString subject;              // 进程名 / 端口 / 启动项名
    QString evidence;
};

// baseline 可为空：那时只评估不需要基线的规则（并如实说明跳过了哪些）
QVector<RuleHit> evaluateRules(const RuleSet& rules, const Snapshot& current, const Snapshot* baseline,
                              QStringList* notes = nullptr);

} // namespace Sn
