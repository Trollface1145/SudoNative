#pragma once

#include <QString>
#include <QVector>

#include "Core/Types.h"

namespace Sn {

struct ActionResult {
    bool ok = false;
    unsigned long errorCode = 0;
    QString message;
};

// 结束操作的准入判断：返回空字符串表示允许，否则为拒绝原因。
QString protectionReason(const ProcessSample& sample, quint32 selfPid);

// 删除主程序文件的准入判断：返回空字符串表示允许，否则为拒绝原因。
// 与结束操作不同，自身进程的映像在“内核组件已加载（Ring 0 可用）”时放行——
// 运行中的映像用户态删不掉，只有内核句柄或“重启后删除”才可能真正生效。
QString imageDeleteProtectionReason(const ProcessSample& sample, quint32 selfPid, bool kernelAvailable);

// 系统关键进程判断（IsProcessCritical，Win8.1+）
bool isProcessCritical(quint32 pid);

// 仅调用 TerminateProcess（不做确认、不写日志，由调用方负责）。
ActionResult terminateProcess(quint32 pid);

// 进程树结束顺序：先子后父，根进程在最后。
QVector<quint32> buildKillOrder(const QVector<ProcessSample>& all, quint32 rootPid);

} // namespace Sn
