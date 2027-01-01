#pragma once

// SnFlow.sys 与用户态 Core/DriverHost 共享的 ABI
// 能力边界（如实标注）：在 WFP ALE_AUTH_CONNECT_V4 层按“协议 + 目标端口”规则**阻断**连接；
// 不做地址/端口改写（NAT 式改写需要重新注入数据包，风险与复杂度都远超本版定位）。

#define SN_FLOW_DEVICE_NAME L"\\Device\\SnFlow"
#define SN_FLOW_SYMLINK_NAME L"\\DosDevices\\SnFlow"
#define SN_FLOW_WIN32_NAME L"\\\\.\\SnFlow"

#define SN_FLOW_IOCTL_TYPE FILE_DEVICE_UNKNOWN

#define IOCTL_SN_FLOW_INFO \
    CTL_CODE(SN_FLOW_IOCTL_TYPE, 0x830, METHOD_BUFFERED, FILE_READ_DATA)
#define IOCTL_SN_FLOW_SET_RULES \
    CTL_CODE(SN_FLOW_IOCTL_TYPE, 0x831, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SN_FLOW_CLEAR_RULES \
    CTL_CODE(SN_FLOW_IOCTL_TYPE, 0x832, METHOD_BUFFERED, FILE_WRITE_DATA)
#define IOCTL_SN_FLOW_STATS \
    CTL_CODE(SN_FLOW_IOCTL_TYPE, 0x833, METHOD_BUFFERED, FILE_READ_DATA)

#define SN_FLOW_MAX_RULES 32
#define SN_FLOW_ACTION_BLOCK 1
#define SN_FLOW_ACTION_ALLOW 2

typedef struct _SN_FLOW_RULE {
    ULONG Protocol;      // 6 = TCP，17 = UDP，0 = 任意
    ULONG Port;          // 目标端口，0 = 任意
    ULONG Action;        // SN_FLOW_ACTION_BLOCK / ALLOW
    ULONG Reserved;
} SN_FLOW_RULE, *PSN_FLOW_RULE;

typedef struct _SN_FLOW_RULES_REQUEST {
    ULONG Count;
    ULONG Enabled;
    SN_FLOW_RULE Rules[SN_FLOW_MAX_RULES];
} SN_FLOW_RULES_REQUEST, *PSN_FLOW_RULES_REQUEST;

typedef struct _SN_FLOW_RESPONSE {
    LONG Status;
    ULONG Enabled;
    ULONG RuleCount;
    ULONG Reserved;
    ULONGLONG Evaluated;
    ULONGLONG Blocked;
} SN_FLOW_RESPONSE, *PSN_FLOW_RESPONSE;

#define SN_FLOW_ABI_VERSION 1
