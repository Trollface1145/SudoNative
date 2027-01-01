#include "Core/DriverHost.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include <windows.h>
#include <winioctl.h>

#include "Core/NativeApi.h"
#include "Core/Types.h"
#include "Driver/SnCapture/SnCapturePublic.h"
#include "Driver/SnFlow/SnFlowPublic.h"
#include "Driver/SnStable/SnStablePublic.h"

namespace Sn {

namespace {

struct SideDriverDef {
    const char* id;
    const char* displayName;
    const char* serviceName;
    const char* fileName;
    const wchar_t* devicePath;
    const char* capability;
};

// 全部走同一套“服务注册 → 启动 → 打开设备”通路，和 SudoNativeCore 一致
const SideDriverDef kDrivers[] = {
    { "stable", "SnStable.sys · 稳定性测试驱动", "SnStable", "SnStable.sys", SN_STABLE_WIN32_NAME,
      "内核池分配/释放压测 + 自旋锁竞争压测（真实内核压力源；不提供必然蓝屏的空指针/栈溢出注入）" },
    { "capture", "SnCapture.sys · 网络抓包驱动", "SnCapture", "SnCapture.sys", SN_CAPTURE_WIN32_NAME,
      "WFP 流级抓包：协议、五元组、所属 PID 入环形缓冲；不含报文负载" },
    { "flow", "SnFlow.sys · 流量改写驱动", "SnFlow", "SnFlow.sys", SN_FLOW_WIN32_NAME,
      "WFP 规则阻断：按协议 + 目标端口阻断连接（地址改写需要重注入报文，本版不做）" },
};

const SideDriverDef* findDriver(const QString& id)
{
    for (const SideDriverDef& def : kDrivers) {
        if (id == QLatin1String(def.id))
            return &def;
    }
    return nullptr;
}

QString driverSysPath(const QString& fileName)
{
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appDir + QStringLiteral("/kernel/") + fileName,
        appDir + QLatin1Char('/') + fileName,
    };
    for (const QString& path : candidates) {
        if (QFileInfo::exists(path))
            return QDir::toNativeSeparators(path);
    }
    return QDir::toNativeSeparators(candidates.first());
}

bool queryServiceState(const wchar_t* name, bool* exists, bool* running)
{
    *exists = false;
    *running = false;

    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        return false;

    SC_HANDLE service = OpenServiceW(manager, name, SERVICE_QUERY_STATUS);
    if (!service) {
        CloseServiceHandle(manager);
        return true;   // 管理器能开、服务打不开 => 服务不存在
    }

    *exists = true;
    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;
    if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status),
                             sizeof(status), &needed)) {
        *running = status.dwCurrentState == SERVICE_RUNNING;
    }
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return true;
}

HANDLE openDevice(const wchar_t* path)
{
    return CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                       OPEN_EXISTING, 0, nullptr);
}

KernelAction deviceIoControl(const wchar_t* path, DWORD code, void* inBuffer, DWORD inSize,
                             void* outBuffer, DWORD outSize)
{
    KernelAction result;
    HANDLE device = openDevice(path);
    if (device == INVALID_HANDLE_VALUE) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开设备失败：%1（需要先部署并启动对应驱动）")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }

    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(device, code, inBuffer, inSize, outBuffer, outSize, &returned, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(device);

    if (!ok) {
        result.win32Error = error;
        result.message = QStringLiteral("IOCTL 0x%1 失败：%2").arg(code, 0, 16).arg(win32ErrorText(error));
        return result;
    }
    result.ok = true;
    return result;
}

QString ipv4Text(const UCHAR* bytes)
{
    return QStringLiteral("%1.%2.%3.%4").arg(bytes[0]).arg(bytes[1]).arg(bytes[2]).arg(bytes[3]);
}

} // namespace

QVector<QString> sideDriverIds()
{
    QVector<QString> ids;
    for (const SideDriverDef& def : kDrivers)
        ids << QString::fromLatin1(def.id);
    return ids;
}

