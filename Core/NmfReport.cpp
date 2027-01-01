#include "Core/NmfReport.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QStandardPaths>
#include <QStringConverter>
#include <QSysInfo>
#include <QTextStream>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "Core/Snapshot.h"

namespace Sn {

namespace {

QString quoteArgument(const QString& value)
{
    QString quoted = value;
    quoted.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QStringLiteral("\"%1\"").arg(quoted);
}

int threadCountOf(quint32 pid)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    int count = 0;
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID == pid)
                ++count;
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return count;
}

QHash<QString, QString> readReportFile(const QString& path)
{
    QHash<QString, QString> values;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return values;
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    while (!stream.atEnd()) {
        const QString line = stream.readLine().trimmed();
        const int split = line.indexOf(QLatin1Char('='));
        if (split <= 0)
            continue;
        values.insert(line.left(split).trimmed(), line.mid(split + 1).trimmed());
    }
    return values;
}

quint64 parseHex(const QString& text)
{
    bool ok = false;
    const quint64 value = text.toULongLong(&ok, 16);
    return ok ? value : 0;
}

QString escapeHtml(const QString& text)
{
    QString out = text;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    out.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    return out;
}

QString escapeJson(const QString& text)
{
    QString out = text;
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    out.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    out.replace(QLatin1Char('\r'), QString());
    out.replace(QLatin1Char('\t'), QStringLiteral("\\t"));
    return out;
}

QString exceptionName(quint32 code)
{
    switch (code) {
    case 0xC0000005: return QStringLiteral("访问冲突（0xC0000005）");
    case 0xC000001D: return QStringLiteral("非法指令（0xC000001D）");
    case 0xC00000FD: return QStringLiteral("栈溢出（0xC00000FD）");
    case 0xC0000094: return QStringLiteral("整数除零（0xC0000094）");
    case 0xC0000374: return QStringLiteral("堆损坏（0xC0000374）");
    case 0xC0000409: return QStringLiteral("快速失败 / 栈缓冲检查（0xC0000409）");
    default: return QStringLiteral("异常码 0x%1").arg(code, 8, 16, QLatin1Char('0')).toUpper();
    }
}

} // namespace

QVector<FaultKind> allFaultKinds()
{
    return { FaultKind::NullPointer, FaultKind::IllegalInstruction, FaultKind::HeapOverflow,
             FaultKind::StackOverflow, FaultKind::MemoryLeak, FaultKind::HandleLeak,
             FaultKind::ThreadLeak, FaultKind::DeadlockWait, FaultKind::DivideByZero };
}

QString faultKindText(FaultKind kind)
{
    switch (kind) {
    case FaultKind::NullPointer: return QStringLiteral("空指针解引用");
    case FaultKind::IllegalInstruction: return QStringLiteral("非法指令");
    case FaultKind::HeapOverflow: return QStringLiteral("堆溢出");
    case FaultKind::StackOverflow: return QStringLiteral("栈溢出");
    case FaultKind::MemoryLeak: return QStringLiteral("内存泄漏（128 MB 上限）");
    case FaultKind::HandleLeak: return QStringLiteral("句柄泄漏（4000 个上限）");
    case FaultKind::ThreadLeak: return QStringLiteral("线程泄漏（200 个上限）");
    case FaultKind::DeadlockWait: return QStringLiteral("死锁等待");
    case FaultKind::DivideByZero: return QStringLiteral("除零");
    }
    return QStringLiteral("未知故障");
}

QString faultKindKey(FaultKind kind)
{
    switch (kind) {
    case FaultKind::NullPointer: return QStringLiteral("null-pointer");
    case FaultKind::IllegalInstruction: return QStringLiteral("illegal-instruction");
    case FaultKind::HeapOverflow: return QStringLiteral("heap-overflow");
    case FaultKind::StackOverflow: return QStringLiteral("stack-overflow");
    case FaultKind::MemoryLeak: return QStringLiteral("memory-leak");
    case FaultKind::HandleLeak: return QStringLiteral("handle-leak");
    case FaultKind::ThreadLeak: return QStringLiteral("thread-leak");
    case FaultKind::DeadlockWait: return QStringLiteral("deadlock-wait");
    case FaultKind::DivideByZero: return QStringLiteral("divide-by-zero");
    }
    return QStringLiteral("null-pointer");
}

