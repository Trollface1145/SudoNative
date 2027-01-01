#pragma once

#include <QString>
#include <QWidget>

namespace Sn {
namespace Glass {

// Win11 (build >= 22000) 时请求 DWM Mica 背景与圆角；Win10 直接返回 false（降级不透明浅色主题）。
bool applyBackdrop(QWidget* window);

// 用于主页/状态栏显示当前毛玻璃后端
QString backendDescription();

} // namespace Glass
} // namespace Sn
