#include "UI/SettingsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include "Core/AuditLog.h"
#include "Core/KernelLink.h"
#include "Core/Settings.h"
#include "Core/Types.h"
#include "UI/DangerDialogs.h"
#include "UI/Dialogs.h"
#include "UI/ResolutionDialog.h"
#include "UI/Theme.h"

namespace Sn {

SettingsDialog::SettingsDialog(bool elevated, QWidget* parent)
    : QDialog(parent)
    , m_elevated(elevated)
{
    setWindowTitle(QStringLiteral("设置"));
    resize(620, 720);
    buildUi();
    refreshKernelStatus();
    updateModeUi();
}

void SettingsDialog::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 12);
    root->setSpacing(10);

    auto* title = new QLabel(QStringLiteral("设置"), this);
    title->setObjectName(QStringLiteral("CardTitle"));
    root->addWidget(title);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto* host = new QWidget(scroll);
    auto* hostLayout = new QVBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 8, 0);
    hostLayout->setSpacing(12);

    // ---------------- 外观 ----------------
    auto* appearance = new QGroupBox(QStringLiteral("外观"), host);
    auto* appearanceForm = new QFormLayout(appearance);

    m_opacityBox = new QComboBox(appearance);
    m_opacityBox->addItem(QStringLiteral("75%"), 75);
    m_opacityBox->addItem(QStringLiteral("85%"), 85);
    m_opacityBox->addItem(QStringLiteral("100%"), 100);
    m_opacityBox->setCurrentIndex(qMax(0, m_opacityBox->findData(AppSettings::opacityPercent())));
    appearanceForm->addRow(QStringLiteral("控件不透明度"), m_opacityBox);

    auto* opacityHint = new QLabel(QStringLiteral("只影响按钮、输入框与顶栏的背景；窗口与表格保持不透明。"), appearance);
    opacityHint->setObjectName(QStringLiteral("HintText"));
    opacityHint->setWordWrap(true);
    appearanceForm->addRow(QString(), opacityHint);

    m_scaleBox = new QComboBox(appearance);
    m_scaleBox->addItem(QStringLiteral("100%（默认）"), 100);
    m_scaleBox->addItem(QStringLiteral("110%"), 110);
    m_scaleBox->addItem(QStringLiteral("125%"), 125);
    m_scaleBox->setCurrentIndex(qMax(0, m_scaleBox->findData(AppSettings::scalePercent())));
    appearanceForm->addRow(QStringLiteral("界面缩放"), m_scaleBox);

    auto* resolutionButton = new QPushButton(QStringLiteral("显示与分辨率…"), appearance);
    resolutionButton->setCursor(Qt::PointingHandCursor);
    appearanceForm->addRow(QString(), resolutionButton);
    connect(resolutionButton, &QPushButton::clicked, this, &SettingsDialog::openResolutionDialog);

    m_themeBox = new QComboBox(appearance);
    m_themeBox->addItem(QStringLiteral("浅色（蓝青）"), 0);
    m_themeBox->addItem(QStringLiteral("暗色"), 1);
    m_themeBox->setCurrentIndex(AppSettings::darkMode() ? 1 : 0);
    appearanceForm->addRow(QStringLiteral("主题"), m_themeBox);

    hostLayout->addWidget(appearance);

    // ---------------- 采样 ----------------
    auto* sampling = new QGroupBox(QStringLiteral("采样"), host);
    auto* samplingForm = new QFormLayout(sampling);
    m_intervalBox = new QComboBox(sampling);
    m_intervalBox->addItem(QStringLiteral("1 秒"), 1000);
    m_intervalBox->addItem(QStringLiteral("2 秒"), 2000);
    m_intervalBox->addItem(QStringLiteral("5 秒"), 5000);
    m_intervalBox->setCurrentIndex(qMax(0, m_intervalBox->findData(AppSettings::refreshIntervalMs())));
    samplingForm->addRow(QStringLiteral("刷新间隔"), m_intervalBox);
    hostLayout->addWidget(sampling);

    // ---------------- 启动模式 ----------------
    auto* modeGroup = new QGroupBox(QStringLiteral("启动模式"), host);
    auto* modeLayout = new QVBoxLayout(modeGroup);

    m_safeRadio = new QRadioButton(QStringLiteral("安全模式（只读）"), modeGroup);
    m_fullRadio = new QRadioButton(QStringLiteral("完全模式（允许用户态危险操作）"), modeGroup);
    modeLayout->addWidget(m_safeRadio);
    modeLayout->addWidget(m_fullRadio);

    if (!m_elevated)
        m_fullRadio->setEnabled(false);

    m_modeNote = new QLabel(modeGroup);
    m_modeNote->setObjectName(QStringLiteral("HintText"));
    m_modeNote->setWordWrap(true);
    modeLayout->addWidget(m_modeNote);

    auto* dangerRow = new QWidget(modeGroup);
    auto* dangerLayout = new QHBoxLayout(dangerRow);
    dangerLayout->setContentsMargins(0, 0, 0, 0);
    dangerLayout->setSpacing(12);
    m_integrityCheck = new QCheckBox(QStringLiteral("允许降低完整性级别"), dangerRow);
    m_deleteCheck = new QCheckBox(QStringLiteral("允许删除主程序"), dangerRow);
    m_kernelCheck = new QCheckBox(QStringLiteral("允许内核组件"), dangerRow);
    m_integrityCheck->setChecked(AppSettings::allowIntegrityChange());
    m_deleteCheck->setChecked(AppSettings::allowImageDelete());
    m_kernelCheck->setChecked(AppSettings::allowKernelComponent());
    dangerLayout->addWidget(m_integrityCheck);
    dangerLayout->addWidget(m_deleteCheck);
    dangerLayout->addWidget(m_kernelCheck);
    dangerLayout->addStretch(1);
    modeLayout->addWidget(dangerRow);

    auto* dangerHint = new QLabel(QStringLiteral("三项能力在完全模式下统一放开（此处仅显示状态）；每个动作仍需二次确认并写入审计日志。"), modeGroup);
    dangerHint->setObjectName(QStringLiteral("HintText"));
    dangerHint->setWordWrap(true);
    modeLayout->addWidget(dangerHint);

    if (AppSettings::fullMode())
        m_fullRadio->setChecked(true);
    else
        m_safeRadio->setChecked(true);

    connect(m_safeRadio, &QRadioButton::toggled, this, &SettingsDialog::updateModeUi);
    connect(m_fullRadio, &QRadioButton::toggled, this, &SettingsDialog::updateModeUi);

    hostLayout->addWidget(modeGroup);

    // ---------------- 内核组件 ----------------
    auto* kernelGroup = new QGroupBox(QStringLiteral("内核组件 SudoNativeCore.sys"), host);
    auto* kernelLayout = new QVBoxLayout(kernelGroup);

    m_kernelState = new QLabel(kernelGroup);
    m_kernelState->setObjectName(QStringLiteral("FieldValue"));
    kernelLayout->addWidget(m_kernelState);

    m_kernelDetail = new QLabel(kernelGroup);
    m_kernelDetail->setObjectName(QStringLiteral("HintText"));
    m_kernelDetail->setWordWrap(true);
    kernelLayout->addWidget(m_kernelDetail);

    auto* kernelRow = new QWidget(kernelGroup);
    auto* kernelRowLayout = new QHBoxLayout(kernelRow);
    kernelRowLayout->setContentsMargins(0, 0, 0, 0);
    kernelRowLayout->setSpacing(8);
    m_kernelEnableButton = new QPushButton(QStringLiteral("部署并启动"), kernelRow);
    m_kernelEnableButton->setProperty("danger", true);
    m_kernelEnableButton->setCursor(Qt::PointingHandCursor);
    m_kernelStopButton = new QPushButton(QStringLiteral("停止并删除服务"), kernelRow);
    m_kernelStopButton->setCursor(Qt::PointingHandCursor);
    auto* kernelRefreshButton = new QPushButton(QStringLiteral("刷新状态"), kernelRow);
    kernelRefreshButton->setCursor(Qt::PointingHandCursor);
    kernelRowLayout->addWidget(m_kernelEnableButton);
    kernelRowLayout->addWidget(m_kernelStopButton);
    kernelRowLayout->addWidget(kernelRefreshButton);
    kernelRowLayout->addStretch(1);
    kernelLayout->addWidget(kernelRow);

    connect(m_kernelEnableButton, &QPushButton::clicked, this, &SettingsDialog::handleKernelEnable);
    connect(m_kernelStopButton, &QPushButton::clicked, this, &SettingsDialog::handleKernelDisable);
    connect(kernelRefreshButton, &QPushButton::clicked, this, &SettingsDialog::refreshKernelStatus);

    hostLayout->addWidget(kernelGroup);

    // ---------------- 审计 ----------------
    auto* auditGroup = new QGroupBox(QStringLiteral("审计日志"), host);
    auto* auditLayout = new QVBoxLayout(auditGroup);
    m_auditPath = new QLabel(AuditLog::instance().filePath(), auditGroup);
    m_auditPath->setObjectName(QStringLiteral("HintText"));
    m_auditPath->setWordWrap(true);
    m_auditPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auditLayout->addWidget(m_auditPath);

    auto* auditRow = new QWidget(auditGroup);
    auto* auditRowLayout = new QHBoxLayout(auditRow);
    auditRowLayout->setContentsMargins(0, 0, 0, 0);
    auditRowLayout->setSpacing(8);
    auto* openAuditButton = new QPushButton(QStringLiteral("打开日志目录"), auditRow);
    openAuditButton->setCursor(Qt::PointingHandCursor);
    auditRowLayout->addWidget(openAuditButton);
    auditRowLayout->addStretch(1);
    auditLayout->addWidget(auditRow);
    connect(openAuditButton, &QPushButton::clicked, this, [this]() {
        const QString folder = QFileInfo(AuditLog::instance().filePath()).absolutePath();
        QProcess::startDetached(QStringLiteral("explorer.exe"), QStringList{ QDir::toNativeSeparators(folder) });
    });

    hostLayout->addWidget(auditGroup);
    hostLayout->addStretch(1);

    scroll->setWidget(host);
    root->addWidget(scroll, 1);

    auto* buttons = new QDialogButtonBox(this);
    auto* okButton = buttons->addButton(QStringLiteral("确定"), QDialogButtonBox::AcceptRole);
    auto* cancelButton = buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
    okButton->setProperty("accent", true);
    root->addWidget(buttons);

    connect(okButton, &QPushButton::clicked, this, &SettingsDialog::applySettings);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
}

