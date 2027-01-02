#include "Core/KernelLink.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include <string>
#include <cstring>

#include <windows.h>
#include <winioctl.h>

#include "Core/NativeApi.h"
#include "Core/Types.h"

namespace Sn {

namespace {

// 与 Driver/SudoNativeCore/Public.h 完全一致
constexpr ULONG kIoctlTerminateProcess =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_WRITE_DATA);

// 与 Driver/SudoNativeCore/Public.h 完全一致（ABI 4）
struct SnTerminateRequest {
    ULONG Pid;
    ULONG Reserved;
    ULONGLONG CreateTimeQuad;
    CHAR ImageName[16];
};

struct SnTerminateResponse {
    LONG Status;
    ULONG TerminatedPid;
    ULONG VerifyFlags;
    ULONG PidReused;
};

constexpr ULONG kVerifyTimeOk = 0x00000001;
constexpr ULONG kVerifyNameOk = 0x00000002;
constexpr ULONG kVerifyPidReused = 0x00000004;
constexpr ULONG kVerifyProtected = 0x00000008;

const wchar_t* kDevicePath = L"\\\\.\\SudoNativeCore";
const wchar_t* kServiceName = L"SudoNativeCore";

// 与 Driver/SudoNativeCore/Public.h 保持一致
constexpr ULONG kIoctlMsrRead =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x810, METHOD_BUFFERED, FILE_ANY_ACCESS);
constexpr ULONG kIoctlMsrWrite =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x811, METHOD_BUFFERED, FILE_WRITE_DATA);
constexpr ULONG kIoctlClockQuery =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x812, METHOD_BUFFERED, FILE_READ_DATA);
constexpr ULONG kIoctlFileDelete =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x813, METHOD_BUFFERED, FILE_WRITE_DATA);
constexpr ULONG kIoctlEnumProcess =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_DATA);

constexpr ULONG kCapEnumProcess = 0x00000008;
constexpr ULONG kCapTerminate = 0x00000001;
constexpr ULONG kCapMsr = 0x00000002;
constexpr ULONG kCapFileDelete = 0x00000004;

// 与 Public.h 完全一致
struct SnProcessEntry {
    ULONG Pid;
    ULONG ParentPid;
    ULONG ThreadCount;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG Flags;
    LONGLONG CreateTimeQuad;
    ULONGLONG Reserved;
    wchar_t ImageName[16];
};

struct SnEnumProcessRequest {
    ULONG StartIndex;
    ULONG MaxEntries;
    ULONG Reserved;
};

struct SnEnumProcessResponseHeader {
    LONG Status;
    ULONG Total;
    ULONG Returned;
    ULONG Reserved;
};

constexpr ULONG kMsrPerfStatus = 0x198;
constexpr ULONG kMsrPerfCtl = 0x199;
constexpr ULONG kMsrHwpCap = 0x770;
constexpr ULONG kMsrHwpRequest = 0x774;

struct SnMsrRequest {
    ULONG MsrIndex;
    ULONG ProcessorNumber;
    ULONGLONG Value;
};

struct SnMsrResponse {
    LONG Status;
    ULONG Reserved;
    ULONGLONG Value;
};

struct SnClockResponse {
    LONG Status;
    ULONG ProcessorCount;
    ULONGLONG PerfStatus;
    ULONGLONG PerfControl;
    ULONGLONG HwpCapabilities;
    ULONGLONG HwpRequest;
    ULONGLONG MaxNonTurboRatio;
    ULONG Flags;      // ABI 5：哪些 MSR 真的可读
    ULONG Reserved;
};

constexpr ULONG kClockFlagPerf = 0x00000001;
constexpr ULONG kClockFlagPerfCtl = 0x00000002;
constexpr ULONG kClockFlagHwp = 0x00000004;

HANDLE openKernelDevice()
{
    return CreateFileW(kDevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       nullptr, OPEN_EXISTING, 0, nullptr);
}

