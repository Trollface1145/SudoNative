#include "UI/GlassHelper.h"

#include <windows.h>
#include <dwmapi.h>

#include "Core/Privilege.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

namespace Sn {
namespace Glass {

namespace {

bool g_micaApplied = false;

} // namespace

bool applyBackdrop(QWidget* window)
{
    g_micaApplied = false;
    if (!window)
        return false;
    if (!isWindows11())
        return false;

    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    if (!hwnd)
        return false;

    // 浅色标题栏
    BOOL dark = FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

    // 圆角（DWMWCP_ROUND = 2）
    const int corner = 2;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

    // Mica 背景（DWMSBT_MAINWINDOW = 2）
    const int backdrop = 2;
    const HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    g_micaApplied = SUCCEEDED(hr);
    return g_micaApplied;
}

QString backendDescription()
{
    if (!isWindows11())
        return QStringLiteral("降级不透明浅色主题（Win10）");
    if (g_micaApplied)
        return QStringLiteral("DWM Mica（Win11）");
    return QStringLiteral("DWM 背景不可用，已降级为半透明浅色");
}

} // namespace Glass
} // namespace Sn
