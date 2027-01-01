#pragma once

#include <QColor>
#include <QVector>
#include <QWidget>

namespace Sn {

// 迷你折线图（sparkline）：只吃数据、不画坐标轴，用于概览条的实时趋势
class Sparkline : public QWidget
{
    Q_OBJECT

public:
    explicit Sparkline(QWidget* parent = nullptr);

    void setCapacity(int points);
    void setFixedRange(double maximum);   // <=0 表示自动缩放
    void setColor(const QColor& color);
    void setUnitSuffix(const QString& suffix);
    void push(double value);
    void clear();
    QVector<double> values() const { return m_values; }

    QSize sizeHint() const override { return QSize(160, 30); }
    QSize minimumSizeHint() const override { return QSize(60, 24); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QVector<double> m_values;
    int m_capacity = 60;
    double m_fixedMax = 0.0;
    QColor m_color { 0x25, 0x63, 0xEB };
    QString m_suffix;
};

} // namespace Sn
