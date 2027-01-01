#include "Core/Rules.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QStringConverter>
#include <QTextStream>

#include <algorithm>

#include "Core/SignatureCheck.h"

namespace Sn {

namespace {

constexpr int kRuleSetVersion = 1;
constexpr int kMaxHitsPerRule = 40;

QString keyOfProcess(const SnapshotProcess& process)
{
    return process.name.toLower() + QLatin1Char('|') + process.path;
}

bool endpointIsOutbound(const SnapshotEndpoint& endpoint)
{
    if (endpoint.state.contains(QStringLiteral("监听")))
        return false;
    if (endpoint.remote.isEmpty())
        return false;
    const QString remoteAddress = endpoint.remote.section(QLatin1Char(':'), 0, -2);
    if (remoteAddress.isEmpty())
        return false;
    return remoteAddress != QStringLiteral("0.0.0.0") && remoteAddress != QStringLiteral("::");
}

quint16 portOfEndpoint(const SnapshotEndpoint& endpoint)
{
    const QStringList parts = endpoint.local.split(QLatin1Char(':'));
    if (parts.size() < 2)
        return 0;
    return quint16(parts.last().toUInt());
}

} // namespace

QString ruleKindText(RuleKind kind)
{
    switch (kind) {
    case RuleKind::UnsignedModuleOutbound: return QStringLiteral("未签名模块外连");
    case RuleKind::HandleGrowth: return QStringLiteral("句柄持续增长");
    case RuleKind::OrphanProcess: return QStringLiteral("孤儿进程");
    case RuleKind::PortChange: return QStringLiteral("监听端口变化");
    case RuleKind::StartupChange: return QStringLiteral("启动项变化");
    case RuleKind::ServiceChange: return QStringLiteral("服务变化");
    }
    return QStringLiteral("未知规则");
}

QString ruleKindKey(RuleKind kind)
{
    switch (kind) {
    case RuleKind::UnsignedModuleOutbound: return QStringLiteral("unsigned-module-outbound");
    case RuleKind::HandleGrowth: return QStringLiteral("handle-growth");
    case RuleKind::OrphanProcess: return QStringLiteral("orphan-process");
    case RuleKind::PortChange: return QStringLiteral("port-change");
    case RuleKind::StartupChange: return QStringLiteral("startup-change");
    case RuleKind::ServiceChange: return QStringLiteral("service-change");
    }
    return QStringLiteral("orphan-process");
}

RuleKind ruleKindFromKey(const QString& key)
{
    for (RuleKind kind : { RuleKind::UnsignedModuleOutbound, RuleKind::HandleGrowth, RuleKind::OrphanProcess,
                           RuleKind::PortChange, RuleKind::StartupChange, RuleKind::ServiceChange }) {
        if (ruleKindKey(kind) == key)
            return kind;
    }
    return RuleKind::OrphanProcess;
}

const RuleDefinition* RuleSet::find(const QString& id) const
{
    for (const RuleDefinition& rule : rules) {
        if (rule.id == id)
            return &rule;
    }
    return nullptr;
}

bool RuleSet::setEnabled(const QString& id, bool enabledValue)
{
    for (RuleDefinition& rule : rules) {
        if (rule.id == id) {
            rule.enabled = enabledValue;
            return true;
        }
    }
    return false;
}

bool RuleSet::setThreshold(const QString& id, int thresholdValue)
{
    for (RuleDefinition& rule : rules) {
        if (rule.id == id) {
            rule.threshold = thresholdValue;
            return true;
        }
    }
    return false;
}

RuleSet defaultRuleSet()
{
    RuleSet set;
    set.version = kRuleSetVersion;

    RuleDefinition unsignedOutbound;
    unsignedOutbound.id = QStringLiteral("rule.unsigned-module-outbound");
    unsignedOutbound.name = QStringLiteral("未签名模块外连");
    unsignedOutbound.description = QStringLiteral("进程映像未通过签名校验，同时存在对外连接；只告警，不断网。");
    unsignedOutbound.kind = RuleKind::UnsignedModuleOutbound;
    unsignedOutbound.severity = CheckSeverity::High;
    set.rules.push_back(unsignedOutbound);

    RuleDefinition handleGrowth;
    handleGrowth.id = QStringLiteral("rule.handle-growth");
    handleGrowth.name = QStringLiteral("句柄持续增长");
    handleGrowth.description = QStringLiteral("相对基线句柄增长超过阈值且超过 1.5 倍；只记录趋势。");
    handleGrowth.kind = RuleKind::HandleGrowth;
    handleGrowth.threshold = 500;
    handleGrowth.severity = CheckSeverity::Warning;
    set.rules.push_back(handleGrowth);

    RuleDefinition orphan;
    orphan.id = QStringLiteral("rule.orphan-process");
    orphan.name = QStringLiteral("孤儿进程");
    orphan.description = QStringLiteral("父 PID 已不在进程表里；多数是正常现象，仅作线索。");
    orphan.kind = RuleKind::OrphanProcess;
    orphan.severity = CheckSeverity::Info;
    set.rules.push_back(orphan);

    RuleDefinition portChange;
    portChange.id = QStringLiteral("rule.port-change");
    portChange.name = QStringLiteral("监听端口新增");
    portChange.description = QStringLiteral("相对基线出现新的监听端口；不关闭端口，只提示属主进程。");
    portChange.kind = RuleKind::PortChange;
    portChange.severity = CheckSeverity::Info;
    set.rules.push_back(portChange);

    RuleDefinition startupChange;
    startupChange.id = QStringLiteral("rule.startup-change");
    startupChange.name = QStringLiteral("启动项新增");
    startupChange.description = QStringLiteral("相对基线出现新的启动项；不删除，只提示来源。");
    startupChange.kind = RuleKind::StartupChange;
    startupChange.severity = CheckSeverity::Warning;
    set.rules.push_back(startupChange);

    RuleDefinition serviceChange;
    serviceChange.id = QStringLiteral("rule.service-change");
    serviceChange.name = QStringLiteral("服务新增");
    serviceChange.description = QStringLiteral("相对基线出现新的服务；不禁用服务，只提示。");
    serviceChange.kind = RuleKind::ServiceChange;
    serviceChange.severity = CheckSeverity::Warning;
    set.rules.push_back(serviceChange);

    return set;
}

QString rulesFilePath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return (base.isEmpty() ? QStringLiteral(".") : base) + QStringLiteral("/rules.json");
}

