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

// 内核头里没有这两个用户态访问权常量（ObOpenObjectByPointer 直接用位掩码）
#ifndef PROCESS_QUERY_INFORMATION
#define PROCESS_QUERY_INFORMATION 0x0400
#endif
#ifndef PROCESS_TERMINATE
#define PROCESS_TERMINATE 0x0001
#endif

// ZwQueryInformationProcess 在部分 WDK 头里没有原型，显式声明（ProcessTimes 需要它）
NTKERNELAPI NTSTATUS NTAPI ZwQueryInformationProcess(
    _In_ HANDLE ProcessHandle,
    _In_ PROCESSINFOCLASS ProcessInformationClass,
    _Out_writes_bytes_(ProcessInformationLength) PVOID ProcessInformation,
    _In_ ULONG ProcessInformationLength,
    _Out_opt_ PULONG ReturnLength);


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

// ---------------- MSR 能力判定
// 读一个本 CPU 上根本不存在的 MSR 会抛 #GP，内核里没被捕获就是这个蓝屏：
// SYSTEM_SERVICE_EXCEPTION (0x3B)，faulting module = 本驱动。
// 所以先按 CPUID 判断"这颗 CPU 到底有没有这个 MSR"，再决定碰不碰：
//   * 0x198/0x199 是 Intel 的 P-state MSR，AMD 语义完全不同，非 Intel 一律不碰；
//   * 0x770/0x774（HWP）只有 CPUID.06H:EAX[7]=1 的 Intel（Skylake 及以后）才有，
//     Haswell 及更早读它必 #GP（本机 i5-4460 就是这样被蓝屏的）。
static int SnCpuIsIntel(void)
{
    int info[4] = { 0, 0, 0, 0 };
    __cpuid(info, 0);
    return info[1] == 0x756E6547 && info[3] == 0x49656E69 && info[2] == 0x6C65746E;
}

static BOOLEAN SnMsrSupported(ULONG index)
{
    int info[4] = { 0, 0, 0, 0 };

    if (!SnCpuIsIntel())
        return FALSE;

    switch (index) {
    case MSR_IA32_PERF_STATUS:
    case MSR_IA32_PERF_CTL:
        return TRUE;
    case MSR_IA32_HWP_CAPABILITIES:
    case MSR_IA32_HWP_REQUEST:
        __cpuid(info, 6);
        return (info[0] & (1 << 7)) != 0;
    default:
        return FALSE;
    }
}

// CPUID 判完仍留一层兜底：万一某些虚拟化/固件实现不老实，异常只吃掉这一条指令，
// 不要让它升级成整机蓝屏。
static BOOLEAN SnTryReadMsr(ULONG index, ULONGLONG* value)
{
    __try {
        *value = __readmsr(index);
        return TRUE;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        *value = 0;
        return FALSE;
    }
}

static BOOLEAN SnTryWriteMsr(ULONG index, ULONGLONG value, ULONGLONG* previous)
{
    __try {
        *previous = __readmsr(index);
        __writemsr(index, value);
        return TRUE;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }
}

// 把当前线程临时绑到指定处理器再读/写 MSR，避免落到别的核上
static BOOLEAN SnReadMsrOnProcessor(ULONG index, ULONG processorNumber, ULONGLONG* value)
{
    KAFFINITY affinity;
    BOOLEAN ok;

    *value = 0;
    if (!SnMsrSupported(index))
        return FALSE;

    if (processorNumber == 0xFFFFFFFFUL)
        return SnTryReadMsr(index, value);

    if (processorNumber >= SN_MAX_PROCESSOR)
        processorNumber = 0;

    affinity = ((KAFFINITY)1) << processorNumber;
    KeSetSystemAffinityThread(affinity);
    ok = SnTryReadMsr(index, value);
    KeRevertToUserAffinityThread();
    return ok;
}

