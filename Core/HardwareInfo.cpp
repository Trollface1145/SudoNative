#include "Core/HardwareInfo.h"

#include <QHash>
#include <QSet>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <powrprof.h>
#include <winioctl.h>

#include <cstring>
#include <vector>

#include "Core/Types.h"

namespace Sn {

namespace {

// 自备结构：部分 SDK 版本的 STORAGE_TEMPERATURE_DATA_DESCRIPTOR 没有对外暴露 Info[] 数组
struct SnTemperatureInfo {
    USHORT Index;
    BOOLEAN OverTemperature;
    BOOLEAN Shutdown;
    BOOLEAN Critical;
    BOOLEAN Warning;
    UCHAR Reserved0[2];
    ULONG Reserved1[2];
    ULONG Temperature;
    ULONG Reserved2[1];
};

struct SnTemperatureDescriptor {
    USHORT Version;
    USHORT Size;
    UCHAR CriticalTemperature;
    UCHAR WarningTemperature;
    USHORT InfoCount;
    UCHAR Reserved0[2];
    ULONG Reserved1[2];
    SnTemperatureInfo Info[1];
};

// CallNtPowerInformation(ProcessorInformation) 的输出结构（winnt/powrprof 里不一定可见）
struct SnProcessorPowerInformation {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};

QString ansiToQString(const char* text)
{
    if (!text || !*text)
        return QString();
    return QString::fromLocal8Bit(text).trimmed();
}

QString busTypeText(STORAGE_BUS_TYPE type)
{
    switch (type) {
    case BusTypeScsi: return QStringLiteral("SCSI");
    case BusTypeAtapi: return QStringLiteral("ATAPI");
    case BusTypeAta: return QStringLiteral("ATA");
    case BusType1394: return QStringLiteral("1394");
    case BusTypeSsa: return QStringLiteral("SSA");
    case BusTypeFibre: return QStringLiteral("Fibre");
    case BusTypeUsb: return QStringLiteral("USB");
    case BusTypeRAID: return QStringLiteral("RAID");
    case BusTypeiScsi: return QStringLiteral("iSCSI");
    case BusTypeSas: return QStringLiteral("SAS");
    case BusTypeSata: return QStringLiteral("SATA");
    case BusTypeSd: return QStringLiteral("SD");
    case BusTypeMmc: return QStringLiteral("MMC");
    case BusTypeVirtual: return QStringLiteral("虚拟");
    case BusTypeSpaces: return QStringLiteral("存储空间");
    case BusTypeNvme: return QStringLiteral("NVMe");
    case BusTypeSCM: return QStringLiteral("SCM");
    case BusTypeUfs: return QStringLiteral("UFS");
    default: return QStringLiteral("总线 %1").arg(static_cast<int>(type));
    }
}

QString driveTypeText(UINT type)
{
    switch (type) {
    case DRIVE_FIXED: return QStringLiteral("本地磁盘");
    case DRIVE_REMOVABLE: return QStringLiteral("可移动磁盘");
    case DRIVE_REMOTE: return QStringLiteral("网络驱动器");
    case DRIVE_CDROM: return QStringLiteral("光盘");
    case DRIVE_RAMDISK: return QStringLiteral("内存盘");
    default: return QStringLiteral("未知");
    }
}

QString macText(const BYTE* address, ULONG length)
{
    QStringList parts;
    for (ULONG i = 0; i < length; ++i)
        parts << QStringLiteral("%1").arg(address[i], 2, 16, QLatin1Char('0')).toUpper();
    return parts.join(QLatin1Char('-'));
}

QString sockAddrText(const SOCKET_ADDRESS& address)
{
    if (!address.lpSockaddr)
        return QString();
    wchar_t buffer[128] = {};
    DWORD length = 128;
    if (WSAAddressToStringW(address.lpSockaddr, address.iSockaddrLength, nullptr, buffer, &length) != 0)
        return QString();
    return QString::fromWCharArray(buffer);
}

QString ipFamilySuffix(const SOCKET_ADDRESS& address)
{
    if (!address.lpSockaddr)
        return QString();
    return address.lpSockaddr->sa_family == AF_INET6 ? QStringLiteral("/v6") : QString();
}

template <typename T>
bool ioctl(HANDLE handle, DWORD code, T* in, size_t inSize, void* out, DWORD outSize, DWORD* returned)
{
    DWORD bytes = 0;
    const BOOL ok = DeviceIoControl(handle, code, in, static_cast<DWORD>(inSize), out, outSize, &bytes, nullptr);
    if (returned)
        *returned = bytes;
    return ok != FALSE;
}

int queryDiskIndexForVolume(const QString& root)
{
    // "\\.\C:" 形式：卷设备号可以映射到物理磁盘编号
    QString devicePath = QStringLiteral("\\\\.\\%1").arg(root.left(2));
    HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(devicePath.utf16()), 0,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        handle = CreateFileW(reinterpret_cast<LPCWSTR>(devicePath.utf16()), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    if (handle == INVALID_HANDLE_VALUE)
        return -1;

    STORAGE_DEVICE_NUMBER number = {};
    DWORD bytes = 0;
    const BOOL ok = DeviceIoControl(handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &number,
                                    sizeof(number), &bytes, nullptr);
    CloseHandle(handle);
    return ok ? static_cast<int>(number.DeviceNumber) : -1;
}

} // namespace

QVector<VolumeEntry> queryVolumes(QString* error)
{
    QVector<VolumeEntry> result;

    const DWORD needed = GetLogicalDriveStringsW(0, nullptr);
    if (needed == 0) {
        if (error)
            *error = win32ErrorText(GetLastError());
        return result;
    }

    std::vector<wchar_t> buffer(needed + 1, L'\0');
    if (GetLogicalDriveStringsW(needed, buffer.data()) == 0) {
        if (error)
            *error = win32ErrorText(GetLastError());
        return result;
    }

    for (const wchar_t* drive = buffer.data(); *drive; drive += wcslen(drive) + 1) {
        VolumeEntry entry;
        entry.letter = QString::fromWCharArray(drive).left(2);

        const UINT type = GetDriveTypeW(drive);
        if (type == DRIVE_NO_ROOT_DIR)
            continue;

        entry.ready = true;
        entry.driveTypeText = driveTypeText(type);

        wchar_t label[64] = {};
        wchar_t fs[64] = {};
        DWORD serial = 0;
        DWORD maxComponent = 0;
        DWORD flags = 0;
        if (GetVolumeInformationW(drive, label, 64, &serial, &maxComponent, &flags, fs, 64)) {
            entry.label = QString::fromWCharArray(label);
            entry.fileSystem = QString::fromWCharArray(fs);
        }

        ULARGE_INTEGER freeToCaller = {};
        ULARGE_INTEGER total = {};
        ULARGE_INTEGER freeTotal = {};
        if (GetDiskFreeSpaceExW(drive, &freeToCaller, &total, &freeTotal)) {
            entry.totalBytes = total.QuadPart;
            entry.freeBytes = freeTotal.QuadPart;
        } else {
            entry.detail = win32ErrorText(GetLastError());
        }

        if (type == DRIVE_FIXED)
            entry.diskIndex = queryDiskIndexForVolume(entry.letter);

        result.push_back(entry);
    }

    return result;
}

QVector<PhysicalDiskEntry> queryPhysicalDisks(QString* error)
{
    QVector<PhysicalDiskEntry> result;

    // 先把卷到物理磁盘的映射建好，磁盘卡片里能列出自己的盘符
    QHash<int, QStringList> volumesByDisk;
    for (const VolumeEntry& volume : queryVolumes(nullptr)) {
        if (volume.diskIndex >= 0)
            volumesByDisk[volume.diskIndex] << volume.letter;
    }

    bool anyOpened = false;
    QString lastError;
    for (int index = 0; index < 32; ++index) {
        const QString path = QStringLiteral("\\\\.\\PhysicalDrive%1").arg(index);
        HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND)
                continue; // 该编号不存在，继续往后找
            if (code == ERROR_ACCESS_DENIED) {
                lastError = win32ErrorText(code);
                continue;
            }
            lastError = win32ErrorText(code);
            continue;
        }
        anyOpened = true;