void SettingsDialog::updateModeUi()
{
    const bool full = m_fullRadio->isChecked();
    // V2.1：完全模式下三项危险能力统一放开，不再逐项勾选；开关只作为状态展示。
    if (full) {
        m_integrityCheck->setChecked(true);
        m_deleteCheck->setChecked(true);
        m_kernelCheck->setChecked(true);
    }
    m_integrityCheck->setEnabled(false);
    m_deleteCheck->setEnabled(false);
    m_kernelCheck->setEnabled(false);
    m_kernelEnableButton->setEnabled(full);

    if (!m_elevated) {
        m_modeNote->setText(QStringLiteral("当前不是管理员会话：只有管理员才能进入完全模式并使用危险能力。"
                                           "安全模式下仍可查看进程、使用应用瞄准镜。"));
    } else if (!full) {
        m_modeNote->setText(QStringLiteral("保护模式（安全模式）：结束进程、降低完整性、删除主程序与内核组件全部禁用。"
                                           "切换后可在主界面横幅恢复。模式不跨会话保持，重启后由启动向导重新询问。"));
    } else {
        m_modeNote->setText(QStringLiteral("完全模式：三项危险能力统一放开（见下方状态），内核驱动会在进入完全模式时"
                                           "自动尝试加载。PID 0/4、受保护进程与 Windows 保护目录仍为硬性拒绝；"
                                           "删除 SudoNative 自身需要内核组件已加载才放行。"
                                           "每个动作都会弹出确认框并写入审计日志。仅本次运行有效。"));
    }
}