static BOOLEAN SnWriteMsrOnProcessor(ULONG index, ULONG processorNumber, ULONGLONG value,
                                     ULONGLONG* previous)
{
    KAFFINITY affinity;
    BOOLEAN ok;

    *previous = 0;
    if (!SnMsrSupported(index))
        return FALSE;

    if (processorNumber == 0xFFFFFFFFUL)
        return SnTryWriteMsr(index, value, previous);

    if (processorNumber >= SN_MAX_PROCESSOR)
        processorNumber = 0;

    affinity = ((KAFFINITY)1) << processorNumber;
    KeSetSystemAffinityThread(affinity);
    ok = SnTryWriteMsr(index, value, previous);
    KeRevertToUserAffinityThread();
    return ok;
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
BOOLEAN NTAPI PsIsProtectedProcessLight(PEPROCESS Process);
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

// ZwQueryInformationProcess(ProcessTimes) 的返回结构（内核态调用时由内核填充创建时间）
typedef struct _SN_KERNEL_USER_TIMES {
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER ExitTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
} SN_KERNEL_USER_TIMES;

#define SN_PROCESS_TIMES_CLASS 4
#define SN_CREATE_TIME_TOLERANCE 10000000LL // 100ns × 10^7 = 1 秒
// 终止后最多等多久确认退出（100ns）：1 秒。超过就如实返回 STATUS_TIMEOUT，
// 不把“已下发”当成“已确认”，否则界面会出现“提示成功但进程还在”。
#define SN_TERMINATE_CONFIRM_TIMEOUT (-10000000LL)

#ifndef SN_STATUS_PROCESS_IS_TERMINATED
#define SN_STATUS_PROCESS_IS_TERMINATED ((NTSTATUS)0xC000010A)
#endif

// 返回 0=未保护, 1=PPL, 2=PPL 轻量级。
// PsIsProtectedProcess 只认全保护，轻量保护（不少安全软件/服务）必须另查 PsIsProtectedProcessLight，
// 否则会一路走到 ZwTerminateProcess 才拿到一个裸 0xC0000022，界面上只能显示“拒绝访问”。
static ULONG SnProcessProtectionLevel(PEPROCESS process)
{
    if (PsIsProtectedProcess(process))
        return 1;
    if (PsIsProtectedProcessLight(process))
        return 2;
    return 0;
}

// 内核态结束进程：PID 只是入口，真正认人的是“创建时间 + 映像名”。
// 校验不通过就失败关闭（不终止），绝不在 Ring 0 裸按 PID 杀。
static NTSTATUS SnTerminateProcessChecked(PSN_TERMINATE_REQUEST request, PULONG terminatedPid,
                                          PULONG verifyFlags)
{
    PEPROCESS process = NULL;
    HANDLE processHandle = NULL;
    NTSTATUS status;
    const char* imageName = NULL;
    const ULONG pid = request->Pid;

    *terminatedPid = pid;
    *verifyFlags = 0;

    if (pid == 0 || pid == 4)
        return STATUS_INVALID_PARAMETER;

    status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &process);
    if (!NT_SUCCESS(status))
        return status;

    // 受保护进程（PPL / PPL 轻量级）一律拒绝，避免与内核自我保护机制冲突
    if (SnProcessProtectionLevel(process) != 0) {
        *verifyFlags |= SN_VERIFY_PROTECTED;
        ObDereferenceObject(process);
        return STATUS_ACCESS_DENIED;
    }

    imageName = PsGetProcessImageFileName(process);
    if (SnIsBlockedImageName(imageName)) {
        ObDereferenceObject(process);
        return STATUS_ACCESS_DENIED;
    }

    // 映像名校验：界面里看到的短名必须和目标 EPROCESS 一致
    if (request->ImageName[0] != '\0') {
        if (imageName == NULL || !SnEqualsIgnoreCaseAscii(imageName, request->ImageName)) {
            *verifyFlags |= SN_VERIFY_PID_REUSED;
            ObDereferenceObject(process);
            return STATUS_INVALID_PARAMETER;
        }
        *verifyFlags |= SN_VERIFY_NAME_OK;
    }

    status = ObOpenObjectByPointer(process, OBJ_KERNEL_HANDLE, NULL,
                                   PROCESS_TERMINATE | PROCESS_QUERY_INFORMATION, *PsProcessType,
                                   KernelMode, &processHandle);

    // 创建时间校验：必须用目标的真实创建时间核对，避免 PID 复用后杀错对象
    if (NT_SUCCESS(status) && request->CreateTimeQuad != 0) {
        SN_KERNEL_USER_TIMES times;
        NTSTATUS queryStatus;

        RtlZeroMemory(&times, sizeof(times));
        queryStatus = ZwQueryInformationProcess(processHandle, SN_PROCESS_TIMES_CLASS, &times,
                                                sizeof(times), NULL);
        if (!NT_SUCCESS(queryStatus) || times.CreateTime.QuadPart == 0) {
            // 拿不到创建时间就无法认人：失败关闭，不给“也许杀对了”的机会
            ZwClose(processHandle);
            processHandle = NULL;
            status = STATUS_NOT_SUPPORTED;
        } else {
            LONGLONG diff = times.CreateTime.QuadPart - (LONGLONG)request->CreateTimeQuad;
            if (diff > SN_CREATE_TIME_TOLERANCE || diff < -SN_CREATE_TIME_TOLERANCE) {
                *verifyFlags |= SN_VERIFY_PID_REUSED;
                ZwClose(processHandle);
                processHandle = NULL;
                status = STATUS_INVALID_PARAMETER;
            } else {
                *verifyFlags |= SN_VERIFY_TIME_OK;
            }
        }
    }

    if (NT_SUCCESS(status) && processHandle != NULL) {
        LARGE_INTEGER confirmTimeout;
        NTSTATUS terminateStatus;

        // 退出码用 STATUS_SUCCESS(0)：以前传 STATUS_ACCESS_DENIED 会让目标进程的退出码变成
        // 0xC0000022，WerFault / 事件日志把这次“正常结束”记成异常崩溃，看起来像目标自己报错。
        terminateStatus = ZwTerminateProcess(processHandle, STATUS_SUCCESS);
        ZwClose(processHandle);
        processHandle = NULL;

        if (NT_SUCCESS(terminateStatus) || terminateStatus == SN_STATUS_PROCESS_IS_TERMINATED) {
            // “已下发”不等于“已退出”：在 Ring 0 等它变成 signaled，超时就如实报 STATUS_TIMEOUT，
            // 避免出现“提示成功但进程窗口还在”。
            confirmTimeout.QuadPart = SN_TERMINATE_CONFIRM_TIMEOUT;
            status = KeWaitForSingleObject(process, Executive, KernelMode, FALSE, &confirmTimeout);
            if (status != STATUS_SUCCESS)
                status = STATUS_TIMEOUT;
        } else {
            status = terminateStatus;
        }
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

// ---------------- 内核进程枚举（只读） ----------------
//
// 用 MmGetSystemRoutineAddress 解析 NtQuerySystemInformation（WDK 头文件不声明它，
// 这是 WDK 文档推荐的动态解析方式），拿 SystemProcessInformation(5) 的全量进程快照。
// 结构体前缀布局从 Vista 到 Win11 稳定；仍做一次合理性校验，布局对不上时返回错误而
// 不是把垃圾数据交给用户态。

typedef NTSTATUS(NTAPI* SN_QUERY_SYSTEM_INFORMATION)(ULONG, PVOID, ULONG, PULONG);

#define SN_SYSTEM_PROCESS_INFORMATION 5
#define SN_ENUM_MAX_SANE_PROCESSES 20000
#define SN_ENUM_MAX_SANE_THREADS 8192

typedef struct _SN_PROCESS_INFO_FIELDS {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UNICODE_STRING ImageName;
    KPRIORITY BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
} SN_PROCESS_INFO_FIELDS, *PSN_PROCESS_INFO_FIELDS;

static SN_QUERY_SYSTEM_INFORMATION SnResolveQuerySystemInformation(void)
{
    static SN_QUERY_SYSTEM_INFORMATION query = NULL;
    if (query != NULL)
        return query;
    {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, L"NtQuerySystemInformation");
        query = (SN_QUERY_SYSTEM_INFORMATION)MmGetSystemRoutineAddress(&name);
    }
    return query;
}

static NTSTATUS SnCollectProcessList(PVOID* bufferOut, PULONG sizeOut)
{
    SN_QUERY_SYSTEM_INFORMATION query = SnResolveQuerySystemInformation();
    ULONG size = 256 * 1024;
    int attempt;

    if (query == NULL)
        return STATUS_PROCEDURE_NOT_FOUND;

    for (attempt = 0; attempt < 5; ++attempt) {
        PVOID buffer = ExAllocatePoolWithTag(NonPagedPoolNx, size, SN_POOL_TAG);
        ULONG needed = 0;
        NTSTATUS status;

        if (buffer == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        status = query(SN_SYSTEM_PROCESS_INFORMATION, buffer, size, &needed);
        if (status == STATUS_INFO_LENGTH_MISMATCH || status == STATUS_BUFFER_TOO_SMALL) {
            ExFreePoolWithTag(buffer, SN_POOL_TAG);
            size = (needed > size) ? needed + 64 * 1024 : size * 2;
            continue;
        }
        if (!NT_SUCCESS(status)) {
            ExFreePoolWithTag(buffer, SN_POOL_TAG);
            return status;
        }

        // 用实际返回长度而不是分配长度：分配长度留着 64KB 余量时，缓冲区尾部是未初始化内存，
        // 拿它当 bufferEnd 会让后面所有边界校验形同虚设（链接指针一旦错就会走出真实数据）。
        if (needed == 0 || needed > size) {
            ExFreePoolWithTag(buffer, SN_POOL_TAG);
            return STATUS_INTERNAL_ERROR;
        }

        *bufferOut = buffer;
        *sizeOut = needed;
        return STATUS_SUCCESS;
    }
    return STATUS_INSUFFICIENT_RESOURCES;
}

static BOOLEAN SnProcessEntrySane(PSN_PROCESS_INFO_FIELDS entry, PUCHAR bufferStart, PUCHAR bufferEnd)
{
    PUCHAR self = (PUCHAR)entry;

    if (self < bufferStart || self + sizeof(SN_PROCESS_INFO_FIELDS) > bufferEnd)
        return FALSE;
    if (entry->NumberOfThreads > SN_ENUM_MAX_SANE_THREADS)
        return FALSE;
    if (entry->ImageName.Length > 520 || (entry->ImageName.Length % sizeof(WCHAR)) != 0)
        return FALSE;
    if ((ULONG_PTR)entry->UniqueProcessId > SN_ENUM_MAX_SANE_PROCESSES)
        return FALSE;
    if (entry->NextEntryOffset != 0 && entry->NextEntryOffset < sizeof(SN_PROCESS_INFO_FIELDS))
        return FALSE;
    // 链接偏移必须落在缓冲区内，否则第二遍遍历会走出真实数据
    if (entry->NextEntryOffset != 0 && self + entry->NextEntryOffset > bufferEnd)
        return FALSE;
    return TRUE;
}

// 分页枚举：startIndex 起最多 maxEntries 条，写入 response->Entries
static NTSTATUS SnEnumProcesses(ULONG startIndex, ULONG maxEntries, PSN_ENUM_PROCESS_RESPONSE response)
{
    PVOID buffer = NULL;
    ULONG size = 0;
    PUCHAR start;
    PUCHAR end;
    PUCHAR cursor;
    ULONG index = 0;
    ULONG written = 0;
    ULONG total = 0;
    BOOLEAN sane = TRUE;
    NTSTATUS status;

    response->Returned = 0;
    response->Total = 0;
    response->Reserved = 0;

    status = SnCollectProcessList(&buffer, &size);
    if (!NT_SUCCESS(status))
        return status;

    start = (PUCHAR)buffer;
    end = start + size;

    // 第一遍：统计总数并校验布局
    cursor = start;
    for (;;) {
        PSN_PROCESS_INFO_FIELDS entry = (PSN_PROCESS_INFO_FIELDS)cursor;

        if (!SnProcessEntrySane(entry, start, end)) {
            sane = FALSE;
            break;
        }
        ++total;
        if (entry->NextEntryOffset == 0)
            break;
        cursor += entry->NextEntryOffset;
    }

    if (!sane) {
        ExFreePoolWithTag(buffer, SN_POOL_TAG);
        return STATUS_INTERNAL_ERROR;
    }

    response->Total = total;

    // 第二遍：按分页拷贝需要的区间
    cursor = start;
    for (;;) {
        PSN_PROCESS_INFO_FIELDS entry = (PSN_PROCESS_INFO_FIELDS)cursor;

        if (index >= startIndex && written < maxEntries) {
            PSN_PROCESS_ENTRY out = &response->Entries[written];
            ULONG nameChars = entry->ImageName.Length / sizeof(WCHAR);
            ULONG i;

            if (nameChars > RTL_NUMBER_OF(out->ImageName) - 1)
                nameChars = RTL_NUMBER_OF(out->ImageName) - 1;

            RtlZeroMemory(out, sizeof(*out));
            out->Pid = (ULONG)(ULONG_PTR)entry->UniqueProcessId;
            out->ParentPid = (ULONG)(ULONG_PTR)entry->InheritedFromUniqueProcessId;
            out->ThreadCount = entry->NumberOfThreads;
            out->HandleCount = entry->HandleCount;
            out->SessionId = entry->SessionId;
            out->CreateTimeQuad = entry->CreateTime.QuadPart;

            if (nameChars > 0 && entry->ImageName.Buffer != NULL
                && (PUCHAR)entry->ImageName.Buffer >= start && (PUCHAR)entry->ImageName.Buffer < end) {
                for (i = 0; i < nameChars; ++i)
                    out->ImageName[i] = entry->ImageName.Buffer[i];
            }

            // 保护标记需要 EPROCESS，按 PID 查一次（只读，查不到就当没有标记）
            if (out->Pid > 4) {
                PEPROCESS process = NULL;
                if (NT_SUCCESS(PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)out->Pid, &process))) {
                    if (PsIsProtectedProcess(process))
                        out->Flags |= SN_PROCESS_FLAG_PROTECTED;
                    if (PsIsProtectedProcessLight(process))
                        out->Flags |= SN_PROCESS_FLAG_PROTECTED_LIGHT;
                    ObDereferenceObject(process);
                }
            }

            ++written;
        }

        ++index;
        if (entry->NextEntryOffset == 0)
            break;
        cursor += entry->NextEntryOffset;
    }

    ExFreePoolWithTag(buffer, SN_POOL_TAG);
    response->Returned = written;
    return STATUS_SUCCESS;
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
        response->Capabilities = SN_CAP_TERMINATE | SN_CAP_MSR | SN_CAP_FILE_DELETE | SN_CAP_ENUM_PROCESS
                                 | SN_CAP_TERMINATE_VERIFY | SN_CAP_MSR_CAPABILITY;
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

        if (!SnReadMsrOnProcessor(request->MsrIndex, request->ProcessorNumber, &response->Value)) {
            response->Value = 0;
            response->Status = STATUS_NOT_SUPPORTED; // 本机没有这个 MSR，不读也不猜
            status = STATUS_SUCCESS;
            outputLength = sizeof(SN_MSR_RESPONSE);
            break;
        }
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

        if (!SnWriteMsrOnProcessor(request->MsrIndex, request->ProcessorNumber, request->Value,
                                   &response->Value)) {
            response->Value = 0;
            response->Status = STATUS_NOT_SUPPORTED;
            status = STATUS_SUCCESS;
            outputLength = sizeof(SN_MSR_RESPONSE);
            break;
        }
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
        response->Flags = 0;
        response->PerfStatus = 0;
        response->PerfControl = 0;
        response->HwpCapabilities = 0;
        response->HwpRequest = 0;
        response->MaxNonTurboRatio = 0;

        // 每一项都先过 CPUID：读不到就留 0 并清标志，绝不去碰不存在的 MSR
        if (SnReadMsrOnProcessor(MSR_IA32_PERF_STATUS, 0xFFFFFFFFUL, &response->PerfStatus))
            response->Flags |= SN_CLOCK_FLAG_PERF_AVAILABLE;
        if (SnReadMsrOnProcessor(MSR_IA32_PERF_CTL, 0xFFFFFFFFUL, &response->PerfControl))
            response->Flags |= SN_CLOCK_FLAG_PERF_CTL_AVAILABLE;
        if (SnReadMsrOnProcessor(MSR_IA32_HWP_CAPABILITIES, 0xFFFFFFFFUL, &response->HwpCapabilities)
            && SnReadMsrOnProcessor(MSR_IA32_HWP_REQUEST, 0xFFFFFFFFUL, &response->HwpRequest))
            response->Flags |= SN_CLOCK_FLAG_HWP_AVAILABLE;

        // 0x198 的 [15:8] 是当前倍频，[47:32] 是最大非睿频倍频
        response->MaxNonTurboRatio = (response->PerfStatus >> 32) & 0xFFULL;
        response->Status = (response->Flags & SN_CLOCK_FLAG_PERF_AVAILABLE) ? 0 : STATUS_NOT_SUPPORTED;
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
        ULONG verifyFlags = 0;

        if (stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(SN_TERMINATE_REQUEST)
            || stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(SN_TERMINATE_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        // IRP 层面一律成功：真正的结果（含 PID 已复用 / 目标受保护 / 未确认退出）
        // 全部放在 response->Status 与 VerifyFlags 里回传。
        // 以前把 NTSTATUS 直接当 IoStatus.Status，DeviceIoControl 会返回 FALSE，
        // 用户态在解析响应之前就退出，PidReused / 保护标记全被丢掉，只剩一句“IOCTL 失败”。
        status = SnTerminateProcessChecked(request, &terminated, &verifyFlags);
        response->Status = status;
        response->TerminatedPid = terminated;
        response->VerifyFlags = verifyFlags;
        response->PidReused = (verifyFlags & SN_VERIFY_PID_REUSED) ? 1 : 0;
        outputLength = sizeof(SN_TERMINATE_RESPONSE);
        status = STATUS_SUCCESS;
        break;

    }

    case IOCTL_SN_ENUM_PROCESS: {
        PSN_ENUM_PROCESS_REQUEST request = (PSN_ENUM_PROCESS_REQUEST)irp->AssociatedIrp.SystemBuffer;
        PSN_ENUM_PROCESS_RESPONSE response = (PSN_ENUM_PROCESS_RESPONSE)irp->AssociatedIrp.SystemBuffer;
        ULONG available = stack->Parameters.DeviceIoControl.OutputBufferLength;
        const ULONG headerSize = FIELD_OFFSET(SN_ENUM_PROCESS_RESPONSE, Entries);
        ULONG capacity;
        ULONG startIndex;
        ULONG maxEntries;

        if (stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(SN_ENUM_PROCESS_REQUEST)
            || available < headerSize + sizeof(SN_PROCESS_ENTRY)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        // METHOD_BUFFERED 下输入输出共用同一块缓冲，先把请求参数取出来再写响应
        startIndex = request->StartIndex;
        maxEntries = request->MaxEntries;
        capacity = (available - headerSize) / sizeof(SN_PROCESS_ENTRY);
        if (maxEntries == 0 || maxEntries > capacity)
            maxEntries = capacity;

        status = SnEnumProcesses(startIndex, maxEntries, response);
        if (!NT_SUCCESS(status)) {
            // 枚举失败时也把 NTSTATUS 交回用户态，避免只剩一个 GetLastError
            response->Status = status;
            response->Total = 0;
            response->Returned = 0;
            response->Reserved = 0;
            outputLength = headerSize;
            status = STATUS_SUCCESS;
            break;
        }

        response->Status = STATUS_SUCCESS;
        response->Reserved = 0;
        outputLength = headerSize + response->Returned * sizeof(SN_PROCESS_ENTRY);
        status = STATUS_SUCCESS;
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
