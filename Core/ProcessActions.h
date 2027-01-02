#pragma once

#include <QString>
#include <QVector>

#include "Core/Types.h"

namespace Sn {

// 结束进程的结果分类。不要用“成功 / 失败”二分：
// 目标本来就已经退出、PID 被复用后我们取消、以及被保护锁定，都不算“失败”。
enum class TerminateStatus {
    Terminated = 0,   // 已终止（确认退出）
    AlreadyExited,    // 已退出（跳过）：目标在操作时已经不存在
    PidReused,        // PID 已复用（取消）：创建时间/映像名对不上，绝不误杀
    AccessDenied,     // 拒绝访问 / 保护锁定
    Blocked,          // 准入拒绝：自身 / 系统关键 / 准入策略
    Failed            // 真正失败：上面都不是
};

QString terminateStatusText(TerminateStatus status);
// 只有 Failed 计入真正失败
bool terminateStatusIsFailure(TerminateStatus status);

struct ActionResult {
    bool ok = false;
    TerminateStatus status = TerminateStatus::Failed;
    unsigned long errorCode = 0;
    long ntstatus = 0;
    quint32 exitCode = 0;
    qint64 createTimeQuad = 0;
    QString channel;              // 实际执行的通道：用户态 / 内核 Ring 0 / 用户态 → 内核 Ring 0
    QString message;
};

// 进程身份的唯一键：{pid, createTimeQuad, imageName, instanceId}
// instanceId 由 pid + 创建时间（100ns）拼成，界面刷新后用它判断“还是不是原来那个进程”。
struct ProcessIdentity {
    quint32 pid = 0;
    qint64 createTimeQuad = 0;   // 100ns since 1601；0 = 未知（拒绝访问时可能取不到）
    QString imageName;           // 短名，如 svchost.exe
    QString imagePath;           // 全路径，取不到为空

    bool isValid() const { return pid != 0; }
    QString instanceId() const;
    // 同一个进程：PID 相同，且创建时间（两边都已知时）必须一致；名字只做辅助判断
    bool sameProcess(const ProcessIdentity& other) const;
};

ProcessIdentity identityOf(const ProcessSample& sample);

// 立即查一次某个 PID 的身份（OpenProcess + GetProcessTimes + QueryFullProcessImageName）
ProcessIdentity queryProcessIdentity(quint32 pid);

// 立即重采样一棵进程树（Toolhelp 快照 + 逐节点读创建时间/路径），用于结束树前复核
QVector<ProcessSample> sampleProcessTreeNow(quint32 rootPid);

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
    qint64 expectedStartQuad = 0;  // 创建时间（100ns since 1601）；0 = 不校验
    qint64 expectedStartSec = 0;   // 兼容旧调用：界面里看到的启动时间（Unix 秒）；0 = 不校验
    QString expectedName;          // 界面里看到的进程名；空 = 不校验
    QString expectedPath;          // 界面里看到的映像路径；空 = 不校验
};

// 结束进程：先校验目标身份（PID 未被复用、映像不是自己），再 TerminateProcess，
// 最后等它真正退出才报成功。不做确认、不写日志，由调用方负责。
ActionResult terminateProcess(quint32 pid);
ActionResult terminateProcessChecked(const TerminateRequest& request);

// 按身份结束：一次打开句柄 → 校验创建时间/映像名/路径 → 用同一个 HANDLE 终止 → 等退出。
ActionResult terminateIdentity(const ProcessIdentity& identity, quint32 selfPid = 0);

// 用户态优先、失败即升级到 Ring 0 的结束进程：
// 1) 先尝试 terminateIdentity（必要时临时启用 SeDebugPrivilege，和任务管理器同一个前提）；
// 2) 只有“拒绝访问”才升级到内核通道——准入拒绝、PID 已复用、已退出都不升级，绝不误杀；
// 3) 内核通道同样先认人：界面里的创建时间/映像名对不上、或内核拿不到创建时间，就不动手。
// kernelAllowed=false（内核组件未加载/策略未开放）时只走用户态，并在消息里说明原因。
ActionResult terminateWithFallback(const ProcessIdentity& identity, quint32 selfPid, bool kernelAllowed);

// 进程树结束顺序：先子后父，根进程在最后。
QVector<quint32> buildKillOrder(const QVector<ProcessSample>& all, quint32 rootPid);

struct TerminateNodeResult {
    ProcessIdentity identity;
    ActionResult result;
};

// 结束一棵进程树：执行前重新采样整棵树、逐节点复核创建时间，
// 已死亡的节点直接标“已退出（跳过）”并从击杀顺序里剔除。
struct TerminateTreeReport {
    ProcessIdentity root;
    QVector<TerminateNodeResult> nodes;

    int count(TerminateStatus status) const;
    int terminated() const { return count(TerminateStatus::Terminated); }
    int alreadyExited() const { return count(TerminateStatus::AlreadyExited); }
    int pidReused() const { return count(TerminateStatus::PidReused); }
    int accessDenied() const { return count(TerminateStatus::AccessDenied); }
    int blocked() const { return count(TerminateStatus::Blocked); }
    int failed() const { return count(TerminateStatus::Failed); }
    QString summary() const;
};

TerminateTreeReport terminateTreeChecked(const ProcessIdentity& root, quint32 selfPid);

} // namespace Sn
