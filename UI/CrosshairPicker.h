#pragma once

#include <QPointer>
#include <QWidget>

#include "Core/WindowTarget.h"

class QTimer;

namespace Sn {

// 应用瞄准镜：全屏透明准星拾取。
// - 只做「读取窗口 -> 选中 PID」，不执行任何危险操作；
// - 左键确认、右键 / Esc 取消；
// - 覆盖层 click-through，点击由低级鼠标钩子吞掉，不会落到目标窗口上。
class CrosshairPicker : public QWidget
{
    Q_OBJECT

public:
    explicit CrosshairPicker(QWidget* parent = nullptr);
    ~CrosshairPicker() override;

    void start();
    void cancel();

signals:
    void picked(quint32 pid, const Sn::WindowTarget& target);
    void cancelled();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void stopHooks();
    void installHooks();
    void refreshTarget();
    void applyPendingInput();
    void minimizeOwner();
    void restoreOwner();
    void drawInfoCard(QPainter& painter, const QPoint& cursorLocal) const;

    static qintptr __stdcall mouseHook(int code, quintptr wParam, qintptr lParam);
    static qintptr __stdcall keyboardHook(int code, quintptr wParam, qintptr lParam);

    QTimer* m_timer = nullptr;
    WindowTarget m_target;
    QPoint m_cursor;
    qint64 m_lastQueryMs = 0;
    qint64 m_startedMs = 0;
    bool m_active = false;

    void* m_mouseHookHandle = nullptr;
    void* m_keyboardHookHandle = nullptr;

    // 拾取期间被最小化的宿主窗口（本程序主窗口）
    QPointer<QWidget> m_ownerWindow;
    bool m_ownerWasMaximized = false;

    static CrosshairPicker* s_active;
    static bool s_leftDown;
    static bool s_leftPending;
    static bool s_cancelPending;
};

} // namespace Sn