RuleSet loadRuleSet(QString* error)
{
    const QString path = rulesFilePath();
    QFile file(path);
    if (!file.exists())
        return defaultRuleSet();
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr)
            *error = QStringLiteral("规则文件打不开：%1（使用默认规则）").arg(path);
        return defaultRuleSet();
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    file.close();
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error != nullptr)
            *error = QStringLiteral("规则文件格式错误：%1（使用默认规则）").arg(parseError.errorString());
        return defaultRuleSet();
    }

    RuleSet set;
    set.version = kRuleSetVersion;
    const QJsonArray array = document.object().value(QStringLiteral("rules")).toArray();
    const RuleSet defaults = defaultRuleSet();
    for (const QJsonValue& value : array) {
        if (!value.isObject())
            continue;
        const QJsonObject object = value.toObject();
        RuleDefinition rule;
        rule.id = object.value(QStringLiteral("id")).toString();
        if (rule.id.isEmpty())
            continue;
        rule.kind = ruleKindFromKey(object.value(QStringLiteral("kind")).toString());
        rule.name = object.value(QStringLiteral("name")).toString();
        rule.description = object.value(QStringLiteral("description")).toString();
        rule.enabled = object.value(QStringLiteral("enabled")).toBool(true);
        rule.threshold = object.value(QStringLiteral("threshold")).toInt(0);
        const QString severity = object.value(QStringLiteral("severity")).toString();
        rule.severity = severity == QStringLiteral("high")
                            ? CheckSeverity::High
                            : (severity == QStringLiteral("warning") ? CheckSeverity::Warning
                                                                     : CheckSeverity::Info);
        if (rule.name.isEmpty()) {
            if (const RuleDefinition* fallback = defaults.find(rule.id))
                rule.name = fallback->name;
        }
        set.rules.push_back(rule);
    }
    if (set.rules.isEmpty())
        return defaults;
    return set;
}