SideDriverStatus querySideDriver(const QString& id)
{
    SideDriverStatus status;
    const SideDriverDef* def = findDriver(id);
    if (!def)
        return status;

    status.id = id;
    status.displayName = QString::fromUtf8(def->displayName);
    status.serviceName = QString::fromLatin1(def->serviceName);
    status.fileName = QString::fromLatin1(def->fileName);
    status.sysPath = driverSysPath(status.fileName);
    status.devicePath = QString::fromWCharArray(def->devicePath);
    status.capability = QString::fromUtf8(def->capability);
    status.fileExists = QFileInfo::exists(status.sysPath);

    const std::wstring serviceName = status.serviceName.toStdWString();
    bool exists = false;
    bool running = false;
    queryServiceState(serviceName.c_str(), &exists, &running);
    status.serviceExists = exists;
    status.serviceRunning = running;

    HANDLE device = openDevice(def->devicePath);
    if (device != INVALID_HANDLE_VALUE) {
        status.deviceOpen = true;
        CloseHandle(device);
    }

    if (!status.fileExists)
        status.state = SideDriverState::Missing;
    else if (!status.serviceExists)
        status.state = SideDriverState::NotInstalled;
    else if (!status.serviceRunning)
        status.state = SideDriverState::Stopped;
    else
        status.state = SideDriverState::Running;

    switch (status.state) {
    case SideDriverState::Missing:
        status.detail = QStringLiteral("缺少 %1：需要用 WDK 构建后放到程序目录的 kernel\\ 子目录。")
                            .arg(status.fileName);
        break;
    case SideDriverState::NotInstalled:
        status.detail = QStringLiteral("驱动文件已就位，服务未注册。");
        break;
    case SideDriverState::Stopped:
        status.detail = QStringLiteral("服务已注册但未运行。");
        break;
    case SideDriverState::Running:
        status.detail = status.deviceOpen
                            ? QStringLiteral("驱动已加载，控制设备 %1 可打开。").arg(status.devicePath)
                            : QStringLiteral("服务在运行，但设备打不开（驱动可能初始化失败）。");
        break;
    }
    return status;
}

KernelAction enableSideDriver(const QString& id)
{
    KernelAction result;
    const SideDriverDef* def = findDriver(id);
    if (!def) {
        result.message = QStringLiteral("未知驱动标识：%1").arg(id);
        return result;
    }

    const SideDriverStatus status = querySideDriver(id);
    if (!status.fileExists) {
        result.message = QStringLiteral("找不到驱动文件：%1").arg(status.sysPath);
        return result;
    }
    if (!NativeApi::testSigningEnabled()) {
        result.win32Error = ERROR_INVALID_PARAMETER;
        result.message = QStringLiteral("系统未启用测试签名：测试签名驱动无法加载。"
                                        "以管理员执行 bcdedit /set testsigning on 并重启后再试。");
        return result;
    }

    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!manager) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开服务控制管理器失败（需要管理员权限）：%1")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }

    const std::wstring serviceName = status.serviceName.toStdWString();
    const std::wstring sysPath = status.sysPath.toStdWString();

    SC_HANDLE service = CreateServiceW(manager, serviceName.c_str(), serviceName.c_str(),
                                       SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START,
                                       SERVICE_ERROR_NORMAL, sysPath.c_str(), nullptr, nullptr, nullptr,
                                       nullptr, nullptr);
    if (!service) {
        const DWORD error = GetLastError();
        if (error != ERROR_SERVICE_EXISTS) {
            CloseServiceHandle(manager);
            result.win32Error = error;
            result.message = QStringLiteral("注册服务失败：%1").arg(win32ErrorText(error));
            return result;
        }
        service = OpenServiceW(manager, serviceName.c_str(), SERVICE_ALL_ACCESS);
        if (!service) {
            const DWORD openError = GetLastError();
            CloseServiceHandle(manager);
            result.win32Error = openError;
            result.message = QStringLiteral("打开已存在的服务失败：%1").arg(win32ErrorText(openError));
            return result;
        }
    }

    if (!StartServiceW(service, 0, nullptr)) {
        const DWORD error = GetLastError();
        if (error == ERROR_SERVICE_ALREADY_RUNNING) {
            result.ok = true;
            result.message = QStringLiteral("服务已在运行。");
        } else if (error == 577) {
            result.message = QStringLiteral("签名校验失败（577）：请确认已用测试证书签名且已开启测试签名。");
        } else {
            result.message = QStringLiteral("启动服务失败：%1").arg(win32ErrorText(error));
        }
        CloseServiceHandle(service);
        CloseServiceHandle(manager);
        if (!result.ok)
            result.win32Error = error;
        return result;
    }

    for (int i = 0; i < 20 && !result.ok; ++i) {
        HANDLE device = openDevice(def->devicePath);
        if (device != INVALID_HANDLE_VALUE) {
            CloseHandle(device);
            result.ok = true;
            break;
        }
        Sleep(50);
    }

    CloseServiceHandle(service);
    CloseServiceHandle(manager);

    if (!result.ok) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("服务已启动，但设备打不开：%1").arg(win32ErrorText(result.win32Error));
        return result;
    }
    result.message = QStringLiteral("%1 已加载，控制设备可用。").arg(status.displayName);
    return result;
}

