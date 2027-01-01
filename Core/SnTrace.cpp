#include "Core/SnTrace.h"

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <algorithm>
#include <QSysInfo>
#include <QTextStream>

#include <chrono>
#include <thread>
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "Core/ReadOnlyQueries.h"
#include "Core/Types.h"

namespace Sn {

QString snTraceKindText(SnTraceKind kind)
{
    switch (kind) {
    case SnTraceKind::SessionStart: return QStringLiteral("开始录制");
    case SnTraceKind::SessionStop: return QStringLiteral("停止录制");
    case SnTraceKind::ProcessStart: return QStringLiteral("进程创建");
    case SnTraceKind::ProcessExit: return QStringLiteral("进程退出");
    case SnTraceKind::ThreadChange: return QStringLiteral("线程变化");
    case SnTraceKind::ModuleLoad: return QStringLiteral("模块加载");
    case SnTraceKind::ModuleUnload: return QStringLiteral("模块卸载");
    case SnTraceKind::ConnectionAdd: return QStringLiteral("网络连接建立");
    case SnTraceKind::ConnectionRemove: return QStringLiteral("网络连接关闭");
    case SnTraceKind::Mark: return QStringLiteral("标记");
    }
    return QStringLiteral("未知");
}

QString snTraceKindKey(SnTraceKind kind)
{
    switch (kind) {
    case SnTraceKind::SessionStart: return QStringLiteral("session-start");
    case SnTraceKind::SessionStop: return QStringLiteral("session-stop");
    case SnTraceKind::ProcessStart: return QStringLiteral("process-start");
    case SnTraceKind::ProcessExit: return QStringLiteral("process-exit");
    case SnTraceKind::ThreadChange: return QStringLiteral("thread-change");
    case SnTraceKind::ModuleLoad: return QStringLiteral("module-load");
    case SnTraceKind::ModuleUnload: return QStringLiteral("module-unload");
    case SnTraceKind::ConnectionAdd: return QStringLiteral("connection-add");
    case SnTraceKind::ConnectionRemove: return QStringLiteral("connection-remove");
    case SnTraceKind::Mark: return QStringLiteral("mark");
    }
    return QStringLiteral("unknown");
}

namespace {

SnTraceKind kindFromKey(const QString& key)
{
    static const QHash<QString, SnTraceKind> map = {
        { QStringLiteral("session-start"), SnTraceKind::SessionStart },
        { QStringLiteral("session-stop"), SnTraceKind::SessionStop },
        { QStringLiteral("process-start"), SnTraceKind::ProcessStart },
        { QStringLiteral("process-exit"), SnTraceKind::ProcessExit },
        { QStringLiteral("thread-change"), SnTraceKind::ThreadChange },
        { QStringLiteral("module-load"), SnTraceKind::ModuleLoad },
        { QStringLiteral("module-unload"), SnTraceKind::ModuleUnload },
        { QStringLiteral("connection-add"), SnTraceKind::ConnectionAdd },
        { QStringLiteral("connection-remove"), SnTraceKind::ConnectionRemove },
        { QStringLiteral("mark"), SnTraceKind::Mark },
    };
    return map.value(key, SnTraceKind::Mark);
}

struct ProcInfo {
    quint32 ppid = 0;
    quint32 threads = 0;
    QString name;
};

QHash<quint32, ProcInfo> snapshotToolhelp()
{
    QHash<quint32, ProcInfo> items;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return items;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            ProcInfo info;
            info.ppid = entry.th32ParentProcessID;
            info.threads = entry.cntThreads;
            info.name = QString::fromWCharArray(entry.szExeFile);
            items.insert(entry.th32ProcessID, info);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return items;
}

QStringList moduleNamesOf(quint32 pid)
{
    QStringList names;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process)
        return names;

