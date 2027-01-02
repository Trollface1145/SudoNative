#include "UI/GearboxDialog.h"

#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Core/AuditLog.h"
#include "Core/KernelLink.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

QLabel* hint(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("HintText"));
    label->setWordWrap(true);
    return label;
}

QString ratioText(quint64 value)
{
    // IA32_PERF_STATUS / PERF_CTL 的 [15:8] 是倍频
    const quint32 ratio = static_cast<quint32>((value >> 8) & 0xFF);
    return QStringLiteral("%1x（约 %2 MHz @100MHz BCLK）").arg(ratio).arg(ratio * 100);
}

} // namespace

GearboxPanel::GearboxPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("PageRoot"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 8, 0, 0);
    root->setSpacing(10);

    // ---------------- 警告 ----------------
    auto* warning = new QFrame(this);
    warning->setObjectName(QStringLiteral("CardDanger"));
    auto* warningLayout = new QVBoxLayout(warning);
    warningLayout->setContentsMargins(14, 12, 14, 12);
    warningLayout->setSpacing(6);
    auto* warningTitle = new QLabel(QStringLiteral("内核身份写入 CPU 频率寄存器"), warning);
    warningTitle->setObjectName(QStringLiteral("CardTitle"));
    warningLayout->addWidget(warningTitle);
    warningLayout->addWidget(hint(
        QStringLiteral("本对话框通过 SudoNativeCore.sys 直接读写 MSR：IA32_PERF_STATUS(0x198)、"
                       "IA32_PERF_CTL(0x199)、IA32_HWP_CAPABILITIES(0x770)、IA32_HWP_REQUEST(0x774)。\n"
                       "• 超频会提高功耗与温度，可能触发降频、蓝屏或缩短硬件寿命；笔记本散热不足时尤其危险。\n"
                       "• 现代平台的 HWP/EPP 与操作系统电源策略可能覆盖写入值，写入不生效是正常现象。\n"
                       "• 随时可以点“恢复默认”，把寄存器写回进入本对话框时的原始值。"),
        warning));
    root->addWidget(warning);

    // ---------------- 处理器与实时状态 ----------------
    auto* stateRow = new QWidget(this);
    auto* stateLayout = new QHBoxLayout(stateRow);
    stateLayout->setContentsMargins(0, 0, 0, 0);
    stateLayout->setSpacing(8);

    stateLayout->addWidget(new QLabel(QStringLiteral("处理器"), stateRow));
    m_processor = new QComboBox(stateRow);
    m_processor->addItem(QStringLiteral("全部（当前核）"), 0xFFFFFFFFu);
    stateLayout->addWidget(m_processor);

    auto* refresh = new QPushButton(QStringLiteral("读取寄存器"), stateRow);
    refresh->setCursor(Qt::PointingHandCursor);
    stateLayout->addWidget(refresh);
    stateLayout->addStretch(1);
    root->addWidget(stateRow);

    m_state = hint(QStringLiteral("尚未读取。"), this);
    root->addWidget(m_state);

    m_live = new QLabel(this);
    m_live->setObjectName(QStringLiteral("FieldValue"));
    m_live->setWordWrap(true);
    root->addWidget(m_live);

    // ---------------- 目标倍频 ----------------
    auto* applyCard = new QFrame(this);
    applyCard->setObjectName(QStringLiteral("Card"));
    auto* applyLayout = new QGridLayout(applyCard);
    applyLayout->setContentsMargins(14, 12, 14, 12);
    applyLayout->setHorizontalSpacing(10);
    applyLayout->setVerticalSpacing(8);

    applyLayout->addWidget(new QLabel(QStringLiteral("目标倍频"), applyCard), 0, 0);
    m_ratio = new QSpinBox(applyCard);
    m_ratio->setRange(4, 120);
    m_ratio->setValue(40);
    m_ratio->setSuffix(QStringLiteral("x"));
    applyLayout->addWidget(m_ratio, 0, 1);

    auto* applyButton = new QPushButton(QStringLiteral("以内核身份写入（超频 / 降频）"), applyCard);
    applyButton->setProperty("danger", true);
    applyButton->setCursor(Qt::PointingHandCursor);
    applyLayout->addWidget(applyButton, 0, 2);

    auto* restore = new QPushButton(QStringLiteral("恢复默认"), applyCard);
    restore->setCursor(Qt::PointingHandCursor);
    applyLayout->addWidget(restore, 0, 3);

    applyLayout->addWidget(new QLabel(QStringLiteral("相对偏移"), applyCard), 1, 0);
    m_delta = new QSpinBox(applyCard);
    m_delta->setRange(-20, 20);
    m_delta->setValue(0);
    m_delta->setSuffix(QStringLiteral("x"));
    applyLayout->addWidget(m_delta, 1, 1);
    applyLayout->addWidget(hint(QStringLiteral("偏移按当前倍频加减，用来做频段升降测试。"), applyCard), 1, 2, 1, 2);

    root->addWidget(applyCard);

    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMinimumHeight(150);
    m_log->setPlaceholderText(QStringLiteral("操作日志"));
    root->addWidget(m_log, 1);

    connect(refresh, &QPushButton::clicked, this, &GearboxPanel::refreshSnapshot);
    connect(applyButton, &QPushButton::clicked, this, &GearboxPanel::applyRatio);
    connect(restore, &QPushButton::clicked, this, &GearboxPanel::restoreDefault);

    refreshSnapshot();
}

