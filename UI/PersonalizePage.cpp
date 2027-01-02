#include "UI/PersonalizePage.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include "Core/Language.h"
#include "UI/BackdropLayer.h"
#include "UI/ColorPickerDialog.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

// 主题色预设：都是能在白字下保持可读的颜色
struct AccentPreset
{
    const char* hex;
    const char* name;
};

const AccentPreset kAccentPresets[] = {
    { "#2563EB", "品牌蓝" },
    { "#4F46E5", "靛蓝" },
    { "#7C3AED", "紫" },
    { "#E11D48", "玫红" },
    { "#EA580C", "橙" },
    { "#059669", "绿" },
    { "#0891B2", "青" },
    { "#334155", "石墨" },
};

QLabel* makeHint(QWidget* parent, const QString& text)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(true);
    return label;
}

QWidget* makeSliderRow(QWidget* parent, QSlider* slider, QLabel* value, int width = 40)
{
    auto* row = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(slider, 1);
    value->setParent(row);
    value->setMinimumWidth(width);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    layout->addWidget(value);
    return row;
}

// 自定义控件清单的勾选框自绘：暗色主题下 Qt 默认的勾选指示器只有一个深色方块，
// 勾了和没勾看起来一模一样（用户以为“没勾也显示在顶栏”）。这里改成：
// 勾选 = 实心主题色方块 + 白对勾；未勾 = 空心描边方块；右侧再写「已显示 / 隐藏」。
class ChipStateDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);

        QStyle* style = opt.widget ? opt.widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, painter, opt.widget);

        const QRect checkRect = style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &opt, opt.widget);
        const bool checked = (index.data(Qt::CheckStateRole).toInt() == Qt::Checked);
        paintIndicator(painter, checkRect, checked);

        QStyleOptionViewItem textOpt = opt;
        textOpt.features &= ~QStyleOptionViewItem::HasCheckIndicator;
        textOpt.checkState = Qt::Unchecked;
        textOpt.rect = opt.rect.adjusted(checkRect.width() + 10, 0, -72, 0);
        textOpt.text = index.data(Qt::DisplayRole).toString();
        style->drawControl(QStyle::CE_ItemViewItem, &textOpt, painter, opt.widget);

        painter->save();
        painter->setPen(checked ? Theme::accentStart() : Theme::textSecondary());
        painter->drawText(opt.rect.adjusted(0, 0, -12, 0), Qt::AlignRight | Qt::AlignVCenter,
                          checked ? Language::t(QStringLiteral("已显示")) : Language::t(QStringLiteral("隐藏")));
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(qMax(size.height(), 26));
        return size;
    }

private:
    static void paintIndicator(QPainter* painter, const QRect& rect, bool checked)
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const QRectF box(rect.center().x() - 8.0, rect.center().y() - 8.0, 16.0, 16.0);
        if (checked) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(Theme::accentStart());
            painter->drawRoundedRect(box, 4, 4);
            QPen mark(QColor(255, 255, 255), 2.0);
            mark.setCapStyle(Qt::RoundCap);
            painter->setPen(mark);
            painter->drawLine(QPointF(box.left() + 4.0, box.center().y() + 0.5),
                              QPointF(box.center().x() - 0.5, box.bottom() - 4.5));
            painter->drawLine(QPointF(box.center().x() - 0.5, box.bottom() - 4.5),
                              QPointF(box.right() - 4.0, box.top() + 4.5));
        } else {
            painter->setPen(QPen(Theme::textSecondary(), 1.6));
            painter->setBrush(QColor(0, 0, 0, 0));
            painter->drawRoundedRect(box.adjusted(0.8, 0.8, -0.8, -0.8), 4, 4);
        }
        painter->restore();
    }
};

} // namespace

PersonalizePage::PersonalizePage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));
    m_config = Personalization::load();
    buildUi();
    refreshBackdropUi();
    refreshAccentUi();
    refreshChipsUi();
    refreshMaskUi();
    refreshPreview();
}

