#pragma once

// SnCapture.sys 与用户态 Core/DriverHost 共享的 ABI
// 能力边界（如实标注）：在 WFP ALE_FLOW_ESTABLISHED_V4 层抓取**流级**事件
// （协议、五元组、所属进程），写入内核环形缓冲，供用户态拉取。
// 不含负载内容（抓取报文负载需要帧镜像/克隆 NET_BUFFER_LIST，本版不做）。

#define SN_CAPTURE_DEVICE_NAME L"\\Device\\SnCapture"
#define SN_CAPTURE_SYMLINK_NAME L"\\DosDevices\\SnCapture"
#define SN_CAPTURE_WIN32_NAME L"\\\\.\\SnCapture"

#define SN_CAPTURE_IOCTL_TYPE FILE_DEVICE_UNKNOWN

#define IOCTL_SN_CAPTURE_INFO \
    CTL_CODE(SN_CAPTURE_IOCTL_TYPE, 0x840, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_SN_CAPTURE_START \
    CTL_CODE(SN_CAPTURE_IOCTL_TYPE, 0x841, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SN_CAPTURE_STOP \
    CTL_CODE(SN_CAPTURE_IOCTL_TYPE, 0x842, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SN_CAPTURE_FETCH \
    CTL_CODE(SN_CAPTURE_IOCTL_TYPE, 0x843, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_SN_CAPTURE_RESET \
    CTL_CODE(SN_CAPTURE_IOCTL_TYPE, 0x844, METHOD_BUFFERED, FILE_WRITE_DATA)

#define SN_CAPTURE_MAX_FETCH 32

typedef struct _SN_CAPTURE_EVENT {
    ULONGLONG Timestamp;      // 100ns 单位（KeQueryInterruptTime）
    ULONG Protocol;           // 6 / 17 / 其他
    ULONG ProcessId;
    ULONG LocalPort;
    ULONG RemotePort;
    UCHAR LocalAddress[16];
    UCHAR RemoteAddress[16];
} SN_CAPTURE_EVENT, *PSN_CAPTURE_EVENT;

typedef struct _SN_CAPTURE_INFO {
    ULONG AbiVersion;
    ULONG Running;
    ULONG BufferCapacity;
    ULONG Buffered;
    ULONGLONG Captured;
    ULONGLONG Dropped;
} SN_CAPTURE_INFO, *PSN_CAPTURE_INFO;

typedef struct _SN_CAPTURE_FETCH_RESPONSE {
    LONG Status;
    ULONG Count;
    ULONG Running;
    ULONG Reserved;
    SN_CAPTURE_EVENT Events[SN_CAPTURE_MAX_FETCH];
} SN_CAPTURE_FETCH_RESPONSE, *PSN_CAPTURE_FETCH_RESPONSE;

#define SN_CAPTURE_ABI_VERSION 1
#define SN_CAPTURE_RING_SIZE 256
