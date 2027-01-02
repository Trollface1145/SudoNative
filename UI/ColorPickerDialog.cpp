#include "UI/ColorPickerDialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include "Core/Language.h"

namespace Sn {

namespace {

} // namespace

ColorSquare::ColorSquare(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(220, 160);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setCursor(Qt::CrossCursor);
    setMouseTracking(true);
}

void ColorSquare::setHue(int hue)
{
    m_hue = ((hue % 360) + 360) % 360;
    update();
}

QColor ColorSquare::color() const
{
    return QColor::fromHsvF(m_hue / 360.0, m_saturation, m_value);
}

void ColorSquare::setColor(const QColor& color)
{
    qreal hue = 0.0;
    qreal saturation = 0.0;
    qreal value = 0.0;
    qreal alpha = 0.0;
    // getHslF/getHsvF 的形参是 float*，不能直接塞 qreal*（double）
    float fHue = 0.0f;
    float fSaturation = 0.0f;
    float fValue = 0.0f;
    float fAlpha = 0.0f;
    color.getHsvF(&fHue, &fSaturation, &fValue, &fAlpha);
    hue = fHue;
    saturation = fSaturation;
    value = fValue;
    alpha = fAlpha;
    Q_UNUSED(alpha);
    if (hue < 0.0)
        hue = 0.0;
    m_hue = qRound(hue * 360.0) % 360;
    m_saturation = qBound(0.0, saturation, 1.0);
    m_value = qBound(0.0, value, 1.0);
    update();
}

void ColorSquare::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF area = rect().adjusted(0.5, 0.5, -0.5, -0.5);

    // 底色：当前色相的纯色
    painter.fillRect(area, QColor::fromHsv(m_hue, 255, 255));
    // 横向：白 -> 透明（饱和度）
    QLinearGradient saturationGradient(area.topLeft(), area.topRight());
    saturationGradient.setColorAt(0.0, QColor(255, 255, 255));
    saturationGradient.setColorAt(1.0, QColor(255, 255, 255, 0));
    painter.fillRect(area, saturationGradient);
    // 纵向：透明 -> 黑（明度）
    QLinearGradient valueGradient(area.topLeft(), area.bottomLeft());
    valueGradient.setColorAt(0.0, QColor(0, 0, 0, 0));
    valueGradient.setColorAt(1.0, QColor(0, 0, 0));
    painter.fillRect(area, valueGradient);

    painter.setPen(QPen(QColor(0, 0, 0, 90), 1));
    painter.drawRect(area);

