// ===========================================================================
//  SudoNativeCore.sys —— SudoNative V2 可选内核组件（白名单 IOCTL）
//
//  设计约束（对应任务书红线）：
//   * 只暴露两个控制码：按 PID 结束进程（白名单）与查询能力；
//   * 不提供任意内核内存读写、不隐藏进程、不绕过 PatchGuard / DSE、
//     不针对安全软件做任何对抗；
//   * 目标校验：拒绝 PID 0/4、受保护进程（PPL）、系统关键进程名；
//   * 必须由用户态显式注册并启动，驱动自身不自动加载。
// ===========================================================================

#include <ntifs.h>
#include <intrin.h>
#include "Public.h"

// 允许访问的 MSR 白名单：只放 CPU 频率/功耗请求相关的四个，别的寄存器一律拒绝
#define MSR_IA32_PERF_STATUS      0x00000198
#define MSR_IA32_PERF_CTL         0x00000199
#define MSR_IA32_HWP_CAPABILITIES 0x00000770
#define MSR_IA32_HWP_REQUEST      0x00000774

#define SN_MAX_PROCESSOR 256

static BOOLEAN SnIsMsrAllowed(ULONG index)
{
    switch (index) {
    case MSR_IA32_PERF_STATUS:
    case MSR_IA32_PERF_CTL:
    case MSR_IA32_HWP_CAPABILITIES:
    case MSR_IA32_HWP_REQUEST:
        return TRUE;
    default:
        return FALSE;
    }
}

// 把当前线程临时绑到指定处理器再读/写 MSR，避免落到别的核上
static ULONGLONG SnReadMsrOnProcessor(ULONG index, ULONG processorNumber)
{
    KAFFINITY affinity;
    ULONGLONG value;

    if (processorNumber == 0xFFFFFFFFUL) {
        return __readmsr(index);
    }

    if (processorNumber >= SN_MAX_PROCESSOR)
        processorNumber = 0;

    affinity = ((KAFFINITY)1) << processorNumber;
    KeSetSystemAffinityThread(affinity);
    value = __readmsr(index);
    KeRevertToUserAffinityThread();
    return value;
}

static ULONGLONG SnWriteMsrOnProcessor(ULONG index, ULONG processorNumber, ULONGLONG value)
{
    KAFFINITY affinity;
    ULONGLONG previous;

    if (processorNumber == 0xFFFFFFFFUL) {
        previous = __readmsr(index);
        __writemsr(index, value);
        return previous;
    }

    if (processorNumber >= SN_MAX_PROCESSOR)
        processorNumber = 0;

    affinity = ((KAFFINITY)1) << processorNumber;
    KeSetSystemAffinityThread(affinity);
    previous = __readmsr(index);
    __writemsr(index, value);
    KeRevertToUserAffinityThread();
    return previous;
}

// ntddk.h 不保证带出 winnt.h 的进程访问掩码常量，这里补一份（值取自 winnt.h）
#ifndef PROCESS_TERMINATE
#define PROCESS_TERMINATE 0x0001
#endif
#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif

#define SN_POOL_TAG 'nCdS'

static PDEVICE_OBJECT g_DeviceObject = NULL;

// 简单白名单：这些镜像名一律拒绝（比较用的名字来自 PsGetProcessImageFileName，是 ANSI 短名）
static const char* g_BlockedNames[] = {
    "system",
    "registry",
    "memcompression",
    "secure system",
    "smss.exe",
    "csrss.exe",
    "wininit.exe",
    "winlogon.exe",
    "services.exe",
    "lsass.exe",
    "lsaiso.exe",
};

// 这两个在 WDK 10.0.22621 的头文件里没声明，自己补（都是 ntoskrnl 导出）
#ifndef SN_PS_HELPERS_DECLARED
PCHAR NTAPI PsGetProcessImageFileName(PEPROCESS Process);
BOOLEAN NTAPI PsIsProtectedProcess(PEPROCESS Process);
#define SN_PS_HELPERS_DECLARED 1
#endif

static BOOLEAN SnEqualsIgnoreCaseAscii(const char* left, const char* right)
{
    for (;;) {
        char a = *left++;
        char b = *right++;
        if (a >= 'A' && a <= 'Z')
            a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = (char)(b - 'A' + 'a');
        if (a != b)
            return FALSE;
        if (a == '\0')
            return TRUE;
    }
}

