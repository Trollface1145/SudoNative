#include <ntddk.h>
#include "Driver/Common/SnCommon.h"
#include "Driver/SnStable/SnStablePublic.h"

// SnStable.sys —— 稳定性测试驱动（真实内核压力源，不做任何会必然蓝屏的注入）
//
// 提供两类可观测压力：
//   1) 内核池压力：非分页池批量分配/填充/释放，用来观察分页池与非分页池曲线、
//      分配失败率与延迟抖动。全部释放，不故意泄漏。
//   2) 自旋锁竞争压力：多个系统线程在 DISPATCH_LEVEL 抢同一把自旋锁，
//      统计成功获取次数与被拒次数（真实竞争，不是死循环空转）。
//
// 明确不提供：内核态空指针解引用 / 栈溢出注入（必然 BSOD，属于破坏性操作）。

static PDEVICE_OBJECT g_Device = NULL;
static PUNICODE_STRING g_Link = NULL;

static volatile LONG64 g_TotalAllocations = 0;
static volatile LONG64 g_TotalFrees = 0;
static volatile LONG64 g_LastElapsedMs = 0;
static volatile LONG g_Running = 0;
static KMUTEX g_BusyMutex;

typedef struct _SN_SPIN_CONTEXT {
    KSPIN_LOCK Lock;
    volatile LONG64 Acquires;
    volatile LONG64 Contentions;
    volatile LONG Stop;
    volatile LONG Remaining;
    KEVENT Done;
} SN_SPIN_CONTEXT, *PSN_SPIN_CONTEXT;

static VOID SnStableUnload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
    SnDeleteDeviceAndLink(g_Device, g_Link);
}

