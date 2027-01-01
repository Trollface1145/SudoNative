#include "UI/DangerDialogs.h"

#include <QInputDialog>
#include <QMessageBox>
#include <QStringList>
#include <algorithm>

#include "Core/AuditLog.h"
#include "Core/IntegrityActions.h"
#include "Core/NativeApi.h"
#include "UI/Dialogs.h"
#include "UI/Theme.h"

namespace Sn {
namespace DangerDialogs {

namespace {

const QVector<IntegrityLevel> kDescending = {
    IntegrityLevel::Protected,
    IntegrityLevel::System,
    IntegrityLevel::High,
    IntegrityLevel::MediumPlus,
    IntegrityLevel::Medium,
    IntegrityLevel::Low,
    IntegrityLevel::Untrusted,
};

QVector<IntegrityLevel> lowerLevels(IntegrityLevel current)
{
    QVector<IntegrityLevel> result;
    for (IntegrityLevel level : kDescending) {
        if (level == IntegrityLevel::Untrusted)
            continue;   // 不可信级别会让目标程序几乎无法访问自身资源，不作为常规选项
        if (current == IntegrityLevel::Unknown) {
            result.push_back(level);
            continue;
        }
        if (static_cast<int>(level) < static_cast<int>(current))
            result.push_back(level);
    }
    // 由低到高排序，便于阅读
    std::reverse(result.begin(), result.end());
    return result;
}

QString detailFooter()
{
    return QStringLiteral("\n\n本次操作会写入审计日志：\n%1").arg(AuditLog::instance().filePath());
}

} // namespace

bool chooseIntegrityTarget(QWidget* parent, IntegrityLevel current, IntegrityLevel* target)
{
    const QVector<IntegrityLevel> levels = lowerLevels(current);
    if (levels.isEmpty()) {
        QMessageBox::information(parent, QStringLiteral("降低完整性级别"),
                                 QStringLiteral("当前级别（%1）没有更低的可用目标级别。")
                                     .arg(integrityLevelText(current)));
        return false;
    }

    QStringList labels;
    for (IntegrityLevel level : levels) {
        labels << QStringLiteral("%1（%2）")
                      .arg(integrityLevelText(level), integritySidString(level));
    }

    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        parent,
        QStringLiteral("降低完整性级别"),
        QStringLiteral("当前完整性级别：%1\n只能向更低级别降级，不允许升权。\n\n目标级别：")
            .arg(integrityLevelText(current)),
        labels, 0, false, &ok);
    if (!ok)
        return false;

