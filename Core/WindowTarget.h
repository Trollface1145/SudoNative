#pragma once

#include <QString>

#include "Core/Types.h"

namespace Sn {

// 瞄准镜的命中结果（只描述，不执行任何操作）
struct WindowTarget {
    bool valid = false;
    quint32 pid = 0;
    QString title;
    QString className;
    QString processName;
    QString path;
    IntegrityLevel integrity = IntegrityLevel::Unknown;
    bool viaUwpHost = false;      // 命中 UWP 代理进程 ApplicationFrameHost
    QString note;                 // 兜底说明（例如被遮挡、桌面）
};

// 取当前光标下的窗口并解析为真实进程（DPI / 多显示器按物理坐标处理）
WindowTarget resolveWindowTargetAtCursor(const QVector<unsigned long long>& ignoreWindows = {});

// 进程名（小写比较友好）
QString processImageName(quint32 pid);

} // namespace Sn
