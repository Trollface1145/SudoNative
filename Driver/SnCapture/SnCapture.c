#include <ntddk.h>
#include <initguid.h>
#define NDIS_WDM 1
#include <ndis.h>
#include <ndis/nbl.h>
#include <fwpsk.h>
#include <fwpmk.h>

#include "Driver/Common/SnCommon.h"
#include "Driver/SnCapture/SnCapturePublic.h"

// SnCapture.sys —— 流级抓包驱动
// WFP callout（FWPM_LAYER_ALE_FLOW_ESTABLISHED_V4）把每条新建流的协议、五元组与所属 PID
// 写入 256 条的内核环形缓冲；用户态用 IOCTL_SN_CAPTURE_FETCH 批量取走。
// 抓取本身在 classify 内同步完成（只做一次结构体拷贝），不在 DPC 里做任何分配。

// {8F1D5C20-7E2B-4C61-9A44-2D8A0B3E5C71}
DEFINE_GUID(SN_CAPTURE_CALLOUT_GUID, 0x8f1d5c20, 0x7e2b, 0x4c61, 0x9a, 0x44, 0x2d, 0x8a, 0x0b, 0x3e, 0x5c, 0x71);
// {8F1D5C21-7E2B-4C61-9A44-2D8A0B3E5C71}
DEFINE_GUID(SN_CAPTURE_SUBLAYER_GUID, 0x8f1d5c21, 0x7e2b, 0x4c61, 0x9a, 0x44, 0x2d, 0x8a, 0x0b, 0x3e, 0x5c, 0x71);

static PDEVICE_OBJECT g_Device = NULL;
static PUNICODE_STRING g_Link = NULL;

static HANDLE g_Engine = NULL;
static UINT32 g_CalloutId = 0;
static UINT64 g_FilterId = 0;
static BOOLEAN g_FiltersInstalled = FALSE;

static KSPIN_LOCK g_RingLock;
static SN_CAPTURE_EVENT g_Ring[SN_CAPTURE_RING_SIZE];
static ULONG g_RingHead = 0;     // 下一个写入位置
static ULONG g_RingCount = 0;    // 有效条目数

static volatile LONG g_Running = 0;
static volatile LONG64 g_Captured = 0;
static volatile LONG64 g_Dropped = 0;

static VOID SnCapturePush(const SN_CAPTURE_EVENT* event)
{
    KIRQL oldIrql;
    KeAcquireSpinLock(&g_RingLock, &oldIrql);
    if (g_RingCount == SN_CAPTURE_RING_SIZE)
        InterlockedIncrement64(&g_Dropped);   // 环形缓冲已满，最旧一条被覆盖
    g_Ring[g_RingHead] = *event;
    g_RingHead = (g_RingHead + 1) % SN_CAPTURE_RING_SIZE;
    if (g_RingCount < SN_CAPTURE_RING_SIZE)
        ++g_RingCount;
    KeReleaseSpinLock(&g_RingLock, oldIrql);
}

static VOID NTAPI SnCaptureClassify(const FWPS_INCOMING_VALUES0* inFixedValues,
                                    const FWPS_INCOMING_METADATA_VALUES0* inMetaValues,
                                    void* layerData,
                                    const void* classifyContext,
                                    const FWPS_FILTER0* filter,
                                    UINT64 flowContext,
                                    FWPS_CLASSIFY_OUT0* classifyOut)
{
    UNREFERENCED_PARAMETER(layerData);
    UNREFERENCED_PARAMETER(classifyContext);
    UNREFERENCED_PARAMETER(filter);
    UNREFERENCED_PARAMETER(flowContext);

    classifyOut->actionType = FWP_ACTION_CONTINUE;

    if (InterlockedCompareExchange(&g_Running, 0, 0) == 0)
        return;
    if (inFixedValues->layerId != FWPS_LAYER_ALE_FLOW_ESTABLISHED_V4)
        return;

    SN_CAPTURE_EVENT event;
    RtlZeroMemory(&event, sizeof(event));
    event.Timestamp = KeQueryInterruptTime();
    event.Protocol = inFixedValues->incomingValue[FWPS_FIELD_ALE_FLOW_ESTABLISHED_V4_IP_PROTOCOL].value.uint8;
    event.LocalPort = inFixedValues->incomingValue[FWPS_FIELD_ALE_FLOW_ESTABLISHED_V4_IP_LOCAL_PORT].value.uint16;
    event.RemotePort = inFixedValues->incomingValue[FWPS_FIELD_ALE_FLOW_ESTABLISHED_V4_IP_REMOTE_PORT].value.uint16;
    const UINT32 localAddress =
        inFixedValues->incomingValue[FWPS_FIELD_ALE_FLOW_ESTABLISHED_V4_IP_LOCAL_ADDRESS].value.uint32;
    const UINT32 remoteAddress =
        inFixedValues->incomingValue[FWPS_FIELD_ALE_FLOW_ESTABLISHED_V4_IP_REMOTE_ADDRESS].value.uint32;
    RtlCopyMemory(event.LocalAddress, &localAddress, sizeof(localAddress));
    RtlCopyMemory(event.RemoteAddress, &remoteAddress, sizeof(remoteAddress));

    if ((inMetaValues->currentMetadataValues & FWPS_METADATA_FIELD_PROCESS_ID) != 0)
        event.ProcessId = (ULONG)inMetaValues->processId;

    SnCapturePush(&event);
    InterlockedIncrement64(&g_Captured);
}