// ---------------------------------------------------------------------------
// 内核池压力
// ---------------------------------------------------------------------------
static NTSTATUS SnStablePoolStress(PSN_STABLE_POOL_REQUEST request, PSN_STABLE_POOL_RESPONSE response)
{
    ULONG durationMs = request->DurationMs; if (durationMs < 100) durationMs = 100; if (durationMs > 60000) durationMs = 60000;
    ULONG chunkCount = request->ChunkCount; if (chunkCount < 1) chunkCount = 1; if (chunkCount > 4096) chunkCount = 4096;
    ULONG chunkSize = request->ChunkSize; if (chunkSize < 16) chunkSize = 16; if (chunkSize > 1024u * 1024u) chunkSize = 1024u * 1024u;

    PVOID* chunks = (PVOID*)ExAllocatePoolWithTag(NonPagedPoolNx,
                                            sizeof(PVOID) * (SIZE_T)chunkCount, 'pSNS');
    if (!chunks) {
        response->Status = STATUS_INSUFFICIENT_RESOURCES;
        return STATUS_SUCCESS;
    }

    const ULONGLONG deadline = KeQueryInterruptTime() + ((ULONGLONG)durationMs * 10000ull);
    ULONGLONG allocations = 0;
    ULONGLONG frees = 0;
    ULONGLONG failed = 0;
    ULONGLONG bytes = 0;
    ULONGLONG peak = 0;
    ULONG rounds = 0;

    for (;;) {
        for (ULONG i = 0; i < chunkCount; ++i) {
            PVOID block = ExAllocatePoolWithTag(NonPagedPoolNx, chunkSize, 'bSNS');
            if (!block) {
                ++failed;
                chunks[i] = NULL;
                continue;
            }
            // 真实触碰内存，避免只分配不提交
            RtlFillMemory(block, chunkSize, (UCHAR)(i & 0xFF));
            chunks[i] = block;
            ++allocations;
            bytes += chunkSize;
            if (bytes > peak)
                peak = bytes;
        }

        for (ULONG i = 0; i < chunkCount; ++i) {
            if (chunks[i]) {
                ExFreePool(chunks[i]);
                chunks[i] = NULL;
                ++frees;
                bytes -= chunkSize;
            }
        }
        ++rounds;

        if (KeQueryInterruptTime() >= deadline)
            break;

        LARGE_INTEGER delay;
        delay.QuadPart = -1000 * 10;  // 1 ms
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }

    ExFreePool(chunks);

    InterlockedAdd64(&g_TotalAllocations, (LONG64)allocations);
    InterlockedAdd64(&g_TotalFrees, (LONG64)frees);

    response->Status = STATUS_SUCCESS;
    response->Rounds = rounds;
    response->Allocations = allocations;
    response->Frees = frees;
    response->FailedAllocations = failed;
    response->PeakBytes = peak;
    response->ElapsedMs = durationMs;
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// 自旋锁竞争压力
// ---------------------------------------------------------------------------
static VOID SnSpinWorker(PVOID context)
{
    PSN_SPIN_CONTEXT ctx = (PSN_SPIN_CONTEXT)context;
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    while (InterlockedCompareExchange(&ctx->Stop, 0, 0) == 0) {
        KIRQL oldIrql;
        KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
        if (KeTryToAcquireSpinLockAtDpcLevel(&ctx->Lock)) {
            InterlockedIncrement64(&ctx->Acquires);
            KeReleaseSpinLockFromDpcLevel(&ctx->Lock);
        } else {
            InterlockedIncrement64(&ctx->Contentions);
        }
        KeLowerIrql(oldIrql);
    }

    if (InterlockedDecrement(&ctx->Remaining) == 0)
        KeSetEvent(&ctx->Done, IO_NO_INCREMENT, FALSE);

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS SnStableSpinStress(PSN_STABLE_SPIN_REQUEST request, PSN_STABLE_SPIN_RESPONSE response)
{
    ULONG threads = request->Threads; if (threads < 1) threads = 1; if (threads > 64) threads = 64;
    ULONG durationMs = request->DurationMs; if (durationMs < 100) durationMs = 100; if (durationMs > 60000) durationMs = 60000;

    SN_SPIN_CONTEXT ctx;
    RtlZeroMemory(&ctx, sizeof(ctx));
    KeInitializeSpinLock(&ctx.Lock);
    KeInitializeEvent(&ctx.Done, NotificationEvent, FALSE);
    ctx.Remaining = (LONG)threads;

    HANDLE handles[64] = { 0 };
    ULONG started = 0;
    for (ULONG i = 0; i < threads; ++i) {
        HANDLE handle = NULL;
        NTSTATUS status = PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                               SnSpinWorker, &ctx);
        if (!NT_SUCCESS(status))
            break;
        handles[started++] = handle;
    }

    if (started == 0) {
        response->Status = STATUS_INSUFFICIENT_RESOURCES;
        return STATUS_SUCCESS;
    }

    LARGE_INTEGER delay;
    delay.QuadPart = -1000 * 10 * (LONGLONG)durationMs;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    InterlockedExchange(&ctx.Stop, 1);
    KeWaitForSingleObject(&ctx.Done, Executive, KernelMode, FALSE, NULL);

    for (ULONG i = 0; i < started; ++i) {
        if (handles[i]) {
            ZwClose(handles[i]);
            handles[i] = NULL;
        }
    }

    response->Status = STATUS_SUCCESS;
    response->Threads = started;
    response->Acquires = (ULONGLONG)ctx.Acquires;
    response->Contentions = (ULONGLONG)ctx.Contentions;
    response->ElapsedMs = durationMs;
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
// IOCTL 派发
// ---------------------------------------------------------------------------
static NTSTATUS SnStableDeviceControl(PDEVICE_OBJECT device, PIRP irp)
{
    UNREFERENCED_PARAMETER(device);

    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    const ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    const ULONG inputLength = stack->Parameters.DeviceIoControl.InputBufferLength;
    const ULONG outputLength = stack->Parameters.DeviceIoControl.OutputBufferLength;

    PVOID buffer = irp->AssociatedIrp.SystemBuffer;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG information = 0;

    if (code != IOCTL_SN_STABLE_INFO) {
        // 同一时间只允许一个压测，避免互相污染统计
        if (KeWaitForSingleObject(&g_BusyMutex, Executive, KernelMode, FALSE, NULL) != STATUS_SUCCESS) {
            irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
            IoCompleteRequest(irp, IO_NO_INCREMENT);
            return STATUS_UNSUCCESSFUL;
        }
        InterlockedExchange(&g_Running, 1);
    }

    switch (code) {
    case IOCTL_SN_STABLE_INFO:
        if (outputLength < sizeof(SN_STABLE_INFO) || !buffer) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PSN_STABLE_INFO info = (PSN_STABLE_INFO)buffer;
            RtlZeroMemory(info, sizeof(*info));
            info->AbiVersion = SN_STABLE_ABI_VERSION;
            info->Running = (ULONG)InterlockedCompareExchange(&g_Running, 0, 0);
            info->TotalAllocations = (ULONGLONG)g_TotalAllocations;
            info->TotalFrees = (ULONGLONG)g_TotalFrees;
            info->LastElapsedMs = (ULONGLONG)g_LastElapsedMs;
            information = sizeof(*info);
        }
        break;

    case IOCTL_SN_STABLE_POOL_STRESS:
        if (inputLength < sizeof(SN_STABLE_POOL_REQUEST) || !buffer
            || outputLength < sizeof(SN_STABLE_POOL_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            SN_STABLE_POOL_RESPONSE response;
            RtlZeroMemory(&response, sizeof(response));
            SnStablePoolStress((PSN_STABLE_POOL_REQUEST)buffer, &response);
            InterlockedExchange64(&g_LastElapsedMs, (LONG64)response.ElapsedMs);
            RtlCopyMemory(buffer, &response, sizeof(response));
            information = sizeof(response);
        }
        break;

    case IOCTL_SN_STABLE_SPIN_STRESS:
        if (inputLength < sizeof(SN_STABLE_SPIN_REQUEST) || !buffer
            || outputLength < sizeof(SN_STABLE_SPIN_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            SN_STABLE_SPIN_RESPONSE response;
            RtlZeroMemory(&response, sizeof(response));
            SnStableSpinStress((PSN_STABLE_SPIN_REQUEST)buffer, &response);
            InterlockedExchange64(&g_LastElapsedMs, (LONG64)response.ElapsedMs);
            RtlCopyMemory(buffer, &response, sizeof(response));
            information = sizeof(response);
        }
        break;

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    if (code != IOCTL_SN_STABLE_INFO) {
        InterlockedExchange(&g_Running, 0);
        KeReleaseMutex(&g_BusyMutex, FALSE);
    }

    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registryPath)
{
    UNREFERENCED_PARAMETER(registryPath);

    KeInitializeMutex(&g_BusyMutex, 0);

    NTSTATUS status = SnCreateDeviceAndLink(driver, SN_STABLE_DEVICE_NAME, SN_STABLE_SYMLINK_NAME,
                                            &g_Device, &g_Link);
    if (!NT_SUCCESS(status))
        return status;

    driver->MajorFunction[IRP_MJ_CREATE] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_CLOSE] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_CLEANUP] = SnPassThroughIrp;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SnStableDeviceControl;
    driver->DriverUnload = SnStableUnload;

    return STATUS_SUCCESS;
}