    HMODULE modules[256];
    DWORD needed = 0;
    if (K32EnumProcessModulesEx(process, modules, sizeof(modules), &needed, LIST_MODULES_ALL)) {
        wchar_t buffer[MAX_PATH] = {};
        const int count = int(needed / sizeof(HMODULE));
        for (int index = 0; index < count && index < 256; ++index) {
            const DWORD length = K32GetModuleBaseNameW(process, modules[index], buffer,
                                                       DWORD(sizeof(buffer) / sizeof(wchar_t)));
            if (length > 0)
                names << QString::fromWCharArray(buffer, int(length));
        }
    }
    CloseHandle(process);
    return names;
}

QStringList connectionKeys(quint32 pid, const QVector<TcpConnectionEntry>& connections)
{
    QStringList keys;
    for (const TcpConnectionEntry& entry : connections) {
        if (entry.pid != pid)
            continue;
        keys << QStringLiteral("%1 %2:%3 → %4:%5 %6")
                    .arg(entry.protocol)
                    .arg(entry.localAddress)
                    .arg(entry.localPort)
                    .arg(entry.remoteAddress)
                    .arg(entry.remotePort)
                    .arg(entry.state);
    }
    keys.sort();
    return keys;
}

} // namespace

// ============================================================ 录制器状态
struct SnTraceRecorder::State {
    SnTraceOptions options;
    std::atomic<bool> running{ false };
    std::atomic<bool> stopRequested{ false };
    std::thread worker;
    mutable std::mutex mutex;
    QVector<SnTraceEvent> events;
    QVector<SnTraceSample> samples;
    qint64 startedMs = 0;
    QString startedAtIso;
    int nextSeq = 0;
    quint32 rootPid = 0;          // 实际根（可能因 pid 易主换掉）
    QString rootName;
    // 上一轮的视图
    QHash<quint32, ProcInfo> lastProcesses;
    QSet<quint32> tracked;
    QHash<quint32, QStringList> lastModules;
    QHash<quint32, QStringList> lastConnections;
    quint64 lastCpuTicks = 0;
    qint64 lastCpuSampleMs = 0;
};

SnTraceRecorder::SnTraceRecorder()
    : m_state(new State)
{
}

SnTraceRecorder::~SnTraceRecorder()
{
    stop();
}

bool SnTraceRecorder::isRunning() const
{
    return m_state && m_state->running.load();
}

SnTraceOptions SnTraceRecorder::options() const
{
    return m_state ? m_state->options : SnTraceOptions();
}

qint64 SnTraceRecorder::elapsedMs() const
{
    if (!m_state || !m_state->running.load())
        return 0;
    return QDateTime::currentMSecsSinceEpoch() - m_state->startedMs;
}

bool SnTraceRecorder::start(const SnTraceOptions& options, QString* error)
{
    if (m_state->running.load()) {
        if (error)
            *error = QStringLiteral("已经在录制了。");
        return false;
    }
    if (options.rootPid == 0) {
        if (error)
            *error = QStringLiteral("请先选择要跟踪的进程（PID 不能为空）。");
        return false;
    }

    // 目标必须在
    const QHash<quint32, ProcInfo> snapshot = snapshotToolhelp();
    if (!snapshot.contains(options.rootPid)) {
        if (error)
            *error = QStringLiteral("PID %1 当前不存在，无法录制。").arg(options.rootPid);
        return false;
    }

    SnTraceOptions normalized = options;
    normalized.intervalMs = qBound(100, options.intervalMs, 5000);
    normalized.ringCapacity = qBound(200, options.ringCapacity, 20000);

    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        m_state->options = normalized;
        m_state->events.clear();
        m_state->samples.clear();
        m_state->startedMs = QDateTime::currentMSecsSinceEpoch();
        m_state->startedAtIso = QDateTime::currentDateTime().toString(Qt::ISODate);
        m_state->nextSeq = 0;
        m_state->rootPid = normalized.rootPid;
        m_state->rootName = snapshot.value(normalized.rootPid).name;
        m_state->lastProcesses = snapshot;
        m_state->tracked.clear();
        m_state->lastModules.clear();
        m_state->lastConnections.clear();
        m_state->lastCpuTicks = 0;
        m_state->lastCpuSampleMs = 0;

        SnTraceEvent event;
        event.ms = 0;
        event.pid = normalized.rootPid;
        event.kind = SnTraceKind::SessionStart;
        event.object = m_state->rootName;
        event.detail = QStringLiteral("采样间隔 %1 ms；%2")
                           .arg(normalized.intervalMs)
                           .arg(normalized.includeTree ? QStringLiteral("包含子进程") : QStringLiteral("仅该进程"));
        event.source = QStringLiteral("采样");
        m_state->events.push_back(event);
    }

    m_state->stopRequested.store(false);
    m_state->running.store(true);
    m_state->worker = std::thread([this]() { run(); });
    return true;
}