KernelAction disableSideDriver(const QString& id)
{
    KernelAction result;
    const SideDriverDef* def = findDriver(id);
    if (!def) {
        result.message = QStringLiteral("未知驱动标识：%1").arg(id);
        return result;
    }

    const SideDriverStatus status = querySideDriver(id);
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开服务控制管理器失败（需要管理员权限）：%1")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }

    const std::wstring serviceName = status.serviceName.toStdWString();
    SC_HANDLE service = OpenServiceW(manager, serviceName.c_str(),
                                     SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!service) {
        const DWORD error = GetLastError();
        CloseServiceHandle(manager);
        if (error == ERROR_SERVICE_DOES_NOT_EXIST) {
            result.ok = true;
            result.message = QStringLiteral("服务本来就没有注册，无需卸载。");
            return result;
        }
        result.win32Error = error;
        result.message = QStringLiteral("打开服务失败：%1").arg(win32ErrorText(error));
        return result;
    }

    SERVICE_STATUS serviceStatus{};
    ControlService(service, SERVICE_CONTROL_STOP, &serviceStatus);

    const BOOL deleted = DeleteService(service);
    const DWORD deleteError = GetLastError();
    CloseServiceHandle(service);
    CloseServiceHandle(manager);

    if (!deleted && deleteError != ERROR_SERVICE_MARKED_FOR_DELETE) {
        result.win32Error = deleteError;
        result.message = QStringLiteral("删除服务失败：%1（若驱动仍在运行请先停止占用它的程序）")
                             .arg(win32ErrorText(deleteError));
        return result;
    }

    result.ok = true;
    result.message = QStringLiteral("%1 已停止并注销（仍在内存中的对象会在重启后彻底释放）。")
                         .arg(status.displayName);
    return result;
}

// ---------------------------------------------------------------------------
// SnStable
// ---------------------------------------------------------------------------
StablePoolResult runStablePoolStress(quint32 durationMs, quint32 chunks, quint32 chunkSize)
{
    StablePoolResult result;
    SN_STABLE_POOL_REQUEST request{};
    request.DurationMs = durationMs;
    request.ChunkCount = chunks;
    request.ChunkSize = chunkSize;

    SN_STABLE_POOL_RESPONSE response{};
    const KernelAction action = deviceIoControl(SN_STABLE_WIN32_NAME, IOCTL_SN_STABLE_POOL_STRESS, &request,
                                                sizeof(request), &response, sizeof(response));
    result.message = action.message;
    if (!action.ok)
        return result;

    result.ok = response.Status == 0;
    result.rounds = response.Rounds;
    result.allocations = response.Allocations;
    result.frees = response.Frees;
    result.failedAllocations = response.FailedAllocations;
    result.peakBytes = response.PeakBytes;
    result.elapsedMs = response.ElapsedMs;
    if (!result.ok)
        result.message = QStringLiteral("驱动返回 NTSTATUS 0x%1").arg(response.Status, 0, 16);
    else
        result.message = QStringLiteral("内核池压测完成：%1 轮，分配 %2 次 / 释放 %3 次，失败 %4 次，峰值 %5")
                             .arg(result.rounds)
                             .arg(result.allocations)
                             .arg(result.frees)
                             .arg(result.failedAllocations)
                             .arg(result.peakBytes);
    return result;
}

