#pragma once

#include <QWidget>

#include "Core/ActionPolicy.h"
#include "Core/Privilege.h"
#include "Core/Types.h"
#include "Core/WindowTarget.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QTreeView;

namespace Sn {

class ProcessSampler;
class ProcessTableModel;
class ProcessFilterProxy;
class ProcessGroupModel;
class TrendChart;

class ProcessPage : public QWidget
{
    Q_OBJECT

public:
    explicit ProcessPage(ProcessSampler* sampler, QWidget* parent = nullptr);

    void setReadOnly(bool readOnly);
    void setPrivilege(const PrivilegeStatus& status);
    void setPolicy(const ActionPolicy& policy);
    void applyInterval(int intervalMs);
    void setPausedUi(bool paused);
    bool isPaused() const;

    int processCount() const;
    quint32 selectedPid() const;

    // 应用瞄准镜确认后：只在进程表中选中 PID，不执行任何危险动作
    void applyCrosshairTarget(const WindowTarget& target);
    void selectPid(quint32 pid);
    // 供其它页面跳转：选中并打开该 PID 的进程详情
    void showProcessDetail(quint32 pid);

    // 仅供离屏冒烟：注入一次样本，验证分组树与曲线的绘制路径
    void previewSnapshot(const QVector<ProcessSample>& processes);

signals:
    void snapshotConsumed(const SystemSample& system, int processCount);
    void userMessage(const QString& message);
    void crosshairRequested();
    void inspectorRequested(quint32 pid);
    void traceRequested(quint32 pid);

private:
    void buildUi();
    void buildDangerMenu();
    void handleSnapshot(const QVector<Sn::ProcessSample>& processes, const Sn::SystemSample& system,
                        bool firstSample);
    void updateSelectionCharts(quint32 pid, bool firstSample);
    void refreshSelectedCharts();
    void killSelected(bool wholeTree);
    void showContextMenu(const QPoint& position);
    void updateStatusLine();
    void updateActionButtons();
    void restoreGroupState();
    const ProcessSample* selectedSample() const;

    void showDetails();
    void showMemoryEditor();
    void changeIntegrity();
    void deleteImage();
    void kernelTerminate();

    ProcessSampler* m_sampler = nullptr;
    ProcessTableModel* m_model = nullptr;
    ProcessFilterProxy* m_proxy = nullptr;
    ProcessGroupModel* m_groupModel = nullptr;

    QTreeView* m_table = nullptr;
    QLineEdit* m_search = nullptr;
    QPushButton* m_pauseButton = nullptr;
    QPushButton* m_killButton = nullptr;
    QPushButton* m_killTreeButton = nullptr;
    QPushButton* m_crosshairButton = nullptr;
    QPushButton* m_detailsButton = nullptr;
    QToolButton* m_dangerButton = nullptr;
    QAction* m_integrityAction = nullptr;
    QAction* m_removeImageAction = nullptr;
    QAction* m_kernelAction = nullptr;
    QComboBox* m_intervalBox = nullptr;
    QLabel* m_readOnlyChip = nullptr;
    QLabel* m_countLabel = nullptr;
    QLabel* m_selectionLabel = nullptr;

    TrendChart* m_systemCpuChart = nullptr;
    TrendChart* m_systemMemoryChart = nullptr;
    TrendChart* m_systemDiskChart = nullptr;
    TrendChart* m_processCpuChart = nullptr;
    TrendChart* m_processMemoryChart = nullptr;
    TrendChart* m_processDiskChart = nullptr;
    QComboBox* m_categoryBox = nullptr;

    // 选中进程磁盘速率的差分状态
    quint64 m_prevIoBytes = 0;
    quint32 m_ioPid = 0;
    qint64 m_ioStampMs = 0;

    // 整机磁盘速率（所有进程 IO 计数之和的差分）
    quint64 m_prevSystemIoBytes = 0;
    qint64 m_systemIoStampMs = 0;

    ActionPolicy m_policy;
    bool m_readOnly = false;
    bool m_paused = false;
    quint32 m_trackedPid = 0;
    int m_totalProcesses = 0;
};

} // namespace Sn
