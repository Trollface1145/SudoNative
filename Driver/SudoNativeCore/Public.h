#pragma once

// 用户态与内核态共享的 IOCTL 定义（Driver/SudoNativeCore 与 Core/KernelLink 必须一致）

#define SN_DEVICE_NAME L"\\Device\\SudoNativeCore"
#define SN_SYMLINK_NAME L"\\DosDevices\\SudoNativeCore"
#define SN_WIN32_DEVICE_NAME L"\\\\.\\SudoNativeCore"

#define SN_IOCTL_DEVICE_TYPE FILE_DEVICE_UNKNOWN

// 按 PID 结束进程（白名单：拒绝 PID 0/4、PPL、系统关键镜像名）
#define IOCTL_SN_TERMINATE_PROCESS \
    CTL_CODE(SN_IOCTL_DEVICE_TYPE, 0x800, METHOD_BUFFERED, FILE_WRITE_DATA)

// 查询驱动版本/能力（只读信息）
#define IOCTL_SN_QUERY_INFO \
    CTL_CODE(SN_IOCTL_DEVICE_TYPE, 0x801, METHOD_BUFFERED, FILE_READ_DATA)

// 读取 MSR（仅白名单：性能控制/状态、HWP 能力/请求）
#define IOCTL_SN_MSR_READ \
    CTL_CODE(SN_IOCTL_DEVICE_TYPE, 0x810, METHOD_BUFFERED, FILE_ANY_ACCESS)

// 写入 MSR（仅白名单，用于在内核身份下调整 P-State / HWP 请求）
#define IOCTL_SN_MSR_WRITE \
    CTL_CODE(SN_IOCTL_DEVICE_TYPE, 0x811, METHOD_BUFFERED, FILE_WRITE_DATA)

// 读取当前处理器频率快照（0x198 / 0x199 / 0x770 / 0x774 一次性带回）
#define IOCTL_SN_CPU_CLOCK_QUERY \
    CTL_CODE(SN_IOCTL_DEVICE_TYPE, 0x812, METHOD_BUFFERED, FILE_READ_DATA)

// 以内核身份删除文件（用于删除运行中映像：用户态拿不到 DELETE 权限或被映像占用时走这里）
#define IOCTL_SN_FILE_DELETE \
    CTL_CODE(SN_IOCTL_DEVICE_TYPE, 0x813, METHOD_BUFFERED, FILE_WRITE_DATA)

typedef struct _SN_TERMINATE_REQUEST {
    ULONG Pid;
    ULONG Reserved;
} SN_TERMINATE_REQUEST, *PSN_TERMINATE_REQUEST;

typedef struct _SN_TERMINATE_RESPONSE {
    LONG Status;         // NTSTATUS
    ULONG TerminatedPid;
    ULONG Reserved;
} SN_TERMINATE_RESPONSE, *PSN_TERMINATE_RESPONSE;

typedef struct _SN_INFO_RESPONSE {
    ULONG AbiVersion;
    ULONG Capabilities;  // bit0: terminate, bit1: msr
    ULONG Reserved[2];
} SN_INFO_RESPONSE, *PSN_INFO_RESPONSE;

typedef struct _SN_MSR_REQUEST {
    ULONG MsrIndex;
    ULONG ProcessorNumber;   // 0xFFFFFFFF 表示当前处理器
    ULONGLONG Value;         // 写入值（读取时忽略）
} SN_MSR_REQUEST, *PSN_MSR_REQUEST;

typedef struct _SN_MSR_RESPONSE {
    LONG Status;
    ULONG Reserved;
    ULONGLONG Value;         // 读取结果 / 写入前的旧值
} SN_MSR_RESPONSE, *PSN_MSR_RESPONSE;

typedef struct _SN_CLOCK_RESPONSE {
    LONG Status;
    ULONG ProcessorCount;
    ULONGLONG PerfStatus;      // IA32_PERF_STATUS (0x198)
    ULONGLONG PerfControl;     // IA32_PERF_CTL (0x199)
    ULONGLONG HwpCapabilities; // IA32_HWP_CAPABILITIES (0x770)
    ULONGLONG HwpRequest;      // IA32_HWP_REQUEST (0x774)
    ULONGLONG MaxNonTurboRatio; // 0x198[15:8] 对应的当前倍频上限参考
} SN_CLOCK_RESPONSE, *PSN_CLOCK_RESPONSE;

#define SN_KERNEL_ABI_VERSION 2
#define SN_CAP_TERMINATE 0x00000001
#define SN_CAP_MSR 0x00000002
#define SN_CAP_FILE_DELETE 0x00000004

// 变长结构：头部 8 字节 + PathLengthBytes 字节的 UTF-16 路径（不含结尾 NUL）
typedef struct _SN_FILE_DELETE_REQUEST {
    ULONG PathLengthBytes;
    ULONG Flags;              // 保留，传 0
    WCHAR Path[1];
} SN_FILE_DELETE_REQUEST, *PSN_FILE_DELETE_REQUEST;

typedef struct _SN_FILE_DELETE_RESPONSE {
    LONG Status;              // NTSTATUS
    ULONG Deleted;            // 1 = 已标记删除
    ULONG Reserved;
} SN_FILE_DELETE_RESPONSE, *PSN_FILE_DELETE_RESPONSE;