GearboxDialog::GearboxDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("行星齿轮变速箱 · 系统时钟"));
    setMinimumWidth(760);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 14);
    root->setSpacing(10);

    m_panel = new GearboxPanel(this);
    root->addWidget(m_panel, 1);

    auto* closeRow = new QWidget(this);
    auto* closeLayout = new QHBoxLayout(closeRow);
    closeLayout->setContentsMargins(0, 0, 0, 0);
    closeLayout->addStretch(1);
    auto* closeButton = new QPushButton(QStringLiteral("关闭"), closeRow);
    closeButton->setCursor(Qt::PointingHandCursor);
    closeLayout->addWidget(closeButton);
    root->addWidget(closeRow);

    connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
}

void GearboxPanel::appendLog(const QString& line)
{
    m_log->appendPlainText(QStringLiteral("[%1] %2")
                               .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")), line));
}

void GearboxPanel::refreshSnapshot()
{
    const CpuClockSnapshot snapshot = queryCpuClock();
    if (!snapshot.ok) {
        m_state->setText(QStringLiteral("读取失败：%1").arg(snapshot.message));
        m_live->clear();
        appendLog(snapshot.message);
        return;
    }

    m_initialPerfControl = snapshot.perfControl;
    m_initialHwpRequest = snapshot.hwpRequest;
    m_perfSupported = snapshot.perfSupported;
    m_perfCtlSupported = snapshot.perfCtlSupported;
    m_hwpSupported = snapshot.hwpSupported;
    m_currentRatio = static_cast<quint32>((snapshot.perfStatus >> 8) & 0xFF);
    m_maxRatio = static_cast<quint32>((snapshot.hwpCapabilities >> 8) & 0xFF);
    if (m_maxRatio == 0)
        m_maxRatio = snapshot.maxNonTurboRatio;

    // 处理器列表按真实核数填充
    const int existing = m_processor->count();
    if (existing == 1 && snapshot.processorCount > 1) {
        for (quint32 i = 0; i < snapshot.processorCount; ++i)
            m_processor->addItem(QStringLiteral("CPU %1").arg(i), i);
    }

    m_state->setText(QStringLiteral("读取成功：%1").arg(snapshot.message));
    m_live->setText(QStringLiteral(
                        "PERF_STATUS 0x%1 → 当前 %2\n"
                        "PERF_CTL    0x%3\n"
                        "HWP_CAP     %4\n"
                        "HWP_REQUEST %5")
                        .arg(snapshot.perfStatus, 0, 16)
                        .arg(ratioText(snapshot.perfStatus))
                        .arg(snapshot.perfControl, 0, 16)
                        .arg(m_hwpSupported ? QStringLiteral("0x%1 → 最高性能档 %2x")
                                                  .arg(snapshot.hwpCapabilities, 0, 16)
                                                  .arg(m_maxRatio)
                                            : QStringLiteral("本机 CPU 无 HWP（不读取）"))
                        .arg(m_hwpSupported ? QStringLiteral("0x%1").arg(snapshot.hwpRequest, 0, 16)
                                            : QStringLiteral("本机 CPU 无 HWP（不读取）")));

    if (m_currentRatio > 0)
        m_ratio->setValue(static_cast<int>(m_currentRatio));
    appendLog(QStringLiteral("读取寄存器完成：当前倍频 %1x，HWP 最高 %2x").arg(m_currentRatio).arg(m_maxRatio));
}

void GearboxPanel::applyRatio()
{
    const quint32 processor = m_processor->currentData().toUInt();
    const int baseRatio = m_ratio->value();
    const int ratio = baseRatio + m_delta->value();
    if (ratio <= 0) {
        QMessageBox::warning(this, QStringLiteral("倍频无效"), QStringLiteral("目标倍频必须大于 0。"));
        return;
    }
    if (!m_perfSupported) {
        QMessageBox::warning(this, QStringLiteral("本机不支持"),
                             QStringLiteral("本机 CPU 没有 IA32_PERF_STATUS/IA32_PERF_CTL（非 Intel 或驱动版本过旧），"
                                            "频率写入已禁用：读不存在的 MSR 会让整机 SYSTEM_SERVICE_EXCEPTION 蓝屏。"));
        return;
    }

    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("确认以内核身份写入 CPU 频率"));
    box.setIcon(QMessageBox::Warning);
    box.setText(m_hwpSupported
                    ? QStringLiteral("即将写入 IA32_PERF_CTL = %1x，并同步写入 HWP_REQUEST 期望档位。").arg(ratio)
                    : QStringLiteral("即将写入 IA32_PERF_CTL = %1x（本机无 HWP，不会写 HWP_REQUEST）。").arg(ratio));
    box.setInformativeText(QStringLiteral("超频会提高功耗与温度，可能导致降频、蓝屏或硬件损伤；\n"
                                          "笔记本请先确认散热。写入后若系统不稳定，立即点“恢复默认”。"));
    box.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel);
    box.button(QMessageBox::Yes)->setText(QStringLiteral("我确认，写入"));
    box.button(QMessageBox::Cancel)->setText(QStringLiteral("取消"));
    if (box.exec() != QMessageBox::Yes)
        return;

    const quint64 perfCtl = (static_cast<quint64>(ratio & 0xFF) << 8);
    const KernelAction perfResult = writePerfControl(perfCtl, processor);
    appendLog(perfResult.message);

    KernelAction hwpResult;
    if (m_hwpSupported) {
        // HWP 平台：期望性能档 [23:16]，最大档 [15:8]
        const quint64 hwp = (static_cast<quint64>(ratio & 0xFF) << 16)
                            | (static_cast<quint64>(ratio & 0xFF) << 8)
                            | static_cast<quint64>(ratio & 0xFF);
        hwpResult = writeHwpRequest(hwp, processor);
        appendLog(hwpResult.message);
    } else {
        appendLog(QStringLiteral("本机无 HWP（CPUID.06H:EAX[7]=0），跳过 HWP_REQUEST 写入。"));
    }

    AuditLog::instance().record(QStringLiteral("gearbox-msr-write"), 0, QString(), perfResult.ok,
                                perfResult.win32Error,
                                QStringLiteral("PERF_CTL=%1x HWP=%2 proc=%3")
                                    .arg(ratio)
                                    .arg(m_hwpSupported ? QStringLiteral("written") : QStringLiteral("unsupported"))
                                    .arg(processor));

    const CpuClockSnapshot after = queryCpuClock();
    if (after.ok) {
        const quint32 nowRatio = static_cast<quint32>((after.perfStatus >> 8) & 0xFF);
        appendLog(QStringLiteral("写入后 PERF_STATUS 倍频 = %1x（%2）")
                      .arg(nowRatio)
                      .arg(nowRatio == static_cast<quint32>(ratio) ? QStringLiteral("已生效")
                                                                   : QStringLiteral("未生效，可能被 HWP/电源策略覆盖")));
    }

    if (!perfResult.ok)
        QMessageBox::warning(this, QStringLiteral("写入失败"), perfResult.message);
}

void GearboxPanel::restoreDefault()
{
    const quint32 processor = m_processor->currentData().toUInt();
    KernelAction perfResult;
    if (m_perfCtlSupported) {
        perfResult = writePerfControl(m_initialPerfControl, processor);
        appendLog(perfResult.message);
    } else {
        appendLog(QStringLiteral("本机没有 IA32_PERF_CTL，跳过 PERF_CTL 恢复。"));
    }
    if (m_hwpSupported) {
        const KernelAction hwpResult = writeHwpRequest(m_initialHwpRequest, processor);
        appendLog(hwpResult.message);
    } else {
        appendLog(QStringLiteral("本机无 HWP，跳过 HWP_REQUEST 恢复。"));
    }

    AuditLog::instance().record(QStringLiteral("gearbox-msr-restore"), 0, QString(), perfResult.ok, 0,
                                QStringLiteral("恢复进入时的 PERF_CTL/HWP_REQUEST"));
    refreshSnapshot();
}

} // namespace Sn
