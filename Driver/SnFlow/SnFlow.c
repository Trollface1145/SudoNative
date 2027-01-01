#include <ntddk.h>
#include <initguid.h>
#define NDIS_WDM 1
#include <ndis.h>
#include <ndis/nbl.h>
#include <fwpsk.h>
#include <fwpmk.h>

#include "Driver/Common/SnCommon.h"
#include "Driver/SnFlow/SnFlowPublic.h"

// SnFlow.sys —— 流量改写驱动（本版为 WFP 规则阻断，见 SnFlowPublic.h 能力边界）
//
// 实现路径：注册 WFP callout（FWPM_LAYER_ALE_AUTH_CONNECT_V4 出站 + ALE_AUTH_RECV_ACCEPT_V4 入站），
// 在 classify 里按“协议 + 端口”规则返回 BLOCK；未命中规则时 CONTINUE，交回系统继续判定。
// 规则表由用户态通过 IOCTL 下发，驱动侧在自旋锁保护下整体替换。

// {8F1D5C10-7E2B-4C61-9A44-2D8A0B3E5C71}
DEFINE_GUID(SN_FLOW_CALLOUT_GUID, 0x8f1d5c10, 0x7e2b, 0x4c61, 0x9a, 0x44, 0x2d, 0x8a, 0x0b, 0x3e, 0x5c, 0x71);
// {8F1D5C11-7E2B-4C61-9A44-2D8A0B3E5C71}
DEFINE_GUID(SN_FLOW_SUBLAYER_GUID, 0x8f1d5c11, 0x7e2b, 0x4c61, 0x9a, 0x44, 0x2d, 0x8a, 0x0b, 0x3e, 0x5c, 0x71);

static PDEVICE_OBJECT g_Device = NULL;
static PUNICODE_STRING g_Link = NULL;

static HANDLE g_Engine = NULL;
static UINT32 g_CalloutId = 0;
static UINT64 g_FilterV4Out = 0;
static UINT64 g_FilterV4In = 0;
static BOOLEAN g_FiltersInstalled = FALSE;

static KSPIN_LOCK g_RuleLock;
static SN_FLOW_RULE g_Rules[SN_FLOW_MAX_RULES];
static ULONG g_RuleCount = 0;
static LONG g_Enabled = 0;

static volatile LONG64 g_Evaluated = 0;
static volatile LONG64 g_Blocked = 0;

// ---------------------------------------------------------------------------
// classify
// ---------------------------------------------------------------------------
static BOOLEAN SnFlowMatch(ULONG protocol, ULONG port)
{
    BOOLEAN hit = FALSE;
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_RuleLock, &oldIrql);
    for (ULONG i = 0; i < g_RuleCount; ++i) {
        const SN_FLOW_RULE* rule = &g_Rules[i];
        if (rule->Action != SN_FLOW_ACTION_BLOCK)
            continue;
        if (rule->Protocol != 0 && rule->Protocol != protocol)
            continue;
        if (rule->Port != 0 && rule->Port != port)
            continue;
        hit = TRUE;
        break;
    }
    KeReleaseSpinLock(&g_RuleLock, oldIrql);
    return hit;
}

static VOID NTAPI SnFlowClassify(const FWPS_INCOMING_VALUES0* inFixedValues,
                                 const FWPS_INCOMING_METADATA_VALUES0* inMetaValues,
                                 void* layerData,
                                 const void* classifyContext,
                                 const FWPS_FILTER0* filter,
                                 UINT64 flowContext,
                                 FWPS_CLASSIFY_OUT0* classifyOut)
{
    UNREFERENCED_PARAMETER(inMetaValues);
    UNREFERENCED_PARAMETER(layerData);
    UNREFERENCED_PARAMETER(classifyContext);
    UNREFERENCED_PARAMETER(filter);
    UNREFERENCED_PARAMETER(flowContext);

    if (InterlockedCompareExchange(&g_Enabled, 0, 0) == 0)
        return;

    if ((classifyOut->rights & FWPS_RIGHT_ACTION_WRITE) == 0)
        return;

    ULONG protocol = 0;
    ULONG remotePort = 0;

    if (inFixedValues->layerId == FWPS_LAYER_ALE_AUTH_CONNECT_V4) {
        protocol = inFixedValues->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_IP_PROTOCOL].value.uint8;
        remotePort = inFixedValues->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_IP_REMOTE_PORT].value.uint16;
    } else if (inFixedValues->layerId == FWPS_LAYER_ALE_AUTH_RECV_ACCEPT_V4) {
        protocol = inFixedValues->incomingValue[FWPS_FIELD_ALE_AUTH_RECV_ACCEPT_V4_IP_PROTOCOL].value.uint8;
        remotePort = inFixedValues->incomingValue[FWPS_FIELD_ALE_AUTH_RECV_ACCEPT_V4_IP_REMOTE_PORT].value.uint16;
    } else {
        return;
    }

    InterlockedIncrement64(&g_Evaluated);

    if (SnFlowMatch(protocol, remotePort)) {
        InterlockedIncrement64(&g_Blocked);
        classifyOut->actionType = FWP_ACTION_BLOCK;
        classifyOut->rights &= ~FWPS_RIGHT_ACTION_WRITE;
        classifyOut->flags |= FWPS_CLASSIFY_OUT_FLAG_ABSORB;
    } else {
        classifyOut->actionType = FWP_ACTION_CONTINUE;
    }
}