// ---------------------------------------------------------------------------
// 界面
// ---------------------------------------------------------------------------

void PersonalizePage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 10, 12, 10);
    root->setSpacing(10);

    auto* header = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("个性化"), this);
    title->setObjectName(QStringLiteral("CardTitle"));
    header->addWidget(title);
    header->addWidget(makeHint(this, QStringLiteral("背景、主题色、顶栏控件与窗口蒙板，改完立刻生效。")), 1);

    auto* resetButton = new QPushButton(QStringLiteral("恢复默认外观"), this);
    resetButton->setCursor(Qt::PointingHandCursor);
    header->addWidget(resetButton);
    connect(resetButton, &QPushButton::clicked, this, &PersonalizePage::resetAll);
    root->addLayout(header);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* host = new QWidget(scroll);
    auto* hostLayout = new QVBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 8, 0);
    hostLayout->setSpacing(12);
    hostLayout->addWidget(buildBackdropGroup(host));
    hostLayout->addWidget(buildAccentGroup(host));
    hostLayout->addWidget(buildChipsGroup(host));
    hostLayout->addWidget(buildMaskGroup(host));
    hostLayout->addStretch(1);
    scroll->setWidget(host);
    root->addWidget(scroll, 1);
}

QWidget* PersonalizePage::buildBackdropGroup(QWidget* parent)
{
    auto* group = new QGroupBox(QStringLiteral("自定义背景"), parent);
    auto* layout = new QVBoxLayout(group);
    layout->setSpacing(8);

    m_bgEnable = new QCheckBox(QStringLiteral("启用自定义背景"), group);
    layout->addWidget(m_bgEnable);

    auto* fileRow = new QHBoxLayout();
    m_bgPath = new QLineEdit(group);
    m_bgPath->setReadOnly(true);
    m_bgPath->setPlaceholderText(QStringLiteral("未选择图片"));
    fileRow->addWidget(m_bgPath, 1);
    m_bgBrowse = new QPushButton(QStringLiteral("选择图片…"), group);
    m_bgBrowse->setCursor(Qt::PointingHandCursor);
    fileRow->addWidget(m_bgBrowse);
    m_bgClear = new QPushButton(QStringLiteral("清除"), group);
    m_bgClear->setCursor(Qt::PointingHandCursor);
    fileRow->addWidget(m_bgClear);
    layout->addLayout(fileRow);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_bgFit = new QComboBox(group);
    for (int index = 0; index <= 4; ++index)
        m_bgFit->addItem(Personalization::fitLabel(Personalization::fitFromIndex(index)), index);
    form->addRow(QStringLiteral("填充方式"), m_bgFit);

    m_bgBlur = new QSlider(Qt::Horizontal, group);
    m_bgBlur->setRange(0, 24);
    m_bgBlurValue = new QLabel(group);
    m_bgBlurValue->setObjectName(QStringLiteral("FieldValue"));
    form->addRow(QStringLiteral("模糊"), makeSliderRow(group, m_bgBlur, m_bgBlurValue));

    m_bgOpacity = new QSlider(Qt::Horizontal, group);
    m_bgOpacity->setRange(10, 100);
    m_bgOpacityValue = new QLabel(group);
    m_bgOpacityValue->setObjectName(QStringLiteral("FieldValue"));
    form->addRow(QStringLiteral("不透明度"), makeSliderRow(group, m_bgOpacity, m_bgOpacityValue));

    m_bgScrimColor = new QComboBox(group);
    m_bgScrimColor->addItem(QStringLiteral("近黑"), 0);
    m_bgScrimColor->addItem(QStringLiteral("暖白"), 1);
    m_bgScrimColor->addItem(QStringLiteral("主题色"), 2);
    form->addRow(QStringLiteral("背景蒙板颜色"), m_bgScrimColor);

    m_bgScrim = new QSlider(Qt::Horizontal, group);
    m_bgScrim->setRange(0, 80);
    m_bgScrimValue = new QLabel(group);
    m_bgScrimValue->setObjectName(QStringLiteral("FieldValue"));
    form->addRow(QStringLiteral("背景蒙板强度"), makeSliderRow(group, m_bgScrim, m_bgScrimValue));
    layout->addLayout(form);

    m_bgPreview = new QLabel(group);
    m_bgPreview->setAlignment(Qt::AlignCenter);
    m_bgPreview->setFixedHeight(150);
    m_bgPreview->setMinimumWidth(280);
    m_bgPreview->setObjectName(QStringLiteral("HintText"));
    layout->addWidget(m_bgPreview);

    layout->addWidget(makeHint(group, QStringLiteral(
        "支持 png / jpg / bmp / webp 与 gif 动图；mp4 视频要 Qt Multimedia，当前构建不含该模块，故不做视频背景。"
        "背景是「垫在下面」的一层，卡片和表格仍是半透明白，文字不会被图片顶花。")));

    connect(m_bgEnable, &QCheckBox::toggled, this, [this](bool) { pushBackdrop(); });
    connect(m_bgBrowse, &QPushButton::clicked, this, &PersonalizePage::chooseImage);
    connect(m_bgClear, &QPushButton::clicked, this, &PersonalizePage::clearBackdrop);
    connect(m_bgFit, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { pushBackdrop(); });
    connect(m_bgBlur, &QSlider::valueChanged, this, [this](int) { pushBackdrop(); });
    connect(m_bgOpacity, &QSlider::valueChanged, this, [this](int) { pushBackdrop(); });
    connect(m_bgScrimColor, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { pushBackdrop(); });
    connect(m_bgScrim, &QSlider::valueChanged, this, [this](int) { pushBackdrop(); });
    return group;
}

