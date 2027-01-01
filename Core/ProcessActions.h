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

// 结束进程的真实结果：ok=true 表示“确认已退出”，不是“已发出请求”。
struct TerminateRequest {
    quint32 pid = 0;
    qint64 expectedStartSec = 0;   // 界面里看到的启动时间（Unix 秒）；0 = 不校验
    QString expectedName;          // 界面里看到的进程名；空 = 不校验
};

// 结束进程：先校验目标身份（PID 未被复用、映像不是自己），再 TerminateProcess，
// 最后等它真正退出才报成功。不做确认、不写日志，由调用方负责。
ActionResult terminateProcess(quint32 pid);
ActionResult terminateProcessChecked(const TerminateRequest& request);

// 进程树结束顺序：先子后父，根进程在最后。
QVector<quint32> buildKillOrder(const QVector<ProcessSample>& all, quint32 rootPid);

} // namespace Sn