static NTSTATUS NTAPI SnCaptureNotify(FWPS_CALLOUT_NOTIFY_TYPE notifyType,
                                      const GUID* filterKey,
                                      FWPS_FILTER0* filter)
{
    UNREFERENCED_PARAMETER(notifyType);
    UNREFERENCED_PARAMETER(filterKey);
    UNREFERENCED_PARAMETER(filter);
    return STATUS_SUCCESS;
}

static NTSTATUS SnCaptureInstallFilters(void)
{
    if (g_FiltersInstalled)
        return STATUS_SUCCESS;

    FWPS_CALLOUT0 callout;
    RtlZeroMemory(&callout, sizeof(callout));
    callout.calloutKey = SN_CAPTURE_CALLOUT_GUID;
    callout.flags = 0;
    callout.classifyFn = SnCaptureClassify;
    callout.notifyFn = SnCaptureNotify;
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
    sublayer.subLayerKey = SN_CAPTURE_SUBLAYER_GUID;
    sublayer.displayData.name = L"SudoNative SnCapture Sublayer";
    sublayer.displayData.description = L"Flow telemetry layer for SudoNative";
    sublayer.weight = 0x4000;
    FwpmSubLayerAdd0(g_Engine, &sublayer, NULL);

    FWPM_CALLOUT0 calloutObject;
    RtlZeroMemory(&calloutObject, sizeof(calloutObject));
    calloutObject.calloutKey = SN_CAPTURE_CALLOUT_GUID;
    calloutObject.displayData.name = L"SudoNative SnCapture Callout";
    calloutObject.displayData.description = L"Records established IPv4 flows";
    calloutObject.applicableLayer = FWPM_LAYER_ALE_FLOW_ESTABLISHED_V4;
    FwpmCalloutAdd0(g_Engine, &calloutObject, NULL, NULL);

    FWPM_FILTER0 filter;
    RtlZeroMemory(&filter, sizeof(filter));
    filter.displayData.name = L"SudoNative SnCapture Establised V4";
    filter.layerKey = FWPM_LAYER_ALE_FLOW_ESTABLISHED_V4;
    filter.subLayerKey = SN_CAPTURE_SUBLAYER_GUID;
    filter.action.type = FWP_ACTION_CALLOUT_TERMINATING;
    filter.action.calloutKey = SN_CAPTURE_CALLOUT_GUID;
    filter.weight.type = FWP_EMPTY;
    filter.numFilterConditions = 0;
    filter.filterCondition = NULL;
    status = FwpmFilterAdd0(g_Engine, &filter, NULL, &g_FilterId);
    if (!NT_SUCCESS(status))
        return status;

    g_FiltersInstalled = TRUE;
    return STATUS_SUCCESS;
}

static VOID SnCaptureRemoveFilters(void)
{
    if (g_Engine) {
        if (g_FilterId) {
            FwpmFilterDeleteById0(g_Engine, g_FilterId);
            g_FilterId = 0;
        }
        FwpmCalloutDeleteByKey0(g_Engine, &SN_CAPTURE_CALLOUT_GUID);
        FwpmSubLayerDeleteByKey0(g_Engine, &SN_CAPTURE_SUBLAYER_GUID);
        FwpmEngineClose0(g_Engine);
        g_Engine = NULL;
    }
    if (g_CalloutId) {
        FwpsCalloutUnregisterById0(g_CalloutId);
        g_CalloutId = 0;
    }
    g_FiltersInstalled = FALSE;
}