bool saveRuleSet(const RuleSet& rules, QString* error)
{
    const QString path = rulesFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonArray array;
    for (const RuleDefinition& rule : rules.rules) {
        QJsonObject object;
        object.insert(QStringLiteral("id"), rule.id);
        object.insert(QStringLiteral("name"), rule.name);
        object.insert(QStringLiteral("description"), rule.description);
        object.insert(QStringLiteral("kind"), ruleKindKey(rule.kind));
        object.insert(QStringLiteral("enabled"), rule.enabled);
        object.insert(QStringLiteral("threshold"), rule.threshold);
        object.insert(QStringLiteral("severity"),
                      rule.severity == CheckSeverity::High
                          ? QStringLiteral("high")
                          : (rule.severity == CheckSeverity::Warning ? QStringLiteral("warning")
                                                                      : QStringLiteral("info")));
        array.append(object);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), kRuleSetVersion);
    root.insert(QStringLiteral("rules"), array);
    root.insert(QStringLiteral("note"),
                QStringLiteral("只读规则：只告警，不自动处置。SudoNative 不会据此杀进程或改配置。"));

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error != nullptr)
            *error = QStringLiteral("规则文件写不进去：%1").arg(path);
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.close();
    return true;
}

QVector<RuleHit> evaluateRules(const RuleSet& rules, const Snapshot& current, const Snapshot* baseline,
                               QStringList* notes)
{
    QVector<RuleHit> hits;
    QStringList localNotes;
    QStringList* sink = notes != nullptr ? notes : &localNotes;

    QHash<QString, const SnapshotProcess*> processByKey;
    QSet<quint32> pids;
    for (const SnapshotProcess& process : current.processes) {
        processByKey.insert(keyOfProcess(process), &process);
        pids.insert(process.pid);
    }

    for (const RuleDefinition& rule : rules.rules) {
        if (!rule.enabled)
            continue;

        switch (rule.kind) {
        case RuleKind::UnsignedModuleOutbound: {
            QSet<quint32> outboundPids;
            for (const SnapshotEndpoint& endpoint : current.endpoints) {
                if (endpointIsOutbound(endpoint) && endpoint.pid != 0)
                    outboundPids.insert(endpoint.pid);
            }
            int reported = 0;
            int checked = 0;
            for (quint32 pid : outboundPids) {
                if (reported >= kMaxHitsPerRule || checked >= 20)
                    break;
                const SnapshotProcess* process = nullptr;
                for (const SnapshotProcess& candidate : current.processes) {
                    if (candidate.pid == pid) {
                        process = &candidate;
                        break;
                    }
                }
                if (process == nullptr || process->path.isEmpty() || process->accessDenied)
                    continue;
                ++checked;
                const SignatureResult signature = verifyFileSignature(process->path);
                if (!signature.checked || signature.valid)
                    continue;
                RuleHit hit;
                hit.ruleId = rule.id;
                hit.ruleName = rule.name;
                hit.severity = rule.severity;
                hit.subject = QStringLiteral("%1 (PID %2)").arg(process->name).arg(pid);
                hit.evidence = QStringLiteral("未签名 / 校验失败：%1 · %2")
                                   .arg(signature.valid ? QStringLiteral("签名有效")
                                                        : (signature.hasSignature
                                                               ? QStringLiteral("签名不可信")
                                                               : QStringLiteral("无签名")),
                                        process->path);
                hits.push_back(hit);
                ++reported;
            }
            if (checked > 0)
                sink->append(QStringLiteral("规则「%1」校验了 %2 个有外连的进程映像").arg(rule.name).arg(checked));
            break;
        }
        case RuleKind::HandleGrowth: {
            if (baseline == nullptr) {
                sink->append(QStringLiteral("规则「%1」需要基线快照，本次跳过").arg(rule.name));
                break;
            }
            QHash<QString, const SnapshotProcess*> before;
            for (const SnapshotProcess& process : baseline->processes)
                before.insert(keyOfProcess(process), &process);
            int reported = 0;
            const int threshold = rule.threshold > 0 ? rule.threshold : 500;
            for (const SnapshotProcess& process : current.processes) {
                if (reported >= kMaxHitsPerRule)
                    break;
                const SnapshotProcess* previous = before.value(keyOfProcess(process));
                if (previous == nullptr || !previous->handleCountKnown || !process.handleCountKnown)
                    continue;
                const int growth = process.handleCount - previous->handleCount;
                if (growth < threshold)
                    continue;
                RuleHit hit;
                hit.ruleId = rule.id;
                hit.ruleName = rule.name;
                hit.severity = rule.severity;
                hit.subject = QStringLiteral("%1 (PID %2)").arg(process.name).arg(process.pid);
                hit.evidence = QStringLiteral("句柄 %1 → %2（+%3，阈值 %4）")
                                   .arg(previous->handleCount)
                                   .arg(process.handleCount)
                                   .arg(growth)
                                   .arg(threshold);
                hits.push_back(hit);
                ++reported;
            }
            break;
        }
        case RuleKind::OrphanProcess: {
            int reported = 0;
            for (const SnapshotProcess& process : current.processes) {
                if (reported >= kMaxHitsPerRule)
                    break;
                if (process.ppid == 0 || process.ppid == 4 || pids.contains(process.ppid))
                    continue;
                RuleHit hit;
                hit.ruleId = rule.id;
                hit.ruleName = rule.name;
                hit.severity = rule.severity;
                hit.subject = QStringLiteral("%1 (PID %2)").arg(process.name).arg(process.pid);
                hit.evidence = QStringLiteral("父 PID %1 已不在进程表中").arg(process.ppid);
                hits.push_back(hit);
                ++reported;
            }
            break;
        }
        case RuleKind::PortChange: {
            if (baseline == nullptr) {
                sink->append(QStringLiteral("规则「%1」需要基线快照，本次跳过").arg(rule.name));
                break;
            }
            auto listenerPorts = [](const Snapshot& snapshot) {
                QSet<quint16> ports;
                for (const SnapshotEndpoint& endpoint : snapshot.endpoints) {
                    if (!endpoint.state.contains(QStringLiteral("监听")))
                        continue;
                    const quint16 port = portOfEndpoint(endpoint);
                    if (port != 0)
                        ports.insert(port);
                }
                return ports;
            };
            const QSet<quint16> beforePorts = listenerPorts(*baseline);
            int reported = 0;
            for (const SnapshotEndpoint& endpoint : current.endpoints) {
                if (reported >= kMaxHitsPerRule)
                    break;
                if (!endpoint.state.contains(QStringLiteral("监听")))
                    continue;
                const quint16 port = portOfEndpoint(endpoint);
                if (port == 0 || beforePorts.contains(port))
                    continue;
                RuleHit hit;
                hit.ruleId = rule.id;
                hit.ruleName = rule.name;
                hit.severity = rule.severity;
                hit.subject = QStringLiteral("%1:%2").arg(endpoint.local.section(QLatin1Char(':'), 0, -2))
                                   .arg(port);
                hit.evidence = QStringLiteral("新监听端口 · 属主 %1 (PID %2)")
                                   .arg(endpoint.processName.isEmpty() ? QStringLiteral("未知")
                                                                       : endpoint.processName)
                                   .arg(endpoint.pid);
                hits.push_back(hit);
                ++reported;
            }
            break;
        }
        case RuleKind::StartupChange: {
            if (baseline == nullptr) {
                sink->append(QStringLiteral("规则「%1」需要基线快照，本次跳过").arg(rule.name));
                break;
            }
            QSet<QString> beforeCommands;
            for (const SnapshotStartup& item : baseline->startupItems)
                beforeCommands.insert(item.command.toLower());
            int reported = 0;
            for (const SnapshotStartup& item : current.startupItems) {
                if (reported >= kMaxHitsPerRule)
                    break;
                if (beforeCommands.contains(item.command.toLower()))
                    continue;
                RuleHit hit;
                hit.ruleId = rule.id;
                hit.ruleName = rule.name;
                hit.severity = rule.severity;
                hit.subject = item.name;
                hit.evidence = QStringLiteral("%1 · 签名 %2").arg(item.command, item.signature);
                hits.push_back(hit);
                ++reported;
            }
            break;
        }
        case RuleKind::ServiceChange: {
            if (baseline == nullptr) {
                sink->append(QStringLiteral("规则「%1」需要基线快照，本次跳过").arg(rule.name));
                break;
            }
            QSet<QString> beforeServices;
            for (const SnapshotService& service : baseline->services)
                beforeServices.insert(service.name.toLower());
            int reported = 0;
            for (const SnapshotService& service : current.services) {
                if (reported >= kMaxHitsPerRule)
                    break;
                if (beforeServices.contains(service.name.toLower()))
                    continue;
                RuleHit hit;
                hit.ruleId = rule.id;
                hit.ruleName = rule.name;
                hit.severity = rule.severity;
                hit.subject = service.displayName.isEmpty() ? service.name : service.displayName;
                hit.evidence = QStringLiteral("新服务 %1 · 状态 %2").arg(service.name, service.state);
                hits.push_back(hit);
                ++reported;
            }
            break;
        }
        }
    }
    return hits;
}

} // namespace Sn