void SnTraceRecorder::stop()
{
    if (!m_state)
        return;
    if (!m_state->running.load() && !m_state->worker.joinable())
        return;

    m_state->stopRequested.store(true);
    if (m_state->worker.joinable())
        m_state->worker.join();
    m_state->running.store(false);
}

QVector<SnTraceEvent> SnTraceRecorder::events() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->events;
}

QVector<SnTraceSample> SnTraceRecorder::samples() const
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->samples;
}

bool SnTraceRecorder::save(const QString& path, QString* error) const
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("无法写入 %1：%2").arg(path, file.errorString());
        return false;
    }

    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("meta"));
    meta.insert(QStringLiteral("version"), kSnTraceVersion);
    meta.insert(QStringLiteral("startedAt"), m_state->startedAtIso);
    meta.insert(QStringLiteral("machine"), QSysInfo::machineHostName());
    meta.insert(QStringLiteral("rootPid"), qint32(m_state->rootPid));
    meta.insert(QStringLiteral("rootName"), m_state->rootName);
    meta.insert(QStringLiteral("includeTree"), m_state->options.includeTree);
    meta.insert(QStringLiteral("intervalMs"), m_state->options.intervalMs);
    meta.insert(QStringLiteral("durationMs"), qint64(elapsedMs()));

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << QJsonDocument(meta).toJson(QJsonDocument::Compact) << '\n';

    const QVector<SnTraceEvent> eventsCopy = events();
    for (const SnTraceEvent& event : eventsCopy) {
        QJsonObject object;
        object.insert(QStringLiteral("type"), QStringLiteral("event"));
        object.insert(QStringLiteral("ms"), qint64(event.ms));
        object.insert(QStringLiteral("pid"), qint32(event.pid));
        object.insert(QStringLiteral("tid"), qint32(event.tid));
        object.insert(QStringLiteral("kind"), snTraceKindKey(event.kind));
        object.insert(QStringLiteral("object"), event.object);
        object.insert(QStringLiteral("detail"), event.detail);
        object.insert(QStringLiteral("result"), qint64(event.result));
        object.insert(QStringLiteral("costMs"), event.costMs);
        object.insert(QStringLiteral("source"), event.source);
        out << QJsonDocument(object).toJson(QJsonDocument::Compact) << '\n';
    }

    const QVector<SnTraceSample> samplesCopy = samples();
    for (const SnTraceSample& sample : samplesCopy) {
        QJsonObject object;
        object.insert(QStringLiteral("type"), QStringLiteral("sample"));
        object.insert(QStringLiteral("ms"), qint64(sample.ms));
        object.insert(QStringLiteral("cpu"), sample.cpuPercent);
        object.insert(QStringLiteral("ws"), qint64(sample.workingSetBytes));
        object.insert(QStringLiteral("handles"), qint32(sample.handleCount));
        object.insert(QStringLiteral("threads"), qint32(sample.threadCount));
        out << QJsonDocument(object).toJson(QJsonDocument::Compact) << '\n';
    }

    file.close();
    return true;
}

