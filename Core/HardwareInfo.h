#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace Sn {

// ---------------------------------------------------------------------------
// 磁盘 / 卷 / SMART
// ---------------------------------------------------------------------------

struct SmartEntry {
    bool queried = false;      // 是否成功发起过硬件查询
    bool predictFailure = false;
    int temperatureC = -1;     // -1 表示读不到（NVMe/USB 桥接常见）
    QString healthText;        // 可读结论
};

struct VolumeEntry {
    QString letter;            // "C:"
    QString label;
    QString fileSystem;
    QString driveTypeText;     // 本地磁盘 / 可移动磁盘 / 网络驱动器 …
    quint64 totalBytes = 0;
    quint64 freeBytes = 0;
    int diskIndex = -1;        // 对应的物理磁盘编号，-1 表示未知
    bool ready = false;
    QString detail;            // 读取失败原因等
};

struct PhysicalDiskEntry {
    int index = -1;
    QString model;
    QString serial;
    QString firmware;
    QString busTypeText;       // SATA / NVMe / USB / RAID …
    QString mediaTypeText;     // SSD / HDD / 未知
    quint64 sizeBytes = 0;
    bool removable = false;
    SmartEntry smart;
    QStringList volumeLetters; // 通过盘符关联到的卷
    QString detail;
};

QVector<VolumeEntry> queryVolumes(QString* error = nullptr);
QVector<PhysicalDiskEntry> queryPhysicalDisks(QString* error = nullptr);

// ---------------------------------------------------------------------------
// CPU
// ---------------------------------------------------------------------------

struct CpuDetail {
    QString brand;             // ProcessorNameString
    QString identifier;
    QString vendor;
    QString architecture;
    int physicalCores = 0;     // 物理核心
    int logicalCores = 0;      // 逻辑处理器
    int baseMHz = 0;           //
    int maxMHz = 0;            // 当前最高频率（CallNtPowerInformation）
    quint32 l2Bytes = 0;
    quint32 l3Bytes = 0;
    bool virtualizationFirmware = false;  // 固件虚拟化（VT-x/AMD-V）
    QString socket;
};

CpuDetail queryCpuDetail();

// ---------------------------------------------------------------------------
// 网络适配器（详细信息）
// ---------------------------------------------------------------------------

struct NetAdapterEntry {
    QString alias;             // 连接名（友好名）
    QString description;       // 硬件描述
    QString mac;
    QString typeText;          // 以太网 / Wi-Fi / 回环 …
    QString speedText;
    QStringList ipv4;
    QStringList ipv6;
    QString gateway;
    QString dns;
    bool operUp = false;
    quint64 recvBytes = 0;
    quint64 sentBytes = 0;
};

QVector<NetAdapterEntry> queryNetAdapters(QString* error = nullptr);

} // namespace Sn