        PhysicalDiskEntry disk;
        disk.index = index;
        disk.volumeLetters = volumesByDisk.value(index);

        GET_LENGTH_INFORMATION length = {};
        DWORD bytes = 0;
        if (DeviceIoControl(handle, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &length, sizeof(length), &bytes, nullptr))
            disk.sizeBytes = static_cast<quint64>(length.Length.QuadPart);

        STORAGE_PROPERTY_QUERY query = {};
        query.PropertyId = StorageDeviceProperty;
        query.QueryType = PropertyStandardQuery;

        std::vector<BYTE> descriptorBuffer(1024, 0);
        if (DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), descriptorBuffer.data(),
                            static_cast<DWORD>(descriptorBuffer.size()), &bytes, nullptr)) {
            const auto* descriptor = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(descriptorBuffer.data());
            if (descriptor->ProductIdOffset)
                disk.model = ansiToQString(reinterpret_cast<const char*>(descriptorBuffer.data() + descriptor->ProductIdOffset));
            if (descriptor->SerialNumberOffset)
                disk.serial = ansiToQString(reinterpret_cast<const char*>(descriptorBuffer.data() + descriptor->SerialNumberOffset));
            if (descriptor->ProductRevisionOffset)
                disk.firmware = ansiToQString(reinterpret_cast<const char*>(descriptorBuffer.data() + descriptor->ProductRevisionOffset));
            disk.busTypeText = busTypeText(descriptor->BusType);
            disk.removable = descriptor->RemovableMedia != FALSE;
            if (descriptor->RawDeviceProperties)
                disk.detail = QStringLiteral("设备属性 %1 字节").arg(descriptor->RawPropertiesLength);
        }

        // SSD / HDD：按“是否需要寻道”判定
        STORAGE_PROPERTY_QUERY seekQuery = {};
        seekQuery.PropertyId = StorageDeviceSeekPenaltyProperty;
        seekQuery.QueryType = PropertyStandardQuery;
        DEVICE_SEEK_PENALTY_DESCRIPTOR seek = {};
        if (DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &seekQuery, sizeof(seekQuery), &seek, sizeof(seek),
                            &bytes, nullptr)) {
            disk.mediaTypeText = seek.IncursSeekPenalty ? QStringLiteral("HDD（机械盘）")
                                                        : QStringLiteral("SSD / 无寻道介质");
        } else {
            disk.mediaTypeText = QStringLiteral("未知");
        }

        // 温度：StorageDeviceTemperatureProperty（Win10 1709+）
        STORAGE_PROPERTY_QUERY tempQuery = {};
        tempQuery.PropertyId = StorageDeviceTemperatureProperty;
        tempQuery.QueryType = PropertyStandardQuery;
        std::vector<BYTE> tempBuffer(sizeof(SnTemperatureDescriptor) + 8 * sizeof(SnTemperatureInfo), 0);
        if (DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &tempQuery, sizeof(tempQuery), tempBuffer.data(),
                            static_cast<DWORD>(tempBuffer.size()), &bytes, nullptr)) {
            const auto* temp = reinterpret_cast<const SnTemperatureDescriptor*>(tempBuffer.data());
            if (temp->InfoCount > 0 && temp->Info[0].Temperature > 0) {
                disk.smart.temperatureC = static_cast<int>(temp->Info[0].Temperature) - 273; // 开尔文 -> 摄氏
                disk.smart.queried = true;
            }
        }

        // 健康：预测失败状态
        STORAGE_PREDICT_FAILURE predict = {};
        if (DeviceIoControl(handle, IOCTL_STORAGE_PREDICT_FAILURE, nullptr, 0, &predict, sizeof(predict), &bytes,
                            nullptr)) {
            disk.smart.queried = true;
            disk.smart.predictFailure = predict.PredictFailure != 0;
        }

        if (disk.smart.queried)
            disk.smart.healthText = disk.smart.predictFailure ? QStringLiteral("SMART 预测将要故障")
                                                              : QStringLiteral("SMART 未报故障");
        else
            disk.smart.healthText = QStringLiteral("该设备不返回 SMART 数据（USB 桥接 / 虚拟盘常见）");

        CloseHandle(handle);
        result.push_back(disk);
    }

    if (!anyOpened && error)
        *error = lastError.isEmpty() ? QStringLiteral("未发现任何物理磁盘") : lastError;

    return result;
}