QString faultKindExpectation(FaultKind kind)
{
    switch (kind) {
    case FaultKind::NullPointer:
        return QStringLiteral("子进程立刻访问冲突退出（0xC0000005），宿主不受影响");
    case FaultKind::IllegalInstruction:
        return QStringLiteral("子进程执行越权指令（0xC000001D）退出");
    case FaultKind::HeapOverflow:
        return QStringLiteral("越界写私有堆，踩到未提交页后崩溃");
    case FaultKind::StackOverflow:
        return QStringLiteral("无限递归耗尽栈（0xC00000FD）");
    case FaultKind::MemoryLeak:
        return QStringLiteral("吃满 128 MB 工作集后正常退出，峰值内存留在报告里");
    case FaultKind::HandleLeak:
        return QStringLiteral("泄漏 4000 个事件句柄后正常退出，峰值句柄数留在报告里");
    case FaultKind::ThreadLeak:
        return QStringLiteral("泄漏 200 个睡眠线程后正常退出，峰值线程数留在报告里");
    case FaultKind::DeadlockWait:
        return QStringLiteral("两个临界区反序获取，卡死后由宿主超时终止");
    case FaultKind::DivideByZero:
        return QStringLiteral("整数除零（0xC0000094）退出");
    }
    return QString();
}

QString defaultNmfDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return (base.isEmpty() ? QStringLiteral(".") : base) + QStringLiteral("/fault-lab");
}

QString faultChildExecutablePath()
{
    const QString dir = QCoreApplication::applicationDirPath();
    const QString candidate = dir + QStringLiteral("/SnFaultChild.exe");
    if (QFileInfo::exists(candidate))
        return candidate;
    // 构建目录布局差异兜底：SnSmoke 在 build\Release，主程序/故障子进程在 build\bin\Release
    const QDir base(dir);
    const QStringList relatives = {
        QStringLiteral("../SnFaultChild.exe"),
        QStringLiteral("../bin/Release/SnFaultChild.exe"),
        QStringLiteral("bin/Release/SnFaultChild.exe"),
        QStringLiteral("../../bin/Release/SnFaultChild.exe"),
    };
    for (const QString& relative : relatives) {
        const QString path = QDir::cleanPath(base.filePath(relative));
        if (QFileInfo::exists(path))
            return path;
    }
    return candidate;
}

bool faultChildAvailable()
{
    return QFileInfo::exists(faultChildExecutablePath());
}

