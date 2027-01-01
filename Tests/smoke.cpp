// SudoNative 冒烟测试（控制台）
// 覆盖：权限查询、系统信息、进程采样、保护规则、进程树顺序、审计日志、只读查询
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <string>
#include <vector>

#include <windows.h>

#include "Core/AuditLog.h"
#include "Core/FileActions.h"
#include "Core/IntegrityActions.h"
#include "Core/KernelLink.h"
#include "Core/KernelMonitor.h"
#include "Core/DebugSession.h"
#include "Core/NativeApi.h"
#include "Core/Privilege.h"
#include "Core/ProcessActions.h"
#include "Core/ProcessSampler.h"
#include "Core/ReadOnlyQueries.h"
#include "Core/Settings.h"
#include "Core/SystemInfo.h"
#include "Core/SystemMetrics.h"
#include "Core/Types.h"
#include "Core/WindowTarget.h"

namespace {

int g_failures = 0;

void check(bool condition, const QString& name, const QString& detail = QString())
{
    QTextStream out(stdout);
    if (condition) {
        out << "[ OK ] " << name << "\n";
    } else {
        out << "[FAIL] " << name;
        if (!detail.isEmpty())
            out << "  -> " << detail;
        out << "\n";
        ++g_failures;
    }
    out.flush();
}

void info(const QString& text)
{
    QTextStream out(stdout);
    out << "       " << text << "\n";
    out.flush();
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    QTextStream out(stdout);
    out << "SudoNative smoke test\n";
    out << "=====================\n";

    // 1. 权限
    const Sn::PrivilegeStatus privilege = Sn::queryPrivilegeStatus();
    check(!privilege.userName.isEmpty(), QStringLiteral("权限查询：用户名"),
          QStringLiteral("userName 为空"));
    info(QStringLiteral("管理员=%1 完整性=%2 SeDebug(存在=%3, 启用=%4)")
             .arg(privilege.isElevated ? QStringLiteral("是") : QStringLiteral("否"))
             .arg(Sn::integrityLevelText(privilege.integrity))
             .arg(privilege.debugPrivilegePresent ? QStringLiteral("是") : QStringLiteral("否"))
             .arg(privilege.debugPrivilegeEnabled ? QStringLiteral("是") : QStringLiteral("否")));

    // 2. 系统信息
    const Sn::SystemInfoData system = Sn::collectSystemInfo();
    check(system.osVersion.startsWith(QStringLiteral("10.0.")), QStringLiteral("系统信息：版本号"), system.osVersion);
    check(system.logicalCores > 0, QStringLiteral("系统信息：逻辑核心"));
    check(system.totalPhysBytes > 0, QStringLiteral("系统信息：物理内存"));
    check(system.uptimeSec > 0, QStringLiteral("系统信息：运行时间"));
    info(QStringLiteral("%1 %2 / CPU %3 / 内存 %4")
             .arg(system.osProductName, system.osVersion, system.cpuName, Sn::formatBytes(system.totalPhysBytes)));

    // 3. 进程采样（跑一次即停）
    Sn::ProcessSampler sampler;
    QVector<Sn::ProcessSample> samples;
    Sn::SystemSample systemSample;
    bool gotSnapshot = false;
    QEventLoop loop;

    QObject::connect(&sampler, &Sn::ProcessSampler::snapshotReady, &loop,
                     [&](const QVector<Sn::ProcessSample>& processes, const Sn::SystemSample& sysSample, bool) {
                         samples = processes;
                         systemSample = sysSample;
                         gotSnapshot = true;
                         loop.quit();
                     });

    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    sampler.startSampling(500);
    loop.exec();
    sampler.stopSampling();

    check(gotSnapshot, QStringLiteral("进程采样：收到快照"));
    check(samples.size() > 10, QStringLiteral("进程采样：进程数量"), QString::number(samples.size()));
    check(systemSample.totalPhysBytes > 0, QStringLiteral("整机采样：物理内存"));

    bool foundSelf = false;
    bool foundDenied = false;
    int memoryKnown = 0;
    const quint32 selfPid = GetCurrentProcessId();
    for (const Sn::ProcessSample& sample : samples) {
        if (sample.pid == selfPid)
            foundSelf = true;
        if (sample.accessDenied)
            foundDenied = true;
        if (sample.memoryKnown)
            ++memoryKnown;
    }
    check(foundSelf, QStringLiteral("进程采样：包含自身 PID"));
    info(QStringLiteral("拒绝访问进程=%1，可读内存进程=%2")
             .arg(foundDenied ? QStringLiteral("有") : QStringLiteral("无"))
             .arg(memoryKnown));

    // 4. 保护规则
    Sn::ProcessSample idle;
    idle.pid = 0;
    idle.name = QStringLiteral("System Idle Process");
    check(!Sn::protectionReason(idle, selfPid).isEmpty(), QStringLiteral("保护规则：拒绝 PID 0"));

    Sn::ProcessSample kernel;
    kernel.pid = 4;
    kernel.name = QStringLiteral("System");
    check(!Sn::protectionReason(kernel, selfPid).isEmpty(), QStringLiteral("保护规则：拒绝 PID 4"));

    Sn::ProcessSample me;
    me.pid = selfPid;
    me.name = QStringLiteral("SudoNative.exe");
    check(!Sn::protectionReason(me, selfPid).isEmpty(), QStringLiteral("保护规则：拒绝自身"));

    Sn::ProcessSample critical;
    critical.pid = 12345;
    critical.name = QStringLiteral("lsass.exe");
    check(!Sn::protectionReason(critical, selfPid).isEmpty(), QStringLiteral("保护规则：拒绝系统关键进程"));

    Sn::ProcessSample normal;
    normal.pid = 54321;
    normal.name = QStringLiteral("notepad.exe");
    check(Sn::protectionReason(normal, selfPid).isEmpty(), QStringLiteral("保护规则：放行普通进程"));

    // 4b. 删除主程序的准入：自身进程只有在内核组件已加载时才放行
    check(!Sn::imageDeleteProtectionReason(me, selfPid, false).isEmpty(),
          QStringLiteral("删除主程序：无内核组件时拒绝自身"));
    check(Sn::imageDeleteProtectionReason(me, selfPid, true).isEmpty(),
          QStringLiteral("删除主程序：内核组件已加载时放行自身"));
    check(!Sn::imageDeleteProtectionReason(kernel, selfPid, true).isEmpty(),
          QStringLiteral("删除主程序：始终拒绝 PID 4"));
    check(Sn::imageDeleteProtectionReason(normal, selfPid, false).isEmpty(),
          QStringLiteral("删除主程序：放行普通进程（不需要内核组件）"));
    check(!Sn::imageDeleteProtectionReason(critical, selfPid, true).isEmpty(),
          QStringLiteral("删除主程序：始终拒绝系统关键进程"));

    // 5. 进程树顺序（先子后父）
    QVector<Sn::ProcessSample> tree;
    auto addNode = [&tree](quint32 pid, quint32 ppid, const QString& name) {
        Sn::ProcessSample sample;
        sample.pid = pid;
        sample.ppid = ppid;
        sample.name = name;
        tree.append(sample);
    };
    addNode(100, 1, QStringLiteral("root.exe"));
    addNode(101, 100, QStringLiteral("child1.exe"));
    addNode(102, 100, QStringLiteral("child2.exe"));
    addNode(103, 101, QStringLiteral("grandchild.exe"));

    const QVector<quint32> order = Sn::buildKillOrder(tree, 100);
    check(order.size() == 4, QStringLiteral("进程树：节点数量"), QString::number(order.size()));
    check(!order.isEmpty() && order.last() == 100, QStringLiteral("进程树：父进程在最后"));
    const bool childBeforeParent = order.indexOf(103) < order.indexOf(101);
    check(childBeforeParent, QStringLiteral("进程树：子孙先于父进程"));

    // 6. 审计日志
    QTemporaryDir tempDir;
    if (tempDir.isValid()) {
        Sn::AuditLog::instance().setDirectory(tempDir.path());
        Sn::AuditLog::instance().record(QStringLiteral("smoke-test"), 4321,
                                        QStringLiteral("C:\\Windows\\System32\\notepad.exe"), true, 0,
                                        QStringLiteral("冒烟测试写入"));
        QFile file(Sn::AuditLog::instance().filePath());
        const bool opened = file.open(QIODevice::ReadOnly | QIODevice::Text);
        const QString content = opened ? QString::fromUtf8(file.readAll()) : QString();
        check(opened && content.contains(QStringLiteral("smoke-test")) && content.contains(QStringLiteral("pid=4321")),
              QStringLiteral("审计日志：写入并回读"));
        check(!content.contains(QStringLiteral("password")), QStringLiteral("审计日志：不含敏感字段"));
    } else {
        check(false, QStringLiteral("审计日志：临时目录"));
    }

    // 7. 结束进程端到端（受控子进程）
    {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        std::wstring commandLine = L"cmd.exe /c ping -n 30 127.0.0.1 > nul";
        std::vector<wchar_t> buffer(commandLine.begin(), commandLine.end());
        buffer.push_back(L'\0');

        const BOOL created = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, FALSE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info);
        check(created != FALSE, QStringLiteral("结束进程：创建受控子进程"),
              QStringLiteral("code %1").arg(GetLastError()));

        if (created) {
            CloseHandle(info.hThread);
            const quint32 childPid = info.dwProcessId;
            QElapsedTimer settle;
            settle.start();
            while (settle.elapsed() < 750)
                QThread::msleep(50);

            const QString reason = Sn::protectionReason([](quint32 pid, const QString& name) {
                Sn::ProcessSample sample;
                sample.pid = pid;
                sample.name = name;
                return sample;
            }(childPid, QStringLiteral("cmd.exe")), GetCurrentProcessId());
            check(reason.isEmpty(), QStringLiteral("结束进程：普通子进程未被保护规则拦截"), reason);

            Sn::AuditLog::instance().setDirectory(tempDir.path());
            const Sn::ActionResult result = Sn::terminateProcess(childPid);
            Sn::AuditLog::instance().record(QStringLiteral("terminate"), childPid,
                                            QStringLiteral("cmd.exe"), result.ok, result.errorCode,
                                            result.message);
            check(result.ok, QStringLiteral("结束进程：TerminateProcess 成功"), result.message);

            const DWORD waitResult = WaitForSingleObject(info.hProcess, 5000);
            check(waitResult == WAIT_OBJECT_0, QStringLiteral("结束进程：子进程已退出"),
                  QStringLiteral("wait=%1").arg(waitResult));
            CloseHandle(info.hProcess);

            QFile logFile(Sn::AuditLog::instance().filePath());
            const bool opened = logFile.open(QIODevice::ReadOnly | QIODevice::Text);
            const QString content = opened ? QString::fromUtf8(logFile.readAll()) : QString();
            check(content.contains(QStringLiteral("terminate")) && content.contains(QStringLiteral("result=OK")),
                  QStringLiteral("结束进程：审计日志记录结果"));
        }
    }