    const int index = labels.indexOf(chosen);
    if (index < 0)
        return false;
    *target = levels.at(index);
    return true;
}

bool confirmIntegrityDowngrade(QWidget* parent, const QString& processName, quint32 pid,
                               const QString& path, IntegrityLevel from, IntegrityLevel to)
{
    const QString text = QStringLiteral("将把 %1（PID %2）的完整性级别从 %3 降到 %4。")
                             .arg(processName)
                             .arg(pid)
                             .arg(integrityLevelText(from), integrityLevelText(to));
    const QString detail = QStringLiteral("目标路径：%1\n\n"
                                          "影响：降级后该进程无法再写入中完整性级别的对象，"
                                          "并且不能通过自身令牌重新提权；进程本身不会被结束。\n"
                                          "约束：只允许降级，不允许升权；自身进程、系统关键进程与受保护进程会被拒绝。")
                               .arg(path.isEmpty() ? QStringLiteral("（未知）") : path)
                           + detailFooter();
    return Dialogs::confirmDangerous(parent, QStringLiteral("降低完整性级别"), text,
                                     QStringLiteral("确认降级"), detail);
}

bool confirmImageDelete(QWidget* parent, const QString& processName, quint32 pid,
                        const QString& path, const QString& extraRisk)
{
    const QString text = QStringLiteral("将尝试删除 %1（PID %2）的主程序文件。").arg(processName).arg(pid);
    QString detail = QStringLiteral("目标路径：%1\n\n"
                                    "执行顺序：NtSetInformationFile(FileDispositionInformationEx) → "
                                    "FileDispositionInformation → 重启后删除（MOVEFILE_DELAY_UNTIL_REBOOT）；"
                                    "内核组件已加载时，用户态失败后还会追加一次 IOCTL_SN_FILE_DELETE（内核句柄）。\n"
                                    "风险：文件被删除后程序无法再次启动；若文件正在被占用，只会排队到重启后删除。\n"
                                    "拒绝条件：PID 0/4、系统关键 / 受保护进程、Windows 保护目录；"
                                    "删除 SudoNative 自身需要内核组件已加载。")
                         .arg(path);
    if (!extraRisk.isEmpty())
        detail += QStringLiteral("\n\n额外提示：%1").arg(extraRisk);
    detail += detailFooter();
    return Dialogs::confirmDangerous(parent, QStringLiteral("删除主程序"), text,
                                     QStringLiteral("确认删除文件"), detail);
}

bool confirmKernelTerminate(QWidget* parent, const QString& processName, quint32 pid,
                            const QString& path, bool testSigning, bool secureBoot, bool hvci)
{
    QStringList env;
    env << QStringLiteral("测试签名：%1").arg(testSigning ? QStringLiteral("已开启") : QStringLiteral("未开启"));
    env << QStringLiteral("Secure Boot：%1").arg(secureBoot ? QStringLiteral("已开启") : QStringLiteral("未开启"));
    env << QStringLiteral("HVCI / 内存完整性：%1").arg(hvci ? QStringLiteral("已开启") : QStringLiteral("未开启"));
    if (!testSigning)
        env << QStringLiteral("提示：未开启测试签名时，未签名的 SudoNativeCore.sys 无法加载。");
    if (hvci)
        env << QStringLiteral("提示：HVCI 已开启时，驱动需要兼容的签名与代码完整性，未签名驱动会被拒绝。");
    if (secureBoot)
        env << QStringLiteral("提示：Secure Boot 已开启时，需要经过签名的驱动才能加载。");

    const QString text = QStringLiteral("将通过内核组件结束 %1（PID %2）。").arg(processName).arg(pid);
    const QString detail = QStringLiteral("目标路径：%1\n\n"
                                          "通道：SudoNativeCore.sys 的 IOCTL_SN_TERMINATE_PROCESS（白名单接口，"
                                          "只接受 PID，不提供任意内核内存读写、隐藏进程或绕过保护）。\n"
                                          "驱动侧会再次校验：PID 0/4、受保护进程、系统关键镜像名白名单。\n"
                                          "%2")
                               .arg(path.isEmpty() ? QStringLiteral("（未知）") : path,
                                    env.join(QStringLiteral("\n")))
                           + detailFooter();
    return Dialogs::confirmDangerous(parent, QStringLiteral("Ring 0 结束进程"), text,
                                     QStringLiteral("通过内核结束"), detail);
}

bool confirmFullMode(QWidget* parent, bool enable)
{
    if (!enable) {
        return Dialogs::confirmDangerous(
            parent, QStringLiteral("切换为安全模式"),
            QStringLiteral("将关闭所有危险能力，只保留查看与只读瞄准。"),
            QStringLiteral("切换为安全模式"),
            QStringLiteral("结束进程、降低完整性级别、删除主程序、Ring 0 结束进程都会立即禁用；"
                           "内核组件会保持当前状态，可在设置中单独停止。"));
    }

    return Dialogs::confirmDangerous(
        parent, QStringLiteral("进入完全模式"),
        QStringLiteral("完全模式允许用户态危险操作，但每项能力仍需在设置中单独开启。"),
        QStringLiteral("进入完全模式"),
        QStringLiteral("进入后仍然受以下约束：\n"
                       "1. 降低完整性级别只允许降级，不允许升权；\n"
                       "2. 删除主程序拒绝 PID 0/4、系统关键进程与 Windows 保护目录；SudoNative 自身只有在"
                       "内核组件已加载时放行；\n"
                       "3. Ring 0 结束进程需要单独部署并有签名的内核组件，默认不加载；\n"
                       "4. 每个动作都会二次确认并写入审计日志。\n\n"
                       "内核驱动不会因为进入完全模式而自动加载。"));
}

bool confirmKernelComponent(QWidget* parent, bool enable)
{
    if (enable) {
        return Dialogs::confirmDangerous(
            parent, QStringLiteral("部署内核组件"),
            QStringLiteral("将注册并启动 SudoNativeCore 内核服务。"),
            QStringLiteral("部署并启动"),
            QStringLiteral("前置条件：\n"
                           "1. 以管理员身份运行；\n"
                           "2. SudoNativeCore.sys 已按 WDK 构建并放在程序目录或 kernel 子目录；\n"
                           "3. 驱动已签名，或系统已开启测试签名（bcdedit /set testsigning on）并重启；\n"
                           "4. HVCI / Secure Boot 开启时，未签名驱动会被拒绝加载。\n\n"
                           "服务类型为 demand start，不写引导项，可随时停止并删除。"));
    }
    return Dialogs::confirmDangerous(
        parent, QStringLiteral("停止内核组件"),
        QStringLiteral("将停止 SudoNativeCore 服务并删除服务注册。"),
        QStringLiteral("停止并删除"),
        QStringLiteral("停止后 Ring 0 结束进程立即不可用；已加载的驱动文件不会被删除。"));
}

void showResult(QWidget* parent, const QString& title, bool ok, const QString& message)
{
    QMessageBox box(parent);
    box.setWindowTitle(title);
    box.setIcon(ok ? QMessageBox::Information : QMessageBox::Warning);
    box.setText(ok ? QStringLiteral("操作完成。") : QStringLiteral("操作失败。"));
    box.setInformativeText(message + QStringLiteral("\n\n审计日志：%1")
                                         .arg(AuditLog::instance().filePath()));
    box.addButton(QStringLiteral("关闭"), QMessageBox::AcceptRole);
    box.exec();
}

void showNativeResult(QWidget* parent, const QString& title, bool ok, const QString& message,
                      unsigned long win32Error, long ntstatus)
{
    QMessageBox box(parent);
    box.setWindowTitle(title);
    box.setIcon(ok ? QMessageBox::Information : QMessageBox::Warning);
    box.setText(ok ? QStringLiteral("操作完成。") : QStringLiteral("操作失败。"));

    QStringList lines;
    lines << message;
    if (!ok) {
        if (win32Error != 0)
            lines << QStringLiteral("GetLastError：%1（%2）").arg(win32Error).arg(win32ErrorText(win32Error));
        if (ntstatus != 0)
            lines << QStringLiteral("NTSTATUS：0x%1（%2）")
                         .arg(static_cast<unsigned long>(ntstatus), 8, 16, QLatin1Char('0'))
                         .arg(NativeApi::ntstatusText(ntstatus));
    }
    lines << QStringLiteral("审计日志：%1").arg(AuditLog::instance().filePath());
    box.setInformativeText(lines.join(QStringLiteral("\n")));
    box.addButton(QStringLiteral("关闭"), QMessageBox::AcceptRole);
    box.exec();
}

} // namespace DangerDialogs
} // namespace Sn