// ============================================================ 采样循环
void SnTraceRecorder::run()
{
    using Clock = std::chrono::steady_clock;

    while (!m_state->stopRequested.load()) {
        const Clock::time_point tickStart = Clock::now();
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        const qint64 relativeMs = nowMs - m_state->startedMs;

        const QHash<quint32, ProcInfo> processes = snapshotToolhelp();

        // 目标是否还在；不在就记一条退出并结束
        QVector<QPair<quint32, QString>> appeared;
        QVector<QPair<quint32, QString>> disappeared;
        QSet<quint32> trackedNow;
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            if (!processes.contains(m_state->rootPid)) {
                SnTraceEvent event;
                event.ms = relativeMs;
                event.pid = m_state->rootPid;
                event.kind = SnTraceKind::ProcessExit;
                event.object = m_state->rootName;
                event.detail = QStringLiteral("根进程已退出，录制结束。");
                event.source = QStringLiteral("采样");
                m_state->events.push_back(event);
                break;
            }

            // 计算当前应跟踪的集合（根 + 后代）
            QHash<quint32, QVector<quint32>> children;
            for (auto it = processes.constBegin(); it != processes.constEnd(); ++it)
                children[it.value().ppid].push_back(it.key());

            QVector<quint32> stack;
            stack.push_back(m_state->rootPid);
            while (!stack.isEmpty()) {
                const quint32 pid = stack.takeLast();
                if (trackedNow.contains(pid))
                    continue;
                trackedNow.insert(pid);
                if (!m_state->options.includeTree)
                    continue;
                const auto found = children.constFind(pid);
                if (found != children.constEnd()) {
                    for (quint32 child : found.value())
                        stack.push_back(child);
                }
            }

            for (quint32 pid : trackedNow) {
                if (!m_state->tracked.contains(pid) && pid != m_state->rootPid) {
                    appeared.push_back({ pid, processes.value(pid).name });
                }
            }
            for (quint32 pid : m_state->tracked) {
                if (!trackedNow.contains(pid) && pid != m_state->rootPid)
                    disappeared.push_back({ pid, m_state->lastProcesses.value(pid).name });
            }

            for (const auto& item : appeared) {
                SnTraceEvent event;
                event.ms = relativeMs;
                event.pid = item.first;
                event.kind = SnTraceKind::ProcessStart;
                event.object = item.second;
                event.detail = QStringLiteral("父 PID %1").arg(processes.value(item.first).ppid);
                event.source = QStringLiteral("采样");
                m_state->events.push_back(event);
            }
            for (const auto& item : disappeared) {
                SnTraceEvent event;
                event.ms = relativeMs;
                event.pid = item.first;
                event.kind = SnTraceKind::ProcessExit;
                event.object = item.second;
                event.source = QStringLiteral("采样");
                m_state->events.push_back(event);
            }

            // 线程数变化
            for (quint32 pid : trackedNow) {
                const ProcInfo& info = processes.value(pid);
                const ProcInfo& previous = m_state->lastProcesses[pid];
                if (previous.threads != 0 && info.threads != previous.threads) {
                    SnTraceEvent event;
                    event.ms = relativeMs;
                    event.pid = pid;
                    event.kind = SnTraceKind::ThreadChange;
                    event.object = info.name;
                    event.detail = QStringLiteral("线程 %1 → %2").arg(previous.threads).arg(info.threads);
                    event.source = QStringLiteral("采样");
                    m_state->events.push_back(event);
                }
            }

            m_state->tracked = trackedNow;
            m_state->lastProcesses = processes;
        }

        // 模块 / 连接变化：只对可打开的进程做，低频事件
        QString netError;
        const QVector<TcpConnectionEntry> connections = queryTcpConnections(&netError);

        QVector<quint32> trackedCopy;
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            trackedCopy = QVector<quint32>(m_state->tracked.begin(), m_state->tracked.end());
            std::sort(trackedCopy.begin(), trackedCopy.end());
        }

        for (quint32 pid : trackedCopy) {
            const QStringList modules = moduleNamesOf(pid);
            const QStringList links = connectionKeys(pid, connections);

            std::lock_guard<std::mutex> lock(m_state->mutex);
            const QStringList previousModules = m_state->lastModules.value(pid);
            if (!previousModules.isEmpty() || !modules.isEmpty()) {
                for (const QString& name : modules) {
                    if (!previousModules.contains(name)) {
                        SnTraceEvent event;
                        event.ms = relativeMs;
                        event.pid = pid;
                        event.kind = SnTraceKind::ModuleLoad;
                        event.object = name;
                        event.source = QStringLiteral("采样");
                        m_state->events.push_back(event);
                    }
                }
                for (const QString& name : previousModules) {
                    if (!modules.contains(name)) {
                        SnTraceEvent event;
                        event.ms = relativeMs;
                        event.pid = pid;
                        event.kind = SnTraceKind::ModuleUnload;
                        event.object = name;
                        event.source = QStringLiteral("采样");
                        m_state->events.push_back(event);
                    }
                }
            }
            m_state->lastModules[pid] = modules;

            const QStringList previousLinks = m_state->lastConnections.value(pid);
            if (!previousLinks.isEmpty() || !links.isEmpty()) {
                for (const QString& link : links) {
                    if (!previousLinks.contains(link)) {
                        SnTraceEvent event;
                        event.ms = relativeMs;
                        event.pid = pid;
                        event.kind = SnTraceKind::ConnectionAdd;
                        event.object = link;
                        event.source = QStringLiteral("采样");
                        m_state->events.push_back(event);
                    }
                }
                for (const QString& link : previousLinks) {
                    if (!links.contains(link)) {
                        SnTraceEvent event;
                        event.ms = relativeMs;
                        event.pid = pid;
                        event.kind = SnTraceKind::ConnectionRemove;
                        event.object = link;
                        event.source = QStringLiteral("采样");
                        m_state->events.push_back(event);
                    }
                }
            }
            m_state->lastConnections[pid] = links;
        }

        // 采样曲线：CPU（根进程，按核数归一）+ 工作集 / 句柄 / 线程合计
        const HANDLE rootProcess =
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, m_state->rootPid);
        quint64 cpuTicks = 0;
        quint64 workingSet = 0;
        quint32 handles = 0;
        quint32 threads = 0;
        if (rootProcess) {
            FILETIME created{}, exited{}, kernel{}, user{};
            if (GetProcessTimes(rootProcess, &created, &exited, &kernel, &user)) {
                ULARGE_INTEGER k{}, u{};
                k.LowPart = kernel.dwLowDateTime;
                k.HighPart = kernel.dwHighDateTime;
                u.LowPart = user.dwLowDateTime;
                u.HighPart = user.dwHighDateTime;
                cpuTicks = k.QuadPart + u.QuadPart;
            }
        }
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            for (quint32 pid : m_state->tracked) {
                const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                if (!process)
                    continue;
                PROCESS_MEMORY_COUNTERS_EX memory{};
                if (K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                            sizeof(memory)))
                    workingSet += memory.WorkingSetSize;
                DWORD count = 0;
                if (GetProcessHandleCount(process, &count))
                    handles += count;
                threads += m_state->lastProcesses.value(pid).threads;
                CloseHandle(process);
            }
        }
        if (rootProcess)
            CloseHandle(rootProcess);

        double cpuPercent = 0.0;
        qint64 deltaMs = 0;
        {
            std::lock_guard<std::mutex> lock(m_state->mutex);
            if (m_state->lastCpuSampleMs != 0 && cpuTicks >= m_state->lastCpuTicks) {
                const double deltaTicks = double(cpuTicks - m_state->lastCpuTicks);
                deltaMs = nowMs - m_state->lastCpuSampleMs;
                if (deltaMs > 0) {
                    // FILETIME 单位 100ns；占满一个逻辑核的 1 个单位 = deltaMs * 10
                    const double cores = double(qMax(1u, std::thread::hardware_concurrency()));
                    cpuPercent = deltaTicks / (double(deltaMs) * 10000.0) / cores * 100.0;
                    cpuPercent = qBound(0.0, cpuPercent, 100.0 * cores);
                }
            }
            m_state->lastCpuTicks = cpuTicks;
            m_state->lastCpuSampleMs = nowMs;

            SnTraceSample sample;
            sample.ms = relativeMs;
            sample.cpuPercent = cpuPercent;
            sample.workingSetBytes = workingSet;
            sample.handleCount = handles;
            sample.threadCount = threads;
            m_state->samples.push_back(sample);

            // 环形缓冲：超容量就丢掉最老的
            while (m_state->events.size() > m_state->options.ringCapacity)
                m_state->events.removeFirst();
            while (m_state->samples.size() > m_state->options.ringCapacity)
                m_state->samples.removeFirst();
        }

        const qint64 elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - tickStart).count();
        const qint64 sleepMs = qMax<qint64>(10, m_state->options.intervalMs - elapsed);
        for (qint64 slept = 0; slept < sleepMs; slept += 50) {
            if (m_state->stopRequested.load())
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<qint64>(50, sleepMs - slept)));
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        SnTraceEvent event;
        event.ms = QDateTime::currentMSecsSinceEpoch() - m_state->startedMs;
        event.pid = m_state->rootPid;
        event.kind = SnTraceKind::SessionStop;
        event.object = m_state->rootName;
        event.detail = QStringLiteral("共 %1 条事件 / %2 个采样点")
                           .arg(m_state->events.size())
                           .arg(m_state->samples.size());
        event.source = QStringLiteral("采样");
        m_state->events.push_back(event);
    }
    m_state->running.store(false);
}

