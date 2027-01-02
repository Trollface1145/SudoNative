#pragma once

#include <QColor>
#include <QDialog>
#include <QWidget>

class QLabel;
class QLineEdit;
class QSlider;

namespace Sn {

// 自绘的饱和度/明度方块：横轴饱和度、纵轴明度，底色是当前色相的纯色。
// 不用 QColorDialog 的原因：它自带英文界面且依赖 Qt 自带翻译文件（当前 Qt 安装没有），
// 也和暗色主题不搭。
class ColorSquare : public QWidget
{
    Q_OBJECT

public:
    explicit ColorSquare(QWidget* parent = nullptr);

    int hue() const { return m_hue; }
    void setHue(int hue);
    QColor color() const;
    void setColor(const QColor& color);

signals:
    void colorPicked(const QColor& color);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    void applyPosition(const QPoint& position);
    QPoint markerPosition() const;

    int m_hue = 210;
    qreal m_saturation = 0.85;
    qreal m_value = 0.85;
};

// 取色器窗口：色相滑条 + 饱和度/明度方块 + 十六进制输入 + 新旧色对比
class ColorPickerDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ColorPickerDialog(const QColor& initial, QWidget* parent = nullptr);

    QColor selectedColor() const { return m_color; }

    // 与 QColorDialog::getColor 同形的静态入口，方便替换
    static QColor getColor(const QColor& initial, QWidget* parent, const QString& title);

private:
    void setColor(const QColor& color, bool syncHex);
    void refreshPreview();

    QColor m_color;
    QColor m_initial;
    ColorSquare* m_square = nullptr;
    QSlider* m_hueSlider = nullptr;
    QLineEdit* m_hexEdit = nullptr;
    QLabel* m_preview = nullptr;
    QLabel* m_oldPreview = nullptr;
};

} // namespace Sn
