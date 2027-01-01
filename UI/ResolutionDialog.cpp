#include "UI/ResolutionDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Core/Settings.h"
#include "UI/Theme.h"

namespace Sn {

ResolutionDialog::ResolutionDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("显示与分辨率"));
    setMinimumWidth(480);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 14);
    root->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("显示与分辨率"), this);
    title->setObjectName(QStringLiteral("CardTitle"));
    root->addWidget(title);

    m_screenLabel = new QLabel(this);
    m_screenLabel->setObjectName(QStringLiteral("HintText"));
    m_screenLabel->setWordWrap(true);
    QStringList screenInfo;
    if (QScreen* screen = this->screen()) {
        screenInfo << QStringLiteral("当前显示器：%1 × %2 · 逻辑 DPI %3 · 缩放 %4%")
                          .arg(screen->geometry().width())
                          .arg(screen->geometry().height())
                          .arg(screen->logicalDotsPerInch())
                          .arg(qRound(screen->logicalDotsPerInch() / 96.0 * 100.0));
    }
    screenInfo << QStringLiteral("说明：这里调整的是 SudoNative 自身的界面缩放与窗口分辨率，"
                                 "不会修改 Windows 显示模式（避免黑屏与远程会话断连）。");
    m_screenLabel->setText(screenInfo.join(QLatin1Char('\n')));
    root->addWidget(m_screenLabel);

    auto* scaleGroup = new QGroupBox(QStringLiteral("界面缩放"), this);
    auto* scaleForm = new QFormLayout(scaleGroup);
    m_scaleBox = new QComboBox(scaleGroup);
    m_scaleBox->addItem(QStringLiteral("100%（默认）"), 100);
    m_scaleBox->addItem(QStringLiteral("110%"), 110);
    m_scaleBox->addItem(QStringLiteral("125%"), 125);
    m_scaleBox->setCurrentIndex(qMax(0, m_scaleBox->findData(AppSettings::scalePercent())));
    scaleForm->addRow(QStringLiteral("缩放比例"), m_scaleBox);
    root->addWidget(scaleGroup);

    auto* sizeGroup = new QGroupBox(QStringLiteral("窗口分辨率"), this);
    auto* sizeForm = new QFormLayout(sizeGroup);

    m_presetBox = new QComboBox(sizeGroup);
    m_presetBox->addItem(QStringLiteral("恢复默认（按屏幕自适应）"), 0);
    m_presetBox->addItem(QStringLiteral("1280 × 800"), 1);
    m_presetBox->addItem(QStringLiteral("1440 × 900"), 2);
    m_presetBox->addItem(QStringLiteral("1600 × 1000"), 3);
    m_presetBox->addItem(QStringLiteral("最大化"), 4);
    m_presetBox->setCurrentIndex(qMax(0, m_presetBox->findData(AppSettings::windowPreset())));
    sizeForm->addRow(QStringLiteral("预设"), m_presetBox);

    auto* customRow = new QWidget(sizeGroup);
    auto* customLayout = new QHBoxLayout(customRow);
    customLayout->setContentsMargins(0, 0, 0, 0);
    customLayout->setSpacing(6);
    m_widthBox = new QSpinBox(customRow);
    m_widthBox->setRange(900, 3840);
    m_widthBox->setSingleStep(20);
    m_widthBox->setValue(parent ? parent->width() : 1380);
    m_heightBox = new QSpinBox(customRow);
    m_heightBox->setRange(600, 2160);
    m_heightBox->setSingleStep(20);
    m_heightBox->setValue(parent ? parent->height() : 900);
    customLayout->addWidget(m_widthBox);
    customLayout->addWidget(new QLabel(QStringLiteral("×"), customRow));
    customLayout->addWidget(m_heightBox);
    customLayout->addStretch(1);
    sizeForm->addRow(QStringLiteral("自定义"), customRow);

    root->addWidget(sizeGroup);

    auto* note = new QLabel(QStringLiteral("提示：选择预设后点击“应用”，窗口会立即调整；"
                                           "自定义尺寸会作为预设 0（默认）之外的手动值保存。"),
                            this);
    note->setObjectName(QStringLiteral("HintText"));
    note->setWordWrap(true);
    root->addWidget(note);

    auto* buttons = new QDialogButtonBox(this);
    auto* applyButton = buttons->addButton(QStringLiteral("应用"), QDialogButtonBox::AcceptRole);
    auto* cancelButton = buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
    applyButton->setProperty("accent", true);
    root->addWidget(buttons);

    connect(applyButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
}

int ResolutionDialog::scalePercent() const
{
    return m_scaleBox->currentData().toInt();
}

int ResolutionDialog::presetIndex() const
{
    return m_presetBox->currentData().toInt();
}

QSize ResolutionDialog::customSize() const
{
    return QSize(m_widthBox->value(), m_heightBox->value());
}

} // namespace Sn