NmfRunResult runFaultIsolated(const NmfOptions& options, const std::atomic_bool* cancel)
{
    NmfRunResult result;
    result.kind = options.kind;
    result.childPath = faultChildExecutablePath();

    if (!QFileInfo::exists(result.childPath)) {
        result.error = QStringLiteral("故障子进程缺失：%1（需要构建目标 SnFaultChild）").arg(result.childPath);
        result.message = result.error;
        return result;
    }

    const QString workRoot = options.workRoot.isEmpty() ? defaultNmfDirectory() : options.workRoot;
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    const QString runDir = workRoot + QStringLiteral("/run-") + stamp + QLatin1Char('-')
                           + faultKindKey(options.kind);
    if (!QDir().mkpath(runDir)) {
        result.error = QStringLiteral("无法创建隔离任务目录：%1").arg(runDir);
        result.message = result.error;
        return result;
    }
    result.runDirectory = runDir;

    const QString reportPath = runDir + QStringLiteral("/fault-child.txt");
    const QString dumpPath = options.captureDump ? runDir + QStringLiteral("/fault-child.dmp") : QString();

    QFile::remove(reportPath);
    if (!dumpPath.isEmpty())
        QFile::remove(dumpPath);

    QString commandLine = quoteArgument(result.childPath) + QLatin1Char(' ')
                          + quoteArgument(faultKindKey(options.kind)) + QLatin1Char(' ')
                          + quoteArgument(QDir::toNativeSeparators(reportPath));
    if (!dumpPath.isEmpty())
        commandLine += QLatin1Char(' ') + quoteArgument(QDir::toNativeSeparators(dumpPath));

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::wstring mutableCommand = commandLine.toStdWString();
    std::wstring workingDirectory = QDir::toNativeSeparators(runDir).toStdWString();

    const BOOL created = CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE,
                                        CREATE_NO_WINDOW, nullptr, workingDirectory.c_str(), &startup,
                                        &process);
    if (!created) {
        result.error = QStringLiteral("无法启动故障子进程（Win32 错误 %1）").arg(GetLastError());
        result.message = result.error;
        return result;
    }

    CloseHandle(process.hThread);
    result.pid = process.dwProcessId;

    QElapsedTimer timer;
    timer.start();
    quint32 peakHandles = 0;
    quint32 peakThreads = 0;
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);

    while (true) {
        const DWORD wait = WaitForSingleObject(process.hProcess, 100);
        if (wait == WAIT_OBJECT_0)
            break;

        if (cancel != nullptr && cancel->load()) {
            TerminateProcess(process.hProcess, 0xC000013A);
            WaitForSingleObject(process.hProcess, 2000);
            result.timedOut = true;
            result.message = QStringLiteral("已取消（用户中止）");
            result.evidence << QStringLiteral("用户在 %1 ms 时取消").arg(timer.elapsed());
            break;
        }

        if (timer.elapsed() > options.timeoutMs) {
            TerminateProcess(process.hProcess, 0xC000013A);
            WaitForSingleObject(process.hProcess, 2000);
            result.timedOut = true;
            result.evidence << QStringLiteral("超过 %1 ms 仍未结束，按卡死处理并终止子进程")
                                   .arg(options.timeoutMs);
            break;
        }

        DWORD handles = 0;
        if (GetProcessHandleCount(process.hProcess, &handles))
            peakHandles = qMax(peakHandles, handles);
        peakThreads = qMax(peakThreads, quint32(threadCountOf(process.dwProcessId)));
        if (GetProcessMemoryInfo(process.hProcess, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                 sizeof(memory))) {
            result.peakWorkingSetBytes = qMax<quint64>(result.peakWorkingSetBytes, memory.PeakWorkingSetSize);
        }
    }

    result.durationMs = timer.elapsed();
    result.peakHandleCount = peakHandles;
    result.peakThreadCount = peakThreads;

    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    result.exitCode = exitCode;
    result.crashed = exitCode >= 0xC0000000u && exitCode != 0xC000013Au && exitCode != STILL_ACTIVE;
    if (!result.timedOut)
        result.timedOut = exitCode == 0xC000013Au;

    FILETIME createdAt{}, exitedAt{}, kernelTime{}, userTime{};
    if (GetProcessTimes(process.hProcess, &createdAt, &exitedAt, &kernelTime, &userTime)) {
        const quint64 kernel100ns = (quint64(kernelTime.dwHighDateTime) << 32) | kernelTime.dwLowDateTime;
        const quint64 user100ns = (quint64(userTime.dwHighDateTime) << 32) | userTime.dwLowDateTime;
        result.cpuSeconds = double(kernel100ns + user100ns) / 1.0e7;
    }
    CloseHandle(process.hProcess);

    // 子进程自报的异常码 / 地址 / 模块偏移
    const QHash<QString, QString> reported = readReportFile(reportPath);
    if (reported.contains(QStringLiteral("exception")))
        result.exceptionCode = quint32(parseHex(reported.value(QStringLiteral("exception"))));
    if (result.exceptionCode == 0 && result.crashed)
        result.exceptionCode = exitCode;
    result.exceptionAddress = parseHex(reported.value(QStringLiteral("address")));
    result.exceptionModule = reported.value(QStringLiteral("module"));
    result.exceptionModuleBase = parseHex(reported.value(QStringLiteral("module_base")));
    result.exceptionModuleOffset = parseHex(reported.value(QStringLiteral("module_offset")));
    result.dumpPath = reported.value(QStringLiteral("dump"));
    if (result.dumpPath.isEmpty() && QFileInfo::exists(dumpPath) && QFileInfo(dumpPath).size() > 0)
        result.dumpPath = dumpPath;

    result.evidence << QStringLiteral("隔离目录：%1").arg(runDir);
    result.evidence << QStringLiteral("子进程 PID %1，退出码 0x%2，耗时 %3 ms")
                           .arg(result.pid)
                           .arg(result.exitCode, 8, 16, QLatin1Char('0'))
                           .arg(result.durationMs);
    result.evidence << QStringLiteral("峰值工作集 %1 MB，峰值句柄 %2，峰值线程 %3，CPU %4 s")
                           .arg(result.peakWorkingSetBytes / (1024.0 * 1024.0), 0, 'f', 1)
                           .arg(result.peakHandleCount)
                           .arg(result.peakThreadCount)
                           .arg(result.cpuSeconds, 0, 'f', 2);
    if (result.crashed)
        result.evidence << QStringLiteral("崩溃：%1，地址 0x%2，模块 %3 + 0x%4")
                               .arg(exceptionName(result.exceptionCode))
                               .arg(result.exceptionAddress, 0, 16)
                               .arg(result.exceptionModule.isEmpty() ? QStringLiteral("(未知)")
                                                                    : QFileInfo(result.exceptionModule).fileName())
                               .arg(result.exceptionModuleOffset, 0, 16);
    if (!result.dumpPath.isEmpty())
        result.evidence << QStringLiteral("转储文件：%1").arg(result.dumpPath);
    if (QFileInfo::exists(reportPath))
        result.evidence << QStringLiteral("子进程自报清单：%1").arg(reportPath);

    if (result.timedOut) {
        result.message = QStringLiteral("按预期卡死：%1 ms 内未结束，已由宿主终止").arg(result.durationMs);
    } else if (result.crashed) {
        result.message = QStringLiteral("按预期崩溃：%1%2")
                             .arg(exceptionName(result.exceptionCode),
                                  result.exceptionModule.isEmpty()
                                      ? QString()
                                      : QStringLiteral(" @ %1+0x%2")
                                            .arg(QFileInfo(result.exceptionModule).fileName())
                                            .arg(result.exceptionModuleOffset, 0, 16));
    } else {
        result.message = QStringLiteral("按预期正常退出（故障表现为资源泄漏，峰值已记录）");
    }

    result.ok = true;
    return result;
}

