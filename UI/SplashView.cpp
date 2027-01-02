#include "UI/SplashView.h"

#include <QPainter>
#include <QPainterPath>

#include "Core/Language.h"

namespace Sn {

namespace {

constexpr int kSplashWidth = 680;
constexpr int kSplashHeight = 400;
constexpr int kStepLineHeight = 20;
constexpr int kStepAreaTop = 246;

QColor accentCyan()
{
    return QColor(0x22, 0xD3, 0xEE);
}

QColor accentBlue()
{
    return QColor(0x3B, 0x82, 0xF6);
}

} // namespace

SplashView::SplashView(const QPixmap& background, QWidget* parent)
    : QWidget(parent)
    , m_background(background)
{
    setAttribute(Qt::WA_TranslucentBackground, false);
    setFixedSize(kSplashWidth, kSplashHeight);
    setWindowFlag(Qt::SplashScreen, true);
    setWindowFlag(Qt::FramelessWindowHint, true);
    setWindowFlag(Qt::WindowStaysOnTopHint, true);
}

void SplashView::setSteps(const QStringList& labels)
{
    m_steps.clear();
    for (const QString& label : labels)
        m_steps << Language::t(label);
    m_current = -1;
    update();
}

void SplashView::enterStep(int index, const QString& note)
{
    m_current = qBound(0, index, qMax(0, m_steps.size() - 1));
    m_note = note;
    update();
    repaint();
}

void SplashView::setNote(const QString& note)
{
    m_note = note;
    update();
    repaint();
}

void SplashView::completeAll()
{
    m_current = m_steps.size();
    // 结尾那行 note（启动耗时 / 进程数）要留到退场，不能在这里清掉
    update();
}

void SplashView::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // 底图（含十六进制水印、Logo、产品名与版本）
    if (!m_background.isNull())
        painter.drawPixmap(rect(), m_background);

    if (m_steps.isEmpty())
        return;

    QPainterPath card;
    card.addRoundedRect(QRectF(0.5, 0.5, width() - 1, height() - 1), 14, 14);
    painter.setClipPath(card);

    // 步骤区底板：水印上直接写行会看不清，压一层渐变
    const int stepsTop = kStepAreaTop - 14;
    const int totalHeight = m_steps.size() * kStepLineHeight + 34;
    const int stepsBottom = qMin(height() - 4, stepsTop + totalHeight);
    QLinearGradient plate(0, stepsTop, 0, stepsBottom);
    plate.setColorAt(0.0, QColor(0x08, 0x0D, 0x14, 0));
    plate.setColorAt(0.25, QColor(0x08, 0x0D, 0x14, 190));
    plate.setColorAt(1.0, QColor(0x08, 0x0D, 0x14, 232));
    painter.fillRect(QRectF(0, stepsTop, width(), stepsBottom - stepsTop), plate);

    // 进度线：完成比例
    const qreal progress = m_steps.isEmpty()
                               ? 0.0
                               : qBound(0.0, (m_current + 1.0) / m_steps.size(), 1.0);
    const QRectF track(24, stepsTop + 12, width() - 48, 3);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x1E, 0x2A, 0x3A));
    painter.drawRoundedRect(track, 1.5, 1.5);
    if (progress > 0.0) {
        const QRectF filled(track.left(), track.top(), track.width() * progress, track.height());
        QLinearGradient fill(filled.topLeft(), filled.topRight());
        fill.setColorAt(0.0, accentBlue());
        fill.setColorAt(1.0, accentCyan());
        painter.setBrush(fill);
        painter.drawRoundedRect(filled, 1.5, 1.5);
    }

    QFont textFont = font();
    textFont.setPixelSize(13);
    QFont noteFont = font();
    noteFont.setPixelSize(11);

    for (int index = 0; index < m_steps.size(); ++index) {
        const qreal lineY = stepsTop + 26 + index * kStepLineHeight;
        const qreal markerX = 28;
        const bool done = index < m_current;
        const bool active = index == m_current;

        painter.setPen(Qt::NoPen);
        if (done) {
            painter.setBrush(QColor(0x22, 0xC5, 0x5E));
            painter.drawEllipse(QPointF(markerX + 5, lineY + 7), 5.5, 5.5);
            // 白色对勾
            painter.setPen(QPen(QColor(0x08, 0x0D, 0x14), 1.8));
            painter.drawLine(QPointF(markerX + 2.6, lineY + 7.0), QPointF(markerX + 4.6, lineY + 9.4));
            painter.drawLine(QPointF(markerX + 4.6, lineY + 9.4), QPointF(markerX + 7.6, lineY + 4.6));
            painter.setPen(Qt::NoPen);
        } else if (active) {
            painter.setBrush(accentCyan());
            painter.drawEllipse(QPointF(markerX + 5, lineY + 7), 5.5, 5.5);
            painter.setBrush(QColor(0x08, 0x0D, 0x14, 120));
            painter.drawEllipse(QPointF(markerX + 5, lineY + 7), 2.2, 2.2);
        } else {
            painter.setBrush(QColor(0x33, 0x41, 0x55));
            painter.drawEllipse(QPointF(markerX + 5, lineY + 7), 4.5, 4.5);
        }

        painter.setFont(textFont);
        if (done)
            painter.setPen(QColor(0x8A, 0x9E, 0xB2));
        else if (active)
            painter.setPen(QColor(0xF2, 0xF6, 0xFA));
        else
            painter.setPen(QColor(0x7A, 0x8A, 0x9D));
        painter.drawText(QRectF(markerX + 18, lineY - 2, width() - markerX - 40, kStepLineHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, m_steps.at(index));
    }

    if (!m_note.isEmpty()) {
        painter.setFont(noteFont);
        painter.setPen(QColor(0x8A, 0x9B, 0xAD));
        painter.drawText(QRectF(28, stepsTop + 26 + m_steps.size() * kStepLineHeight, width() - 56, 18),
                         Qt::AlignLeft | Qt::AlignVCenter, m_note);
    }
}

} // namespace Sn