QWidget* PersonalizePage::buildAccentGroup(QWidget* parent)
{
    auto* group = new QGroupBox(QStringLiteral("自定义主题色"), parent);
    auto* layout = new QVBoxLayout(group);
    layout->setSpacing(8);

    m_swatchRow = new QWidget(group);
    auto* swatchLayout = new QHBoxLayout(m_swatchRow);
    swatchLayout->setContentsMargins(0, 0, 0, 0);
    swatchLayout->setSpacing(6);
    for (const AccentPreset& preset : kAccentPresets) {
        auto* swatch = new QPushButton(m_swatchRow);
        swatch->setProperty("swatch", true);
        swatch->setCursor(Qt::PointingHandCursor);
        swatch->setToolTip(Language::t(QString::fromUtf8(preset.name)));
        swatch->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 8px;")
                                  .arg(QString::fromLatin1(preset.hex)));
        const QString hex = QString::fromLatin1(preset.hex);
        connect(swatch, &QPushButton::clicked, this, [this, hex]() { applyAccentHex(hex); });
        swatchLayout->addWidget(swatch);
        m_swatches << swatch;
    }

    auto* customButton = new QPushButton(QStringLiteral("自定义…"), m_swatchRow);
    customButton->setCursor(Qt::PointingHandCursor);
    connect(customButton, &QPushButton::clicked, this, &PersonalizePage::chooseCustomColor);
    swatchLayout->addWidget(customButton);

    auto* brandButton = new QPushButton(QStringLiteral("品牌蓝青"), m_swatchRow);
    brandButton->setCursor(Qt::PointingHandCursor);
    connect(brandButton, &QPushButton::clicked, this, &PersonalizePage::resetAccent);
    swatchLayout->addWidget(brandButton);
    swatchLayout->addStretch(1);
    layout->addWidget(m_swatchRow);

    m_accentStrip = new QLabel(group);
    m_accentStrip->setFixedHeight(14);
    m_accentStrip->setMinimumWidth(240);
    layout->addWidget(m_accentStrip);

    m_accentInfo = new QLabel(group);
    m_accentInfo->setObjectName(QStringLiteral("FieldValue"));
    layout->addWidget(m_accentInfo);

    layout->addWidget(makeHint(group, QStringLiteral(
        "主题色同时作用于按钮、导航高亮、表格选中与曲线颜色。挑到很亮的颜色时会按可读性自动压暗"
        "（亮度钳到 28%–55%），末端色按同色系色相 -28° 推导，保证渐变两端都是一个色系。")));
    return group;
}