int NmfReport::crashedCount() const
{
    int count = 0;
    for (const NmfRunResult& run : runs)
        count += run.crashed ? 1 : 0;
    return count;
}

int NmfReport::leakedCount() const
{
    int count = 0;
    for (const NmfRunResult& run : runs)
        count += (!run.crashed && !run.timedOut && run.ok) ? 1 : 0;
    return count;
}

int NmfReport::timeoutCount() const
{
    int count = 0;
    for (const NmfRunResult& run : runs)
        count += run.timedOut ? 1 : 0;
    return count;
}

QString nmfReportToText(const NmfReport& report)
{
    QString text;
    QTextStream out(&text);
    out << "Not my fault 报告（SudoNative 故障实验室）\n";
    out << "生成时间：" << report.generatedAtIso << "\n";
    out << "机器：" << report.machine << (report.elevated ? "（管理员）" : "（普通权限）") << "\n";
    out << "隔离根目录：" << report.workRoot << "\n";
    out << "结论：故意注入的故障，不代表 SudoNative 自身崩溃；每种故障都在独立子进程中发生。\n";
    out << QStringLiteral("统计：崩溃 %1 · 泄漏/正常退出 %2 · 超时 %3\n\n")
               .arg(report.crashedCount()).arg(report.leakedCount()).arg(report.timeoutCount());

    for (const NmfRunResult& run : report.runs) {
        out << "[" << faultKindText(run.kind) << "]\n";
        out << "  结论：" << (run.ok ? run.message : run.error) << "\n";
        out << QStringLiteral("  退出码：0x%1\n")
                   .arg(run.exitCode, 8, 16, QLatin1Char('0')).toUpper();
        out << QStringLiteral("  异常码：0x%1 %2\n")
                   .arg(run.exceptionCode, 8, 16, QLatin1Char('0'))
                   .arg(run.crashed ? exceptionName(run.exceptionCode) : QStringLiteral("（无）"));
        out << "  证据：\n";
        for (const QString& line : run.evidence)
            out << "    - " << line << "\n";
        out << "\n";
    }
    return text;
}

