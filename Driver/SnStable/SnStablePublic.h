#pragma once

// SnStable.sys 与用户态 Core/DriverHost 共享的 ABI

#define SN_STABLE_DEVICE_NAME L"\\Device\\SnStable"
#define SN_STABLE_SYMLINK_NAME L"\\DosDevices\\SnStable"
#define SN_STABLE_WIN32_NAME L"\\\\.\\SnStable"

#define SN_STABLE_IOCTL_TYPE FILE_DEVICE_UNKNOWN

#define IOCTL_SN_STABLE_INFO \
    CTL_CODE(SN_STABLE_IOCTL_TYPE, 0x820, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_SN_STABLE_POOL_STRESS \
    CTL_CODE(SN_STABLE_IOCTL_TYPE, 0x821, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SN_STABLE_SPIN_STRESS \
    CTL_CODE(SN_STABLE_IOCTL_TYPE, 0x822, METHOD_BUFFERED, FILE_WRITE_DATA)

typedef struct _SN_STABLE_INFO {
    ULONG AbiVersion;
    ULONG Running;
    ULONG Reserved[2];
    ULONGLONG TotalAllocations;
    ULONGLONG TotalFrees;
    ULONGLONG LastElapsedMs;
} SN_STABLE_INFO, *PSN_STABLE_INFO;

typedef struct _SN_STABLE_POOL_REQUEST {
    ULONG DurationMs;    // 压测时长（毫秒），上限 60000
    ULONG ChunkCount;    // 每轮同时持有的分配块数，上限 4096
    ULONG ChunkSize;     // 每块字节数，上限 1MB
    ULONG Reserved;
} SN_STABLE_POOL_REQUEST, *PSN_STABLE_POOL_REQUEST;

typedef struct _SN_STABLE_POOL_RESPONSE {
    LONG Status;
    ULONG Rounds;
    ULONGLONG Allocations;
    ULONGLONG Frees;
    ULONGLONG FailedAllocations;
    ULONGLONG PeakBytes;
    ULONGLONG ElapsedMs;
} SN_STABLE_POOL_RESPONSE, *PSN_STABLE_POOL_RESPONSE;

typedef struct _SN_STABLE_SPIN_REQUEST {
    ULONG Threads;       // 竞争线程数，上限 64
    ULONG DurationMs;    // 压测时长，上限 60000
} SN_STABLE_SPIN_REQUEST, *PSN_STABLE_SPIN_REQUEST;

typedef struct _SN_STABLE_SPIN_RESPONSE {
    LONG Status;
    ULONG Threads;
    ULONGLONG Acquires;
    ULONGLONG Contentions;
    ULONGLONG ElapsedMs;
} SN_STABLE_SPIN_RESPONSE, *PSN_STABLE_SPIN_RESPONSE;

#define SN_STABLE_ABI_VERSION 1