CpuDetail queryCpuDetail()
{
    CpuDetail detail;
    detail.logicalCores = static_cast<int>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &key)
        == ERROR_SUCCESS) {
        auto readString = [key](const wchar_t* name) {
            wchar_t buffer[256] = {};
            DWORD size = sizeof(buffer);
            DWORD type = 0;
            if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size) == ERROR_SUCCESS)
                return QString::fromWCharArray(buffer);
            return QString();
        };
        detail.brand = readString(L"ProcessorNameString");
        detail.identifier = readString(L"Identifier");
        detail.vendor = readString(L"VendorIdentifier");

        DWORD mhz = 0;
        DWORD size = sizeof(mhz);
        DWORD type = 0;
        if (RegQueryValueExW(key, L"~MHz", nullptr, &type, reinterpret_cast<LPBYTE>(&mhz), &size) == ERROR_SUCCESS)
            detail.baseMHz = static_cast<int>(mhz);
        RegCloseKey(key);
    }

    // 物理核心数 / 缓存
    DWORD length = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &length);
    if (length > 0) {
        std::vector<BYTE> buffer(length, 0);
        if (GetLogicalProcessorInformationEx(RelationAll, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()),
                                             &length)) {
            BYTE* cursor = buffer.data();
            BYTE* end = buffer.data() + length;
            int cores = 0;
            while (cursor < end) {
                auto* info = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(cursor);
                if (info->Relationship == RelationProcessorCore) {
                    ++cores;
                } else if (info->Relationship == RelationCache) {
                    const CACHE_RELATIONSHIP& cache = info->Cache;
                    if (cache.Level == 2)
                        detail.l2Bytes += cache.CacheSize;
                    else if (cache.Level == 3)
                        detail.l3Bytes += cache.CacheSize;
                }
                cursor += info->Size;
            }
            detail.physicalCores = cores;
        }
    }

    // 最大频率
    const int logical = qMax(1, detail.logicalCores);
    std::vector<SnProcessorPowerInformation> power(static_cast<size_t>(logical));
    if (CallNtPowerInformation(ProcessorInformation, nullptr, 0, power.data(),
                               static_cast<ULONG>(power.size() * sizeof(SnProcessorPowerInformation)))
        == 0) {
        detail.maxMHz = static_cast<int>(power[0].MaxMhz);
        if (detail.baseMHz <= 0)
            detail.baseMHz = static_cast<int>(power[0].CurrentMhz);
    }

    detail.virtualizationFirmware = IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED) != FALSE;

    const QString arch = detail.identifier;
    if (arch.contains(QStringLiteral("ARM"), Qt::CaseInsensitive))
        detail.architecture = QStringLiteral("ARM64");
    else if (arch.contains(QStringLiteral("AMD")))
        detail.architecture = QStringLiteral("x64（AMD）");
    else if (arch.contains(QStringLiteral("Intel")))
        detail.architecture = QStringLiteral("x64（Intel）");
    else
        detail.architecture = QStringLiteral("x64");

    return detail;
}

