#pragma once

#include <QString>
#include <QVector>

#include <atomic>
#include <memory>
#include <mutex>

namespace Sn {

// ============================================================ SnTrace 行为时间线
// 采样型时间线：固定间隔对目标进程树做一次只读快照，把“出现 / 消失 / 变化”变成事件。
// 它不是 ETW 内核事件流 —— 事件来源一律标成「采样」，不冒充事件级时间戳。
// 能力边界写在文档里：拿不到的事件类型（异常、调试事件）不伪造。

constexpr int kSnTraceVersion = 1;

enum class SnTraceKind {
    SessionStart = 0,
    SessionStop,
    ProcessStart,
    ProcessExit,
    ThreadChange,
    ModuleLoad,
    ModuleUnload,
    ConnectionAdd,
    ConnectionRemove,
    Mark
};

QString snTraceKindText(SnTraceKind kind);
QString snTraceKindKey(SnTraceKind kind);       // 存盘用的稳定键（英文）

struct SnTraceEvent {
    qint64 ms = 0;              // 相对录制开始的毫秒
    quint32 pid = 0;
    quint32 tid = 0;            // 采样型没有 TID，留 0
    SnTraceKind kind = SnTraceKind::Mark;
    QString object;             // 模块名 / 端点 / 进程名
    QString detail;             // 附带说明（采样型写“采样间隔内的变化”）
    long result = 0;            // 结果码（采样型为 0）
    int costMs = 0;             // 耗时（采样型为采样本身耗时）
    QString source;             // 采样 / 调试事件
};

struct SnTraceSample {
    qint64 ms = 0;
    double cpuPercent = 0.0;
    quint64 workingSetBytes = 0;
    quint32 handleCount = 0;
    quint32 threadCount = 0;
};

struct SnTraceOptions {
    quint32 rootPid = 0;
    bool includeTree = true;    // 连子进程一起录
    int intervalMs = 500;       // 采样间隔（最小 100）
    int ringCapacity = 4000;    // 事件环形缓冲容量
};

struct SnTraceDocument {
    bool ok = false;
    QString error;
    int version = kSnTraceVersion;
    QString startedAtIso;
    QString machine;
    SnTraceOptions options;
    QVector<SnTraceEvent> events;
    QVector<SnTraceSample> samples;
    qint64 durationMs = 0;
};

// 录制器：后台线程采样，主线程随时取快照；stop() 之后可以再次 start()。
class SnTraceRecorder
{
public:
    SnTraceRecorder();
    ~SnTraceRecorder();

    bool start(const SnTraceOptions& options, QString* error);
    void stop();
    bool isRunning() const;
    SnTraceOptions options() const;
    qint64 elapsedMs() const;

    QVector<SnTraceEvent> events() const;
    QVector<SnTraceSample> samples() const;
    bool save(const QString& path, QString* error) const;

private:
    void run();

    struct State;
    std::unique_ptr<State> m_state;
};

// 离线打开 .sntrace（JSONL，首行 meta）：只回放数据，不碰目标进程
SnTraceDocument loadSnTrace(const QString& path, QString* error);

} // namespace Sn
