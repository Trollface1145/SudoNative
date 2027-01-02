#include "UI/ChartWidget.h"

#include <QFontMetrics>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include "UI/Theme.h"

namespace Sn {

TrendChart::TrendChart(QWidget* parent)
    : QWidget(parent)
{
    setMinimumHeight(MinimumCardHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_color = Theme::accentStart();
    setAttribute(Qt::WA_OpaquePaintEvent, false);
}

void TrendChart::setTitle(const QString& title)
{
    m_title = title;
    update();
}

void TrendChart::setSubtitle(const QString& subtitle)
{
    m_subtitle = subtitle;
    update();
}

void TrendChart::setSeriesColor(const QColor& color)
{
    m_color = color;
    update();
}

void TrendChart::setUnit(Unit unit)
{
    m_unit = unit;
    update();
}

void TrendChart::setCapacity(int points)
{
    m_capacity = qMax(2, points);
    while (m_values.size() > m_capacity)
        m_values.removeFirst();
    update();
}

void TrendChart::addSample(double value, bool valid)
{
    m_values.append(valid ? value : qQNaN());
    while (m_values.size() > m_capacity)
        m_values.removeFirst();
    update();
}

void TrendChart::clear()
{
    m_values.clear();
    update();
}

void TrendChart::setPaused(bool paused)
{
    m_paused = paused;
    update();
}

QSize TrendChart::sizeHint() const
{
    return QSize(360, 150);
}

void TrendChart::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(Theme::border(), 1.0));
    painter.setBrush(Theme::surfaceDense());
    painter.drawRoundedRect(card, 10.0, 10.0);

    const QRectF plot = QRectF(46.0, 42.0, width() - 60.0, height() - 64.0);
    if (plot.width() <= 10.0 || plot.height() <= 10.0)
        return;

    // 标题
    QFont titleFont = font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 0.5);
    titleFont.setWeight(QFont::DemiBold);
    painter.setFont(titleFont);
    painter.setPen(Theme::textPrimary());
    painter.drawText(QRectF(12.0, 8.0, width() - 140.0, 20.0), Qt::AlignLeft | Qt::AlignVCenter, m_title);

    // 当前值与单位
    double lastValid = qQNaN();
    for (int i = m_values.size() - 1; i >= 0; --i) {
        if (!qIsNaN(m_values.at(i))) {
            lastValid = m_values.at(i);
            break;
        }
    }

    QFont valueFont = font();
    valueFont.setPointSizeF(valueFont.pointSizeF() + 2.0);
    valueFont.setWeight(QFont::DemiBold);
    painter.setFont(valueFont);
    painter.setPen(lastValid == lastValid ? m_color : Theme::textSecondary());
    const QString valueText = lastValid == lastValid
                                  ? (m_unit == Unit::Percent
                                         ? QStringLiteral("%1%").arg(lastValid, 0, 'f', 1)
                                         : (m_unit == Unit::Count
                                                ? QStringLiteral("%1").arg(qRound64(lastValid))
                                                : QStringLiteral("%1 MB").arg(lastValid, 0, 'f', 1)))
                                  : QStringLiteral("—");
    painter.drawText(QRectF(width() - 140.0, 4.0, 128.0, 24.0), Qt::AlignRight | Qt::AlignVCenter, valueText);

    QFont hintFont = font();
    hintFont.setPointSizeF(qMax(7.5, hintFont.pointSizeF() - 1.5));
    painter.setFont(hintFont);
    if (!m_subtitle.isEmpty() || m_paused) {
        const QString hint = m_paused ? QStringLiteral("已暂停 · %1").arg(m_subtitle) : m_subtitle;
        painter.setPen(Theme::textSecondary());
        painter.drawText(QRectF(width() - 200.0, 26.0, 188.0, 14.0), Qt::AlignRight | Qt::AlignVCenter, hint);
    }

    // 坐标范围
    double maxValue = 100.0;
    if (m_unit != Unit::Percent) {
        double observed = 0.0;
        for (double v : m_values) {
            if (!qIsNaN(v))
                observed = qMax(observed, v);
        }
        maxValue = qMax(1.0, observed * 1.15);
        // 计数单位：范围太小时整数刻度会重复（0/1/1），抬到能显示 4 个刻度
        if (m_unit == Unit::Count)
            maxValue = qMax(4.0, static_cast<double>(qCeil(observed * 1.15)));
    }

    // 网格与纵轴刻度
    QColor gridColor = Theme::border();
    gridColor.setAlpha(160);
    painter.setPen(QPen(gridColor, 1.0));
    for (int i = 0; i <= 4; ++i) {
        const double y = plot.top() + plot.height() * (static_cast<double>(i) / 4.0);
        painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    }

    painter.setFont(hintFont);
    painter.setPen(Theme::textSecondary());
    for (int i = 0; i <= 2; ++i) {
        const double ratio = static_cast<double>(i) / 2.0;
        const double y = plot.bottom() - plot.height() * ratio;
        const double value = maxValue * ratio;
        const QString label = m_unit == Unit::Percent
                                  ? QStringLiteral("%1%").arg(value, 0, 'f', 0)
                                  : (m_unit == Unit::Count
                                         ? QStringLiteral("%1").arg(qRound64(value))
                                         : QStringLiteral("%1").arg(value, 0, 'f', value < 10 ? 1 : 0));
        painter.drawText(QRectF(2.0, y - 8.0, 40.0, 16.0), Qt::AlignRight | Qt::AlignVCenter, label);
    }

    // 折线与柔和填充
    if (m_values.size() >= 2) {
        const int n = m_values.size();
        const double stepX = plot.width() / static_cast<double>(qMax(1, m_capacity - 1));
        const double startX = plot.right() - stepX * static_cast<double>(n - 1);

        QPainterPath linePath;
        QPainterPath areaPath;
        bool started = false;
        bool hasAny = false;

        for (int i = 0; i < n; ++i) {
            const double value = m_values.at(i);
            if (qIsNaN(value))
                continue;
            const double x = startX + stepX * i;
            const double ratio = qBound(0.0, value / maxValue, 1.0);
            const double y = plot.bottom() - plot.height() * ratio;
            if (!started) {
                linePath.moveTo(x, y);
                areaPath.moveTo(x, plot.bottom());
                areaPath.lineTo(x, y);
                started = true;
            } else {
                linePath.lineTo(x, y);
                areaPath.lineTo(x, y);
            }
            hasAny = true;
        }

        if (hasAny) {
            areaPath.lineTo(linePath.currentPosition().x(), plot.bottom());
            areaPath.closeSubpath();

            QLinearGradient gradient(0, plot.top(), 0, plot.bottom());
            QColor topColor = m_color;
            topColor.setAlpha(28);
            QColor bottomColor = m_color;
            bottomColor.setAlpha(4);
            gradient.setColorAt(0.0, topColor);
            gradient.setColorAt(1.0, bottomColor);
            painter.setPen(Qt::NoPen);
            painter.setBrush(gradient);
            painter.drawPath(areaPath);

            QPen linePen(m_color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(linePen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(linePath);
        }
    } else {
        painter.setFont(hintFont);
        painter.setPen(Theme::textSecondary());
        painter.drawText(plot, Qt::AlignCenter, QStringLiteral("等待采样…"));
    }
}

} // namespace Sn