void SettingsDialog::openResolutionDialog()
{
    ResolutionDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const int scale = dialog.scalePercent();
    AppSettings::setScalePercent(scale);
    AppSettings::setWindowPreset(dialog.presetIndex());
    m_scaleBox->setCurrentIndex(qMax(0, m_scaleBox->findData(scale)));
    emit resolutionChanged(scale, dialog.presetIndex(), dialog.customSize());
    emit settingsChanged();
}

void SettingsDialog::refreshKernelStatus()
{
    const KernelStatus status = queryKernelStatus();
    QString stateText;
    switch (status.state) {
    case KernelComponentState::Running: stateText = QStringLiteral("运行中"); break;
    case KernelComponentState::Installed: stateText = QStringLiteral("已注册但未运行"); break;
    case KernelComponentState::Unavailable: stateText = QStringLiteral("不可用（未部署）"); break;
    default: stateText = QStringLiteral("未知"); break;
    }
    m_kernelState->setText(QStringLiteral("状态：%1").arg(stateText));

    QStringList details;
    details << QStringLiteral("驱动文件：%1（%2）")
                   .arg(status.sysPath, status.fileExists ? QStringLiteral("存在") : QStringLiteral("缺失"));
    details << QStringLiteral("服务：%1 · 运行：%2 · 设备可打开：%3")
                   .arg(status.serviceExists ? QStringLiteral("已注册") : QStringLiteral("未注册"),
                        status.serviceRunning ? QStringLiteral("是") : QStringLiteral("否"),
                        status.deviceOpen ? QStringLiteral("是") : QStringLiteral("否"));
    details << QStringLiteral("测试签名：%1 · Secure Boot：%2 · HVCI：%3")
                   .arg(status.testSigning ? QStringLiteral("开启") : QStringLiteral("关闭"),
                        status.secureBoot ? QStringLiteral("开启") : QStringLiteral("关闭"),
                        status.hvci ? QStringLiteral("开启") : QStringLiteral("关闭"));
    if (!status.detail.isEmpty())
        details << status.detail;
    details << QStringLiteral("说明：本机未安装 WDK 时无法编译驱动，可将 WDK 构建出的 SudoNativeCore.sys 放进程序目录或 kernel 子目录。");
    m_kernelDetail->setText(details.join(QLatin1Char('\n')));

    m_kernelStopButton->setEnabled(status.serviceExists);
    updateModeUi();
}

