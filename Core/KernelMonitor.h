#pragma once

#include <QString>
#include <QVector>

namespace Sn {

// ---------------------------------------------------------------- 内核模块
struct KernelModuleDetail {
    QString name;
    QString path;
    QString typeText;    // 内核映像 / 驱动 / 文件系统驱动 …
    quint64 base = 0;
    quint64 size = 0;
};

// EnumDeviceDrivers + GetDeviceDriverBaseName/FileName，并按路径与 PE 特征粗分类
QVector<KernelModuleDetail> queryKernelModuleDetails(QString* error);

// ---------------------------------------------------------------- WMI
// 通过 WMI（ROOT\CIMV2）读取 Win32_OperatingSystem / Win32_Processor /
// Win32_PhysicalMemory / Win32_DiskDrive 的关键属性，返回可直接显示的多行文本
QString queryWmiSnapshot(QString* error);

// ---------------------------------------------------------------- ETW
struct EtwSessionInfo {
    QString name;
    QString stateText;
    quint32 buffers = 0;
    quint32 freeBuffers = 0;
    quint32 eventsLost = 0;
    quint32 buffersWritten = 0;
    quint32 buffersLost = 0;
    quint32 enableFlags = 0;
};

QVector<EtwSessionInfo> queryEtwSessions(QString* error);

} // namespace Sn
