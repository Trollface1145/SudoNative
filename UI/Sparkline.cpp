#include "UI/Sparkline.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

namespace Sn {

Sparkline::Sparkline(QWidget* parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(30);
}

void Sparkline::setCapacity(int points)
{
    m_capacity = qMax(4, points);
    while (m_values.size() > m_capacity)
        m_values.removeFirst();
    update();
}

void Sparkline::setFixedRange(double maximum)
{
    m_fixedMax = maximum;
    update();
}

void Sparkline::setColor(const QColor& color)
{
    m_color = color;
    update();
}

void Sparkline::setUnitSuffix(const QString& suffix)
{
    m_suffix = suffix;
    update();
}

void Sparkline::push(double value)
{
    m_values.append(value);
    while (m_values.size() > m_capacity)
        m_values.removeFirst();
    update();
}

void Sparkline::clear()
{
    m_values.clear();
    update();
}

void Sparkline::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF area = rect().adjusted(1, 2, -1, -2);
    if (area.width() < 4 || area.height() < 4)
        return;

    // 底格线：三档，够看趋势又不抢眼
    painter.setPen(QPen(QColor(0xE2, 0xE8, 0xF1), 1));
    for (int step = 0; step <= 2; ++step) {
        const qreal y = area.top() + area.height() * step / 2.0;
        painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    }

    if (m_values.isEmpty())
        return;

    double maximum = m_fixedMax;
    if (maximum <= 0.0) {
        maximum = 0.0;
        for (double value : m_values)
            maximum = qMax(maximum, value);
        maximum = maximum <= 0.0 ? 1.0 : maximum * 1.15;
    }

    const qreal stepX = area.width() / static_cast<qreal>(m_capacity - 1);

    QPainterPath line;
    QVector<QPointF> points;
    points.reserve(m_values.size());
    for (int index = 0; index < m_values.size(); ++index) {
        const qreal x = area.left() + index * stepX;   // 从左往右生长，攒满一窗就连续滚动
        const qreal ratio = qBound(0.0, m_values.at(index) / maximum, 1.0);
        const qreal y = area.bottom() - ratio * area.height();
        points.append(QPointF(x, y));
    }
    line.moveTo(points.first());
    for (int index = 1; index < points.size(); ++index)
        line.lineTo(points.at(index));

    // 面积渐变
    QPainterPath filled = line;
    filled.lineTo(QPointF(points.last().x(), area.bottom()));
    filled.lineTo(QPointF(points.first().x(), area.bottom()));
    filled.closeSubpath();
    QLinearGradient gradient(0, area.top(), 0, area.bottom());
    QColor top = m_color;
    top.setAlpha(90);
    QColor bottom = m_color;
    bottom.setAlpha(10);
    gradient.setColorAt(0.0, top);
    gradient.setColorAt(1.0, bottom);
    painter.fillPath(filled, gradient);

    painter.setPen(QPen(m_color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(line);

    // 末端点
    const QPointF last = points.last();
    painter.setBrush(m_color);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(last, 2.6, 2.6);
}

} // namespace Sn