QString nmfReportToHtml(const NmfReport& report, bool redact)
{
    auto mask = [redact](const QString& text) {
        if (!redact)
            return text;
        return maskPath(text);
    };

    QString html;
    QTextStream out(&html);
    out << "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        << "<title>Not my fault 报告</title><style>"
        << "body{font-family:'Segoe UI','Microsoft YaHei',sans-serif;background:#f6f8fb;color:#1f2937;"
           "margin:0;padding:24px}h1{font-size:20px;margin:0 0 6px}"
        << ".meta{color:#4b5563;font-size:13px;margin-bottom:16px}"
        << "table{border-collapse:collapse;width:100%;background:#fff;font-size:13px}"
        << "th,td{border:1px solid #e5e7eb;padding:6px 8px;text-align:left;vertical-align:top}"
        << "th{background:#eef2ff;color:#1e3a8a}"
        << ".crash{color:#b91c1c;font-weight:600}.leak{color:#0369a1;font-weight:600}"
        << ".timeout{color:#b45309;font-weight:600}"
        << ".note{margin:14px 0;padding:10px 12px;background:#fff7ed;border-left:3px solid #f59e0b;"
           "font-size:13px}</style></head><body>"
        << "<h1>Not my fault 报告</h1>";
    out << QStringLiteral("<div class=\"meta\">生成时间 %1 · 机器 %2 · 管理员 %3</div>")
               .arg(escapeHtml(report.generatedAtIso), escapeHtml(report.machine),
                    report.elevated ? QStringLiteral("是") : QStringLiteral("否"));
    out << "<div class=\"note\">这些故障是<strong>故意注入</strong>的，不代表 SudoNative 自身崩溃。"
           "每种故障都在独立子进程与独立任务目录中执行，宿主只观测与记录，不注入任何其它进程。</div>";
    out << QStringLiteral("<div class=\"meta\">崩溃 %1 · 泄漏/正常退出 %2 · 超时 %3</div>")
               .arg(report.crashedCount()).arg(report.leakedCount()).arg(report.timeoutCount());

    out << "<table><tr><th>故障</th><th>结论</th><th>退出码</th><th>异常码</th><th>模块 + 偏移</th>"
           "<th>峰值工作集</th><th>峰值句柄 / 线程</th><th>转储</th></tr>";
    for (const NmfRunResult& run : report.runs) {
        const QString cssClass = run.crashed ? QStringLiteral("crash")
                                             : (run.timedOut ? QStringLiteral("timeout")
                                                             : QStringLiteral("leak"));
        out << QStringLiteral("<tr><td>%1</td><td class=\"%2\">%3</td><td>0x%4</td><td>%5</td>"
                              "<td>%6</td><td>%7 MB</td><td>%8 / %9</td><td>%10</td></tr>")
                   .arg(escapeHtml(faultKindText(run.kind)), cssClass,
                        escapeHtml(run.ok ? run.message : run.error))
                   .arg(run.exitCode, 8, 16, QLatin1Char('0'))
                   .arg(escapeHtml(run.crashed ? exceptionName(run.exceptionCode) : QStringLiteral("—")))
                   .arg(escapeHtml(run.exceptionModule.isEmpty()
                                       ? QStringLiteral("—")
                                       : QStringLiteral("%1 + 0x%2")
                                             .arg(QFileInfo(run.exceptionModule).fileName())
                                             .arg(run.exceptionModuleOffset, 0, 16)))
                   .arg(run.peakWorkingSetBytes / (1024.0 * 1024.0), 0, 'f', 1)
                   .arg(run.peakHandleCount).arg(run.peakThreadCount)
                   .arg(escapeHtml(run.dumpPath.isEmpty() ? QStringLiteral("—") : mask(run.dumpPath)));
    }
    out << "</table>";

    out << "<h2 style=\"font-size:15px;margin:18px 0 8px\">证据明细</h2><table>"
           "<tr><th>故障</th><th>证据（逐条）</th></tr>";
    for (const NmfRunResult& run : report.runs) {
        QStringList lines;
        for (const QString& line : run.evidence)
            lines << QStringLiteral("• ") + escapeHtml(mask(line));
        out << QStringLiteral("<tr><td>%1</td><td>%2</td></tr>")
                   .arg(escapeHtml(faultKindText(run.kind)), lines.join(QStringLiteral("<br>")));
    }
    out << "</table></body></html>";
    return html;
}