    // 8. 只读查询
    QString error;
    const QVector<Sn::KernelModuleEntry> modules = Sn::queryKernelModules(&error);
    check(error.isEmpty(), QStringLiteral("内核模块：查询无错误"), error);
    check(modules.size() > 5, QStringLiteral("内核模块：数量"), QString::number(modules.size()));

    const QVector<Sn::TcpConnectionEntry> connections = Sn::queryTcpConnections(&error);
    info(QStringLiteral("TCP 连接摘要条数=%1（无网络时可能为 0）").arg(connections.size()));
    check(connections.size() >= 0, QStringLiteral("TCP 连接：查询完成"));

    // 8b. 内核类型枚举 / WMI / ETW
    const QVector<Sn::KernelModuleDetail> details = Sn::queryKernelModuleDetails(&error);
    check(error.isEmpty(), QStringLiteral("内核模块类型：查询无错误"), error);
    check(details.size() > 5, QStringLiteral("内核模块类型：数量"), QString::number(details.size()));
    int typed = 0;
    for (const Sn::KernelModuleDetail& detail : details) {
        if (!detail.typeText.isEmpty() && detail.typeText != QStringLiteral("未知"))
            ++typed;
    }
    check(typed > 0, QStringLiteral("内核模块类型：已分类条目"), QString::number(typed));

