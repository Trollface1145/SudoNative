#include "UI/Dialogs.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include "UI/Theme.h"

namespace Sn {
namespace Dialogs {

namespace {

QString warningBody()
{
    return QStringLiteral(
        "SudoNative 是 Windows 原生调试与诊断工具箱，仅用于学术交流、系统诊断和经授权的软件调试。\n\n"
        "禁止用于：游戏反作弊绕过、未授权内存注入、外挂开发、隐藏进程或驱动、绕过 PatchGuard/DSE、"
        "未授权的远程控制。\n\n"
        "滥用上述能力可能违反当地法律与服务条款，滥用者自行承担全部法律责任。\n\n"
        "本版本（0.3.1-Assessment）在任务管理器基础上分阶段放开危险能力：应用瞄准镜（只读）、"
        "降低完整性级别（仅允许降级）、删除主程序（用户态，拒绝系统保护目录）、可选内核组件（默认不加载）。\n\n"
        "仍然禁止：进程注入、内存 Hook、任意内核内存读写、隐藏进程或驱动、绕过 PatchGuard/DSE、"
        "对抗安全软件。");
}

} // namespace

bool showUsageWarning(QWidget* parent, bool* doNotShowAgain)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("使用警告"));
    dialog.setMinimumWidth(520);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(22, 20, 22, 18);
    layout->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("使用前请确认"), &dialog);
    title->setObjectName(QStringLiteral("CardTitle"));
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 2.5);
    titleFont.setWeight(QFont::DemiBold);
    title->setFont(titleFont);
    layout->addWidget(title);

    auto* body = new QLabel(warningBody(), &dialog);
    body->setWordWrap(true);
    body->setObjectName(QStringLiteral("HintText"));
    layout->addWidget(body);

    auto* check = new QCheckBox(QStringLiteral("我已知悉以上条款，默认仅用于学术交流与授权诊断"), &dialog);
    layout->addWidget(check);

    auto* buttons = new QDialogButtonBox(&dialog);
    auto* acceptButton = buttons->addButton(QStringLiteral("接受并继续"), QDialogButtonBox::AcceptRole);
    auto* quitButton = buttons->addButton(QStringLiteral("退出"), QDialogButtonBox::RejectRole);
    acceptButton->setProperty("accent", true);
    layout->addWidget(buttons);

    bool accepted = false;
    QObject::connect(acceptButton, &QPushButton::clicked, &dialog, [&]() {
        if (!check->isChecked()) {
            QMessageBox::information(&dialog,
                                     QStringLiteral("需要确认"),
                                     QStringLiteral("请先勾选确认项后再继续。"));
            return;
        }
        accepted = true;
        dialog.accept();
    });
    QObject::connect(quitButton, &QPushButton::clicked, &dialog, &QDialog::reject);

    dialog.exec();
    if (doNotShowAgain)
        *doNotShowAgain = accepted;
    return accepted;
}

bool confirmDangerous(QWidget* parent,
                      const QString& title,
                      const QString& text,
                      const QString& acceptText,
                      const QString& detail)
{
    QMessageBox box(parent);
    box.setWindowTitle(title);
    box.setIcon(QMessageBox::Warning);
    box.setText(text);
    if (!detail.isEmpty())
        box.setInformativeText(detail);

    auto* accept = box.addButton(acceptText, QMessageBox::AcceptRole);
    auto* cancel = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    accept->setProperty("danger", true);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    return box.clickedButton() == accept;
}

bool confirmElevateRequest(QWidget* parent)
{
    return confirmDangerous(
        parent,
        QStringLiteral("以管理员身份重启"),
        QStringLiteral("SudoNative 将请求管理员权限重启，并可能启用 SeDebugPrivilege。"),
        QStringLiteral("同意并重启"),
        QStringLiteral("将发生以下动作：\n"
                       "1. 通过 Windows UAC 请求管理员权限（会弹出系统确认窗口）；\n"
                       "2. 重启后显示管理员横幅与完整性级别；\n"
                       "3. 若你在横幅中选择“继续”，才会再次确认并启用 SeDebugPrivilege，"
                       "以便读取更多进程的路径、命令行与内存数据。\n\n"
                       "不会自动提升到 SYSTEM / TrustedInstaller，也不会加载内核驱动。"));
}

bool confirmEnableDebugPrivilege(QWidget* parent)
{
    return confirmDangerous(
        parent,
        QStringLiteral("启用 SeDebugPrivilege"),
        QStringLiteral("启用后本程序可打开系统关键进程并读取其内存统计。"),
        QStringLiteral("确认启用"),
        QStringLiteral("用途：读取受保护进程的路径、命令行、工作集等诊断信息。\n"
                       "风险：该权限等同于调试器能力，误操作可能影响系统稳定性。\n"
                       "本次操作会记入审计日志（时间、操作、结果、错误码）。"));
}

void showDisabledFeatureSkeleton(QWidget* parent, const QString& feature, const QString& plan)
{
    QMessageBox box(parent);
    box.setWindowTitle(QStringLiteral("功能未启用"));
    box.setIcon(QMessageBox::Information);
    box.setText(QStringLiteral("“%1”在 v0.3.1-Assessment 中仅保留确认弹窗骨架。").arg(feature));
    box.setInformativeText(QStringLiteral("计划：%1\n\n第一版不包含注入、Hook、驱动加载与超频写入能力，"
                                          "按钮保持禁用；后续版本开启前会先给出风险评估与二次确认流程。")
                               .arg(plan));
    box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    box.exec();
}

} // namespace Dialogs
} // namespace Sn

