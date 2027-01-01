#pragma once

// 四个 SudoNative 内核模块共用的设备对象脚手架。
// 只做：创建设备 + 符号链接 + 基本 IRP 直通，不隐藏任何对象、不拦文件/注册表操作。

#include <ntddk.h>

static NTSTATUS SnCreateDeviceAndLink(PDRIVER_OBJECT driver,
                                      PCWSTR deviceName,
                                      PCWSTR symbolicLinkName,
                                      PDEVICE_OBJECT* outDevice,
                                      PUNICODE_STRING* outLink)
{
    UNICODE_STRING deviceString;
    RtlInitUnicodeString(&deviceString, deviceName);

    PDEVICE_OBJECT device = NULL;
    NTSTATUS status = IoCreateDevice(driver, 0, &deviceString, FILE_DEVICE_UNKNOWN,
                                     FILE_DEVICE_SECURE_OPEN, FALSE, &device);
    if (!NT_SUCCESS(status))
        return status;

    device->Flags |= DO_BUFFERED_IO;
    device->Flags &= ~DO_DEVICE_INITIALIZING;

    UNICODE_STRING linkString;
    RtlInitUnicodeString(&linkString, symbolicLinkName);
    status = IoCreateSymbolicLink(&linkString, &deviceString);

    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(device);
        return status;
    }

    if (outDevice)
        *outDevice = device;
    if (outLink) {
        PUNICODE_STRING copy = (PUNICODE_STRING)ExAllocatePoolWithTag(NonPagedPoolNx,
                                                                     sizeof(UNICODE_STRING), 'nklS');
        if (copy) {
            RtlInitUnicodeString(copy, symbolicLinkName);
            *outLink = copy;
        } else {
            *outLink = NULL;
            IoDeleteSymbolicLink(&linkString);
            IoDeleteDevice(device);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    return STATUS_SUCCESS;
}

static VOID SnDeleteDeviceAndLink(PDEVICE_OBJECT device, PUNICODE_STRING link)
{
    if (link) {
        IoDeleteSymbolicLink(link);
        RtlInitUnicodeString(link, NULL);
        ExFreePool(link);
    }
    if (device)
        IoDeleteDevice(device);
}

// IRP_MJ_CREATE / CLOSE / CLEANUP 统一成功
static NTSTATUS SnPassThroughIrp(PDEVICE_OBJECT device, PIRP irp)
{
    UNREFERENCED_PARAMETER(device);
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

// 不支持的 IOCTL 明确返回“功能未实现”，不做假成功
static NTSTATUS SnUnsupportedIrp(PDEVICE_OBJECT device, PIRP irp)
{
    UNREFERENCED_PARAMETER(device);
    irp->IoStatus.Status = STATUS_NOT_IMPLEMENTED;
    irp->IoStatus.Information = 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_NOT_IMPLEMENTED;
}