KernelAction msrWrite(ULONG index, ULONGLONG value, ULONG processorNumber)
{
    KernelAction result;
    HANDLE device = openKernelDevice();
    if (device == INVALID_HANDLE_VALUE) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开内核设备失败：%1（需要先部署并启动内核组件）")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }

    SnMsrRequest request{};
    request.MsrIndex = index;
    request.ProcessorNumber = processorNumber;
    request.Value = value;
    SnMsrResponse response{};
    DWORD returned = 0;

    const BOOL ok = DeviceIoControl(device, kIoctlMsrWrite, &request, sizeof(request), &response,
                                    sizeof(response), &returned, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(device);

    if (!ok) {
        result.win32Error = error;
        result.message = QStringLiteral("IOCTL_SN_MSR_WRITE(0x%1) 失败：%2")
                             .arg(index, 0, 16)
                             .arg(win32ErrorText(error));
        return result;
    }
    if (response.Status != 0) {
        result.ntstatus = response.Status;
        result.message = QStringLiteral("驱动拒绝写入 MSR 0x%1：%2")
                             .arg(index, 0, 16)
                             .arg(NativeApi::ntstatusText(response.Status));
        return result;
    }

    result.ok = true;
    result.message = QStringLiteral("已写入 MSR 0x%1 = 0x%2（旧值 0x%3）")
                         .arg(index, 0, 16)
                         .arg(value, 0, 16)
                         .arg(response.Value, 0, 16);
    return result;
}

QString driverPath()
{
    // 依次尝试：exe 同目录、Kernel 子目录、源码树 Driver/build
    const QString base = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir(base).filePath(QStringLiteral("SudoNativeCore.sys")),
        QDir(base).filePath(QStringLiteral("kernel/SudoNativeCore.sys")),
        QDir(base).filePath(QStringLiteral("../../Driver/build/Release/SudoNativeCore.sys")),
    };
    for (const QString& candidate : candidates) {
        if (QFileInfo::exists(candidate))
            return QDir::toNativeSeparators(QFileInfo(candidate).absoluteFilePath());
    }
    return QDir::toNativeSeparators(QFileInfo(candidates.first()).absoluteFilePath());
}

bool queryService(SC_HANDLE manager, bool* exists, bool* running)
{
    *exists = false;
    *running = false;
    SC_HANDLE service = OpenServiceW(manager, kServiceName, SERVICE_QUERY_STATUS);
    if (!service)
        return false;
    *exists = true;
    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;
    if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status),
                             sizeof(status), &needed)) {
        *running = status.dwCurrentState == SERVICE_RUNNING;
    }
    CloseServiceHandle(service);
    return true;
}

} // namespace

QString kernelDriverFileName()
{
    return QStringLiteral("SudoNativeCore.sys");
}

QString kernelServiceName()
{
    return QStringLiteral("SudoNativeCore");
}