StableSpinResult runStableSpinStress(quint32 threads, quint32 durationMs)
{
    StableSpinResult result;
    SN_STABLE_SPIN_REQUEST request{};
    request.Threads = threads;
    request.DurationMs = durationMs;

    SN_STABLE_SPIN_RESPONSE response{};
    const KernelAction action = deviceIoControl(SN_STABLE_WIN32_NAME, IOCTL_SN_STABLE_SPIN_STRESS, &request,
                                                sizeof(request), &response, sizeof(response));
    result.message = action.message;
    if (!action.ok)
        return result;

    result.ok = response.Status == 0;
    result.threads = response.Threads;
    result.acquires = response.Acquires;
    result.contentions = response.Contentions;
    result.elapsedMs = response.ElapsedMs;
    if (!result.ok)
        result.message = QStringLiteral("驱动返回 NTSTATUS 0x%1").arg(response.Status, 0, 16);
    else
        result.message = QStringLiteral("自旋锁压测完成：%1 线程，成功获取 %2 次，被拒 %3 次")
                             .arg(result.threads)
                             .arg(result.acquires)
                             .arg(result.contentions);
    return result;
}

// ---------------------------------------------------------------------------
// SnFlow
// ---------------------------------------------------------------------------
FlowStatus setFlowRules(const QVector<FlowRule>& rules, bool enabled)
{
    FlowStatus status;
    SN_FLOW_RULES_REQUEST request{};
    request.Enabled = enabled ? 1 : 0;
    request.Count = static_cast<ULONG>(qMin(rules.size(), int(SN_FLOW_MAX_RULES)));
    for (int i = 0; i < request.Count; ++i) {
        request.Rules[i].Protocol = rules.at(i).protocol;
        request.Rules[i].Port = rules.at(i).port;
        request.Rules[i].Action = rules.at(i).block ? SN_FLOW_ACTION_BLOCK : SN_FLOW_ACTION_ALLOW;
    }

    const KernelAction action = deviceIoControl(SN_FLOW_WIN32_NAME, IOCTL_SN_FLOW_SET_RULES, &request,
                                                sizeof(request), nullptr, 0);
    status.message = action.message;
    status.ok = action.ok;
    if (action.ok) {
        status.enabled = enabled;
        status.ruleCount = request.Count;
        status.message = QStringLiteral("规则已下发：%1 条，策略%2。")
                             .arg(request.Count)
                             .arg(enabled ? QStringLiteral("已启用") : QStringLiteral("未启用"));
    }
    return status;
}

FlowStatus clearFlowRules()
{
    FlowStatus status;
    const KernelAction action = deviceIoControl(SN_FLOW_WIN32_NAME, IOCTL_SN_FLOW_CLEAR_RULES, nullptr, 0,
                                                nullptr, 0);
    status.ok = action.ok;
    status.message = action.ok ? QStringLiteral("规则已清空，策略已停用。") : action.message;
    return status;
}

FlowStatus queryFlowStatus()
{
    FlowStatus status;
    SN_FLOW_RESPONSE response{};
    const KernelAction action = deviceIoControl(SN_FLOW_WIN32_NAME, IOCTL_SN_FLOW_STATS, nullptr, 0,
                                                &response, sizeof(response));
    status.message = action.message;
    status.ok = action.ok;
    if (!action.ok)
        return status;

    status.enabled = response.Enabled != 0;
    status.ruleCount = response.RuleCount;
    status.evaluated = response.Evaluated;
    status.blocked = response.Blocked;
    status.message = QStringLiteral("策略%1 · %2 条规则 · 已判定 %3 个连接 · 阻断 %4 个")
                         .arg(status.enabled ? QStringLiteral("启用") : QStringLiteral("停用"))
                         .arg(status.ruleCount)
                         .arg(status.evaluated)
                         .arg(status.blocked);
    return status;
}

