#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <future>
#include <thread>

namespace Sn {

// 持续附加调试：DebugActiveProcess + 后台 WaitForDebugEvent 循环，
// 事件实时回传 UI，直到点「分离」或目标退出。
class DebugSession : public QObject
{
    Q_OBJECT

public:
    explicit DebugSession(QObject* parent = nullptr);
    ~DebugSession() override;

    bool attach(quint32 pid, QString* error);
    void detach();
    bool isAttached() const { return m_attached.load(); }
    quint32 targetPid() const { return m_pid; }

signals:
    void debugEventEmitted(const QString& type, quint32 pid, quint32 tid, const QString& detail,
                           bool isException);
    void sessionEnded(const QString& reason);

private:
    void eventLoop(std::promise<QString>* ready);

    std::thread m_thread;
    std::atomic<bool> m_stop { false };
    std::atomic<bool> m_attached { false };
    quint32 m_pid = 0;
};

// 线程寄存器（含 Dr0-Dr3 / Dr6 / Dr7，硬件断点用）
struct ThreadRegisters {
    bool valid = false;
    QString text;
};

ThreadRegisters readThreadRegisters(quint32 pid, quint32 tid, QString* error);

// 硬件断点：slot 0-3；size 1/2/4/8 字节；execute=false 表示数据断点（读写都触发）
bool setHardwareBreakpoint(quint32 pid, quint32 tid, int slot, quint64 address, int size, bool execute,
                           QString* error);
bool clearHardwareBreakpoints(quint32 pid, quint32 tid, QString* error);

} // namespace Sn
