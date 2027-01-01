#include "UI/CrosshairPicker.h"

#include <QCursor>
#include <QDateTime>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>

#include <windows.h>

namespace Sn {

CrosshairPicker* CrosshairPicker::s_active = nullptr;
bool CrosshairPicker::s_leftDown = false;
bool CrosshairPicker::s_leftPending = false;
bool CrosshairPicker::s_cancelPending = false;

namespace {
constexpr int kGap = 26;          // 准星中心留空，便于看清目标
constexpr int kArmLength = 220;   // 准星臂长

QString integrityShortText(IntegrityLevel level)
{
    switch (level) {
    case IntegrityLevel::Untrusted: return QStringLiteral("不可信");
    case IntegrityLevel::Low: return QStringLiteral("低");
    case IntegrityLevel::Medium: return QStringLiteral("中");
    case IntegrityLevel::MediumPlus: return QStringLiteral("中+");
    case IntegrityLevel::High: return QStringLiteral("高");
    case IntegrityLevel::System: return QStringLiteral("系统");
    case IntegrityLevel::Protected: return QStringLiteral("受保护");
    default: return QStringLiteral("未知");
    }
}
} // namespace

CrosshairPicker::CrosshairPicker(QWidget* parent)
    : QWidget(parent, Qt::FramelessWindowHint | Qt::Tool | Qt::WindowStaysOnTopHint
                          | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus)
{
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setWindowTitle(QStringLiteral("SudoNative 应用瞄准镜"));

    m_timer = new QTimer(this);
    m_timer->setInterval(16);
    connect(m_timer, &QTimer::timeout, this, [this]() {
        applyPendingInput();
        m_cursor = QCursor::pos();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - m_lastQueryMs > 70) {
            m_lastQueryMs = now;
            refreshTarget();
        }
        update();
    });
}

CrosshairPicker::~CrosshairPicker()
{
    stopHooks();
}

void CrosshairPicker::start()
{
    if (m_active)
        return;

    QRect unionRect;
    for (const QScreen* screen : QGuiApplication::screens())
        unionRect = unionRect.united(screen->geometry());

    setGeometry(unionRect);
    m_target = WindowTarget();
    m_lastQueryMs = 0;
    m_active = true;
    s_active = this;
    s_leftDown = false;
    s_leftPending = false;
    s_cancelPending = false;
    m_startedMs = QDateTime::currentMSecsSinceEpoch();

    m_cursor = QCursor::pos();
    minimizeOwner();
    refreshTarget();
    show();
    raise();
    ShowCursor(FALSE);
    installHooks();
    m_timer->start();
    update();
}

void CrosshairPicker::minimizeOwner()
{
    // 本窗口是全屏置顶覆盖层，主窗口留在原地会把目标窗口顶到后面，导致选不中
    QWidget* owner = parentWidget() ? parentWidget()->window() : nullptr;
    if (!owner)
        return;
    m_ownerWindow = owner;
    m_ownerWasMaximized = owner->isMaximized();
    owner->showMinimized();
}

void CrosshairPicker::restoreOwner()
{
    if (!m_ownerWindow)
        return;
    QWidget* owner = m_ownerWindow.data();
    m_ownerWindow = nullptr;
    if (!owner)
        return;
    // 选完把主窗口拿回来并最大化（用户要求：选择时最小化、选中后最大化）
    owner->showNormal();
    owner->showMaximized();
    owner->raise();
    owner->activateWindow();
}

void CrosshairPicker::cancel()
{
    if (!m_active)
        return;
    m_active = false;
    m_timer->stop();
    stopHooks();
    ShowCursor(TRUE);
    hide();
    s_active = nullptr;
    restoreOwner();
    emit cancelled();
}

void CrosshairPicker::installHooks()
{
    HMODULE module = GetModuleHandleW(nullptr);
    m_mouseHookHandle = SetWindowsHookExW(WH_MOUSE_LL,
                                          reinterpret_cast<HOOKPROC>(&CrosshairPicker::mouseHook),
                                          module, 0);
    m_keyboardHookHandle = SetWindowsHookExW(WH_KEYBOARD_LL,
                                             reinterpret_cast<HOOKPROC>(&CrosshairPicker::keyboardHook),
                                             module, 0);
}