// ---------------------------------------------------------------------------
// SnCapture
// ---------------------------------------------------------------------------
CaptureStatus queryCaptureStatus()
{
    CaptureStatus status;
    SN_CAPTURE_INFO info{};
    const KernelAction action = deviceIoControl(SN_CAPTURE_WIN32_NAME, IOCTL_SN_CAPTURE_INFO, nullptr, 0, &info,
                                                sizeof(info));
    status.message = action.message;
    status.ok = action.ok;
    if (!action.ok)
        return status;

    status.running = info.Running != 0;
    status.buffered = info.Buffered;
    status.captured = info.Captured;
    status.dropped = info.Dropped;
    status.message = QStringLiteral("%1 · 缓冲 %2/%3 · 已抓 %4 · 丢弃 %5")
                         .arg(status.running ? QStringLiteral("抓取中") : QStringLiteral("已停止"))
                         .arg(status.buffered)
                         .arg(info.BufferCapacity)
                         .arg(status.captured)
                         .arg(status.dropped);
    return status;
}

CaptureStatus startCapture()
{
    CaptureStatus status;
    const KernelAction action = deviceIoControl(SN_CAPTURE_WIN32_NAME, IOCTL_SN_CAPTURE_START, nullptr, 0,
                                                nullptr, 0);
    status.ok = action.ok;
    status.message = action.ok ? QStringLiteral("抓取已启动（WFP 过滤器已注册）。") : action.message;
    if (action.ok)
        status = queryCaptureStatus();
    return status;
}

CaptureStatus stopCapture()
{
    CaptureStatus status;
    const KernelAction action = deviceIoControl(SN_CAPTURE_WIN32_NAME, IOCTL_SN_CAPTURE_STOP, nullptr, 0,
                                                nullptr, 0);
    status.ok = action.ok;
    status.message = action.ok ? QStringLiteral("抓取已停止，WFP 过滤器已摘除。") : action.message;
    return status;
}

CaptureStatus resetCapture()
{
    CaptureStatus status;
    const KernelAction action = deviceIoControl(SN_CAPTURE_WIN32_NAME, IOCTL_SN_CAPTURE_RESET, nullptr, 0,
                                                nullptr, 0);
    status.ok = action.ok;
    status.message = action.ok ? QStringLiteral("缓冲与计数已清零。") : action.message;
    return status;
}

QVector<CaptureEvent> fetchCaptureEvents(CaptureStatus* status)
{
    QVector<CaptureEvent> events;
    SN_CAPTURE_FETCH_RESPONSE response{};
    const KernelAction action = deviceIoControl(SN_CAPTURE_WIN32_NAME, IOCTL_SN_CAPTURE_FETCH, nullptr, 0,
                                                &response, sizeof(response));
    if (!action.ok) {
        if (status) {
            status->ok = false;
            status->message = action.message;
        }
        return events;
    }

    for (ULONG i = 0; i < response.Count && i < SN_CAPTURE_MAX_FETCH; ++i) {
        const SN_CAPTURE_EVENT& source = response.Events[i];
        CaptureEvent event;
        event.timestamp = source.Timestamp;
        event.protocol = source.Protocol;
        event.processId = source.ProcessId;
        event.localPort = source.LocalPort;
        event.remotePort = source.RemotePort;
        event.localAddress = ipv4Text(source.LocalAddress);
        event.remoteAddress = ipv4Text(source.RemoteAddress);
        events.push_back(event);
    }

    if (status) {
        status->ok = true;
        status->running = response.Running != 0;
        status->message = QStringLiteral("本次取回 %1 条流事件。").arg(events.size());
    }
    return events;
}

} // namespace Sn