static NTSTATUS NTAPI SnFlowNotify(FWPS_CALLOUT_NOTIFY_TYPE notifyType,
                                   const GUID* filterKey,
                                   FWPS_FILTER0* filter)
{
    UNREFERENCED_PARAMETER(notifyType);
    UNREFERENCED_PARAMETER(filterKey);
    UNREFERENCED_PARAMETER(filter);
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// WFP 注册/注销
// ---------------------------------------------------------------------------
static NTSTATUS SnFlowInstallFilters(void)
{
    FWPS_CALLOUT0 callout;
    RtlZeroMemory(&callout, sizeof(callout));
    callout.calloutKey = SN_FLOW_CALLOUT_GUID;
    callout.flags = 0;
    callout.classifyFn = SnFlowClassify;
    callout.notifyFn = SnFlowNotify;
    callout.flowDeleteFn = NULL;

    NTSTATUS status = FwpsCalloutRegister0(g_Device, &callout, &g_CalloutId);
    if (!NT_SUCCESS(status))
        return status;

    FWPM_SESSION0 session;
    RtlZeroMemory(&session, sizeof(session));
    session.flags = FWPM_SESSION_FLAG_DYNAMIC;

    status = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &session, &g_Engine);
    if (!NT_SUCCESS(status))
        return status;

    FWPM_SUBLAYER0 sublayer;
    RtlZeroMemory(&sublayer, sizeof(sublayer));
    sublayer.subLayerKey = SN_FLOW_SUBLAYER_GUID;
    sublayer.displayData.name = L"SudoNative SnFlow Sublayer";
    sublayer.displayData.description = L"Transparent flow policy layer for SudoNative";
    sublayer.weight = 0x8000;
    FwpmSubLayerAdd0(g_Engine, &sublayer, NULL);

    FWPM_CALLOUT0 calloutObject;
    RtlZeroMemory(&calloutObject, sizeof(calloutObject));
    calloutObject.calloutKey = SN_FLOW_CALLOUT_GUID;
    calloutObject.displayData.name = L"SudoNative SnFlow Callout";
    calloutObject.displayData.description = L"Blocks matched outbound/inbound flows";
    calloutObject.applicableLayer = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    FwpmCalloutAdd0(g_Engine, &calloutObject, NULL, NULL);

    FWPM_FILTER0 filter;
    RtlZeroMemory(&filter, sizeof(filter));
    filter.displayData.name = L"SudoNative SnFlow Outbound";
    filter.layerKey = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    filter.subLayerKey = SN_FLOW_SUBLAYER_GUID;
    filter.action.type = FWP_ACTION_CALLOUT_TERMINATING;
    filter.action.calloutKey = SN_FLOW_CALLOUT_GUID;
    filter.weight.type = FWP_EMPTY;
    filter.numFilterConditions = 0;
    filter.filterCondition = NULL;
    status = FwpmFilterAdd0(g_Engine, &filter, NULL, &g_FilterV4Out);
    if (!NT_SUCCESS(status))
        return status;

    RtlZeroMemory(&filter, sizeof(filter));
    filter.displayData.name = L"SudoNative SnFlow Inbound";
    filter.layerKey = FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4;
    filter.subLayerKey = SN_FLOW_SUBLAYER_GUID;
    filter.action.type = FWP_ACTION_CALLOUT_TERMINATING;
    filter.action.calloutKey = SN_FLOW_CALLOUT_GUID;
    filter.weight.type = FWP_EMPTY;
    filter.numFilterConditions = 0;
    filter.filterCondition = NULL;
    status = FwpmFilterAdd0(g_Engine, &filter, NULL, &g_FilterV4In);
    if (!NT_SUCCESS(status))
        return status;

    g_FiltersInstalled = TRUE;
    return STATUS_SUCCESS;
}

