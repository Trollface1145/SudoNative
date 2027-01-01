#pragma once

#include <QHash>
#include <QMutex>
#include <QThread>
#include <QVector>
#include <QWaitCondition>

#include "Core/Types.h"

namespace Sn {

// 后台采样线程：进程表 + 整机 CPU/内存，默认 1s 一次。
// UI 线程只接收 snapshotReady，不做任何阻塞调用。
class ProcessSampler : public QThread
{
    Q_OBJECT

public:
    explicit ProcessSampler(QObject* parent = nullptr);
    ~ProcessSampler() override;

    void startSampling(int intervalMs = 1000);
    void stopSampling();
    void setInterval(int intervalMs);
    int interval() const;
    void setPaused(bool paused);
    bool isPaused() const;
    void requestRefresh();

signals:
    void snapshotReady(const QVector<Sn::ProcessSample>& processes,
                       const Sn::SystemSample& system,
                       bool firstSample);
    void samplingError(const QString& message);

protected:
    void run() override;

private:
    struct CpuState {
        quint64 ticks = 0;
        bool valid = false;
    };

    struct VersionInfoCache {
        QString description;
        QString company;
    };

    void collectOnce();

    mutable QMutex m_mutex;
    QWaitCondition m_wait;
    bool m_stop = false;
    bool m_paused = false;
    bool m_refreshRequested = false;
    int m_intervalMs = 1000;

    // 以下状态只在采样线程内访问
    QHash<quint32, CpuState> m_prevCpu;
    QHash<quint32, QString> m_cmdLineCache;
    QHash<quint32, QString> m_userCache;
    QHash<quint32, Sn::IntegrityLevel> m_integrityCache;
    QHash<quint32, QString> m_pathCache;
    QHash<QString, VersionInfoCache> m_versionCache;
    quint64 m_prevIdle = 0;
    quint64 m_prevKernel = 0;
    quint64 m_prevUserTicks = 0;
    quint64 m_prevStamp = 0;
    bool m_firstSample = true;
};

} // namespace Sn