QString nmfReportToJson(const NmfReport& report, bool redact)
{
    auto mask = [redact](const QString& text) { return redact ? maskPath(text) : text; };

    QStringList runs;
    for (const NmfRunResult& run : report.runs) {
        runs << QStringLiteral(
                    "{\"kind\":\"%1\",\"ok\":%2,\"crashed\":%3,\"timedOut\":%4,\"exitCode\":\"0x%5\","
                    "\"exceptionCode\":\"0x%6\",\"exceptionAddress\":\"0x%7\",\"module\":\"%8\","
                    "\"moduleOffset\":\"0x%9\",\"dump\":\"%10\",\"peakWorkingSetBytes\":%11,"
                    "\"peakHandleCount\":%12,\"peakThreadCount\":%13,\"cpuSeconds\":%14,"
                    "\"durationMs\":%15,\"message\":\"%16\"}")
                 .arg(faultKindKey(run.kind))
                 .arg(run.ok ? QStringLiteral("true") : QStringLiteral("false"))
                 .arg(run.crashed ? QStringLiteral("true") : QStringLiteral("false"))
                 .arg(run.timedOut ? QStringLiteral("true") : QStringLiteral("false"))
                 .arg(run.exitCode, 8, 16, QLatin1Char('0'))
                 .arg(run.exceptionCode, 8, 16, QLatin1Char('0'))
                 .arg(run.exceptionAddress, 0, 16)
                 .arg(escapeJson(mask(run.exceptionModule)))
                 .arg(run.exceptionModuleOffset, 0, 16)
                 .arg(escapeJson(mask(run.dumpPath)))
                 .arg(run.peakWorkingSetBytes)
                 .arg(run.peakHandleCount)
                 .arg(run.peakThreadCount)
                 .arg(run.cpuSeconds, 0, 'f', 3)
                 .arg(run.durationMs)
                 .arg(escapeJson(run.ok ? run.message : run.error));
    }

    return QStringLiteral("{\"report\":\"not-my-fault\",\"version\":1,\"generatedAt\":\"%1\","
                          "\"machine\":\"%2\",\"elevated\":%3,\"redacted\":%4,\"workRoot\":\"%5\","
                          "\"crashed\":%6,\"leaked\":%7,\"timedOut\":%8,\"runs\":[%9]}")
        .arg(escapeJson(report.generatedAtIso), escapeJson(report.machine),
             report.elevated ? QStringLiteral("true") : QStringLiteral("false"),
             redact ? QStringLiteral("true") : QStringLiteral("false"),
             escapeJson(mask(report.workRoot)))
        .arg(report.crashedCount())
        .arg(report.leakedCount())
        .arg(report.timeoutCount())
        .arg(runs.join(QStringLiteral(",")));
}

bool saveNmfReport(const NmfReport& report, const QString& path, bool redact, QString* error)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    QString content;
    if (suffix == QStringLiteral("html") || suffix == QStringLiteral("htm"))
        content = nmfReportToHtml(report, redact);
    else if (suffix == QStringLiteral("json"))
        content = nmfReportToJson(report, redact);
    else
        content = nmfReportToText(report);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error != nullptr)
            *error = QStringLiteral("无法写入报告：%1").arg(path);
        return false;
    }
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    stream << content;
    file.close();
    return true;
}

} // namespace Sn