KernelStatus queryKernelStatus()
{
    KernelStatus status;
    status.testSigning = NativeApi::testSigningEnabled();
    status.secureBoot = NativeApi::secureBootEnabled();
    status.hvci = NativeApi::hvciEnabled();

    status.sysPath = driverPath();
    status.fileExists = QFileInfo::exists(status.sysPath);

    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (manager) {
        queryService(manager, &status.serviceExists, &status.serviceRunning);
        CloseServiceHandle(manager);
    }

    HANDLE device = CreateFileW(kDevicePath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (device != INVALID_HANDLE_VALUE) {
        status.deviceOpen = true;
        CloseHandle(device);
    }

    if (status.deviceOpen && status.serviceRunning) {
        status.state = KernelComponentState::Running;
        status.detail = QStringLiteral("内核组件已加载，设备 \\Device\\SudoNativeCore 可打开。");
    } else if (status.serviceExists && !status.serviceRunning) {
        status.state = KernelComponentState::Installed;
        status.detail = QStringLiteral("服务已注册但未运行。");
    } else {
        status.state = KernelComponentState::Unavailable;
        if (!status.fileExists) {
            status.detail = QStringLiteral("未找到 %1：本机未编译/未部署内核组件。")
                                .arg(kernelDriverFileName());
        } else if (!status.testSigning) {
            status.detail = QStringLiteral("驱动文件存在，但系统未启用测试签名（bcdedit /set testsigning on）。");
        } else {
            status.detail = QStringLiteral("驱动文件存在但服务未注册，可在“启用内核组件”中注册并启动。");
        }
    }
    return status;
}

KernelAction enableKernelComponent()
{
    KernelAction result;

    const KernelStatus status = queryKernelStatus();
    if (!status.fileExists) {
        result.message = QStringLiteral("找不到 %1，请先按 Docs/KERNEL.md 编译并放到程序目录。")
                             .arg(kernelDriverFileName());
        return result;
    }
    if (!status.testSigning) {
        result.win32Error = ERROR_INVALID_PARAMETER;
        result.message = QStringLiteral("系统未启用测试签名：未签名/测试签名驱动无法加载。"
                                        "请以管理员执行 bcdedit /set testsigning on 后重启，"
                                        "或在 HVCI / Secure Boot 环境下使用正式签名驱动。");
        return result;
    }

    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!manager) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开服务控制管理器失败（需要管理员权限）：%1")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }

    const std::wstring sysPath = status.sysPath.toStdWString();
    SC_HANDLE service = CreateServiceW(manager, kServiceName, kServiceName, SERVICE_ALL_ACCESS,
                                       SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL,
                                       sysPath.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!service) {
        const DWORD error = GetLastError();
        if (error != ERROR_SERVICE_EXISTS) {
            CloseServiceHandle(manager);
            result.win32Error = error;
            result.message = QStringLiteral("注册内核服务失败：%1").arg(win32ErrorText(error));
            return result;
        }
        service = OpenServiceW(manager, kServiceName, SERVICE_ALL_ACCESS);
        if (!service) {
            const DWORD openError = GetLastError();
            CloseServiceHandle(manager);
            result.win32Error = openError;
            result.message = QStringLiteral("打开已存在的内核服务失败：%1").arg(win32ErrorText(openError));
            return result;
        }
    }

    if (!StartServiceW(service, 0, nullptr)) {
        const DWORD error = GetLastError();
        CloseServiceHandle(service);
        CloseServiceHandle(manager);
        result.win32Error = error;
        if (error == ERROR_SERVICE_ALREADY_RUNNING) {
            result.ok = true;
            result.message = QStringLiteral("内核组件已在运行。");
        } else if (error == 577) {
            result.message = QStringLiteral("驱动签名校验失败（错误 577）：请启用测试签名或使用正式签名驱动。");
        } else {
            result.message = QStringLiteral("启动内核服务失败：%1").arg(win32ErrorText(error));
        }
        return result;
    }

    // 等待设备可打开
    for (int i = 0; i < 20; ++i) {
        HANDLE device = CreateFileW(kDevicePath, GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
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
        result.message = QStringLiteral("服务已启动，但设备对象无法打开：%1")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }
    result.message = QStringLiteral("内核组件已加载并可通过白名单 IOCTL 访问。");
    return result;
}

KernelAction disableKernelComponent()
{
    KernelAction result;

    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开服务控制管理器失败：%1").arg(win32ErrorText(result.win32Error));
        return result;
    }

    SC_HANDLE service = OpenServiceW(manager, kServiceName, SERVICE_STOP | DELETE | SERVICE_QUERY_STATUS);
    if (!service) {
        const DWORD error = GetLastError();
        CloseServiceHandle(manager);
        if (error == ERROR_SERVICE_DOES_NOT_EXIST) {
            result.ok = true;
            result.message = QStringLiteral("内核服务本来就不存在。");
            return result;
        }
        result.win32Error = error;
        result.message = QStringLiteral("打开内核服务失败：%1").arg(win32ErrorText(error));
        return result;
    }

    SERVICE_STATUS status{};
    if (!ControlService(service, SERVICE_CONTROL_STOP, &status)) {
        const DWORD error = GetLastError();
        if (error != ERROR_SERVICE_NOT_ACTIVE) {
            result.win32Error = error;
            result.message = QStringLiteral("停止内核服务失败：%1").arg(win32ErrorText(error));
            CloseServiceHandle(service);
            CloseServiceHandle(manager);
            return result;
        }
    }

    if (!DeleteService(service)) {
        const DWORD error = GetLastError();
        result.win32Error = error;
        result.message = QStringLiteral("删除内核服务失败：%1").arg(win32ErrorText(error));
        CloseServiceHandle(service);
        CloseServiceHandle(manager);
        return result;
    }

    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    result.ok = true;
    result.message = QStringLiteral("内核组件已停止并注销。");
    return result;
}