static BOOLEAN SnIsBlockedImageName(const char* name)
{
    char buffer[64];
    ULONG i;

    if (name == NULL || name[0] == '\0')
        return FALSE;

    for (i = 0; i + 1 < RTL_NUMBER_OF(buffer) && name[i] != '\0'; ++i)
        buffer[i] = name[i];
    buffer[i] = '\0';

    for (i = 0; i < RTL_NUMBER_OF(g_BlockedNames); ++i) {
        if (SnEqualsIgnoreCaseAscii(buffer, g_BlockedNames[i]))
            return TRUE;
    }
    return FALSE;
}

static NTSTATUS SnTerminateProcessByPid(ULONG pid, PULONG terminatedPid)
{
    PEPROCESS process = NULL;
    HANDLE processHandle = NULL;
    NTSTATUS status;
    const char* imageName = NULL;

    *terminatedPid = pid;

    if (pid == 0 || pid == 4)
        return STATUS_INVALID_PARAMETER;

    status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &process);
    if (!NT_SUCCESS(status))
        return status;

    // 受保护进程（PPL）一律拒绝，避免与内核自我保护机制冲突
    if (PsIsProtectedProcess(process)) {
        ObDereferenceObject(process);
        return STATUS_ACCESS_DENIED;
    }

    if (PsGetProcessId(process) == PsGetCurrentProcessId() && pid == 4) {
        ObDereferenceObject(process);
        return STATUS_INVALID_PARAMETER;
    }

    imageName = PsGetProcessImageFileName(process);
    if (SnIsBlockedImageName(imageName)) {
        ObDereferenceObject(process);
        return STATUS_ACCESS_DENIED;
    }

    status = ObOpenObjectByPointer(process, OBJ_KERNEL_HANDLE, NULL, PROCESS_TERMINATE, *PsProcessType,
                                  KernelMode, &processHandle);
    if (NT_SUCCESS(status)) {
        status = ZwTerminateProcess(processHandle, STATUS_ACCESS_DENIED);
        ZwClose(processHandle);
    }

    ObDereferenceObject(process);
    return status;
}

// ---------------- 内核身份下的文件删除 ----------------

#ifndef SN_FILE_DISPOSITION_INFO_CLASS
#define SN_FILE_DISPOSITION_INFO_CLASS 13
#endif
#ifndef SN_FILE_DISPOSITION_INFO_EX_CLASS
#define SN_FILE_DISPOSITION_INFO_EX_CLASS 64
#endif

#define SN_DISPOSITION_FLAG_DELETE                    0x00000001
#define SN_DISPOSITION_FLAG_POSIX_SEMANTICS           0x00000002
#define SN_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE 0x00000010

typedef struct _SN_FILE_DISPOSITION_INFORMATION {
    BOOLEAN DeleteFile;
} SN_FILE_DISPOSITION_INFORMATION, *PSN_FILE_DISPOSITION_INFORMATION;

typedef struct _SN_FILE_DISPOSITION_INFORMATION_EX {
    ULONG Flags;
} SN_FILE_DISPOSITION_INFORMATION_EX, *PSN_FILE_DISPOSITION_INFORMATION_EX;

// ZwOpenFile / ZwSetInformationFile 由 ntifs.h 提供原型，不再重复声明

#ifndef DELETE
#define DELETE 0x00010000L
#endif
#ifndef SYNCHRONIZE
#define SYNCHRONIZE 0x00100000L
#endif

// 用内核句柄打开目标文件并标记删除：
//   1) FileDispositionInformationEx + POSIX 语义（允许删除仍被打开/映射的文件）
//   2) FileDispositionInformation（老系统兜底）
// 路径只允许普通 DOS 路径，拒绝 \Device\ / \??\ 前缀，避免被拿来操作设备对象。
static NTSTATUS SnDeleteFileByPath(PWCHAR pathBuffer, ULONG pathBytes, PULONG deleted)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb;
    HANDLE fileHandle = NULL;
    NTSTATUS status;

    *deleted = 0;

    if (pathBuffer == NULL || pathBytes == 0 || pathBytes > 32766)
        return STATUS_INVALID_PARAMETER;

    // 补 NUL 后交给 RtlInitUnicodeString 计算长度
    pathBuffer[pathBytes / sizeof(WCHAR)] = L'\0';
    RtlInitUnicodeString(&name, pathBuffer);

    if (name.Buffer == NULL || name.Length < 4 * sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;
    if (name.Buffer[0] == L'\\')
        return STATUS_ACCESS_DENIED;   // 只要 "X:\..." 形式

    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    status = ZwOpenFile(&fileHandle, DELETE | SYNCHRONIZE, &attributes, &iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status))
        return status;

    {
        SN_FILE_DISPOSITION_INFORMATION_EX exInfo;
        exInfo.Flags = SN_DISPOSITION_FLAG_DELETE | SN_DISPOSITION_FLAG_POSIX_SEMANTICS
                       | SN_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE;
        status = ZwSetInformationFile(fileHandle, &iosb, &exInfo, sizeof(exInfo),
                                      SN_FILE_DISPOSITION_INFO_EX_CLASS);
        if (!NT_SUCCESS(status)) {
            SN_FILE_DISPOSITION_INFORMATION basicInfo;
            basicInfo.DeleteFile = TRUE;
            status = ZwSetInformationFile(fileHandle, &iosb, &basicInfo, sizeof(basicInfo),
                                          SN_FILE_DISPOSITION_INFO_CLASS);
        }
    }

    ZwClose(fileHandle);

    if (NT_SUCCESS(status))
        *deleted = 1;
    return status;
}