void CrosshairPicker::stopHooks()
{
    if (m_mouseHookHandle) {
        UnhookWindowsHookEx(static_cast<HHOOK>(m_mouseHookHandle));
        m_mouseHookHandle = nullptr;
    }
    if (m_keyboardHookHandle) {
        UnhookWindowsHookEx(static_cast<HHOOK>(m_keyboardHookHandle));
        m_keyboardHookHandle = nullptr;
    }
}

qintptr __stdcall CrosshairPicker::mouseHook(int code, quintptr wParam, qintptr lParam)
{
    if (code == HC_ACTION && s_active) {
        switch (wParam) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
            // 只认「先按下、再抬起」的完整左键动作，单独一次抬起不确认，避免误确认
            if (wParam == WM_LBUTTONDOWN) {
                s_leftDown = true;
            } else if (wParam == WM_LBUTTONUP) {
                if (s_leftDown)
                    s_leftPending = true;
                s_leftDown = false;
            }
            if (wParam == WM_RBUTTONUP)
                s_cancelPending = true;
            // 吞掉按键，保证不会误触目标窗口
            return 1;
        default:
            break;
        }
    }
    return CallNextHookEx(nullptr, code, static_cast<WPARAM>(wParam), static_cast<LPARAM>(lParam));
}

qintptr __stdcall CrosshairPicker::keyboardHook(int code, quintptr wParam, qintptr lParam)
{
    if (code == HC_ACTION && s_active && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (info && info->vkCode == VK_ESCAPE) {
            s_cancelPending = true;
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, static_cast<WPARAM>(wParam), static_cast<LPARAM>(lParam));
}

void CrosshairPicker::applyPendingInput()
{
    if (!m_active)
        return;

    if (s_cancelPending) {
        s_cancelPending = false;
        s_leftPending = false;
        cancel();
        return;
    }

    if (!s_leftPending)
        return;

    s_leftPending = false;

    // 起始 350ms 宽限期：忽略刚进入瞄准镜时的残留点击
    if (QDateTime::currentMSecsSinceEpoch() - m_startedMs < 350)
        return;

    refreshTarget();
    if (!m_target.valid) {
        // 没有有效目标：保持拾取状态，避免误确认
        return;
    }

    const WindowTarget confirmed = m_target;
    m_active = false;
    m_timer->stop();
    stopHooks();
    ShowCursor(TRUE);
    hide();
    s_active = nullptr;
    restoreOwner();
    emit picked(confirmed.pid, confirmed);
}

void CrosshairPicker::refreshTarget()
{
    QVector<unsigned long long> ignore;
    ignore.push_back(static_cast<unsigned long long>(winId()));
    m_target = resolveWindowTargetAtCursor(ignore);
}

void CrosshairPicker::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    if (!m_active)
        return;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 轻微压暗，让准星与信息卡更清晰；窗口本身不改变透明度
    painter.fillRect(rect(), QColor(15, 23, 42, 38));

    const QPoint cursorLocal = m_cursor - geometry().topLeft();

    // 准星
    QPen pen(QColor(255, 255, 255, 210), 1.0);
    painter.setPen(pen);
    painter.drawLine(QPoint(cursorLocal.x() - kArmLength, cursorLocal.y()),
                     QPoint(cursorLocal.x() - kGap, cursorLocal.y()));
    painter.drawLine(QPoint(cursorLocal.x() + kGap, cursorLocal.y()),
                     QPoint(cursorLocal.x() + kArmLength, cursorLocal.y()));
    painter.drawLine(QPoint(cursorLocal.x(), cursorLocal.y() - kArmLength),
                     QPoint(cursorLocal.x(), cursorLocal.y() - kGap));
    painter.drawLine(QPoint(cursorLocal.x(), cursorLocal.y() + kGap),
                     QPoint(cursorLocal.x(), cursorLocal.y() + kArmLength));

    QPen accent(QColor(37, 99, 235, 235), 1.6);
    painter.setPen(accent);
    painter.drawEllipse(cursorLocal, kGap + 6, kGap + 6);
    painter.setBrush(QColor(37, 99, 235, 235));
    painter.drawEllipse(cursorLocal, 2, 2);
    painter.setBrush(Qt::NoBrush);

    drawInfoCard(painter, cursorLocal);
}