KernelAction kernelTerminateProcess(const KernelTerminateTarget& target)
{
    KernelAction result;

    HANDLE device = CreateFileW(kDevicePath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开内核组件设备失败：%1").arg(win32ErrorText(result.win32Error));
        return result;
    }

    SnTerminateRequest request{};
    request.Pid = target.pid;
    request.CreateTimeQuad = target.createTimeQuad > 0 ? ULONGLONG(target.createTimeQuad) : 0ULL;
    // 映像名只取短名，最多 15 个 ASCII/ANSI 字符（驱动侧按 ANSI 短名比较）
    if (!target.imageName.isEmpty()) {
        const QByteArray name = QFileInfo(target.imageName).fileName().toLatin1().left(15);
        memcpy(request.ImageName, name.constData(), size_t(name.size()));
        request.ImageName[name.size()] = '\0';
    }

    SnTerminateResponse response{};
    DWORD returned = 0;

    const BOOL ok = DeviceIoControl(device, kIoctlTerminateProcess, &request, sizeof(request), &response,
                                    sizeof(response), &returned, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(device);

    if (!ok) {
        result.win32Error = error;
        result.message = QStringLiteral("IOCTL_SN_TERMINATE_PROCESS 失败：%1").arg(win32ErrorText(error));
        return result;
    }

    result.ntstatus = response.Status;
    result.verifyFlags = response.VerifyFlags;
    if (response.PidReused != 0 || (response.VerifyFlags & kVerifyPidReused) != 0) {
        result.win32Error = ERROR_INVALID_PARAMETER;
        result.message = QStringLiteral(
            "内核拒绝：PID %1 已复用（创建时间/映像名与界面里的目标不符），未执行任何终止。")
                             .arg(response.TerminatedPid);
        return result;
    }

    if (response.Status == 0) {
        result.ok = true;
        QString verified;
        if ((response.VerifyFlags & kVerifyTimeOk) != 0)
            verified += QStringLiteral("创建时间");
        if ((response.VerifyFlags & kVerifyNameOk) != 0)
            verified += verified.isEmpty() ? QStringLiteral("映像名") : QStringLiteral(" + 映像名");
        result.message = QStringLiteral("Ring 0 已终止 PID %1，并确认其退出（已核对 %2）。")
                             .arg(response.TerminatedPid)
                             .arg(verified.isEmpty() ? QStringLiteral("准入白名单") : verified);
    } else if (static_cast<quint32>(response.Status) == 0x00000102u) { // STATUS_TIMEOUT
        result.win32Error = ERROR_TIMEOUT;
        result.message = QStringLiteral(
            "Ring 0 已下发终止（PID %1），但 1 秒内未确认退出：目标可能卡在内核态或正在收尾。"
            "这不是“成功”，稍后刷新进程表核对。")
                             .arg(response.TerminatedPid);
    } else if (static_cast<quint32>(response.Status) == 0xC0000022u
               && (response.VerifyFlags & kVerifyProtected) != 0) {
        result.win32Error = ERROR_ACCESS_DENIED;
        result.message = QStringLiteral(
            "目标 PID %1 是受保护进程（PPL / PPL 轻量级），内核按保护策略拒绝终止。"
            "任务管理器对同一目标同样只能报“拒绝访问”，这不是 SudoNative 的 bug，"
            "也不提供任何绕过手段。")
                             .arg(response.TerminatedPid);
    } else if (static_cast<quint32>(response.Status) == 0xC00000BBu) { // STATUS_NOT_SUPPORTED
        result.message =
            QStringLiteral("内核组件不支持创建时间校验（ABI 低于 4，PID %1 未终止）。"
                           "请重新构建并部署 SudoNativeCore.sys。")
                .arg(response.TerminatedPid);
    } else if (static_cast<quint32>(response.Status) == 0xC0000022u) {
        result.win32Error = ERROR_ACCESS_DENIED;
        result.message = QStringLiteral("内核返回“拒绝访问”（PID %1）：目标不可终止（系统保护或关键进程）。")
                             .arg(response.TerminatedPid);
    } else {
        result.message = QStringLiteral("内核返回 NTSTATUS %1（PID %2）。")
                             .arg(NativeApi::ntstatusText(response.Status))
                             .arg(response.TerminatedPid);
    }
    return result;
}

bool kernelProcessIdentity(quint32 pid, qint64* createTimeQuad, QString* imageName)
{
    if (pid == 0)
        return false;

    const KernelProcessList list = kernelEnumerateProcesses(8192);
    if (!list.ok)
        return false;

    for (const KernelProcessEntry& entry : list.processes) {
        if (entry.pid != pid)
            continue;
        if (createTimeQuad)
            *createTimeQuad = entry.createTimeQuad;
        if (imageName)
            *imageName = entry.imageName;
        return entry.createTimeQuad != 0;
    }
    return false;
}

namespace {

// 与 Driver/SudoNativeCore/Public.h 一致的变长删除请求头
struct SnFileDeleteHeader {
    ULONG PathLengthBytes;
    ULONG Flags;
};

struct SnFileDeleteResponse {
    LONG Status;
    ULONG Deleted;
    ULONG Reserved;
};

} // namespace

KernelProcessList kernelEnumerateProcesses(quint32 maxEntries)
{
    KernelProcessList list;

    HANDLE device = CreateFileW(kDevicePath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) {
        list.win32Error = GetLastError();
        list.message = QStringLiteral("内核组件未就绪：%1").arg(win32ErrorText(list.win32Error));
        return list;
    }

    constexpr ULONG kPage = 128;
    QVector<BYTE> buffer(qsizetype(sizeof(SnEnumProcessResponseHeader) + kPage * sizeof(SnProcessEntry)));
    ULONG startIndex = 0;

    while (list.processes.size() < qint64(maxEntries)) {
        SnEnumProcessRequest request{};
        request.StartIndex = startIndex;
        request.MaxEntries = kPage;

        DWORD returned = 0;
        const BOOL ok = DeviceIoControl(device, kIoctlEnumProcess, &request, sizeof(request), buffer.data(),
                                        ULONG(buffer.size()), &returned, nullptr);
        if (!ok) {
            list.win32Error = GetLastError();
            list.message = QStringLiteral("IOCTL_SN_ENUM_PROCESS 失败：%1").arg(win32ErrorText(list.win32Error));
            CloseHandle(device);
            return list;
        }
        if (returned < sizeof(SnEnumProcessResponseHeader)) {
            list.message = QStringLiteral("内核返回长度异常（%1 字节）。").arg(returned);
            CloseHandle(device);
            return list;
        }

        const auto* header = reinterpret_cast<const SnEnumProcessResponseHeader*>(buffer.constData());
        list.ntstatus = header->Status;
        list.total = header->Total;
        if (header->Status != 0) {
            list.message = QStringLiteral("内核枚举失败：NTSTATUS %1")
                               .arg(NativeApi::ntstatusText(header->Status));
            CloseHandle(device);
            return list;
        }

        const ULONG available =
            (returned - ULONG(sizeof(SnEnumProcessResponseHeader))) / ULONG(sizeof(SnProcessEntry));
        const auto* entries = reinterpret_cast<const SnProcessEntry*>(
            buffer.constData() + sizeof(SnEnumProcessResponseHeader));
        for (ULONG index = 0; index < header->Returned && index < available; ++index) {
            const SnProcessEntry& entry = entries[index];
            KernelProcessEntry item;
            item.pid = entry.Pid;
            item.parentPid = entry.ParentPid;
            item.threadCount = entry.ThreadCount;
            item.handleCount = entry.HandleCount;
            item.sessionId = entry.SessionId;
            item.flags = entry.Flags;
            item.createTimeQuad = entry.CreateTimeQuad;
            item.imageName = QString::fromWCharArray(entry.ImageName);
            list.processes.push_back(item);
            if (qint64(list.processes.size()) >= qint64(maxEntries))
                break;
        }

        if (header->Returned == 0)
            break;
        startIndex += header->Returned;
        if (startIndex >= header->Total)
            break;
    }

    CloseHandle(device);
    list.available = true;
    list.ok = true;
    list.message = QStringLiteral("内核枚举 %1 / %2 个进程。").arg(list.processes.size()).arg(list.total);
    return list;
}

KernelAction deleteFileAtKernel(const QString& path)
{
    KernelAction result;

    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        result.message = QStringLiteral("路径为空，无法交给内核删除。");
        return result;
    }

    HANDLE device = openKernelDevice();
    if (device == INVALID_HANDLE_VALUE) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开内核设备失败：%1（需要先部署并启动内核组件）")
                             .arg(win32ErrorText(result.win32Error));
        return result;
    }

    const QString native = QDir::toNativeSeparators(trimmed);
    QByteArray pathUtf16(reinterpret_cast<const char*>(native.utf16()), native.size() * 2);

    QByteArray request;
    request.resize(static_cast<int>(sizeof(SnFileDeleteHeader)) + pathUtf16.size() + 2);
    auto* header = reinterpret_cast<SnFileDeleteHeader*>(request.data());
    header->PathLengthBytes = static_cast<ULONG>(pathUtf16.size());
    header->Flags = 0;
    memcpy(request.data() + sizeof(SnFileDeleteHeader), pathUtf16.constData(),
           static_cast<size_t>(pathUtf16.size()));
    request[request.size() - 2] = '\0';
    request[request.size() - 1] = '\0';

    SnFileDeleteResponse response{};
    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(device, kIoctlFileDelete, request.data(),
                                    static_cast<DWORD>(request.size()), &response, sizeof(response),
                                    &returned, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(device);

    if (!ok) {
        result.win32Error = error;
        result.message = QStringLiteral("IOCTL_SN_FILE_DELETE 失败：%1").arg(win32ErrorText(error));
        return result;
    }

    result.ntstatus = response.Status;
    if (response.Status == 0 && response.Deleted != 0) {
        result.ok = true;
        result.message = QStringLiteral("已通过内核句柄标记删除：%1").arg(native);
    } else {
        result.message = QStringLiteral("内核拒绝删除：NTSTATUS %1（%2）")
                             .arg(NativeApi::ntstatusText(response.Status))
                             .arg(native);
    }
    return result;
}

