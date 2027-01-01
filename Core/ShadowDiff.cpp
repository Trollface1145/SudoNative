#include "Core/ShadowDiff.h"

#include <QHash>
#include <QMap>
#include <QSet>

#include "Core/KernelLink.h"
#include "Core/ReadOnlyQueries.h"

namespace Sn {

QString diffKindText(DiffKind kind)
{
    switch (kind) {
    case DiffKind::Added: return QStringLiteral("新增");
    case DiffKind::Removed: return QStringLiteral("消失");
    case DiffKind::Changed: return QStringLiteral("属性变化");
    case DiffKind::OnlyKernel: return QStringLiteral("仅内核可见");
    case DiffKind::OnlyUserMode: return QStringLiteral("仅用户态可见");
    }
    return QStringLiteral("未知");
}

namespace {

QString joinText(const QStringList& parts)
{
    QStringList cleaned;
    for (const QString& part : parts) {
        if (!part.trimmed().isEmpty())
            cleaned << part.trimmed();
    }
    return cleaned.join(QStringLiteral(" · "));
}

QString listenerKey(const SnapshotEndpoint& endpoint)
{
    // 只按协议 + 本地地址比较：PID 换了才是真正值得看的“监听端口易主”
    return QStringLiteral("%1|%2").arg(endpoint.protocol, endpoint.local);
}

bool isListener(const SnapshotEndpoint& endpoint)
{
    return endpoint.state.contains(QStringLiteral("监听")) || endpoint.state.contains(QStringLiteral("LISTEN"));
}

// 多实例进程只比较“属性分布”：把用户/完整性/签名/保护各自出现次数聚合成一段文字，
// 内部 PID 抖动不会产生差异，属性整体变化（例如全部降权）才会体现出来。
QString profileText(const QVector<SnapshotProcess>& processes)
{
    auto aggregate = [&processes](QString SnapshotProcess::*field) {
        QMap<QString, int> counts;
        for (const SnapshotProcess& process : processes)
            counts[(process.*field).isEmpty() ? QStringLiteral("—") : (process.*field)] += 1;
        QStringList parts;
        for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
            parts << QStringLiteral("%1×%2").arg(it.key()).arg(it.value());
        return parts.join(QStringLiteral(", "));
    };
    return QStringLiteral("用户[%1] 完整性[%2] 签名[%3] 保护[%4]")
        .arg(aggregate(&SnapshotProcess::user), aggregate(&SnapshotProcess::integrity),
             aggregate(&SnapshotProcess::signature), aggregate(&SnapshotProcess::protection));
}

} // namespace

QVector<DiffEntry> diffSnapshots(const Snapshot& baseline, const Snapshot& current, const DiffOptions& options)
{
    QVector<DiffEntry> entries;

    // ---------------- 进程（按 名称+路径 配对，PID 变了不算变化）
    if (options.processes) {
        // 同名同路径可能有多实例（svchost/fontdrvhost），因此按 key 存一组实例，
        // 单实例才逐项比对属性；多实例比属性分布，避免“自己跟自己比出差异”。
        QHash<QString, QVector<SnapshotProcess>> baselineMap;
        for (const SnapshotProcess& process : baseline.processes)
            baselineMap[process.name.toLower() + QLatin1Char('|') + process.path].push_back(process);

        QHash<QString, QVector<SnapshotProcess>> currentMap;
        for (const SnapshotProcess& process : current.processes)
            currentMap[process.name.toLower() + QLatin1Char('|') + process.path].push_back(process);

        for (auto it = currentMap.constBegin(); it != currentMap.constEnd(); ++it) {
            const QString& key = it.key();
            const auto found = baselineMap.constFind(key);
            if (found == baselineMap.constEnd()) {
                for (const SnapshotProcess& process : it.value()) {
                    DiffEntry entry;
                    entry.group = QStringLiteral("进程");
                    entry.key = key;
                    entry.name = process.name;
                    entry.kind = DiffKind::Added;
                    entry.currentText = joinText({ QStringLiteral("PID %1").arg(process.pid), process.path,
                                                   process.user, process.integrity });
                    entry.evidence = process.path.isEmpty() ? QStringLiteral("（路径不可读）") : process.path;
                    entry.pid = process.pid;
                    entries.push_back(entry);
                }
                continue;
            }

            const QVector<SnapshotProcess>& baseList = found.value();
            const QVector<SnapshotProcess>& currentList = it.value();
            const SnapshotProcess& sample = currentList.first();

            if (baseList.size() != currentList.size()) {
                DiffEntry entry;
                entry.group = QStringLiteral("进程");
                entry.key = key + QStringLiteral("|count");
                entry.name = QStringLiteral("%1 实例数").arg(sample.name);
                entry.kind = DiffKind::Changed;
                entry.baselineText = QStringLiteral("%1 个").arg(baseList.size());
                entry.currentText = QStringLiteral("%1 个").arg(currentList.size());
                entry.evidence = sample.path;
                entry.pid = sample.pid;
                entries.push_back(entry);
                continue;
            }

            if (baseList.size() == 1) {
                const SnapshotProcess& base = baseList.first();
                QStringList changes;
                if (base.integrity != sample.integrity)
                    changes << QStringLiteral("完整性：%1 → %2").arg(base.integrity, sample.integrity);
                if (base.user != sample.user)
                    changes << QStringLiteral("用户：%1 → %2").arg(base.user, sample.user);
                if (base.signature != sample.signature)
                    changes << QStringLiteral("签名：%1 → %2").arg(base.signature, sample.signature);
                if (base.protection != sample.protection)
                    changes << QStringLiteral("保护：%1 → %2").arg(base.protection, sample.protection);
                if (!changes.isEmpty()) {
                    DiffEntry entry;
                    entry.group = QStringLiteral("进程");
                    entry.key = key;
                    entry.name = QStringLiteral("%1（PID %2）").arg(sample.name).arg(sample.pid);
                    entry.kind = DiffKind::Changed;
                    entry.baselineText = joinText({ QStringLiteral("PID %1").arg(base.pid), base.integrity,
                                                    base.user, base.protection });
                    entry.currentText = changes.join(QStringLiteral("；"));
                    entry.evidence = sample.path;
                    entry.pid = sample.pid;
                    entries.push_back(entry);
                }
                continue;
            }

            // 多实例：只比较属性分布（实例内部换 PID 属于正常抖动）
            const QString baseProfile = profileText(baseList);
            const QString currentProfile = profileText(currentList);
            if (baseProfile != currentProfile) {
                DiffEntry entry;
                entry.group = QStringLiteral("进程");
                entry.key = key + QStringLiteral("|profile");
                entry.name = QStringLiteral("%1 属性分布").arg(sample.name);
                entry.kind = DiffKind::Changed;
                entry.baselineText = baseProfile;
                entry.currentText = currentProfile;
                entry.evidence = sample.path;
                entry.pid = sample.pid;
                entries.push_back(entry);
            }
        }

        for (auto it = baselineMap.constBegin(); it != baselineMap.constEnd(); ++it) {
            if (currentMap.contains(it.key()))
                continue;
            for (const SnapshotProcess& process : it.value()) {
                DiffEntry entry;
                entry.group = QStringLiteral("进程");
                entry.key = it.key();
                entry.name = process.name;
                entry.kind = DiffKind::Removed;
                entry.baselineText = joinText({ QStringLiteral("PID %1").arg(process.pid), process.path });
                entry.evidence = process.path;
                entries.push_back(entry);
            }
        }
    }

    // ---------------- 服务
    if (options.services) {
        QHash<QString, SnapshotService> baselineMap;
        for (const SnapshotService& service : baseline.services)
            baselineMap.insert(service.name, service);
        QSet<QString> seen;
        for (const SnapshotService& service : current.services) {
            seen.insert(service.name);
            const auto found = baselineMap.constFind(service.name);
            if (found == baselineMap.constEnd()) {
                DiffEntry entry;
                entry.group = QStringLiteral("服务");
                entry.key = service.name;
                entry.name = service.displayName.isEmpty() ? service.name : service.displayName;
                entry.kind = DiffKind::Added;
                entry.currentText = service.state;
                entry.evidence = QStringLiteral("服务名 %1（services.msc）").arg(service.name);
                entries.push_back(entry);
                continue;
            }
            if (found.value().state != service.state) {
                DiffEntry entry;
                entry.group = QStringLiteral("服务");
                entry.key = service.name;
                entry.name = service.displayName.isEmpty() ? service.name : service.displayName;
                entry.kind = DiffKind::Changed;
                entry.baselineText = found.value().state;
                entry.currentText = service.state;
                entry.evidence = QStringLiteral("服务名 %1（services.msc）").arg(service.name);
                entries.push_back(entry);
            }
        }
        for (const SnapshotService& service : baseline.services) {
            if (seen.contains(service.name))
                continue;
            DiffEntry entry;
            entry.group = QStringLiteral("服务");
            entry.key = service.name;
            entry.name = service.displayName.isEmpty() ? service.name : service.displayName;
            entry.kind = DiffKind::Removed;
            entry.baselineText = service.state;
            entry.evidence = QStringLiteral("服务名 %1（services.msc）").arg(service.name);
            entries.push_back(entry);
        }
    }

    // ---------------- 启动项
    if (options.startup) {
        QHash<QString, SnapshotStartup> baselineMap;
        for (const SnapshotStartup& item : baseline.startupItems)
            baselineMap.insert(item.scope + QLatin1Char('|') + item.name, item);
        QSet<QString> seen;
        for (const SnapshotStartup& item : current.startupItems) {
            const QString key = item.scope + QLatin1Char('|') + item.name;
            seen.insert(key);
            const auto found = baselineMap.constFind(key);
            if (found == baselineMap.constEnd()) {
                DiffEntry entry;
                entry.group = QStringLiteral("启动项");
                entry.key = key;
                entry.name = item.name;
                entry.kind = DiffKind::Added;
                entry.currentText = item.command;
                entry.evidence = QStringLiteral("%1：%2").arg(item.scope, item.command);
                entries.push_back(entry);
                continue;
            }
            if (found.value().command != item.command) {
                DiffEntry entry;
                entry.group = QStringLiteral("启动项");
                entry.key = key;
                entry.name = item.name;
                entry.kind = DiffKind::Changed;
                entry.baselineText = found.value().command;
                entry.currentText = item.command;
                entry.evidence = QStringLiteral("%1 启动项：%2").arg(item.scope, item.name);
                entries.push_back(entry);
            }
        }
        for (const SnapshotStartup& item : baseline.startupItems) {
            const QString key = item.scope + QLatin1Char('|') + item.name;
            if (seen.contains(key))
                continue;
            DiffEntry entry;
            entry.group = QStringLiteral("启动项");
            entry.key = key;
            entry.name = item.name;
            entry.kind = DiffKind::Removed;
            entry.baselineText = item.command;
            entry.evidence = QStringLiteral("%1 启动项：%2").arg(item.scope, item.name);
            entries.push_back(entry);
        }
    }

    // ---------------- 监听端口
    if (options.listeners) {
        QHash<QString, SnapshotEndpoint> baselineMap;
        for (const SnapshotEndpoint& endpoint : baseline.endpoints) {
            if (isListener(endpoint))
                baselineMap.insert(listenerKey(endpoint), endpoint);
        }
        QSet<QString> seen;
        for (const SnapshotEndpoint& endpoint : current.endpoints) {
            if (!isListener(endpoint))
                continue;
            const QString key = listenerKey(endpoint);
            seen.insert(key);
            const auto found = baselineMap.constFind(key);
            if (found == baselineMap.constEnd()) {
                DiffEntry entry;
                entry.group = QStringLiteral("监听端口");
                entry.key = key;
                entry.name = endpoint.local;
                entry.kind = DiffKind::Added;
                entry.currentText = QStringLiteral("%1 · PID %2 · %3")
                                        .arg(endpoint.protocol, QString::number(endpoint.pid), endpoint.processName);
                entry.evidence = QStringLiteral("本地 %1（%2）").arg(endpoint.local, endpoint.protocol);
                entry.pid = endpoint.pid;
                entries.push_back(entry);
                continue;
            }
            const SnapshotEndpoint& base = found.value();
            if (base.pid != endpoint.pid || base.processName != endpoint.processName) {
                DiffEntry entry;
                entry.group = QStringLiteral("监听端口");
                entry.key = key;
                entry.name = endpoint.local;
                entry.kind = DiffKind::Changed;
                entry.baselineText = QStringLiteral("PID %1 · %2").arg(base.pid).arg(base.processName);
                entry.currentText = QStringLiteral("PID %1 · %2").arg(endpoint.pid).arg(endpoint.processName);
                entry.evidence = QStringLiteral("本地 %1（%2）").arg(endpoint.local, endpoint.protocol);
                entry.pid = endpoint.pid;
                entries.push_back(entry);
            }
        }
        for (const SnapshotEndpoint& endpoint : baseline.endpoints) {
            if (!isListener(endpoint))
                continue;
            const QString key = listenerKey(endpoint);
            if (seen.contains(key))
                continue;
            DiffEntry entry;
            entry.group = QStringLiteral("监听端口");
            entry.key = key;
            entry.name = endpoint.local;
            entry.kind = DiffKind::Removed;
            entry.baselineText = QStringLiteral("%1 · PID %2 · %3")
                                     .arg(endpoint.protocol, QString::number(endpoint.pid), endpoint.processName);
            entry.evidence = QStringLiteral("本地 %1（%2）").arg(endpoint.local, endpoint.protocol);
            entry.pid = endpoint.pid;
            entries.push_back(entry);
        }
    }

    // ---------------- 驱动
    if (options.drivers) {
        QHash<QString, SnapshotDriver> baselineMap;
        for (const SnapshotDriver& driver : baseline.drivers)
            baselineMap.insert(driver.name.toLower(), driver);
        QSet<QString> seen;
        for (const SnapshotDriver& driver : current.drivers) {
            const QString key = driver.name.toLower();
            seen.insert(key);
            const auto found = baselineMap.constFind(key);
            if (found == baselineMap.constEnd()) {
                DiffEntry entry;
                entry.group = QStringLiteral("驱动");
                entry.key = key;
                entry.name = driver.name;
                entry.kind = DiffKind::Added;
                entry.currentText = QStringLiteral("基址 0x%1 · %2 字节")
                                        .arg(driver.baseAddress, 0, 16)
                                        .arg(driver.imageSize);
                entry.evidence = driver.signature;
                entries.push_back(entry);
                continue;
            }
            if (found.value().imageSize != driver.imageSize) {
                DiffEntry entry;
                entry.group = QStringLiteral("驱动");
                entry.key = key;
                entry.name = driver.name;
                entry.kind = DiffKind::Changed;
                entry.baselineText = QStringLiteral("%1 字节").arg(found.value().imageSize);
                entry.currentText = QStringLiteral("%1 字节").arg(driver.imageSize);
                entry.evidence = QStringLiteral("内核模块 %1").arg(driver.name);
                entries.push_back(entry);
            }
        }
        for (const SnapshotDriver& driver : baseline.drivers) {
            const QString key = driver.name.toLower();
            if (seen.contains(key))
                continue;
            DiffEntry entry;
            entry.group = QStringLiteral("驱动");
            entry.key = key;
            entry.name = driver.name;
            entry.kind = DiffKind::Removed;
            entry.baselineText = QStringLiteral("基址 0x%1 · %2 字节")
                                     .arg(driver.baseAddress, 0, 16)
                                     .arg(driver.imageSize);
            entry.evidence = QStringLiteral("内核模块 %1").arg(driver.name);
            entries.push_back(entry);
        }
    }

    return entries;
}

// ============================================================ 内核视图
KernelView queryKernelView()
{
    KernelView view;

    const KernelStatus status = queryKernelStatus();
    const QVector<KernelModuleEntry> modules = queryKernelModules();
    for (const KernelModuleEntry& module : modules) {
        KernelModuleViewEntry entry;
        entry.name = module.baseName;
        entry.baseAddress = module.baseAddress;
        entry.imageSize = module.imageSize;
        view.modules.push_back(entry);
    }
    view.moduleViewAvailable = !view.modules.isEmpty();

    // 内核进程视图：只有驱动真的返回了数据才算可用
    const KernelProcessList kernelList = kernelEnumerateProcesses();
    view.kernelProcessTotal = kernelList.total;
    if (kernelList.ok && !kernelList.processes.isEmpty()) {
        for (const KernelProcessEntry& process : kernelList.processes) {
            KernelProcessViewEntry entry;
            entry.pid = process.pid;
            entry.parentPid = process.parentPid;
            entry.threadCount = process.threadCount;
            entry.handleCount = process.handleCount;
            entry.sessionId = process.sessionId;
            entry.protectedProcess = (process.flags & 0x1u) != 0;
            entry.protectedLight = (process.flags & 0x2u) != 0;
            entry.createTimeQuad = process.createTimeQuad;
            entry.imageName = process.imageName;
            view.processes.push_back(entry);
        }
        view.processViewAvailable = true;
        view.processViewReason = QStringLiteral("内核枚举真实返回 %1 / %2 个进程（IOCTL_SN_ENUM_PROCESS）。")
                                     .arg(view.processes.size())
                                     .arg(kernelList.total);
    } else if (status.state == KernelComponentState::Unavailable) {
        view.processViewAvailable = false;
        view.processViewReason = QStringLiteral("内核组件不可用：%1（没有 SudoNativeCore.sys 或环境不允许加载）")
                                     .arg(status.detail.isEmpty() ? QStringLiteral("未检测到驱动") : status.detail);
    } else if (!status.deviceOpen) {
        view.processViewAvailable = false;
        view.processViewReason = QStringLiteral("SudoNativeCore 已注册但设备未打开（%1），内核进程视图不可用")
                                     .arg(status.detail.isEmpty() ? QStringLiteral("无法打开设备") : status.detail);
    } else {
        view.processViewAvailable = false;
        view.processViewReason = kernelList.message.isEmpty()
                                     ? QStringLiteral("内核进程视图不可用：驱动没有返回进程枚举结果。")
                                     : QStringLiteral("内核进程视图不可用：%1").arg(kernelList.message);
    }
    return view;
}

// 当前用户态快照 vs 内核视图：只标出“只在一边出现”的进程
QVector<DiffEntry> diffProcessViews(const Snapshot& userMode, const KernelView& kernelView)
{
    QVector<DiffEntry> entries;
    if (!kernelView.processViewAvailable)
        return entries;

    QHash<quint32, const SnapshotProcess*> userIndex;
    for (const SnapshotProcess& process : userMode.processes)
        userIndex.insert(process.pid, &process);

    QSet<quint32> kernelPids;
    for (const KernelProcessViewEntry& process : kernelView.processes)
        kernelPids.insert(process.pid);

    for (const KernelProcessViewEntry& process : kernelView.processes) {
        if (userIndex.contains(process.pid))
            continue;
        DiffEntry entry;
        entry.group = QStringLiteral("进程（视图差异）");
        entry.key = QStringLiteral("kernel|%1").arg(process.pid);
        entry.name = process.imageName.isEmpty() ? QStringLiteral("PID %1").arg(process.pid) : process.imageName;
        entry.kind = DiffKind::OnlyKernel;
        entry.currentText = QStringLiteral("PID %1 · 父 PID %2 · 线程 %3 · 句柄 %4%5")
                               .arg(process.pid)
                               .arg(process.parentPid)
                               .arg(process.threadCount)
                               .arg(process.handleCount)
                               .arg(process.protectedProcess ? QStringLiteral(" · PPL") : QString());
        entry.evidence = QStringLiteral("内核进程枚举返回，但用户态 Toolhelp 没有这个 PID。"
                                        "差异不等于恶意（可能是竞态或用户态枚举被过滤）。");
        entry.pid = process.pid;
        entries.push_back(entry);
    }

    for (const SnapshotProcess& process : userMode.processes) {
        if (kernelPids.contains(process.pid))
            continue;
        DiffEntry entry;
        entry.group = QStringLiteral("进程（视图差异）");
        entry.key = QStringLiteral("user|%1").arg(process.pid);
        entry.name = process.name.isEmpty() ? QStringLiteral("PID %1").arg(process.pid) : process.name;
        entry.kind = DiffKind::OnlyUserMode;
        entry.baselineText = QStringLiteral("PID %1").arg(process.pid);
        entry.evidence = process.path.isEmpty() ? QStringLiteral("用户态 Toolhelp 有的 PID，内核枚举里没有。")
                                                : process.path;
        entry.pid = process.pid;
        entries.push_back(entry);
    }
    return entries;
}

} // namespace Sn