    // 位置标记：白圈 + 黑边，深浅底色上都能看见
    const QPoint marker = markerPosition();
    painter.setPen(QPen(QColor(255, 255, 255), 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(marker, 6, 6);
    painter.setPen(QPen(QColor(0, 0, 0, 160), 1));
    painter.drawEllipse(marker, 7, 7);
}

void ColorSquare::mousePressEvent(QMouseEvent* event)
{
    applyPosition(event->pos());
}

void ColorSquare::mouseMoveEvent(QMouseEvent* event)
{
    if (event->buttons() & Qt::LeftButton)
        applyPosition(event->pos());
}

void ColorSquare::applyPosition(const QPoint& position)
{
    const QRectF area = rect().adjusted(0, 0, -1, -1);
    if (area.width() <= 0 || area.height() <= 0)
        return;
    const qreal x = qBound(0.0, (position.x() - area.left()) / area.width(), 1.0);
    const qreal y = qBound(0.0, (position.y() - area.top()) / area.height(), 1.0);
    m_saturation = x;
    m_value = 1.0 - y;
    update();
    emit colorPicked(color());
}

QPoint ColorSquare::markerPosition() const
{
    const QRectF area = rect().adjusted(0, 0, -1, -1);
    return QPoint(qRound(area.left() + m_saturation * area.width()),
                  qRound(area.top() + (1.0 - m_value) * area.height()));
}

ColorPickerDialog::ColorPickerDialog(const QColor& initial, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(Language::t(QStringLiteral("自定义主题色")));
    setMinimumWidth(420);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(10);

    auto* body = new QHBoxLayout();
    body->setSpacing(12);

    m_square = new ColorSquare(this);
    body->addWidget(m_square, 1);

    m_hueSlider = new QSlider(Qt::Vertical, this);
    m_hueSlider->setRange(0, 359);
    m_hueSlider->setFixedWidth(28);
    m_hueSlider->setStyleSheet(QStringLiteral(
        "QSlider::groove:vertical{border:none;border-radius:8px;width:16px;"
        "background:qlineargradient(x1:0,y1:0,x2:0,y2:1,"
        "stop:0 #FF0000,stop:0.166 #FFFF00,stop:0.333 #00FF00,stop:0.5 #00FFFF,"
        "stop:0.666 #0000FF,stop:0.833 #FF00FF,stop:1 #FF0000);}"
        "QSlider::handle:vertical{background:#FFFFFF;border:2px solid #1E293B;"
        "border-radius:6px;height:12px;margin:0 -6px;}"));
    body->addWidget(m_hueSlider);
    root->addLayout(body, 1);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_hexEdit = new QLineEdit(this);
    m_hexEdit->setMaxLength(7);
    m_hexEdit->setPlaceholderText(QStringLiteral("#RRGGBB"));
    form->addRow(Language::t(QStringLiteral("十六进制")), m_hexEdit);

    auto* previewRow = new QWidget(this);
    auto* previewLayout = new QHBoxLayout(previewRow);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(8);
    m_oldPreview = new QLabel(previewRow);
    m_oldPreview->setFixedSize(56, 22);
    m_oldPreview->setToolTip(Language::t(QStringLiteral("恢复默认")));
    m_preview = new QLabel(previewRow);
    m_preview->setFixedSize(56, 22);
    previewLayout->addWidget(m_oldPreview);
    previewLayout->addWidget(m_preview);
    previewLayout->addStretch(1);
    form->addRow(Language::t(QStringLiteral("颜色预览")), previewRow);
    root->addLayout(form);

    auto* buttons = new QDialogButtonBox(this);
    auto* okButton = buttons->addButton(Language::t(QStringLiteral("确定")), QDialogButtonBox::AcceptRole);
    buttons->addButton(Language::t(QStringLiteral("取消")), QDialogButtonBox::RejectRole);
    root->addWidget(buttons);

    m_initial = initial.isValid() ? initial : QColor(0x25, 0x63, 0xEB);
    setColor(m_initial, true);

    connect(m_hueSlider, &QSlider::valueChanged, this, [this](int value) {
        m_square->setHue(value);
        setColor(m_square->color(), true);
    });
    connect(m_square, &ColorSquare::colorPicked, this, [this](const QColor& color) {
        setColor(color, true);
    });
    connect(m_hexEdit, &QLineEdit::editingFinished, this, [this]() {
        const QString text = m_hexEdit->text().trimmed();
        static const QRegularExpression pattern(QStringLiteral("^#?[0-9A-Fa-f]{6}$"));
        if (!pattern.match(text).hasMatch()) {
            m_hexEdit->setToolTip(Language::t(QStringLiteral("颜色值无效，请填 #RRGGBB。")));
            m_hexEdit->setText(m_color.name(QColor::HexRgb).toUpper());
            return;
        }
        QString hex = text.startsWith(QLatin1Char('#')) ? text : QLatin1Char('#') + text;
        setColor(QColor(hex), true);
    });
    connect(okButton, &QPushButton::clicked, this, &QDialog::accept);
}

void ColorPickerDialog::setColor(const QColor& color, bool syncHex)
{
    if (!color.isValid())
        return;
    m_color = color;
    if (syncHex) {
        m_hexEdit->setText(color.name(QColor::HexRgb).toUpper());
        m_square->setColor(color);
        // 只在色相确实变了时回写滑条，否则拖动方块会被滑条反向拽偏
        if (m_hueSlider->value() != m_square->hue()) {
            const QSignalBlocker blocker(m_hueSlider);
            m_hueSlider->setValue(m_square->hue());
        }
    }
    refreshPreview();
}

void ColorPickerDialog::refreshPreview()
{
    const QString hex = m_color.name(QColor::HexRgb).toUpper();
    m_preview->setStyleSheet(QStringLiteral("background:%1;border-radius:6px;").arg(hex));
    m_oldPreview->setStyleSheet(QStringLiteral("background:%1;border-radius:6px;opacity:0.55;")
                                    .arg(m_initial.isValid() ? m_initial.name(QColor::HexRgb) : hex));
}

QColor ColorPickerDialog::getColor(const QColor& initial, QWidget* parent, const QString& title)
{
    ColorPickerDialog dialog(initial, parent);
    if (!title.isEmpty())
        dialog.setWindowTitle(Language::t(title));
    if (dialog.exec() != QDialog::Accepted)
        return QColor();
    return dialog.selectedColor();
}

} // namespace Sn
