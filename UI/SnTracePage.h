#pragma once

#include <QWidget>

#include "Core/SnTrace.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QTableWidget;
class QTimer;

namespace Sn {

class TrendChart;

// SnTrace 行为时间线：录制（采样型）+ 离线回放。
// 录制、保存、回放都在这里；危险动作一个都没有，面板只提供数据。
class SnTracePage : public QWidget
{
    Q_OBJECT

public:
    explicit SnTracePage(QWidget* parent = nullptr);
    ~SnTracePage() override;

    void setTargetPid(quint32 pid);      // 从进程表 / 检查器带过来
    void startRecordingFor(quint32 pid); // 带目标直接开录
    bool isRecording() const;

signals:
    void userMessage(const QString& message);

private:
    void buildUi();
    void startRecording();
    void stopRecording();
    void saveRecording();
    void openDocument();
    void refreshLive();
    void refreshPlayback();
    void fillEventTable(const QVector<SnTraceEvent>& events, qint64 windowStartMs, qint64 windowEndMs);
    void fillCharts(const QVector<SnTraceSample>& samples, qint64 windowStartMs, qint64 windowEndMs);
    QVector<SnTraceEvent> filteredEvents(const QVector<SnTraceEvent>& events) const;

    QLineEdit* m_pidEdit = nullptr;
    QPushButton* m_startButton = nullptr;
    QPushButton* m_stopButton = nullptr;
    QPushButton* m_saveButton = nullptr;
    QPushButton* m_openButton = nullptr;
    QCheckBox* m_treeBox = nullptr;
    QSpinBox* m_intervalBox = nullptr;
    QComboBox* m_kindBox = nullptr;
    QLabel* m_statusLabel = nullptr;
    QTableWidget* m_eventTable = nullptr;
    QSlider* m_zoomSlider = nullptr;
    QSlider* m_offsetSlider = nullptr;
    QLabel* m_windowLabel = nullptr;
    TrendChart* m_cpuChart = nullptr;
    TrendChart* m_memoryChart = nullptr;
    TrendChart* m_handleChart = nullptr;
    QTimer* m_uiTimer = nullptr;

    SnTraceRecorder m_recorder;
    SnTraceDocument m_document;      // 回放数据（录制时为空）
    bool m_playingBack = false;
    QString m_currentPath;
};

} // namespace Sn