QWidget* PersonalizePage::buildChipsGroup(QWidget* parent)
{
    auto* group = new QGroupBox(QStringLiteral("自定义控件（顶栏快捷入口）"), parent);
    auto* layout = new QVBoxLayout(group);
    layout->setSpacing(8);

    m_chipList = new QListWidget(group);
    m_chipList->setObjectName(QStringLiteral("ChipList"));
    m_chipList->setFixedHeight(150);
    m_chipList->setItemDelegate(new ChipStateDelegate(m_chipList));
    layout->addWidget(m_chipList);

    auto* buttonRow = new QHBoxLayout();
    auto* upButton = new QPushButton(QStringLiteral("上移"), group);
    auto* downButton = new QPushButton(QStringLiteral("下移"), group);
    upButton->setCursor(Qt::PointingHandCursor);
    downButton->setCursor(Qt::PointingHandCursor);
    buttonRow->addWidget(upButton);
    buttonRow->addWidget(downButton);
    buttonRow->addStretch(1);
    layout->addLayout(buttonRow);

    layout->addWidget(makeHint(group, QStringLiteral(
        "勾选即显示在顶栏右侧，列表顺序就是显示顺序。一级导航按钮不够位置时优先往这里放常用入口，"
        "别硬塞进一级栏。")));

    connect(m_chipList, &QListWidget::itemChanged, this, [this](QListWidgetItem*) { pushChips(); });
    connect(upButton, &QPushButton::clicked, this, [this]() {
        const int row = m_chipList->currentRow();
        if (row <= 0)
            return;
        QListWidgetItem* item = m_chipList->takeItem(row);
        m_chipList->insertItem(row - 1, item);
        m_chipList->setCurrentRow(row - 1);
        pushChips();
    });
    connect(downButton, &QPushButton::clicked, this, [this]() {
        const int row = m_chipList->currentRow();
        if (row < 0 || row >= m_chipList->count() - 1)
            return;
        QListWidgetItem* item = m_chipList->takeItem(row);
        m_chipList->insertItem(row + 1, item);
        m_chipList->setCurrentRow(row + 1);
        pushChips();
    });
    return group;
}

QWidget* PersonalizePage::buildMaskGroup(QWidget* parent)
{
    auto* group = new QGroupBox(QStringLiteral("窗口蒙板"), parent);
    auto* layout = new QVBoxLayout(group);
    layout->setSpacing(8);

    m_maskEnable = new QCheckBox(QStringLiteral("启用窗口蒙板（整窗压亮度）"), group);
    layout->addWidget(m_maskEnable);

    auto* form = new QFormLayout();
    m_maskColor = new QComboBox(group);
    m_maskColor->addItem(QStringLiteral("近黑（夜间）"), 0);
    m_maskColor->addItem(QStringLiteral("暖白（日间柔光）"), 1);
    m_maskColor->addItem(QStringLiteral("主题色"), 2);
    form->addRow(QStringLiteral("蒙板颜色"), m_maskColor);

    m_maskStrength = new QSlider(Qt::Horizontal, group);
    m_maskStrength->setRange(0, 70);
    m_maskValue = new QLabel(group);
    m_maskValue->setObjectName(QStringLiteral("FieldValue"));
    form->addRow(QStringLiteral("蒙板强度"), makeSliderRow(group, m_maskStrength, m_maskValue));
    layout->addLayout(form);

    layout->addWidget(makeHint(group, QStringLiteral(
        "蒙板是覆盖整窗的一层半透明色，只压亮度、不改对比；它不吃鼠标事件，"
        "下面的按钮、表格、滚轮全都照常操作。")));

    connect(m_maskEnable, &QCheckBox::toggled, this, [this](bool) { pushMask(); });
    connect(m_maskColor, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { pushMask(); });
    connect(m_maskStrength, &QSlider::valueChanged, this, [this](int) { pushMask(); });
    return group;
}