static NTSTATUS SnCaptureDeviceControl(PDEVICE_OBJECT device, PIRP irp)
{
    UNREFERENCED_PARAMETER(device);

    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    const ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    const ULONG outputLength = stack->Parameters.DeviceIoControl.OutputBufferLength;

    PVOID buffer = irp->AssociatedIrp.SystemBuffer;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG information = 0;

    switch (code) {
    case IOCTL_SN_CAPTURE_INFO:
        if (outputLength < sizeof(SN_CAPTURE_INFO) || !buffer) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PSN_CAPTURE_INFO info = (PSN_CAPTURE_INFO)buffer;
            RtlZeroMemory(info, sizeof(*info));
            info->AbiVersion = SN_CAPTURE_ABI_VERSION;
            info->Running = (ULONG)InterlockedCompareExchange(&g_Running, 0, 0);
            info->BufferCapacity = SN_CAPTURE_RING_SIZE;
            info->Buffered = g_RingCount;
            info->Captured = (ULONGLONG)g_Captured;
            info->Dropped = (ULONGLONG)g_Dropped;
            information = sizeof(*info);
        }
        break;

    case IOCTL_SN_CAPTURE_START:
        status = SnCaptureInstallFilters();
        if (NT_SUCCESS(status))
            InterlockedExchange(&g_Running, 1);
        else
            SnCaptureRemoveFilters();
        information = 0;
        break;

    case IOCTL_SN_CAPTURE_STOP:
        InterlockedExchange(&g_Running, 0);
        SnCaptureRemoveFilters();   // 停止时把 WFP 过滤器彻底摘掉，不留常驻负担
        information = 0;
        break;

    case IOCTL_SN_CAPTURE_RESET:
        {
            KIRQL oldIrql;
            KeAcquireSpinLock(&g_RingLock, &oldIrql);
            g_RingHead = 0;
            g_RingCount = 0;
            KeReleaseSpinLock(&g_RingLock, oldIrql);
            InterlockedExchange64(&g_Captured, 0);
            InterlockedExchange64(&g_Dropped, 0);
            information = 0;
        }
        break;

    case IOCTL_SN_CAPTURE_FETCH:
        if (outputLength < sizeof(SN_CAPTURE_FETCH_RESPONSE) || !buffer) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PSN_CAPTURE_FETCH_RESPONSE response = (PSN_CAPTURE_FETCH_RESPONSE)buffer;
            RtlZeroMemory(response, sizeof(*response));
            response->Status = STATUS_SUCCESS;
            response->Running = (ULONG)InterlockedCompareExchange(&g_Running, 0, 0);

            KIRQL oldIrql;
            KeAcquireSpinLock(&g_RingLock, &oldIrql);
            ULONG taken = g_RingCount;
            if (taken > SN_CAPTURE_MAX_FETCH)
                taken = SN_CAPTURE_MAX_FETCH;
            // 取最旧的 taken 条
            const ULONG start = (g_RingHead + SN_CAPTURE_RING_SIZE - g_RingCount) % SN_CAPTURE_RING_SIZE;
            for (ULONG i = 0; i < taken; ++i)
                response->Events[i] = g_Ring[(start + i) % SN_CAPTURE_RING_SIZE];
            g_RingCount -= taken;
            response->Count = taken;
            KeReleaseSpinLock(&g_RingLock, oldIrql);
            information = sizeof(*response);
        }
        break;

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static VOID SnCaptureUnload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
    SnCaptureRemoveFilters();
    SnDeleteDeviceAndLink(g_Device, g_Link);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registryPath)
{
    UNREFERENCED_PARAMETER(registryPath);

    KeInitializeSpinLock(&g_RingLock);

    NTSTATUS status = SnCreateDeviceAndLink(driver, SN_CAPTURE_DEVICE_NAME, SN_CAPTURE_SYMLINK_NAME,
                                            &g_Device, &g_Link);
    if (!NT_SUCCESS(status))
        return status;

    driver->MajorFunction[IRP_MJ_CREATE] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_CLOSE] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_CLEANUP] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SnCaptureDeviceControl;
    driver->DriverUnload = SnCaptureUnload;

    return STATUS_SUCCESS;
}