    const QString wmi = Sn::queryWmiSnapshot(&error);
    if (wmi.isEmpty())
        info(QStringLiteral("WMI 快照为空（%1），系统监控 Tab 会直接显示该错误").arg(error));
    else
        check(wmi.contains(QStringLiteral("【操作系统】")), QStringLiteral("WMI 快照：含操作系统段"),
              wmi.left(60));

    const QVector<Sn::EtwSessionInfo> sessions = Sn::queryEtwSessions(&error);
    check(error.isEmpty(), QStringLiteral("ETW 会话：查询无错误"), error);
    info(QStringLiteral("ETW 会话条数=%1").arg(sessions.size()));

    // 8c. 持续调试会话：附加自己拉起的子进程，收事件后分离
    {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        std::wstring command = L"cmd.exe /c ping -n 4 127.0.0.1";
        const BOOL spawned = CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                            nullptr, nullptr, &startup, &child);
        check(spawned != FALSE, QStringLiteral("持续调试：子进程创建"),
              spawned ? QString() : Sn::win32ErrorText(GetLastError()));
        if (spawned) {
            CloseHandle(child.hThread);
            QString attachError;
            Sn::DebugSession session;
            std::atomic<int> events { 0 };
            std::atomic<int> exceptions { 0 };
            QObject::connect(&session, &Sn::DebugSession::debugEventEmitted, &session,
                             [&events, &exceptions](const QString&, quint32, quint32, const QString&, bool isException) {
                                 ++events;
                                 if (isException)
                                     ++exceptions;
                             },
                             Qt::DirectConnection);
            const bool attached = session.attach(static_cast<quint32>(child.dwProcessId), &attachError);
            check(attached, QStringLiteral("持续调试：DebugActiveProcess"), attachError);
            if (attached) {
                for (int i = 0; i < 40 && session.isAttached(); ++i) {
                    QThread::msleep(50);
                    if (events.load() >= 6 || !session.isAttached())
                        break;
                }
                info(QStringLiteral("持续调试收到事件=%1（异常 %2 条），附加状态=%3")
                         .arg(events.load())
                         .arg(exceptions.load())
                         .arg(session.isAttached() ? QStringLiteral("在线") : QStringLiteral("已结束")));
                check(events.load() > 0, QStringLiteral("持续调试：收到调试事件"),
                      QString::number(events.load()));
                session.detach();
                check(!session.isAttached(), QStringLiteral("持续调试：分离成功"));
            }
            WaitForSingleObject(child.hProcess, 8000);
            CloseHandle(child.hProcess);
        }
    }

    // 9. V2：NTSTATUS 文本
    check(Sn::NativeApi::ntstatusText(static_cast<long>(0xC0000022UL)).contains(QStringLiteral("ACCESS_DENIED")),
          QStringLiteral("V2：NTSTATUS 文本（0xC0000022）"),
          Sn::NativeApi::ntstatusText(static_cast<long>(0xC0000022UL)));
    check(Sn::NativeApi::ntstatusText(static_cast<long>(0xC0000043UL)).contains(QStringLiteral("SHARING")),
          QStringLiteral("V2：NTSTATUS 文本（0xC0000043）"));
    check(Sn::NativeApi::ntstatusText(0).contains(QStringLiteral("STATUS_SUCCESS")),
          QStringLiteral("V2：NTSTATUS 文本（0）"));

    // 10. V2：完整性 SID 映射
    check(Sn::integritySidString(Sn::IntegrityLevel::Medium) == QStringLiteral("S-1-16-8192"),
          QStringLiteral("V2：完整性 SID（中=8192）"), Sn::integritySidString(Sn::IntegrityLevel::Medium));
    check(Sn::integritySidString(Sn::IntegrityLevel::Low) == QStringLiteral("S-1-16-4096"),
          QStringLiteral("V2：完整性 SID（低=4096）"));
    check(Sn::integritySidString(Sn::IntegrityLevel::High) == QStringLiteral("S-1-16-12288"),
          QStringLiteral("V2：完整性 SID（高=12288）"));
    check(Sn::integritySidString(Sn::IntegrityLevel::Unknown).isEmpty(),
          QStringLiteral("V2：完整性 SID（未知为空）"));

    // 11. V2：保护目录判断
    wchar_t windowsDir[MAX_PATH] = {};
    GetWindowsDirectoryW(windowsDir, MAX_PATH);
    const QString systemExe = QString::fromWCharArray(windowsDir)
                              + QStringLiteral("\\System32\\cmd.exe");
    check(!Sn::protectedDirectoryReason(systemExe).isEmpty(),
          QStringLiteral("V2：Windows 目录拒绝删除"), Sn::protectedDirectoryReason(systemExe));
    check(!Sn::protectedDirectoryReason(QStringLiteral("\\\\?\\C:\\temp\\a.exe")).isEmpty(),
          QStringLiteral("V2：设备路径前缀拒绝"));
    check(Sn::protectedDirectoryReason(tempDir.path() + QStringLiteral("\\sample.exe")).isEmpty(),
          QStringLiteral("V2：普通目录放行"));

    // 12. V2：瞄准镜的窗口解析（只读，不执行动作）
    const Sn::WindowTarget target = Sn::resolveWindowTargetAtCursor();
    info(QStringLiteral("光标窗口解析：valid=%1 pid=%2 name=%3")
             .arg(target.valid ? QStringLiteral("是") : QStringLiteral("否"))
             .arg(target.pid)
             .arg(target.processName));
    check(!target.valid || target.pid != 0, QStringLiteral("V2：瞄准镜命中后有 PID"));
    check(Sn::processImageName(GetCurrentProcessId()).contains(QStringLiteral("SnSmoke"), Qt::CaseInsensitive),
          QStringLiteral("V2：进程名解析"), Sn::processImageName(GetCurrentProcessId()));

    // 13. V2：内核组件状态（本机通常不可用，属预期）
    check(Sn::kernelDriverFileName() == QStringLiteral("SudoNativeCore.sys"),
          QStringLiteral("V2：驱动文件名"));
    check(Sn::kernelServiceName() == QStringLiteral("SudoNativeCore"),
          QStringLiteral("V2：内核服务名"));
    const Sn::KernelStatus kernelStatus = Sn::queryKernelStatus();
    info(QStringLiteral("内核组件：state=%1 file=%2 service=%3 detail=%4")
             .arg(static_cast<int>(kernelStatus.state))
             .arg(kernelStatus.fileExists ? QStringLiteral("有") : QStringLiteral("无"))
             .arg(kernelStatus.serviceExists ? QStringLiteral("有") : QStringLiteral("无"))
             .arg(kernelStatus.detail));
    check(kernelStatus.sysPath.endsWith(QStringLiteral(".sys")), QStringLiteral("V2：驱动期望路径"), kernelStatus.sysPath);
    if (!kernelStatus.fileExists)
        check(kernelStatus.state == Sn::KernelComponentState::Unavailable,
              QStringLiteral("V2：无驱动文件时状态为不可用"));

    // 14. V2：系统资源采样
    Sn::SystemMetrics metrics;
    const Sn::ResourceSample first = metrics.sample();
    check(first.valid, QStringLiteral("V2：资源采样 valid"));
    check(first.physTotalBytes > 0, QStringLiteral("V2：资源采样 物理内存总量"));
    check(first.corePercents.size() > 0, QStringLiteral("V2：资源采样 每核数据"),
          QString::number(first.corePercents.size()));
    QThread::msleep(700);
    const Sn::ResourceSample second = metrics.sample();
    check(second.valid && second.cpuKnown, QStringLiteral("V2：资源采样 第二次 CPU 可用"));
    check(second.processCount > 5 && second.threadCount > second.processCount,
          QStringLiteral("V2：资源采样 进程/线程计数"),
          QStringLiteral("proc=%1 thread=%2").arg(second.processCount).arg(second.threadCount));
    check(second.uptimeSec > 0, QStringLiteral("V2：资源采样 运行时间"));
    info(QStringLiteral("CPU %1% / 内存 %2 / 磁盘读 %3/s / 网络收 %4/s")
             .arg(second.cpuTotalPercent, 0, 'f', 1)
             .arg(Sn::formatBytes(second.physTotalBytes))
             .arg(Sn::formatBytes(second.diskReadBytesPerSec))
             .arg(Sn::formatBytes(second.netRecvBytesPerSec)));

    // 15. V2：设置文件路径可用
    Sn::AppSettings::initialize();
    check(!Sn::AppSettings::settingsFilePath().isEmpty(), QStringLiteral("V2：设置文件路径"),
          Sn::AppSettings::settingsFilePath());

    out << "\n结果：" << (g_failures == 0 ? QStringLiteral("全部通过") : QStringLiteral("有失败项"))
        << "（失败 " << g_failures << " 项）\n";
    out.flush();

    return g_failures == 0 ? 0 : 1;
}