void CrosshairPicker::drawInfoCard(QPainter& painter, const QPoint& cursorLocal) const
{
    const int cardWidth = 460;
    const QFont base = painter.font();
    QFont titleFont = base;
    titleFont.setPointSizeF(10.5);
    titleFont.setBold(true);
    QFont smallFont = base;
    smallFont.setPointSizeF(9.0);

    QStringList lines;
    if (!m_target.valid) {
        lines << QStringLiteral("未命中窗口");
        if (!m_target.note.isEmpty())
            lines << m_target.note;
    } else {
        lines << QStringLiteral("PID %1 · %2")
                     .arg(m_target.pid)
                     .arg(m_target.processName.isEmpty() ? QStringLiteral("(未知进程)")
                                                        : m_target.processName);
        lines << QStringLiteral("标题：%1").arg(m_target.title);
        lines << QStringLiteral("类名：%1").arg(m_target.className);
        lines << QStringLiteral("完整性：%1").arg(integrityShortText(m_target.integrity));
        if (!m_target.path.isEmpty())
            lines << QStringLiteral("路径：%1").arg(m_target.path);
        else
            lines << QStringLiteral("路径：读取被拒绝");
        if (m_target.viaUwpHost)
            lines << QStringLiteral("UWP：已从 ApplicationFrameHost 代理解析到实际进程");
        if (!m_target.note.isEmpty())
            lines << m_target.note;
    }

    painter.setFont(smallFont);
    QFontMetrics smallMetrics(smallFont);
    int textHeight = 0;
    for (const QString& line : lines)
        textHeight += smallMetrics.height() + 2;

    const int headHeight = 30;
    const int footerHeight = 26;
    const int cardHeight = headHeight + textHeight + footerHeight + 18;

    int x = cursorLocal.x() + kGap + 28;
    int y = cursorLocal.y() + kGap + 6;
    if (x + cardWidth > width() - 12)
        x = cursorLocal.x() - kGap - 28 - cardWidth;
    if (y + cardHeight > height() - 12)
        y = height() - cardHeight - 12;
    if (x < 12)
        x = 12;
    if (y < 12)
        y = 12;

    const QRectF card(x, y, cardWidth, cardHeight);
    QPainterPath path;
    path.addRoundedRect(card, 10, 10);

    painter.fillPath(path, QColor(255, 255, 255, 242));
    painter.setPen(QPen(QColor(37, 99, 235, 120), 1.0));
    painter.drawPath(path);

    // 标题条
    QRectF headRect(card.left(), card.top(), card.width(), headHeight);
    QPainterPath headPath;
    headPath.addRoundedRect(QRectF(headRect.left(), headRect.top(), headRect.width(), headHeight + 10), 10, 10);
    painter.save();
    painter.setClipRect(headRect);
    painter.fillPath(headPath, QColor(37, 99, 235, 235));
    painter.restore();

    painter.setPen(QColor(255, 255, 255));
    painter.setFont(titleFont);
    painter.drawText(QRectF(card.left() + 12, card.top() + 6, cardWidth - 24, 20),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     m_target.valid ? QStringLiteral("目标窗口") : QStringLiteral("瞄准镜"));

    painter.setFont(smallFont);
    painter.setPen(QColor(15, 23, 42));
    int lineY = static_cast<int>(card.top()) + headHeight + 8;
    for (const QString& line : lines) {
        const QString elided = smallMetrics.elidedText(line, Qt::ElideMiddle, cardWidth - 24);
        painter.drawText(QRect(card.left() + 12, lineY, cardWidth - 24, smallMetrics.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, elided);
        lineY += smallMetrics.height() + 2;
    }

    painter.setPen(QColor(71, 85, 105));
    painter.drawText(QRectF(card.left() + 12, card.bottom() - footerHeight - 4, cardWidth - 24, footerHeight),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("左键确认选中 · 右键 / Esc 取消"));

    // 顶部提示
    const QString hint = QStringLiteral("应用瞄准镜：把光标移到目标窗口上，左键确认，Esc 取消");
    painter.setFont(smallFont);
    const QFontMetrics hintMetrics(smallFont);
    const int hintWidth = hintMetrics.horizontalAdvance(hint) + 32;
    const QRectF hintRect((width() - hintWidth) / 2.0, 18, hintWidth, 34);
    QPainterPath hintPath;
    hintPath.addRoundedRect(hintRect, 17, 17);
    painter.fillPath(hintPath, QColor(15, 23, 42, 210));
    painter.setPen(QColor(248, 250, 252));
    painter.drawText(hintRect, Qt::AlignCenter, hint);
}

} // namespace Sn