// ---------------------------------------------------------------------------
// 刷新界面 -> 配置
// ---------------------------------------------------------------------------

void PersonalizePage::refreshBackdropUi()
{
    m_loading = true;
    m_bgEnable->setChecked(m_config.backdrop.enabled);
    m_bgPath->setText(m_config.backdrop.path);
    m_bgPath->setToolTip(m_config.backdrop.path);
    m_bgFit->setCurrentIndex(Personalization::fitToIndex(m_config.backdrop.fit));
    m_bgBlur->setValue(m_config.backdrop.blur);
    m_bgOpacity->setValue(m_config.backdrop.opacity);
    m_bgScrimColor->setCurrentIndex(m_config.backdrop.scrimColor);
    m_bgScrim->setValue(m_config.backdrop.scrimStrength);
    m_bgBlurValue->setText(QStringLiteral("%1 px").arg(m_config.backdrop.blur));
    m_bgOpacityValue->setText(QStringLiteral("%1%").arg(m_config.backdrop.opacity));
    m_bgScrimValue->setText(QStringLiteral("%1%").arg(m_config.backdrop.scrimStrength));
    m_loading = false;
}

void PersonalizePage::refreshAccentUi()
{
    const QColor start = Theme::accentStart();
    const QColor end = Theme::accentEnd();
    m_accentStrip->setStyleSheet(QStringLiteral(
        "background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2); border-radius: 7px;")
        .arg(start.name(QColor::HexRgb), end.name(QColor::HexRgb)));
    m_accentInfo->setText(m_config.accent.isCustom()
                              ? Language::t(QStringLiteral("当前主题色：%1 → %2（自定义）"))
                                    .arg(start.name(QColor::HexRgb), end.name(QColor::HexRgb))
                              : Language::t(QStringLiteral("当前主题色：品牌蓝青 %1 → %2"))
                                    .arg(start.name(QColor::HexRgb), end.name(QColor::HexRgb)));
    for (int index = 0; index < m_swatches.size(); ++index) {
        const int presetCount = int(sizeof(kAccentPresets) / sizeof(kAccentPresets[0]));
        if (index >= presetCount)
            break;
        QPushButton* swatch = m_swatches.at(index);
        const QString hex = QString::fromLatin1(kAccentPresets[index].hex);
        const bool picked = m_config.accent.isCustom()
                                ? QString::compare(start.name(QColor::HexRgb), hex, Qt::CaseInsensitive) == 0
                                : hex == QStringLiteral("#2563EB");
        swatch->setProperty("picked", picked);
        swatch->style()->unpolish(swatch);
        swatch->style()->polish(swatch);
    }
}

void PersonalizePage::refreshChipsUi()
{
    m_loading = true;
    m_chipList->clear();
    QStringList order = m_config.quickChips;
    for (const QString& id : Personalization::knownQuickChips()) {
        if (!order.contains(id))
            order << id;
    }
    for (const QString& id : order) {
        auto* item = new QListWidgetItem(Language::t(Personalization::quickChipLabel(id)), m_chipList);
        item->setData(Qt::UserRole, id);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(m_config.quickChips.contains(id) ? Qt::Checked : Qt::Unchecked);
    }
    m_loading = false;
}