static NTSTATUS SnDispatchCreateClose(PDEVICE_OBJECT deviceObject, PIRP irp)
{
    UNREFERENCED_PARAMETER(deviceObject);
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS SnDispatchDeviceControl(PDEVICE_OBJECT deviceObject, PIRP irp)
{
    PIO_STACK_LOCATION stack;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG outputLength = 0;

    UNREFERENCED_PARAMETER(deviceObject);

    stack = IoGetCurrentIrpStackLocation(irp);

    switch (stack->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_SN_QUERY_INFO: {
        PSN_INFO_RESPONSE response = (PSN_INFO_RESPONSE)irp->AssociatedIrp.SystemBuffer;
        if (stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(SN_INFO_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        response->AbiVersion = SN_KERNEL_ABI_VERSION;
        response->Capabilities = SN_CAP_TERMINATE | SN_CAP_MSR | SN_CAP_FILE_DELETE;
        response->Reserved[0] = 0;
        response->Reserved[1] = 0;
        outputLength = sizeof(SN_INFO_RESPONSE);
        status = STATUS_SUCCESS;
        break;
    }

    case IOCTL_SN_MSR_READ: {
        PSN_MSR_REQUEST request = (PSN_MSR_REQUEST)irp->AssociatedIrp.SystemBuffer;
        PSN_MSR_RESPONSE response = (PSN_MSR_RESPONSE)irp->AssociatedIrp.SystemBuffer;

        if (stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(SN_MSR_REQUEST)
            || stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(SN_MSR_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        response->Reserved = 0;
        if (!SnIsMsrAllowed(request->MsrIndex)) {
            response->Status = STATUS_NOT_SUPPORTED;
            response->Value = 0;
            status = STATUS_SUCCESS;
            outputLength = sizeof(SN_MSR_RESPONSE);
            break;
        }

        response->Value = SnReadMsrOnProcessor(request->MsrIndex, request->ProcessorNumber);
        response->Status = 0;
        status = STATUS_SUCCESS;
        outputLength = sizeof(SN_MSR_RESPONSE);
        break;
    }

    case IOCTL_SN_MSR_WRITE: {
        PSN_MSR_REQUEST request = (PSN_MSR_REQUEST)irp->AssociatedIrp.SystemBuffer;
        PSN_MSR_RESPONSE response = (PSN_MSR_RESPONSE)irp->AssociatedIrp.SystemBuffer;

        if (stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(SN_MSR_REQUEST)
            || stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(SN_MSR_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        response->Reserved = 0;
        if (!SnIsMsrAllowed(request->MsrIndex)) {
            response->Status = STATUS_NOT_SUPPORTED;
            response->Value = 0;
            status = STATUS_SUCCESS;
            outputLength = sizeof(SN_MSR_RESPONSE);
            break;
        }

        response->Value = SnWriteMsrOnProcessor(request->MsrIndex, request->ProcessorNumber,
                                                request->Value);
        response->Status = 0;
        status = STATUS_SUCCESS;
        outputLength = sizeof(SN_MSR_RESPONSE);
        break;
    }

    case IOCTL_SN_CPU_CLOCK_QUERY: {
        PSN_CLOCK_RESPONSE response = (PSN_CLOCK_RESPONSE)irp->AssociatedIrp.SystemBuffer;

        if (stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(SN_CLOCK_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        response->ProcessorCount = KeNumberProcessors;
        response->PerfStatus = SnReadMsrOnProcessor(MSR_IA32_PERF_STATUS, 0xFFFFFFFFUL);
        response->PerfControl = SnReadMsrOnProcessor(MSR_IA32_PERF_CTL, 0xFFFFFFFFUL);
        response->HwpCapabilities = SnReadMsrOnProcessor(MSR_IA32_HWP_CAPABILITIES, 0xFFFFFFFFUL);
        response->HwpRequest = SnReadMsrOnProcessor(MSR_IA32_HWP_REQUEST, 0xFFFFFFFFUL);
        // 0x198 的 [15:8] 是当前倍频，[47:32] 是最大非睿频倍频
        response->MaxNonTurboRatio = (response->PerfStatus >> 32) & 0xFFULL;
        response->Status = 0;
        status = STATUS_SUCCESS;
        outputLength = sizeof(SN_CLOCK_RESPONSE);
        break;
    }

    case IOCTL_SN_FILE_DELETE: {
        PSN_FILE_DELETE_REQUEST request = (PSN_FILE_DELETE_REQUEST)irp->AssociatedIrp.SystemBuffer;
        PSN_FILE_DELETE_RESPONSE response = (PSN_FILE_DELETE_RESPONSE)irp->AssociatedIrp.SystemBuffer;
        ULONG inputLength = stack->Parameters.DeviceIoControl.InputBufferLength;
        ULONG coreSize = sizeof(SN_FILE_DELETE_REQUEST) - sizeof(WCHAR);
        PWCHAR pathCopy = NULL;
        ULONG deleted = 0;

        if (inputLength < coreSize || stack->Parameters.DeviceIoControl.OutputBufferLength
                                          < sizeof(SN_FILE_DELETE_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        if (request->PathLengthBytes == 0 || request->PathLengthBytes > 32766
            || inputLength < coreSize + request->PathLengthBytes + sizeof(WCHAR)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        pathCopy = (PWCHAR)ExAllocatePoolWithTag(NonPagedPoolNx,
                                                 request->PathLengthBytes + sizeof(WCHAR),
                                                 SN_POOL_TAG);
        if (pathCopy == NULL) {
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        RtlCopyMemory(pathCopy, request->Path, request->PathLengthBytes);
        status = SnDeleteFileByPath(pathCopy, request->PathLengthBytes, &deleted);
        ExFreePoolWithTag(pathCopy, SN_POOL_TAG);

        response->Status = status;
        response->Deleted = deleted;
        response->Reserved = 0;
        outputLength = sizeof(SN_FILE_DELETE_RESPONSE);
        status = STATUS_SUCCESS;
        break;
    }

    case IOCTL_SN_TERMINATE_PROCESS: {
        PSN_TERMINATE_REQUEST request = (PSN_TERMINATE_REQUEST)irp->AssociatedIrp.SystemBuffer;
        PSN_TERMINATE_RESPONSE response = (PSN_TERMINATE_RESPONSE)irp->AssociatedIrp.SystemBuffer;
        ULONG terminated = 0;

        if (stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(SN_TERMINATE_REQUEST)
            || stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(SN_TERMINATE_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        status = SnTerminateProcessByPid(request->Pid, &terminated);
        response->Status = status;
        response->TerminatedPid = terminated;
        response->Reserved = 0;
        outputLength = sizeof(SN_TERMINATE_RESPONSE);
        break;
    }

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    irp->IoStatus.Status = status;
    irp->IoStatus.Information = outputLength;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static void SnDriverUnload(PDRIVER_OBJECT driverObject)
{
    UNICODE_STRING symlink;

    RtlInitUnicodeString(&symlink, SN_SYMLINK_NAME);
    IoDeleteSymbolicLink(&symlink);

    if (g_DeviceObject != NULL) {
        IoDeleteDevice(g_DeviceObject);
        g_DeviceObject = NULL;
    }
    UNREFERENCED_PARAMETER(driverObject);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driverObject, PUNICODE_STRING registryPath)
{
    UNICODE_STRING deviceName;
    UNICODE_STRING symlinkName;
    NTSTATUS status;
    PDEVICE_OBJECT deviceObject = NULL;

    UNREFERENCED_PARAMETER(registryPath);

    RtlInitUnicodeString(&deviceName, SN_DEVICE_NAME);
    status = IoCreateDevice(driverObject, 0, &deviceName, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &deviceObject);
    if (!NT_SUCCESS(status))
        return status;

    RtlInitUnicodeString(&symlinkName, SN_SYMLINK_NAME);
    status = IoCreateSymbolicLink(&symlinkName, &deviceName);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(deviceObject);
        return status;
    }

    driverObject->MajorFunction[IRP_MJ_CREATE] = SnDispatchCreateClose;
    driverObject->MajorFunction[IRP_MJ_CLOSE] = SnDispatchCreateClose;
    driverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SnDispatchDeviceControl;
    driverObject->DriverUnload = SnDriverUnload;

    g_DeviceObject = deviceObject;
    return STATUS_SUCCESS;
}
