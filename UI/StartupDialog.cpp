#include "UI/StartupDialog.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QVBoxLayout>

#include "Core/Settings.h"
#include "UI/Theme.h"

namespace Sn {

StartupDialog::StartupDialog(bool elevated, QWidget* parent)
    : QDialog(parent)
    , m_elevated(elevated)
{
    setWindowTitle(QStringLiteral("启动选项 · SudoNative"));
    setModal(true);
    resize(620, 560);
    buildUi();
    updateModeUi();
}

void StartupDialog::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 14);
    root->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("SudoNative"), this);
    title->setObjectName(QStringLiteral("AppTitle"));
    root->addWidget(title);

    auto* subtitle = new QLabel(QStringLiteral("启动前选择界面分辨率与本次运行模式（每次启动都会询问）"), this);
    subtitle->setObjectName(QStringLiteral("AppSubtitle"));
    root->addWidget(subtitle);

    // ---------------- 显示 ----------------
    auto* displayGroup = new QGroupBox(QStringLiteral("显示与分辨率"), this);
    auto* displayForm = new QFormLayout(displayGroup);

    const QScreen* screen = QGuiApplication::primaryScreen();
    const QRect geo = screen ? screen->geometry() : QRect(0, 0, 1280, 720);
    const qreal ratio = screen ? screen->devicePixelRatio() : 1.0;
    m_displayLabel = new QLabel(QStringLiteral("当前显示器：%1 × %2 · DPI 缩放 %3%")
                                   .arg(geo.width())
                                   .arg(geo.height())
                                   .arg(QString::number(ratio * 100.0, 'f', 0)),
                               displayGroup);
    m_displayLabel->setObjectName(QStringLiteral("HintText"));
    displayForm->addRow(QString(), m_displayLabel);

    m_scaleBox = new QComboBox(displayGroup);
    m_scaleBox->addItem(QStringLiteral("100%（默认）"), 100);
    m_scaleBox->addItem(QStringLiteral("110%"), 110);
    m_scaleBox->addItem(QStringLiteral("125%"), 125);
    m_scaleBox->setCurrentIndex(qMax(0, m_scaleBox->findData(AppSettings::scalePercent())));
    displayForm->addRow(QStringLiteral("界面缩放"), m_scaleBox);

    m_presetBox = new QComboBox(displayGroup);
    m_presetBox->addItem(QStringLiteral("自适应当前屏幕"), 0);
    m_presetBox->addItem(QStringLiteral("1280 × 800"), 1);
    m_presetBox->addItem(QStringLiteral("1440 × 900"), 2);
    m_presetBox->addItem(QStringLiteral("1600 × 1000"), 3);
    m_presetBox->addItem(QStringLiteral("启动最大化"), 4);
    m_presetBox->setCurrentIndex(qMax(0, m_presetBox->findData(AppSettings::windowPreset())));
    displayForm->addRow(QStringLiteral("窗口大小"), m_presetBox);

    m_themeBox = new QComboBox(displayGroup);
    m_themeBox->addItem(QStringLiteral("浅色（蓝青）"), 0);
    m_themeBox->addItem(QStringLiteral("暗色"), 1);
    m_themeBox->setCurrentIndex(AppSettings::darkMode() ? 1 : 0);
    displayForm->addRow(QStringLiteral("主题"), m_themeBox);

    root->addWidget(displayGroup);

    // ---------------- 模式 ----------------
    auto* modeGroup = new QGroupBox(QStringLiteral("启动模式"), this);
    auto* modeLayout = new QVBoxLayout(modeGroup);

    m_safeRadio = new QRadioButton(QStringLiteral("保护模式（只读 / 安全模式）"), modeGroup);
    m_fullRadio = new QRadioButton(QStringLiteral("完全模式（放开用户态危险能力，需要管理员）"), modeGroup);
    modeLayout->addWidget(m_safeRadio);
    modeLayout->addWidget(m_fullRadio);

    m_modeNote = new QLabel(modeGroup);
    m_modeNote->setObjectName(QStringLiteral("HintText"));
    m_modeNote->setWordWrap(true);
    modeLayout->addWidget(m_modeNote);

    if (m_elevated && AppSettings::startupFullMode())
        m_fullRadio->setChecked(true);
    else
        m_safeRadio->setChecked(true);
    if (!m_elevated)
        m_fullRadio->setEnabled(false);

    connect(m_safeRadio, &QRadioButton::toggled, this, &StartupDialog::updateModeUi);
    connect(m_fullRadio, &QRadioButton::toggled, this, &StartupDialog::updateModeUi);

    root->addWidget(modeGroup);
    root->addStretch(1);

    auto* buttons = new QDialogButtonBox(this);
    auto* startButton = buttons->addButton(QStringLiteral("开始"), QDialogButtonBox::AcceptRole);
    auto* quitButton = buttons->addButton(QStringLiteral("退出"), QDialogButtonBox::RejectRole);
    startButton->setProperty("accent", true);
    startButton->setCursor(Qt::PointingHandCursor);
    quitButton->setCursor(Qt::PointingHandCursor);
    root->addWidget(buttons);

    connect(startButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(quitButton, &QPushButton::clicked, this, &QDialog::reject);
}

void StartupDialog::updateModeUi()
{
    if (!m_elevated) {
        m_modeNote->setText(QStringLiteral("当前不是管理员会话：只能以保护模式启动（可查看进程、使用应用瞄准镜）。"
                                           "需要完全模式时先用“以管理员重启”。"));
    } else if (m_fullRadio->isChecked()) {
        m_modeNote->setText(QStringLiteral("完全模式：结束进程、降低完整性级别、删除主程序、内核组件统一放开；"
                                           "每个动作仍会弹出确认框，PID 0/4、受保护进程与 Windows "
                                           "保护目录始终拒绝；删除本程序自身要等内核组件加载后才放行。"
                                           "若驱动文件存在会自动尝试加载。仅本次运行有效。"));
    } else {
        m_modeNote->setText(QStringLiteral("保护模式：所有高危动作禁用，只做查看与瞄准定位。"));
    }
}

bool StartupDialog::fullMode() const
{
    return m_elevated && m_fullRadio->isChecked();
}

int StartupDialog::scalePercent() const
{
    return m_scaleBox->currentData().toInt();
}

int StartupDialog::windowPreset() const
{
    return m_presetBox->currentData().toInt();
}

bool StartupDialog::darkMode() const
{
    return m_themeBox->currentData().toInt() == 1;
}

} // namespace Sn