void PersonalizePage::refreshMaskUi()
{
    m_loading = true;
    m_maskEnable->setChecked(m_config.mask.enabled);
    m_maskColor->setCurrentIndex(m_config.mask.color);
    m_maskStrength->setValue(m_config.mask.strength);
    m_maskValue->setText(QStringLiteral("%1%").arg(m_config.mask.strength));
    m_loading = false;
}

void PersonalizePage::refreshPreview()
{
    if (m_config.backdrop.path.isEmpty()) {
        m_bgPreview->setPixmap(QPixmap());
        m_bgPreview->setText(QStringLiteral("未选择背景图"));
        return;
    }
    const QImage source = BackdropLayer::loadSource(m_config.backdrop.path);
    if (source.isNull()) {
        m_bgPreview->setPixmap(QPixmap());
        m_bgPreview->setText(QStringLiteral("读不出这张图：%1").arg(QFileInfo(m_config.backdrop.path).fileName()));
        return;
    }
    const QSize target(320, 150);
    const QImage composed = BackdropLayer::compose(m_config.backdrop, target, source);
    m_bgPreview->setText(QString());
    m_bgPreview->setPixmap(QPixmap::fromImage(composed));
}

// ---------------------------------------------------------------------------
// 配置 -> 生效
// ---------------------------------------------------------------------------

void PersonalizePage::pushBackdrop()
{
    if (m_loading)
        return;
    m_config.backdrop.enabled = m_bgEnable->isChecked();
    m_config.backdrop.path = m_bgPath->text();
    m_config.backdrop.fit = Personalization::fitFromIndex(m_bgFit->currentIndex());
    m_config.backdrop.blur = m_bgBlur->value();
    m_config.backdrop.opacity = m_bgOpacity->value();
    m_config.backdrop.scrimColor = m_bgScrimColor->currentData().toInt();
    m_config.backdrop.scrimStrength = m_bgScrim->value();
    m_bgBlurValue->setText(QStringLiteral("%1 px").arg(m_config.backdrop.blur));
    m_bgOpacityValue->setText(QStringLiteral("%1%").arg(m_config.backdrop.opacity));
    m_bgScrimValue->setText(QStringLiteral("%1%").arg(m_config.backdrop.scrimStrength));

    if (m_config.backdrop.enabled && m_config.backdrop.path.isEmpty()) {
        // 没图就别装作"已启用"，否则用户会以为设置没生效
        m_config.backdrop.enabled = false;
        m_loading = true;
        m_bgEnable->setChecked(false);
        m_loading = false;
        emit userMessage(QStringLiteral("还没选择背景图片：先点「选择图片…」。"));
    }

    Personalization::save(m_config);
    refreshPreview();
    emit appearanceChanged();
}

void PersonalizePage::pushAccent()
{
    Personalization::save(m_config);
    // 先让主窗口把新主题色装进 Theme，再回刷本页色条；
    // 顺序反了的话页面还显示上一版颜色（条上蓝青、按钮已经变红）
    emit appearanceChanged();
    refreshAccentUi();
    refreshPreview();
}

void PersonalizePage::pushChips()
{
    if (m_loading)
        return;
    QStringList ids;
    for (int row = 0; row < m_chipList->count(); ++row) {
        QListWidgetItem* item = m_chipList->item(row);
        if (item->checkState() == Qt::Checked)
            ids << item->data(Qt::UserRole).toString();
    }
    m_config.quickChips = ids;
    Personalization::save(m_config);
    emit quickChipsChanged();
}

void PersonalizePage::pushMask()
{
    if (m_loading)
        return;
    m_config.mask.enabled = m_maskEnable->isChecked();
    m_config.mask.color = m_maskColor->currentData().toInt();
    m_config.mask.strength = m_maskStrength->value();
    m_maskValue->setText(QStringLiteral("%1%").arg(m_config.mask.strength));
    Personalization::save(m_config);
    emit appearanceChanged();
}

// ---------------------------------------------------------------------------
// 交互
// ---------------------------------------------------------------------------