QVector<NetAdapterEntry> queryNetAdapters(QString* error)
{
    QVector<NetAdapterEntry> result;

    ULONG size = 16 * 1024;
    std::vector<BYTE> buffer(size, 0);
    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST;
    ULONG status = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr,
                                        reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &size);
    if (status == ERROR_BUFFER_OVERFLOW) {
        buffer.assign(size, 0);
        status = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
                                      &size);
    }
    if (status != NO_ERROR) {
        if (error)
            *error = QStringLiteral("GetAdaptersAddresses 失败：%1").arg(win32ErrorText(status));
        return result;
    }

    for (PIP_ADAPTER_ADDRESSES adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()); adapter;
         adapter = adapter->Next) {
        NetAdapterEntry entry;
        entry.alias = QString::fromWCharArray(adapter->FriendlyName);
        entry.description = QString::fromWCharArray(adapter->Description);
        entry.mac = adapter->PhysicalAddressLength > 0 ? macText(adapter->PhysicalAddress, adapter->PhysicalAddressLength)
                                                       : QStringLiteral("无 MAC（虚拟 / 回环）");
        entry.operUp = adapter->OperStatus == IfOperStatusUp;

        switch (adapter->IfType) {
        case IF_TYPE_ETHERNET_CSMACD: entry.typeText = QStringLiteral("以太网"); break;
        case IF_TYPE_IEEE80211: entry.typeText = QStringLiteral("Wi-Fi"); break;
        case IF_TYPE_SOFTWARE_LOOPBACK: entry.typeText = QStringLiteral("回环"); break;
        case IF_TYPE_TUNNEL: entry.typeText = QStringLiteral("隧道"); break;
        case IF_TYPE_PPP: entry.typeText = QStringLiteral("PPP"); break;
        default: entry.typeText = QStringLiteral("类型 %1").arg(static_cast<int>(adapter->IfType)); break;
        }

        if (adapter->TransmitLinkSpeed > 0 && adapter->TransmitLinkSpeed < 0xFFFFFFFFull)
            entry.speedText = QStringLiteral("%1 Mbps").arg(adapter->TransmitLinkSpeed / 1000000ull);
        else
            entry.speedText = QStringLiteral("未知 / 虚拟");

        for (IP_ADAPTER_UNICAST_ADDRESS* unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next) {
            const QString text = sockAddrText(unicast->Address);
            if (text.isEmpty())
                continue;
            if (unicast->Address.lpSockaddr->sa_family == AF_INET6)
                entry.ipv6 << text;
            else
                entry.ipv4 << text;
        }

        for (IP_ADAPTER_GATEWAY_ADDRESS_LH* gateway = adapter->FirstGatewayAddress; gateway; gateway = gateway->Next) {
            const QString text = sockAddrText(gateway->Address);
            if (!text.isEmpty() && gateway->Address.lpSockaddr->sa_family == AF_INET)
                entry.gateway = text;
        }

        QStringList dns;
        for (IP_ADAPTER_DNS_SERVER_ADDRESS_XP* server = adapter->FirstDnsServerAddress; server; server = server->Next) {
            const QString text = sockAddrText(server->Address);
            if (!text.isEmpty())
                dns << text;
        }
        entry.dns = dns.join(QStringLiteral("，"));

        MIB_IF_ROW2 row = {};
        row.InterfaceLuid = adapter->Luid;
        row.InterfaceIndex = adapter->IfIndex;
        if (GetIfEntry2(&row) == NO_ERROR) {
            entry.recvBytes = row.InOctets;
            entry.sentBytes = row.OutOctets;
        }

        result.push_back(entry);
    }

    return result;
}

} // namespace Sn
