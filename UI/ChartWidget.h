#pragma once

#include <QColor>
#include <QString>
#include <QVector>
#include <QWidget>

namespace Sn {

// 自绘趋势折线图：C++ 环形缓冲保存最近 120 点，QPainter 绘制（无 QWidget 子项）。
class TrendChart : public QWidget
{
    Q_OBJECT

public:
    // 卡片的最小高度：标题 + 数值 + 三档刻度 + 折线区，压到这个值以下就会互相压盖，
    // 所以任何摆放卡片的容器都必须按"行数 × 本值 + 行间距"给最小高度，不许再写死更小的上限。
    static constexpr int MinimumCardHeight = 132;

    enum class Unit {
        Percent,     // 0 ~ 100%
        Megabytes,   // 动态上限
        Count,       // 计数（句柄数、线程数）：动态上限，按整数显示
    };

    explicit TrendChart(QWidget* parent = nullptr);

    void setTitle(const QString& title);
    void setSeriesColor(const QColor& color);
    void setUnit(Unit unit);
    void setCapacity(int points);

    void addSample(double value, bool valid);
    void clear();

    void setPaused(bool paused);
    void setSubtitle(const QString& subtitle);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString m_title;
    QString m_subtitle;
    QColor m_color;
    Unit m_unit = Unit::Percent;
    int m_capacity = 120;
    QVector<double> m_values;
    bool m_paused = false;
};

} // namespace Sn
