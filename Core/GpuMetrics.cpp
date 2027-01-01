#include "Core/GpuMetrics.h"

#include <QString>

#include <windows.h>

#include <d3dcommon.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace Sn {

namespace {

const wchar_t* vendorName(unsigned int vendorId)
{
    switch (vendorId) {
    case 0x8086: return L"Intel";
    case 0x10DE: return L"NVIDIA";
    case 0x1002:
    case 0x1022: return L"AMD";
    case 0x1414: return L"Microsoft";
    default: break;
    }
    return L"其他";
}

QString trimDescription(const wchar_t* description)
{
    return QString::fromWCharArray(description).trimmed();
}

} // namespace

QString gpuVendorName(unsigned int vendorId)
{
    return QString::fromWCharArray(vendorName(vendorId));
}

QVector<GpuSample> sampleGpus()
{
    QVector<GpuSample> result;

    ComPtr<IDXGIFactory1> factory;
    const HRESULT createResult =
        CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(createResult)) {
        GpuSample failed;
        failed.note = QStringLiteral("DXGI 初始化失败（HRESULT 0x%1）")
                          .arg(static_cast<unsigned long>(createResult), 8, 16, QLatin1Char('0'));
        result.push_back(failed);
        return result;
    }

    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(index, adapter.GetAddressOf()) == DXGI_ERROR_NOT_FOUND)
            break;
        if (!adapter)
            break;

        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)))
            continue;

        // 同一物理适配器可能被重复枚举：LUID 相同，或描述 / 厂商 / 专用显存完全一致，都视为重复
        bool duplicated = false;
        for (const GpuSample& existing : result) {
            if (!existing.valid)
                continue;
            const bool sameLuid = existing.luidLow == desc.AdapterLuid.LowPart
                                  && existing.luidHigh == desc.AdapterLuid.HighPart;
            const bool sameIdentity = existing.name == trimDescription(desc.Description)
                                      && existing.vendorId == desc.VendorId
                                      && existing.dedicatedVideoBytes == desc.DedicatedVideoMemory;
            if (sameLuid || sameIdentity) {
                duplicated = true;
                break;
            }
        }
        if (duplicated)
            continue;

        GpuSample sample;
        sample.valid = true;
        sample.index = static_cast<int>(result.size());
        sample.luidLow = desc.AdapterLuid.LowPart;
        sample.luidHigh = desc.AdapterLuid.HighPart;
        sample.name = trimDescription(desc.Description);
        sample.vendorId = desc.VendorId;
        sample.vendor = gpuVendorName(desc.VendorId);
        sample.dedicatedVideoBytes = desc.DedicatedVideoMemory;
        sample.sharedSystemBytes = desc.SharedSystemMemory;

        ComPtr<IDXGIAdapter3> adapter3;
        if (SUCCEEDED(adapter.As(&adapter3))) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                sample.budgetBytes = info.Budget;
                sample.usageBytes = info.CurrentUsage;
                sample.availableBytes = info.AvailableForReservation;
                sample.budgetKnown = info.Budget > 0;
            }
        }
        if (!sample.budgetKnown)
            sample.note = QStringLiteral("该系统/驱动组合不支持 QueryVideoMemoryInfo，仅显示适配器静态显存。");

        result.push_back(sample);
    }

    if (result.isEmpty()) {
        GpuSample empty;
        empty.note = QStringLiteral("DXGI 未枚举到任何显示适配器。");
        result.push_back(empty);
    }
    return result;
}

} // namespace Sn