static VOID SnFlowRemoveFilters(void)
{
    if (g_Engine) {
        if (g_FilterV4Out) {
            FwpmFilterDeleteById0(g_Engine, g_FilterV4Out);
            g_FilterV4Out = 0;
        }
        if (g_FilterV4In) {
            FwpmFilterDeleteById0(g_Engine, g_FilterV4In);
            g_FilterV4In = 0;
        }
        FwpmCalloutDeleteByKey0(g_Engine, &SN_FLOW_CALLOUT_GUID);
        FwpmSubLayerDeleteByKey0(g_Engine, &SN_FLOW_SUBLAYER_GUID);
        FwpmEngineClose0(g_Engine);
        g_Engine = NULL;
    }
    if (g_CalloutId) {
        FwpsCalloutUnregisterById0(g_CalloutId);
        g_CalloutId = 0;
    }
    g_FiltersInstalled = FALSE;
}

// ---------------------------------------------------------------------------
// IOCTL
// ---------------------------------------------------------------------------
static NTSTATUS SnFlowDeviceControl(PDEVICE_OBJECT device, PIRP irp)
{
    UNREFERENCED_PARAMETER(device);

    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    const ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    const ULONG inputLength = stack->Parameters.DeviceIoControl.InputBufferLength;
    const ULONG outputLength = stack->Parameters.DeviceIoControl.OutputBufferLength;

    PVOID buffer = irp->AssociatedIrp.SystemBuffer;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG information = 0;

    if ((code == IOCTL_SN_FLOW_INFO || code == IOCTL_SN_FLOW_STATS)
        && outputLength < sizeof(SN_FLOW_RESPONSE)) {
        status = STATUS_BUFFER_TOO_SMALL;
        goto done;
    }

    switch (code) {
    case IOCTL_SN_FLOW_INFO:
    case IOCTL_SN_FLOW_STATS:
        {
            PSN_FLOW_RESPONSE response = (PSN_FLOW_RESPONSE)buffer;
            RtlZeroMemory(response, sizeof(*response));
            response->Status = STATUS_SUCCESS;
            response->Enabled = (ULONG)InterlockedCompareExchange(&g_Enabled, 0, 0);
            response->RuleCount = g_RuleCount;
            response->Evaluated = (ULONGLONG)g_Evaluated;
            response->Blocked = (ULONGLONG)g_Blocked;
            information = sizeof(*response);
        }
        break;

    case IOCTL_SN_FLOW_SET_RULES:
        if (inputLength < sizeof(SN_FLOW_RULES_REQUEST)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PSN_FLOW_RULES_REQUEST request = (PSN_FLOW_RULES_REQUEST)buffer;
            ULONG count = request->Count;
            if (count > SN_FLOW_MAX_RULES)
                count = SN_FLOW_MAX_RULES;

            if (count > 0 && !g_FiltersInstalled) {
                status = SnFlowInstallFilters();
                if (!NT_SUCCESS(status)) {
                    SnFlowRemoveFilters();
                    break;
                }
            } else if (!g_FiltersInstalled) {
                // 清空规则时也确保过滤器在
                status = SnFlowInstallFilters();
                if (!NT_SUCCESS(status)) {
                    SnFlowRemoveFilters();
                    break;
                }
            }

            KIRQL oldIrql;
            KeAcquireSpinLock(&g_RuleLock, &oldIrql);
            RtlZeroMemory(g_Rules, sizeof(g_Rules));
            for (ULONG i = 0; i < count; ++i)
                g_Rules[i] = request->Rules[i];
            g_RuleCount = count;
            KeReleaseSpinLock(&g_RuleLock, oldIrql);

            InterlockedExchange(&g_Enabled, request->Enabled ? 1 : 0);
            information = 0;
        }
        break;

    case IOCTL_SN_FLOW_CLEAR_RULES:
        {
            KIRQL oldIrql;
            KeAcquireSpinLock(&g_RuleLock, &oldIrql);
            RtlZeroMemory(g_Rules, sizeof(g_Rules));
            g_RuleCount = 0;
            KeReleaseSpinLock(&g_RuleLock, oldIrql);
            InterlockedExchange(&g_Enabled, 0);
            information = 0;
        }
        break;

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

done:
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static VOID SnFlowUnload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
    SnFlowRemoveFilters();
    SnDeleteDeviceAndLink(g_Device, g_Link);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registryPath)
{
    UNREFERENCED_PARAMETER(registryPath);

    KeInitializeSpinLock(&g_RuleLock);

    NTSTATUS status = SnCreateDeviceAndLink(driver, SN_FLOW_DEVICE_NAME, SN_FLOW_SYMLINK_NAME,
                                            &g_Device, &g_Link);
    if (!NT_SUCCESS(status))
        return status;

    driver->MajorFunction[IRP_MJ_CREATE] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_CLOSE] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_CLEANUP] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SnFlowDeviceControl;
    driver->DriverUnload = SnFlowUnload;

    return STATUS_SUCCESS;
}