void SettingsDialog::handleKernelEnable()
{
    if (!m_fullRadio->isChecked() || !m_kernelCheck->isChecked()) {
        QMessageBox::information(this, QStringLiteral("内核组件"),
                                 QStringLiteral("需要先选择完全模式，并勾选“允许内核组件”。"));
        return;
    }
    if (!m_elevated) {
        QMessageBox::warning(this, QStringLiteral("内核组件"),
                             QStringLiteral("注册与启动内核服务需要管理员权限。"));
        return;
    }
    if (!DangerDialogs::confirmKernelComponent(this, true))
        return;

    const KernelAction action = enableKernelComponent();
    AuditLog::instance().record(QStringLiteral("kernel-enable"), 0, QString(), action.ok, action.win32Error,
                                action.message);
    refreshKernelStatus();
    emit settingsChanged();
    DangerDialogs::showNativeResult(this, QStringLiteral("部署内核组件"), action.ok, action.message,
                                    action.win32Error, action.ntstatus);
}

void SettingsDialog::handleKernelDisable()
{
    if (!DangerDialogs::confirmKernelComponent(this, false))
        return;

    const KernelAction action = disableKernelComponent();
    AuditLog::instance().record(QStringLiteral("kernel-disable"), 0, QString(), action.ok, action.win32Error,
                                action.message);
    refreshKernelStatus();
    emit settingsChanged();
    DangerDialogs::showNativeResult(this, QStringLiteral("停止内核组件"), action.ok, action.message,
                                    action.win32Error, action.ntstatus);
}

void SettingsDialog::applySettings()
{
    const bool full = m_fullRadio->isChecked() && m_elevated;
    if (full && !AppSettings::fullMode()) {
        if (!DangerDialogs::confirmFullMode(this, true))
            return;
    }

    const int opacity = m_opacityBox->currentData().toInt();
    AppSettings::setOpacityPercent(opacity);
    AppSettings::setScalePercent(m_scaleBox->currentData().toInt());
    AppSettings::setRefreshIntervalMs(m_intervalBox->currentData().toInt());

    const bool modeChanged = (full != AppSettings::fullMode());
    AppSettings::setFullMode(full);
    AppSettings::setReadOnlyMode(!full);
    if (modeChanged) {
        AuditLog::instance().record(QStringLiteral("mode-change"), 0, QString(), true, 0,
                                    full ? QStringLiteral("通过设置进入完全模式")
                                         : QStringLiteral("通过设置切换为安全模式"));
    }
    AppSettings::setAllowIntegrityChange(full);
    AppSettings::setAllowImageDelete(full);
    AppSettings::setAllowKernelComponent(full);
    AppSettings::setDarkMode(m_themeBox->currentData().toInt() == 1);

    emit settingsChanged();
    accept();
}

} // namespace Sn
