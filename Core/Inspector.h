#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace Sn {

// ============================================================ 应用检查器（Inspector）
// 只读：把窗口 / 进程的身份、签名、完整性、网络、子进程一次讲清楚。
// 这里不做任何危险动作；调用方拿到的 operable / operableReason 只用来决定
// “能不能在别处对它动手”，本模块自己一个字节都不写。

struct InspectorConnection {
    QString protocol;
    QString local;
    QString remote;
    QString state;
};

struct InspectorChild {
    quint32 pid = 0;
    QString name;
};

struct InspectorReport {
    bool ok = false;
    QString error;                 // ok=false 时的原因（拒绝访问 / 进程已退出…）

    // 窗口
    quintptr window = 0;
    QString windowTitle;
    QString className;

    // 进程
    quint32 pid = 0;
    quint32 ppid = 0;
    QString processName;
    QString processPath;
    QString commandLine;
    QString parentName;
    QString user;
    QString integrity;
    QString protection;            // 无保护 / PPL-完全（…）
    QString architecture;
    QString signature;             // 已签名（签名者）/ 未签名 / 校验失败 / 未校验

    quint32 threadCount = 0;
    quint32 handleCount = 0;
    bool handleCountKnown = false;
    quint64 workingSetBytes = 0;

    int moduleCount = 0;
    QStringList topModules;        // 只列前若干个，避免卡片过长

    QVector<InspectorConnection> connections;
    QVector<InspectorChild> children;

    bool operable = false;         // 是否允许在别处执行危险操作
    QString operableReason;        // 不可操作的原因（PPL / 系统关键 / 自身 …）
    QString riskNote;              // 安全软件、高完整性、系统关键等提示
};

// 只读检查一个窗口所属进程
InspectorReport inspectWindow(quintptr window);
// 只读检查一个进程
InspectorReport inspectProcess(quint32 pid);

} // namespace Sn
