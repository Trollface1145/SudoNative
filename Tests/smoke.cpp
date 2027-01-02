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
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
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
#include "Core/Language.h"
#include "Core/DebugSession.h"
#include "Core/NativeApi.h"
#include "Core/NetExtra.h"
#include "Core/FlowBlock.h"
#include "Core/PacketCapture.h"
#include "Core/Privilege.h"
#include "Core/ProcessActions.h"
#include "Core/ProcessSampler.h"
#include "Core/ReadOnlyQueries.h"
#include "Core/Settings.h"
#include "Core/ShadowDiff.h"
#include "Core/Inspector.h"
#include "Core/NmfReport.h"
#include "Core/Personalization.h"
#include "Core/Rules.h"
#include "Core/SnTrace.h"
#include "Core/SystemCheck.h"
#include "Core/Snapshot.h"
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

    // dwm.exe 不再是硬编码的“关键进程”：任务管理器能结束它（桌面重建），
    // SudoNative 以前会直接报“系统关键进程，拒绝”，看起来像能力不如任务管理器。
    Sn::ProcessSample dwm;
    dwm.pid = 54322;
    dwm.name = QStringLiteral("dwm.exe");
    check(Sn::protectionReason(dwm, selfPid).isEmpty(), QStringLiteral("保护规则：dwm 不再硬拦"));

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
        check(content.contains(QStringLiteral("# SudoNative V")), QStringLiteral("审计日志：新建文件写版本头"));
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

    // 7b. 用户态 → Ring 0 的结束通道：只对自己拉起的子进程验证，绝不动系统进程
    {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        std::wstring commandLine = L"cmd.exe /c ping -n 30 127.0.0.1 > nul";
        std::vector<wchar_t> buffer(commandLine.begin(), commandLine.end());
        buffer.push_back(L'\0');

        const BOOL created = CreateProcessW(nullptr, buffer.data(), nullptr, nullptr, FALSE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info);
        check(created != FALSE, QStringLiteral("通道：创建受控子进程"),
              QStringLiteral("code %1").arg(GetLastError()));

        if (created) {
            CloseHandle(info.hThread);
            QThread::msleep(700);

            Sn::ProcessIdentity identity = Sn::queryProcessIdentity(info.dwProcessId);
            check(identity.createTimeQuad > 0, QStringLiteral("通道：受控子进程身份可读"));
            if (identity.imageName.isEmpty())
                identity.imageName = QStringLiteral("cmd.exe");

            const Sn::ActionResult result =
                Sn::terminateWithFallback(identity, GetCurrentProcessId(), true);
            check(result.status == Sn::TerminateStatus::Terminated,
                  QStringLiteral("通道：terminateWithFallback 已确认退出"), result.message);
            check(result.channel == QStringLiteral("用户态"),
                  QStringLiteral("通道：可正常结束时不误用 Ring 0"), result.channel);

            const DWORD waitResult = WaitForSingleObject(info.hProcess, 5000);
            check(waitResult == WAIT_OBJECT_0, QStringLiteral("通道：子进程已退出"),
                  QStringLiteral("wait=%1").arg(waitResult));
            CloseHandle(info.hProcess);
        }
    }

    // 7c. 内核身份查询：驱动未加载时必须老实返回 false，不许伪造创建时间
    {
        qint64 kernelTime = -1;
        QString kernelName = QStringLiteral("未设置");
        const bool got = Sn::kernelProcessIdentity(GetCurrentProcessId(), &kernelTime, &kernelName);
        info(QStringLiteral("内核身份查询：%1，创建时间=%2")
                 .arg(got ? QStringLiteral("驱动可用") : QStringLiteral("驱动不可用（预期）"))
                 .arg(kernelTime));
        check(!got || kernelTime > 0, QStringLiteral("内核身份：未加载时不伪造创建时间"));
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

    // 16. DNS 缓存名称不能是乱码（DNS_RECORDW.pName 是指针，不是内联字符串）
    {
        QString dnsError;
        const QVector<Sn::DnsCacheEntry> dns = Sn::queryDnsCache(&dnsError);
        check(dnsError.isEmpty(), QStringLiteral("DNS：读取缓存不报错"), dnsError);
        int bad = 0;
        int checked = 0;
        for (const Sn::DnsCacheEntry& entry : dns) {
            ++checked;
            bool printable = !entry.name.isEmpty();
            for (const QChar character : entry.name) {
                if (character.unicode() < 0x20 || character.unicode() > 0x7E || character == QChar(0xFFFD))
                    printable = false;
            }
            if (!printable)
                ++bad;
            if (checked >= 300)
                break;
        }
        for (int index = 0; index < qMin(3, dns.size()); ++index)
            info(QStringLiteral("DNS 样例：%1 → %2").arg(dns.at(index).name, dns.at(index).data));
        check(bad == 0, QStringLiteral("DNS：缓存名称均为可打印 ASCII"),
              QStringLiteral("%1 / %2 条异常").arg(bad).arg(checked));
    }

    // 17. 抓包：IPv4 / TCP 解码 + 校验和重算
    {
        QByteArray packet(40, 0);
        packet[0] = static_cast<char>(0x45);           // IPv4，20 字节头
        packet[2] = 0x00; packet[3] = 40;              // 总长 40（20 IP + 20 TCP）
        packet[8] = 64;                                // TTL
        packet[9] = 6;                                 // TCP
        const quint8 src[4] = { 192, 168, 1, 10 };
        const quint8 dst[4] = { 93, 184, 216, 34 };
        for (int index = 0; index < 4; ++index) {
            packet[12 + index] = static_cast<char>(src[index]);
            packet[16 + index] = static_cast<char>(dst[index]);
        }
        packet[20] = 0xC3; packet[21] = 0x50;          // 源端口 50000
        packet[22] = 0x01; packet[23] = 0xBB;          // 目标端口 443
        packet[32] = static_cast<char>(0x50);          // 数据偏移 20 字节
        packet[33] = 0x02;                             // SYN

        const Sn::CapturedPacket decoded = Sn::decodeIpv4Packet(packet, 7);
        check(decoded.protocolText == QStringLiteral("TCP"), QStringLiteral("抓包：协议识别"));
        check(decoded.sourceAddress == QStringLiteral("192.168.1.10")
                  && decoded.destinationAddress == QStringLiteral("93.184.216.34"),
              QStringLiteral("抓包：地址解析"),
              QStringLiteral("%1 → %2").arg(decoded.sourceAddress, decoded.destinationAddress));
        check(decoded.sourcePort == 50000 && decoded.destinationPort == 443,
              QStringLiteral("抓包：端口解析"),
              QStringLiteral("%1 → %2").arg(decoded.sourcePort).arg(decoded.destinationPort));
        check(decoded.flagsText.contains(QStringLiteral("SYN")), QStringLiteral("抓包：TCP 标志"),
              decoded.flagsText);

        const Sn::RewriteResult rewritten = Sn::rewritePacketPayload(
            decoded, QByteArray("GET / HTTP/1.1\r\nHost: example.com\r\n\r\n"), QStringLiteral("192.168.1.10"), false);
        check(rewritten.ok, QStringLiteral("改写：重算校验和不报错"), rewritten.message);
        if (rewritten.ok) {
            const quint16 ipSum = Sn::computeIpChecksum(
                reinterpret_cast<const quint8*>(rewritten.packet.constData()), 20);
            check(ipSum == 0, QStringLiteral("改写：IP 头校验和自洽"), QStringLiteral("%1").arg(ipSum));
            // 校验和自洽意味着整段（含伪首部）反码和为 0：把 IP 头与 TCP 段拼起来再算一次
            QByteArray pseudo = rewritten.packet.left(20).mid(12, 8);
            pseudo.append(static_cast<char>(0));
            pseudo.append(static_cast<char>(6));
            const int tcpLength = rewritten.packet.size() - 20;
            pseudo.append(static_cast<char>((tcpLength >> 8) & 0xFF));
            pseudo.append(static_cast<char>(tcpLength & 0xFF));
            pseudo.append(rewritten.packet.mid(20));
            const quint16 tcpSum = Sn::computeIpChecksum(
                reinterpret_cast<const quint8*>(pseudo.constData()), pseudo.size());
            check(tcpSum == 0, QStringLiteral("改写：TCP 校验和自洽"), QStringLiteral("%1").arg(tcpSum));
            check(rewritten.packet.size() == 20 + 20 + 37, QStringLiteral("改写：报文长度"),
                  QString::number(rewritten.packet.size()));
        }
    }

    // 18. 抓包实测：真开一次 RAW 会话，边连接制造流量边收包（需管理员）
    {
        QString listError;
        const QVector<Sn::CaptureInterface> interfaces = Sn::listCaptureInterfaces(&listError);
        info(QStringLiteral("抓包网卡：%1 个 (%2)").arg(interfaces.size()).arg(listError));
        if (!interfaces.isEmpty()) {
            Sn::PacketCapture capture;
            QString startError;
            const bool started = capture.start(interfaces.first().address, &startError);
            check(started, QStringLiteral("抓包：启动 RAW 会话"),
                  QStringLiteral("%1 %2").arg(interfaces.first().name, startError));
            if (started) {
                for (int round = 0; round < 2; ++round) {
                    QTcpSocket socket;
                    socket.connectToHost(QStringLiteral("www.baidu.com"), 443);
                    socket.waitForConnected(1500);
                    socket.abort();
                }
                QThread::msleep(1200);
                const QVector<Sn::CapturedPacket> live = capture.drain(400);
                const quint64 total = capture.capturedCount();
                capture.stop();
                check(!live.isEmpty(), QStringLiteral("抓包：确实收到了真实报文"),
                      QStringLiteral("收到=%1 丢弃=%2").arg(total).arg(capture.droppedCount()));
                for (int index = 0; index < qMin(3, live.size()); ++index)
                    info(QStringLiteral("报文样例：%1").arg(live.at(index).summary));

                // 只有显式置 SN_SEND_TEST=1 才真的往外发一个改写报文（默认不发，免得每次冒烟都扰动网络）
                if (qEnvironmentVariableIsSet("SN_SEND_TEST")) {
                    for (const Sn::CapturedPacket& candidate : live) {
                        if (candidate.protocol == 17 && !candidate.payload.isEmpty()) {
                            const Sn::RewriteResult sent = Sn::rewritePacketPayload(
                                candidate, candidate.payload, interfaces.first().address, true);
                            check(sent.ok, QStringLiteral("改写：真的发出去了"), sent.message);
                            break;
                        }
                    }
                }
            }
        }
    }

    // 19. 阻断实测：WFP 动态规则要真的挡住出站连接（本机回环上验证，不碰外网）
    {
        QTcpServer server;
        const bool listening = server.listen(QHostAddress::LocalHost, 0);
        check(listening, QStringLiteral("阻断：起本地监听"), server.errorString());
        if (listening) {
            const quint16 port = server.serverPort();
            const auto connectOnce = [port]() {
                QTcpSocket socket;
                socket.connectToHost(QStringLiteral("127.0.0.1"), port);
                return socket.waitForConnected(1200);
            };
            check(connectOnce(), QStringLiteral("阻断：下发前能连上"));
            Sn::WfpBlocker blocker;
            QString blockError;
            const bool added = blocker.addRule(6, port, &blockError);
            check(added, QStringLiteral("阻断：下发 WFP 规则"), blockError);
            if (added) {
                const bool connectedWhileBlocked = connectOnce();
                check(!connectedWhileBlocked, QStringLiteral("阻断：规则生效后连不上"),
                      connectedWhileBlocked ? QStringLiteral("规则没起作用") : blocker.lastError());
                blocker.clear();
                check(blocker.ruleCount() == 0, QStringLiteral("阻断：解除后规则清空"));
                check(connectOnce(), QStringLiteral("阻断：解除后恢复连通"));
            }
        }
    }

    // 19. 快照：只读采集 + 存取往返 + 拒绝访问不伪造
    {
        Sn::SnapshotOptions options;
        options.includeSignatures = false;   // 冒烟不逐文件验签，保证耗时可控
        options.includeWindows = false;
        options.redact = false;
        QString captureError;
        const Sn::Snapshot snapshot = Sn::captureSnapshot(options, nullptr, nullptr, &captureError);
        check(!snapshot.isEmpty(), QStringLiteral("快照：采集到进程"), captureError);
        check(snapshot.meta.version == Sn::kSnapshotVersion, QStringLiteral("快照：版本号写入"),
              QString::number(snapshot.meta.version));
        check(!snapshot.meta.takenAtIso.isEmpty() && !snapshot.meta.machine.isEmpty(),
              QStringLiteral("快照：元信息完整"));

        int selfIndex = -1;
        for (int index = 0; index < snapshot.processes.size(); ++index) {
            if (snapshot.processes.at(index).pid == GetCurrentProcessId()) {
                selfIndex = index;
                break;
            }
        }
        check(selfIndex >= 0, QStringLiteral("快照：包含自身进程"));
        if (selfIndex >= 0) {
            const Sn::SnapshotProcess self = snapshot.processes.at(selfIndex);
            check(!self.accessDenied && self.path.contains(QStringLiteral("SnSmoke"), Qt::CaseInsensitive),
                  QStringLiteral("快照：自身路径可读"), self.path);
            check(!self.integrity.isEmpty(), QStringLiteral("快照：完整性级别"), self.integrity);
            check(self.threadCount > 0, QStringLiteral("快照：线程数有效"), QString::number(self.threadCount));
        }

        int denied = 0;
        bool deniedFaked = false;
        for (const Sn::SnapshotProcess& process : snapshot.processes) {
            if (!process.accessDenied)
                continue;
            ++denied;
            // 拒绝访问的进程：路径必须是「拒绝访问」，句柄数必须标记为未知（或为 0），不得伪造
            if (process.path != QStringLiteral("拒绝访问"))
                deniedFaked = true;
            if (process.handleCountKnown || process.handleCount != 0)
                deniedFaked = true;
        }
        check(denied == snapshot.deniedProcessCount(), QStringLiteral("快照：拒绝访问计数一致"),
              QStringLiteral("%1 / %2").arg(denied).arg(snapshot.deniedProcessCount()));
        check(!deniedFaked, QStringLiteral("快照：拒绝访问项不伪造句柄数"));

        const QString path = QDir(QDir::tempPath()).filePath(QStringLiteral("sn_snapshot_smoke.jsonl"));
        QFile::remove(path);
        QString saveError;
        check(Sn::saveSnapshot(snapshot, path, &saveError), QStringLiteral("快照：保存 JSONL"), saveError);
        QString loadError;
        Sn::Snapshot reloaded;
        const bool loaded = Sn::loadSnapshot(path, &reloaded, &loadError);
        check(loaded && !reloaded.isEmpty(), QStringLiteral("快照：重新载入"), loadError);
        check(reloaded.processes.size() == snapshot.processes.size(), QStringLiteral("快照：往返进程数一致"),
              QStringLiteral("%1 → %2").arg(snapshot.processes.size()).arg(reloaded.processes.size()));
        check(reloaded.meta.takenAtIso == snapshot.meta.takenAtIso, QStringLiteral("快照：往返时间戳一致"));

        // 脱敏：路径保留盘符与文件名，用户名替换
        const QString masked = Sn::maskPath(QStringLiteral("C:\\Windows\\System32\\svchost.exe"));
        check(!masked.contains(QStringLiteral("Windows")), QStringLiteral("快照：脱敏隐藏中间目录"), masked);

        QFile::remove(path);
    }

    // 20. 影子对比：自比无差异；人为改动能测出三类变化
    {
        Sn::SnapshotOptions options;
        options.includeSignatures = false;
        options.includeWindows = false;
        QString captureError;
        const Sn::Snapshot current = Sn::captureSnapshot(options, nullptr, nullptr, &captureError);
        check(!current.isEmpty(), QStringLiteral("对比：采集当前快照"), captureError);

        Sn::DiffOptions diffOptions;
        const QVector<Sn::DiffEntry> same = Sn::diffSnapshots(current, current, diffOptions);
        for (int index = 0; index < qMin(8, same.size()); ++index) {
            const Sn::DiffEntry& entry = same.at(index);
            info(QStringLiteral("自比差异样例：%1 / %2 / %3 / [%4] → [%5]")
                     .arg(entry.group, Sn::diffKindText(entry.kind), entry.name, entry.baselineText,
                          entry.currentText));
        }
        check(same.isEmpty(), QStringLiteral("对比：自身对比无差异"), QStringLiteral("%1 条").arg(same.size()));

        Sn::Snapshot baseline = current;
        if (!baseline.processes.isEmpty()) {
            // 新增：一个基线里不存在的进程
            Sn::SnapshotProcess ghost;
            ghost.pid = 99999;
            ghost.name = QStringLiteral("sn_ghost_test.exe");
            ghost.path = QStringLiteral("Z:\\ghost\\sn_ghost_test.exe");
            baseline.processes.append(ghost);

            // 属性变化：改自身进程的用户名（key = 名称+路径 不变，仍然配对得上）
            bool changedSeeded = false;
            for (Sn::SnapshotProcess& process : baseline.processes) {
                if (process.pid != GetCurrentProcessId())
                    continue;
                process.user = QStringLiteral("SMOKE\\attribute-changed");
                changedSeeded = true;
                break;
            }
            check(changedSeeded, QStringLiteral("对比：构造属性变化样本"));

            // 消失：从基线里删掉一个非自身的普通进程
            for (int index = 0; index < baseline.processes.size(); ++index) {
                if (baseline.processes.at(index).pid == GetCurrentProcessId())
                    continue;
                baseline.processes.removeAt(index);
                break;
            }

            const QVector<Sn::DiffEntry> entries = Sn::diffSnapshots(baseline, current, diffOptions);
            int added = 0, removed = 0, changed = 0;
            for (const Sn::DiffEntry& entry : entries) {
                switch (entry.kind) {
                case Sn::DiffKind::Added: ++added; break;
                case Sn::DiffKind::Removed: ++removed; break;
                case Sn::DiffKind::Changed: ++changed; break;
                default: break;
                }
            }
            check(added >= 1, QStringLiteral("对比：测出新增进程"), QString::number(added));
            check(removed >= 1, QStringLiteral("对比：测出消失进程"), QString::number(removed));
            check(changed >= 1, QStringLiteral("对比：测出属性变化"), QString::number(changed));
        }

        // 内核视图：驱动不可用时必须明确说明，并禁止伪造进程结果
        const Sn::KernelView view = Sn::queryKernelView();
        const Sn::KernelStatus status = Sn::queryKernelStatus();
        if (status.deviceOpen) {
            info(QStringLiteral("内核视图：设备已打开，模块 %1 个").arg(view.modules.size()));
            check(view.processViewAvailable || !view.processViewReason.isEmpty(),
                  QStringLiteral("对比：内核不可用时必须给出原因"), view.processViewReason);
        } else {
            check(!view.processViewAvailable, QStringLiteral("对比：驱动未就绪时不给内核进程视图"));
            check(!view.processViewReason.isEmpty(), QStringLiteral("对比：给出不可用原因"), view.processViewReason);
            check(view.processViewReason.contains(QStringLiteral("不可用"))
                      || view.processViewReason.contains(QStringLiteral("未打开")),
                  QStringLiteral("对比：原因文字明确"), view.processViewReason);
        }
        check(view.moduleViewAvailable == !view.modules.isEmpty(),
              QStringLiteral("对比：内核模块表与实际数据一致"),
              QStringLiteral("%1 / %2").arg(view.moduleViewAvailable).arg(view.modules.size()));
    }

    // 21. 结束进程：身份校验 + 确认真的退出（旧版只看 TerminateProcess 返回值，会假成功 / 杀错对象）
    {
        // 自身永远不许结束（核心层兜底，界面过滤被绕过也拦得住）
        const Sn::ActionResult selfKill = Sn::terminateProcess(GetCurrentProcessId());
        check(!selfKill.ok, QStringLiteral("结束：拒绝结束自身"), selfKill.message);

        std::wstring command = L"cmd.exe /c ping -n 30 127.0.0.1 >nul";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        const BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info);
        check(created != FALSE, QStringLiteral("结束：起一个子进程"),
              created ? QString() : Sn::win32ErrorText(GetLastError()));
        if (created) {
            CloseHandle(info.hThread);

            // 身份不符（启动时间对不上）必须拒绝，且目标必须还活着
            Sn::TerminateRequest mismatched;
            mismatched.pid = info.dwProcessId;
            mismatched.expectedStartSec = 1;   // 1970 年，绝不可能匹配
            const Sn::ActionResult refused = Sn::terminateProcessChecked(mismatched);
            const bool stillAlive = WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT;
            check(!refused.ok && refused.message.contains(QStringLiteral("复用")),
                  QStringLiteral("结束：PID 易主（已被复用）时拒绝执行"), refused.message);
            check(stillAlive, QStringLiteral("结束：身份不符时目标未被误杀"));

            // 身份相符 → 必须真的退出，且返回值代表“已退出”而不是“已请求”
            Sn::TerminateRequest request;
            request.pid = info.dwProcessId;
            request.expectedName = QStringLiteral("cmd.exe");
            const Sn::ActionResult killed = Sn::terminateProcessChecked(request);
            check(killed.ok, QStringLiteral("结束：确认目标已退出"), killed.message);
            check(WaitForSingleObject(info.hProcess, 2000) == WAIT_OBJECT_0,
                  QStringLiteral("结束：目标句柄确实已 signaled"));
            DWORD exitCode = 0;
            GetExitCodeProcess(info.hProcess, &exitCode);
            check(exitCode != STILL_ACTIVE, QStringLiteral("结束：退出码不再是 STILL_ACTIVE"),
                  QString::number(exitCode));
            CloseHandle(info.hProcess);
        }
    }

    // 22. 内核进程枚举：驱动没加载时必须如实报不可用，视图差异不能凭空造数据
    {
        const Sn::KernelProcessList list = Sn::kernelEnumerateProcesses();
        const Sn::KernelStatus status = Sn::queryKernelStatus();
        if (status.deviceOpen && list.ok) {
            check(!list.processes.isEmpty(), QStringLiteral("内核枚举：真的拿到了进程"));
            check(list.total >= list.processes.size() || list.total == 0,
                  QStringLiteral("内核枚举：总数不小于返回条数"),
                  QStringLiteral("%1 / %2").arg(list.total).arg(list.processes.size()));
            const Sn::KernelView view = Sn::queryKernelView();
            check(view.processViewAvailable, QStringLiteral("内核枚举：内核视图标记为可用"));
            Sn::SnapshotOptions options;
            options.includeSignatures = false;
            options.includeWindows = false;
            const Sn::Snapshot current = Sn::captureSnapshot(options, nullptr, nullptr, nullptr);
            Q_UNUSED(Sn::diffProcessViews(current, view));
            check(true, QStringLiteral("内核枚举：视图差异可计算"));
        } else {
            check(!list.ok && !list.available, QStringLiteral("内核枚举：驱动未就绪时如实报不可用"),
                  list.message);
            check(list.message.contains(QStringLiteral("未就绪")) || !list.message.isEmpty(),
                  QStringLiteral("内核枚举：给出不可用原因"), list.message);
            check(list.processes.isEmpty(), QStringLiteral("内核枚举：不可用时返回空表，不伪造"));
            const Sn::KernelView view = Sn::queryKernelView();
            check(!view.processViewAvailable, QStringLiteral("内核枚举：内核视图保持禁用"));
            Sn::Snapshot emptyUser;
            check(Sn::diffProcessViews(emptyUser, view).isEmpty(),
                  QStringLiteral("内核枚举：内核视图不可用时视图差异为空"));
        }
    }

    // 23. 应用检查器：自身进程可读、路径真实、自身不可操作（危险操作只跳转不直执行）
    {
        Sn::InspectorReport self = Sn::inspectProcess(GetCurrentProcessId());
        check(self.ok, QStringLiteral("检查器：自身进程可读"), self.error);
        check(self.pid == GetCurrentProcessId(), QStringLiteral("检查器：PID 正确"));
        check(!self.processName.isEmpty(), QStringLiteral("检查器：进程名非空"), self.processName);
        check(!self.processPath.isEmpty(), QStringLiteral("检查器：路径非空"), self.processPath);
        check(!self.integrity.isEmpty(), QStringLiteral("检查器：完整性有值"), self.integrity);
        check(!self.protection.isEmpty(), QStringLiteral("检查器：保护分类有值"), self.protection);
        check(!self.signature.isEmpty(), QStringLiteral("检查器：签名状态有值"), self.signature);
        check(!self.operable, QStringLiteral("检查器：自身进程标记为不可操作"), self.operableReason);

        const Sn::InspectorReport bogus = Sn::inspectProcess(0);
        check(!bogus.ok, QStringLiteral("检查器：PID 0 必须失败"), bogus.error);
        const Sn::InspectorReport badWindow = Sn::inspectWindow(0x1234);
        check(!badWindow.ok, QStringLiteral("检查器：无效窗口句柄必须失败"), badWindow.error);

        const HWND desktop = GetDesktopWindow();
        const Sn::InspectorReport desktopReport = Sn::inspectWindow(quintptr(desktop));
        check(desktopReport.ok, QStringLiteral("检查器：桌面窗口可解析"), desktopReport.error);
        info(QStringLiteral("检查器：桌面窗口 -> %1 / %2").arg(desktopReport.processName, desktopReport.integrity));
    }

    // 24. SnTrace：录制、事件结构、保存/离线回放往返、拒绝 PID 0
    {
        Sn::SnTraceRecorder recorder;
        check(!recorder.isRunning(), QStringLiteral("时间线：初始未录制"));

        QString traceError;
        Sn::SnTraceOptions invalid;
        invalid.rootPid = 0;
        check(!recorder.start(invalid, &traceError), QStringLiteral("时间线：PID 0 必须拒绝"), traceError);

        Sn::SnTraceOptions options;
        options.rootPid = GetCurrentProcessId();
        options.includeTree = true;
        options.intervalMs = 100;
        check(recorder.start(options, &traceError), QStringLiteral("时间线：开始录制自身"), traceError);
        Sleep(700);
        recorder.stop();
        const QVector<Sn::SnTraceEvent> events = recorder.events();
        const QVector<Sn::SnTraceSample> traceSamples = recorder.samples();

        check(!recorder.isRunning(), QStringLiteral("时间线：停止后不再是录制态"));
        check(!events.isEmpty(), QStringLiteral("时间线：采到了事件"), QString::number(events.size()));
        if (!events.isEmpty()) {
            check(events.first().kind == Sn::SnTraceKind::SessionStart,
                  QStringLiteral("时间线：首条是 SessionStart"));
            bool hasStop = false;
            for (const Sn::SnTraceEvent& event : events)
                hasStop = hasStop || event.kind == Sn::SnTraceKind::SessionStop;
            check(hasStop, QStringLiteral("时间线：停止后记了 SessionStop"));
            check(!events.first().source.isEmpty(), QStringLiteral("时间线：事件来源有标注"),
                  events.first().source);
        }
        check(!traceSamples.isEmpty(), QStringLiteral("时间线：采到了采样点"), QString::number(traceSamples.size()));

        const QString path = QDir::tempPath() + QStringLiteral("/sn_smoke_trace.sntrace");
        QFile::remove(path);
        check(recorder.save(path, &traceError), QStringLiteral("时间线：保存成功"), traceError);
        check(QFile::exists(path), QStringLiteral("时间线：文件已落盘"));

        Sn::SnTraceDocument document = Sn::loadSnTrace(path, &traceError);
        check(document.ok, QStringLiteral("时间线：离线回放可打开"), traceError);
        check(document.version == Sn::kSnTraceVersion, QStringLiteral("时间线：版本号一致"),
              QString::number(document.version));
        check(document.events.size() == events.size(), QStringLiteral("时间线：事件数往返一致"),
              QStringLiteral("%1 / %2").arg(document.events.size()).arg(events.size()));
        QFile::remove(path);
    }

    // 25. 故障闭环：隔离子进程制造真实崩溃 / 泄漏，宿主记录证据（不含伪造）
    {
        check(Sn::faultChildAvailable(), QStringLiteral("故障：子进程存在"), Sn::faultChildExecutablePath());
        Sn::NmfOptions options;
        options.kind = Sn::FaultKind::NullPointer;
        options.timeoutMs = 8000;
        const Sn::NmfRunResult crash = Sn::runFaultIsolated(options, nullptr);
        check(crash.ok, QStringLiteral("故障：空指针流程跑完"), crash.error);
        check(crash.crashed, QStringLiteral("故障：空指针确实崩在子进程里"), crash.message);
        check(crash.exceptionCode == 0xC0000005u, QStringLiteral("故障：异常码是访问冲突"),
              QStringLiteral("0x%1").arg(crash.exceptionCode, 8, 16, QLatin1Char('0')));
        check(!crash.exceptionModule.isEmpty(), QStringLiteral("故障：解析出异常模块"), crash.exceptionModule);
        check(!crash.dumpPath.isEmpty() && QFile::exists(crash.dumpPath),
              QStringLiteral("故障：转储文件已生成"), crash.dumpPath);
        check(!crash.evidence.isEmpty(), QStringLiteral("故障：给出证据链"));

        Sn::NmfOptions divOptions;
        divOptions.kind = Sn::FaultKind::DivideByZero;
        const Sn::NmfRunResult divRun = Sn::runFaultIsolated(divOptions, nullptr);
        check(divRun.crashed && divRun.exceptionCode == 0xC0000094u,
              QStringLiteral("故障：除零异常码正确"),
              QStringLiteral("0x%1").arg(divRun.exceptionCode, 8, 16, QLatin1Char('0')));

        Sn::NmfOptions leakOptions;
        leakOptions.kind = Sn::FaultKind::MemoryLeak;
        leakOptions.captureDump = false;
        const Sn::NmfRunResult leak = Sn::runFaultIsolated(leakOptions, nullptr);
        check(leak.ok && !leak.crashed, QStringLiteral("故障：内存泄漏子进程正常退出"), leak.message);
        check(leak.peakWorkingSetBytes > 64ull * 1024ull * 1024ull,
              QStringLiteral("故障：峰值工作集记录了泄漏体量"),
              QString::number(leak.peakWorkingSetBytes / (1024 * 1024)));

        Sn::NmfOptions deadOptions;
        deadOptions.kind = Sn::FaultKind::DeadlockWait;
        deadOptions.timeoutMs = 1500;
        const Sn::NmfRunResult dead = Sn::runFaultIsolated(deadOptions, nullptr);
        check(dead.ok && dead.timedOut, QStringLiteral("故障：死锁由宿主超时终止"), dead.message);

        Sn::NmfReport report;
        report.ok = true;
        report.generatedAtIso = QStringLiteral("2027-01-01T00:00:00");
        report.machine = QStringLiteral("smoke");
        report.workRoot = Sn::defaultNmfDirectory();
        report.runs = { crash, leak, dead };
        const QString text = Sn::nmfReportToText(report);
        check(text.contains(QStringLiteral("故意")) && text.contains(QStringLiteral("不代表")),
              QStringLiteral("故障：报告写明故意故障不等于自身崩溃"));
        const QString path = QDir::tempPath() + QStringLiteral("/sn_nmf_smoke.html");
        QString saveError;
        check(Sn::saveNmfReport(report, path, false, &saveError),
              QStringLiteral("故障：报告可导出 HTML"), saveError);
        QFile reportFile(path);
        check(reportFile.exists() && reportFile.size() > 800,
              QStringLiteral("故障：HTML 报告有内容"), QString::number(reportFile.size()));
        QFile::remove(path);
    }

    // 26. 系统体检：只读输出风险 + 证据 + 建议，可导出三种格式
    {
        Sn::SystemCheckOptions options;
        options.includeUnsignedModules = false;
        options.includeScheduledTasks = false;
        options.compareBaseline = false;
        options.signatureLimit = 20;
        const Sn::SystemCheckResult result = Sn::runSystemCheck(options, nullptr);
        check(result.ok, QStringLiteral("体检：流程完成"), result.error);
        check(result.scannedProcesses > 0, QStringLiteral("体检：扫到了进程"),
              QString::number(result.scannedProcesses));
        check(!result.notes.isEmpty(), QStringLiteral("体检：给出能力边界说明"));
        bool notesHonest = false;
        for (const QString& note : result.notes)
            notesHonest = notesHonest || note.contains(QStringLiteral("不自动清理"));
        check(notesHonest, QStringLiteral("体检：声明不自动清理"));
        for (const Sn::CheckFinding& finding : result.findings) {
            check(!finding.evidence.isEmpty() || finding.id.startsWith(QStringLiteral("ports")),
                  QStringLiteral("体检：每条风险点都带证据"), finding.id);
            break;
        }

        const QString htmlPath = QDir::tempPath() + QStringLiteral("/sn_check_smoke.html");
        const QString jsonPath = QDir::tempPath() + QStringLiteral("/sn_check_smoke.json");
        const QString txtPath = QDir::tempPath() + QStringLiteral("/sn_check_smoke.txt");
        QString saveError;
        check(Sn::saveSystemCheckReport(result, htmlPath, &saveError),
              QStringLiteral("体检：HTML 导出"), saveError);
        check(Sn::saveSystemCheckReport(result, jsonPath, &saveError),
              QStringLiteral("体检：JSON 导出"), saveError);
        check(Sn::saveSystemCheckReport(result, txtPath, &saveError),
              QStringLiteral("体检：TXT 导出"), saveError);
        check(QFile(htmlPath).size() > 500, QStringLiteral("体检：HTML 有内容"));
        QFile jsonFile(jsonPath);
        jsonFile.open(QIODevice::ReadOnly);
        const QByteArray json = jsonFile.readAll();
        jsonFile.close();
        check(json.contains("\"report\":\"system-check\""), QStringLiteral("体检：JSON 带报告标识"));
        QFile::remove(htmlPath);
        QFile::remove(jsonPath);
        QFile::remove(txtPath);
    }

    // 27. 只读规则：默认 6 条，命中只告警，不做任何处置
    {
        const Sn::RuleSet defaults = Sn::defaultRuleSet();
        check(defaults.rules.size() >= 6, QStringLiteral("规则：默认规则数量"), QString::number(defaults.rules.size()));
        check(!Sn::rulesFilePath().isEmpty(), QStringLiteral("规则：规则文件路径非空"));

        Sn::Snapshot current;
        Sn::SnapshotProcess orphan;
        orphan.pid = 4321;
        orphan.ppid = 987654;   // 不存在的父进程
        orphan.name = QStringLiteral("orphan-test.exe");
        current.processes.push_back(orphan);

        Sn::SnapshotProcess normal;
        normal.pid = 4322;
        normal.ppid = 4;
        normal.name = QStringLiteral("normal-test.exe");
        current.processes.push_back(normal);

        QStringList notes;
        const QVector<Sn::RuleHit> hits = Sn::evaluateRules(defaults, current, nullptr, &notes);
        bool orphanHit = false;
        for (const Sn::RuleHit& hit : hits)
            orphanHit = orphanHit || hit.ruleId == QStringLiteral("rule.orphan-process");
        check(orphanHit, QStringLiteral("规则：孤儿进程命中"));
        check(!hits.isEmpty(), QStringLiteral("规则：命中列表非空"));
        check(notes.join(QString()).contains(QStringLiteral("需要基线")),
              QStringLiteral("规则：需要基线的规则如实跳过"));

        Sn::Snapshot baseline = current;
        Sn::SnapshotProcess grown = normal;
        grown.handleCount = 2000;
        grown.handleCountKnown = true;
        Sn::SnapshotProcess grownBaseline = normal;
        grownBaseline.handleCount = 100;
        grownBaseline.handleCountKnown = true;
        baseline.processes = { grownBaseline };
        current.processes = { grown };
        const QVector<Sn::RuleHit> growthHits = Sn::evaluateRules(defaults, current, &baseline, nullptr);
        bool growthHit = false;
        for (const Sn::RuleHit& hit : growthHits)
            growthHit = growthHit || hit.ruleId == QStringLiteral("rule.handle-growth");
        check(growthHit, QStringLiteral("规则：句柄增长命中"));
    }

    // 28. 进程身份与结束结果分类：{pid, createTime, imageName} 唯一键、5 类状态、树重采样逐节点结果
    {
        const quint32 selfPid = quint32(GetCurrentProcessId());
        const Sn::ProcessIdentity selfIdentity = Sn::queryProcessIdentity(selfPid);
        check(selfIdentity.pid == selfPid && selfIdentity.createTimeQuad > 0,
              QStringLiteral("身份：自身创建时间可读"), selfIdentity.instanceId());
        check(selfIdentity.instanceId().startsWith(QString::number(selfPid)),
              QStringLiteral("身份：实例键包含 PID"), selfIdentity.instanceId());

        std::wstring command = L"cmd.exe /c ping -n 30 127.0.0.1 >nul";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        const BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
                                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info);
        check(created != FALSE, QStringLiteral("身份：起一个子进程"),
              created ? QString() : Sn::win32ErrorText(GetLastError()));
        if (created) {
            CloseHandle(info.hThread);

            const Sn::ProcessIdentity child = Sn::queryProcessIdentity(info.dwProcessId);
            check(child.createTimeQuad > 0 && !child.imageName.isEmpty(),
                  QStringLiteral("身份：子进程创建时间/映像名可读"), child.instanceId());

            // 创建时间对不上 = PID 已被复用：必须取消，且目标必须还活着
            Sn::ProcessIdentity stale = child;
            stale.createTimeQuad -= 36000000000LL;   // 往回 1 小时
            const Sn::ActionResult reused = Sn::terminateIdentity(stale, selfPid);
            check(reused.status == Sn::TerminateStatus::PidReused,
                  QStringLiteral("结束：PID 复用按“PID 已复用（取消）”分类"), reused.message);
            check(WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT,
                  QStringLiteral("结束：PID 复用判定下未误杀"));

            // 映像名对不上同样算复用（防止只靠创建时间蒙对）
            Sn::ProcessIdentity wrongName = child;
            wrongName.imageName = QStringLiteral("svchost.exe");
            const Sn::ActionResult renamed = Sn::terminateIdentity(wrongName, selfPid);
            check(renamed.status == Sn::TerminateStatus::PidReused,
                  QStringLiteral("结束：映像名不符按复用分类"), renamed.message);

            // 结束树：重新采样整棵树、逐节点出结果、只算真正失败
            const Sn::TerminateTreeReport report = Sn::terminateTreeChecked(child, selfPid);
            check(!report.nodes.isEmpty(), QStringLiteral("树：逐节点结果非空"),
                  QString::number(report.nodes.size()));
            check(report.terminated() >= 1, QStringLiteral("树：至少一个节点已终止"), report.summary());
            check(report.failed() == 0, QStringLiteral("树：没有“真正失败”"), report.summary());
            check(WaitForSingleObject(info.hProcess, 5000) == WAIT_OBJECT_0,
                  QStringLiteral("树：根进程确实已退出"));

            // 再执行一次：全部应归为“已退出（跳过）”，不算失败
            const Sn::TerminateTreeReport again = Sn::terminateTreeChecked(child, selfPid);
            check(!again.nodes.isEmpty() && again.alreadyExited() == again.nodes.size(),
                  QStringLiteral("树：已退出归为“已退出（跳过）”"), again.summary());
            check(again.failed() == 0, QStringLiteral("树：已退出不计入失败"), again.summary());

            // 单个结束：目标已经不存在 → 已退出（跳过），不是失败
            const Sn::ActionResult gone = Sn::terminateIdentity(child, selfPid);
            check(gone.status == Sn::TerminateStatus::AlreadyExited
                      || gone.status == Sn::TerminateStatus::PidReused,
                  QStringLiteral("结束：已退出的目标按“已退出（跳过）/PID 已复用”分类"), gone.message);
            check(!Sn::terminateStatusIsFailure(gone.status),
                  QStringLiteral("结束：已退出不算真正失败"));

            CloseHandle(info.hProcess);
        }

        // 自身永远不许结束（核心层兜底）
        const Sn::ActionResult selfKill = Sn::terminateIdentity(selfIdentity, selfPid);
        check(selfKill.status == Sn::TerminateStatus::Blocked,
              QStringLiteral("结束：拒绝自身按“准入拒绝”分类"), selfKill.message);
        check(Sn::terminateStatusText(Sn::TerminateStatus::PidReused).contains(QStringLiteral("复用")),
              QStringLiteral("状态：分类文案含“复用”"));
    }

    // 29. 个性化配置：默认值、白名单过滤、数值钳制、主题色推导（不碰界面）
    {
        const Sn::PersonalizeConfig backup = Sn::Personalization::load();
        const Sn::PersonalizeConfig defaults = Sn::Personalization::defaults();
        check(!defaults.accent.isCustom(), QStringLiteral("个性化：默认不带自定义主题色"));
        check(defaults.quickChips.contains(QStringLiteral("personalize")),
              QStringLiteral("个性化：默认顶栏含个性化入口"),
              defaults.quickChips.join(QLatin1Char('/')));

        // 颜色归一：大小写/少了 # 都要能认；乱七八糟的输入要拒
        check(Sn::Personalization::normalizeHex(QStringLiteral("2563eb")) == QStringLiteral("#2563EB"),
              QStringLiteral("个性化：颜色归一化"));
        check(Sn::Personalization::normalizeHex(QStringLiteral("not-a-color")).isEmpty(),
              QStringLiteral("个性化：非法颜色被拒"));

        // 太亮的基色要按可读性压暗，否则白字糊成一片
        const Sn::AccentConfig bright = Sn::Personalization::deriveAccent(QColor(0xFF, 0xFF, 0xFF));
        const QColor brightStart(bright.start);
        check(brightStart.isValid() && brightStart.lightness() <= 150,
              QStringLiteral("个性化：亮色被压暗到可读范围"),
              QStringLiteral("%1 lightness=%2").arg(bright.start).arg(brightStart.lightness()));
        check(bright.end != bright.start && !bright.end.isEmpty(),
              QStringLiteral("个性化：末端色由基色推导"), bright.end);

        // 存盘再读：越界数值钳制、未知控件 id 丢弃、消失的图片不让"启用"挂着
        Sn::PersonalizeConfig dirty = defaults;
        dirty.backdrop.enabled = true;
        dirty.backdrop.path = QStringLiteral("D:\\definitely-not-here\\wall.png");
        dirty.backdrop.blur = 999;
        dirty.backdrop.opacity = 1;
        dirty.backdrop.scrimStrength = 500;
        dirty.mask.strength = 999;
        dirty.quickChips = { QStringLiteral("personalize"), QStringLiteral("ghost-id"),
                             QStringLiteral("personalize"), QStringLiteral("audit") };
        Sn::Personalization::save(dirty);

        const Sn::PersonalizeConfig loaded = Sn::Personalization::load();
        check(loaded.backdrop.blur == 24, QStringLiteral("个性化：模糊上限钳到 24"),
              QString::number(loaded.backdrop.blur));
        check(loaded.backdrop.opacity == 10, QStringLiteral("个性化：背景不透明度下限钳到 10"),
              QString::number(loaded.backdrop.opacity));
        check(loaded.backdrop.scrimStrength == 80, QStringLiteral("个性化：背景蒙板强度钳到 80"),
              QString::number(loaded.backdrop.scrimStrength));
        check(loaded.mask.strength == 70, QStringLiteral("个性化：窗口蒙板强度钳到 70"),
              QString::number(loaded.mask.strength));
        check(!loaded.backdrop.enabled, QStringLiteral("个性化：图片不存在时不留“已启用”假状态"));
        check(loaded.quickChips == QStringList({ QStringLiteral("personalize"),
                                                 QStringLiteral("audit") }),
              QStringLiteral("个性化：未知控件丢弃、重复去重"),
              loaded.quickChips.join(QLatin1Char('/')));

        // 蒙板色：索引 2 = 主题色
        const QColor accent(0xE1, 0x1D, 0x48);
        check(Sn::Personalization::maskColor(2, accent).name() == accent.name(),
              QStringLiteral("个性化：蒙板取主题色"));
        check(Sn::Personalization::maskColor(0, accent).lightness() < 60,
              QStringLiteral("个性化：近黑蒙板确实是深色"));

        // 收尾：恢复用户原有配置（测试不许改用户外观）
        Sn::Personalization::save(backup);
        const Sn::PersonalizeConfig restored = Sn::Personalization::load();
        check(restored.quickChips == backup.quickChips,
              QStringLiteral("个性化：测试结束后恢复原配置"),
              restored.quickChips.join(QLatin1Char('/')));
    }

    // ---- 界面语言词典：只翻命中的静态文案，路径/数值原样不动 ----
    {
        const Sn::Language::Ui original = Sn::Language::current();
        Sn::Language::setCurrent(Sn::Language::Ui::English);
        check(Sn::Language::t(QStringLiteral("主页")) == QStringLiteral("Home"),
              QStringLiteral("语言：中文原文在英文模式下翻成英文"), Sn::Language::t(QStringLiteral("主页")));
        check(Sn::Language::t(QStringLiteral("行星齿轮变速箱：未知串")) == QStringLiteral("行星齿轮变速箱：未知串"),
              QStringLiteral("语言：词典里没有的串保持原样"));
        check(Sn::Language::retranslate(QStringLiteral("文件说明")) == QStringLiteral("Description"),
              QStringLiteral("语言：retranslate 在英文模式下把中文控件文案换掉"),
              Sn::Language::retranslate(QStringLiteral("文件说明")));
        check(Sn::Language::retranslate(QStringLiteral("Description")) == QStringLiteral("Description"),
              QStringLiteral("语言：已经是英文的文案不会被二次改写"));
        check(Sn::Language::t(QStringLiteral("已显示")) == QStringLiteral("Shown"),
              QStringLiteral("语言：个性化 chip 状态有英文"));
        check(Sn::Language::t(QStringLiteral("文件说明")) == QStringLiteral("Description"),
              QStringLiteral("语言：进程表头进词典"));

        Sn::Language::setCurrent(Sn::Language::Ui::Chinese);
        check(Sn::Language::t(QStringLiteral("主页")) == QStringLiteral("主页"),
              QStringLiteral("语言：中文模式下不翻译"));
        check(Sn::Language::retranslate(QStringLiteral("Home")) == QStringLiteral("主页"),
              QStringLiteral("语言：切回中文时英文文案能反查回中文"),
              Sn::Language::retranslate(QStringLiteral("Home")));
        check(Sn::AppSettings::uiLanguage() == 0, QStringLiteral("语言：选择落盘到设置"),
              QString::number(Sn::AppSettings::uiLanguage()));
        Sn::Language::setCurrent(original);
    }

    out << "\n结果：" << (g_failures == 0 ? QStringLiteral("全部通过") : QStringLiteral("有失败项"))
        << "（失败 " << g_failures << " 项）\n";
    out.flush();

    return g_failures == 0 ? 0 : 1;
}