void PersonalizePage::chooseImage()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择背景图片"), QString(),
        QStringLiteral("图片 (*.png *.jpg *.jpeg *.bmp *.webp *.gif);;所有文件 (*)"));
    if (path.isEmpty())
        return;
    setBackdropImage(path, true);
}

void PersonalizePage::chooseCustomColor()
{
    const QColor base = Theme::accentStart();
    // 用自己的取色器：QColorDialog 的按钮文案是 Qt 内置英文，且依赖本机没装的 Qt 翻译文件
    const QColor picked = ColorPickerDialog::getColor(base, this, QStringLiteral("自定义主题色"));
    if (!picked.isValid())
        return;
    applyAccentHex(picked.name(QColor::HexRgb));
}

void PersonalizePage::applyAccentHex(const QString& hex)
{
    const QString normalized = Personalization::normalizeHex(hex);
    if (normalized.isEmpty()) {
        emit userMessage(QStringLiteral("颜色格式不对：%1").arg(hex));
        return;
    }
    if (normalized == QStringLiteral("#2563EB")) {
        resetAccent();
        return;
    }
    m_config.accent = Personalization::deriveAccent(QColor(normalized));
    pushAccent();
    emit userMessage(QStringLiteral("主题色已切换：%1").arg(normalized));
}

void PersonalizePage::resetAccent()
{
    m_config.accent = AccentConfig();
    pushAccent();
    emit userMessage(QStringLiteral("主题色已恢复品牌蓝青。"));
}

void PersonalizePage::setBackdropImage(const QString& path, bool enable)
{
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        emit userMessage(QStringLiteral("图片不存在：%1").arg(path));
        return;
    }
    m_config.backdrop.path = path;
    m_config.backdrop.enabled = enable;
    // 第一次选图时给一档暖白蒙板：纯照片背景叠深色文字大多看不清，
    // 用户之后把这个滑块拖到 0 就是明确不要，不再自动改回来
    if (enable && m_config.backdrop.scrimStrength == 0) {
        m_config.backdrop.scrimColor = 1;
        m_config.backdrop.scrimStrength = 30;
    }
    refreshBackdropUi();
    Personalization::save(m_config);
    refreshPreview();
    emit appearanceChanged();
}

void PersonalizePage::clearBackdrop()
{
    m_config.backdrop = BackdropConfig();
    refreshBackdropUi();
    Personalization::save(m_config);
    refreshPreview();
    emit appearanceChanged();
    emit userMessage(QStringLiteral("已清除自定义背景。"));
}

void PersonalizePage::setMaskStrength(int strength, bool enable)
{
    m_config.mask.enabled = enable;
    m_config.mask.strength = qBound(0, strength, 70);
    refreshMaskUi();
    Personalization::save(m_config);
    emit appearanceChanged();
}

void PersonalizePage::setActiveChips(const QStringList& ids)
{
    QStringList clean;
    for (const QString& id : ids) {
        if (Personalization::knownQuickChips().contains(id) && !clean.contains(id))
            clean << id;
    }
    m_config.quickChips = clean;
    refreshChipsUi();
    Personalization::save(m_config);
    emit quickChipsChanged();
}

QStringList PersonalizePage::availableChips() const
{
    return Personalization::knownQuickChips();
}

QStringList PersonalizePage::activeChips() const
{
    return m_config.quickChips;
}

void PersonalizePage::applyLanguage()
{
    refreshChipsUi();
    refreshAccentUi();
    refreshMaskUi();
    refreshBackdropUi();
}

void PersonalizePage::resetAll(){
    m_config = Personalization::defaults();
    Personalization::save(m_config);
    refreshBackdropUi();
    refreshAccentUi();
    refreshChipsUi();
    refreshMaskUi();
    refreshPreview();
    emit appearanceChanged();
    emit quickChipsChanged();
    emit userMessage(QStringLiteral("已恢复默认外观。"));
}

} // namespace Sn
