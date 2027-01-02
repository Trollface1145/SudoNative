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

// 内核态进程枚举（只读）：影子对比的“内核视图”就拿这份数据，
// 用来和用户态 Toolhelp 结果对照，看有没有只在一边出现的进程。
#define IOCTL_SN_ENUM_PROCESS \
    CTL_CODE(SN_IOCTL_DEVICE_TYPE, 0x802, METHOD_BUFFERED, FILE_READ_DATA)

typedef struct _SN_TERMINATE_REQUEST {
    ULONG Pid;
    ULONG Reserved;
    // 进程创建时间（100ns since 1601）。0 = 不校验（兼容旧客户端）。
    // 非 0 时必须与目标 EPROCESS 的创建时间一致，否则视为“PID 已复用”并拒绝终止。
    ULONGLONG CreateTimeQuad;
    // 映像短名（最多 15 字符 + 结尾 0），空串 = 不校验
    CHAR ImageName[16];
} SN_TERMINATE_REQUEST, *PSN_TERMINATE_REQUEST;

typedef struct _SN_TERMINATE_RESPONSE {
    LONG Status;         // NTSTATUS：0=已确认退出, 0x102=已下发但未确认退出
    ULONG TerminatedPid;
    // 本次执行的校验位：bit0 创建时间已核对, bit1 映像名已核对, bit2 判定 PID 已复用,
    // bit3 目标受保护（PPL 或 PPL 轻量级），内核按保护策略拒绝
    ULONG VerifyFlags;
    ULONG PidReused;     // 非 0 表示身份校验失败、未执行终止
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
    ULONG Flags;               // ABI 5 起：哪些 MSR 真的可读（见 SN_CLOCK_FLAG_*）
    ULONG Reserved;
} SN_CLOCK_RESPONSE, *PSN_CLOCK_RESPONSE;

// 哪些 MSR 在本机可用。为 0 的项表示"这颗 CPU 没有该 MSR"，对应字段一律是 0，
// 用户态据此把写入入口禁用，而不是拿 0 当真实值去写。
#define SN_CLOCK_FLAG_PERF_AVAILABLE 0x00000001
#define SN_CLOCK_FLAG_PERF_CTL_AVAILABLE 0x00000002
#define SN_CLOCK_FLAG_HWP_AVAILABLE 0x00000004

#define SN_KERNEL_ABI_VERSION 5
#define SN_CAP_TERMINATE 0x00000001
#define SN_CAP_MSR 0x00000002
#define SN_CAP_FILE_DELETE 0x00000004
#define SN_CAP_ENUM_PROCESS 0x00000008
// ABI 4 起：终止前按创建时间 + 映像名核对身份（Ring 0 不再裸按 PID 杀）
#define SN_CAP_TERMINATE_VERIFY 0x00000010
// ABI 5 起：MSR 访问按 CPUID 能力裁剪，读不到就报不支持（此前读不存在的 MSR 会 0x3B 蓝屏）
#define SN_CAP_MSR_CAPABILITY 0x00000020

#define SN_VERIFY_TIME_OK 0x00000001
#define SN_VERIFY_NAME_OK 0x00000002
#define SN_VERIFY_PID_REUSED 0x00000004
// 目标受保护（PPL / PPL 轻量级）：内核不做终止，属“保护锁定”，与任务管理器一致
#define SN_VERIFY_PROTECTED 0x00000008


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

// ---------------- 内核进程枚举（只读） ----------------
// 字段全部来自 NtQuerySystemInformation(SystemProcessInformation) 的真实返回，
// 不暴露 EPROCESS 地址、不提供任何写能力。
#define SN_PROCESS_FLAG_PROTECTED       0x00000001  // PPL（PsIsProtectedProcess）
#define SN_PROCESS_FLAG_PROTECTED_LIGHT 0x00000002  // PPL 轻量级（PsIsProtectedProcessLight）

typedef struct _SN_PROCESS_ENTRY {
    ULONG Pid;
    ULONG ParentPid;
    ULONG ThreadCount;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG Flags;
    LONGLONG CreateTimeQuad;   // 100ns since 1601（与 FILETIME 同口径）
    ULONGLONG Reserved;        // 固定 0，不返回内核地址
    WCHAR ImageName[16];       // 映像短名（不含 NUL 结尾的上限内）
} SN_PROCESS_ENTRY, *PSN_PROCESS_ENTRY;

typedef struct _SN_ENUM_PROCESS_REQUEST {
    ULONG StartIndex;          // 分页起点（从 0 开始）
    ULONG MaxEntries;          // 本次最多返回多少条（按输出缓冲区长度钳制）
    ULONG Reserved;
} SN_ENUM_PROCESS_REQUEST, *PSN_ENUM_PROCESS_REQUEST;

typedef struct _SN_ENUM_PROCESS_RESPONSE {
    LONG Status;               // NTSTATUS
    ULONG Total;               // 内核里的进程总数
    ULONG Returned;            // 本次实际返回条数
    ULONG Reserved;
    SN_PROCESS_ENTRY Entries[1];
} SN_ENUM_PROCESS_RESPONSE, *PSN_ENUM_PROCESS_RESPONSE;