// ============================================================ 离线回放
SnTraceDocument loadSnTrace(const QString& path, QString* error)
{
    SnTraceDocument document;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        document.error = QStringLiteral("无法打开 %1：%2").arg(path, file.errorString());
        if (error)
            *error = document.error;
        return document;
    }

    bool metaSeen = false;
    qint64 lastMs = 0;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonObject object = QJsonDocument::fromJson(line).object();
        if (object.isEmpty())
            continue;

        const QString type = object.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("meta")) {
            metaSeen = true;
            document.version = object.value(QStringLiteral("version")).toInt();
            document.startedAtIso = object.value(QStringLiteral("startedAt")).toString();
            document.machine = object.value(QStringLiteral("machine")).toString();
            document.options.rootPid = quint32(object.value(QStringLiteral("rootPid")).toInt());
            document.options.includeTree = object.value(QStringLiteral("includeTree")).toBool(true);
            document.options.intervalMs = object.value(QStringLiteral("intervalMs")).toInt(500);
            document.durationMs = qint64(object.value(QStringLiteral("durationMs")).toDouble());
        } else if (type == QStringLiteral("event")) {
            SnTraceEvent event;
            event.ms = qint64(object.value(QStringLiteral("ms")).toDouble());
            event.pid = quint32(object.value(QStringLiteral("pid")).toInt());
            event.tid = quint32(object.value(QStringLiteral("tid")).toInt());
            event.kind = kindFromKey(object.value(QStringLiteral("kind")).toString());
            event.object = object.value(QStringLiteral("object")).toString();
            event.detail = object.value(QStringLiteral("detail")).toString();
            event.result = long(object.value(QStringLiteral("result")).toDouble());
            event.costMs = object.value(QStringLiteral("costMs")).toInt();
            event.source = object.value(QStringLiteral("source")).toString();
            lastMs = qMax(lastMs, event.ms);
            document.events.push_back(event);
        } else if (type == QStringLiteral("sample")) {
            SnTraceSample sample;
            sample.ms = qint64(object.value(QStringLiteral("ms")).toDouble());
            sample.cpuPercent = object.value(QStringLiteral("cpu")).toDouble();
            sample.workingSetBytes = quint64(object.value(QStringLiteral("ws")).toDouble());
            sample.handleCount = quint32(object.value(QStringLiteral("handles")).toInt());
            sample.threadCount = quint32(object.value(QStringLiteral("threads")).toInt());
            lastMs = qMax(lastMs, sample.ms);
            document.samples.push_back(sample);
        }
    }

    if (!metaSeen) {
        document.error = QStringLiteral("%1 不是 SnTrace 文件（缺少首行 meta）。").arg(path);
        if (error)
            *error = document.error;
        return document;
    }
    if (document.version != kSnTraceVersion) {
        document.error = QStringLiteral("SnTrace 版本 %1 与当前 %2 不一致，只做只读回放。")
                             .arg(document.version)
                             .arg(kSnTraceVersion);
    }
    if (document.durationMs <= 0)
        document.durationMs = lastMs;
    document.ok = true;
    if (error)
        *error = document.error;   // 版本不一致时给提示，但数据仍然可用
    return document;
}

} // namespace Sn