CpuClockSnapshot queryCpuClock()
{
    CpuClockSnapshot snapshot;

    HANDLE device = openKernelDevice();
    if (device == INVALID_HANDLE_VALUE) {
        snapshot.message = QStringLiteral("打开内核设备失败：%1（需要先部署并启动内核组件）")
                               .arg(win32ErrorText(GetLastError()));
        return snapshot;
    }

    SnClockResponse response{};
    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(device, kIoctlClockQuery, nullptr, 0, &response, sizeof(response),
                                    &returned, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(device);

    if (!ok) {
        snapshot.message = QStringLiteral("IOCTL_SN_CPU_CLOCK_QUERY 失败：%1").arg(win32ErrorText(error));
        return snapshot;
    }

    snapshot.ok = true;
    snapshot.processorCount = response.ProcessorCount;
    snapshot.perfStatus = response.PerfStatus;
    snapshot.perfControl = response.PerfControl;
    snapshot.hwpCapabilities = response.HwpCapabilities;
    snapshot.hwpRequest = response.HwpRequest;
    snapshot.maxNonTurboRatio = response.MaxNonTurboRatio;

    // ABI 5 起驱动会明确说"哪些 MSR 本机存在"。老驱动不计标志位（那时读不存在的 MSR
    // 会直接蓝屏），这里退回按字段是否非 0 判断，绝不当成"支持"。
    const bool haveFlags = response.Flags != 0;
    snapshot.perfSupported = haveFlags ? ((response.Flags & kClockFlagPerf) != 0)
                                       : (response.PerfStatus != 0);
    snapshot.perfCtlSupported = haveFlags ? ((response.Flags & kClockFlagPerfCtl) != 0)
                                         : (response.PerfControl != 0);
    snapshot.hwpSupported = haveFlags ? ((response.Flags & kClockFlagHwp) != 0)
                                      : (response.HwpCapabilities != 0 && response.HwpRequest != 0);

    if (!snapshot.perfSupported) {
        snapshot.message = QStringLiteral("本机 CPU 没有 IA32_PERF_STATUS（0x198）：不是 Intel，"
                                          "或内核组件版本过旧；频率写入已禁用。");
    } else if (!snapshot.hwpSupported) {
        snapshot.message = QStringLiteral("已读取 %1 个处理器；本机 CPU 不支持 HWP（Skylake 之前，"
                                          "如 Haswell），HWP 写入已禁用，只用 IA32_PERF_CTL。")
                               .arg(response.ProcessorCount);
    } else {
        snapshot.message = QStringLiteral("已从内核身份读取 %1 个处理器的频率寄存器").arg(response.ProcessorCount);
    }
    return snapshot;
}

KernelAction writePerfControl(quint64 value, quint32 processorNumber)
{
    return msrWrite(kMsrPerfCtl, value, processorNumber);
}

KernelAction writeHwpRequest(quint64 value, quint32 processorNumber)
{
    return msrWrite(kMsrHwpRequest, value, processorNumber);
}

} // namespace Sn
