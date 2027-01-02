#pragma once

#include <QWidget>

#include "Core/ActionPolicy.h"
#include "Core/ProcessActions.h"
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
    // 主题色变更后重新给曲线着色（曲线颜色在创建时就定死了，不刷新会一直是老颜色）
    void applyAccentTheme();
    // 语言切换后重发表头
    void applyLanguage();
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
    // 仅供离屏冒烟：屏蔽在途的真实快照，保证注入的样本不被下一秒的真实数据覆盖
    void setLiveSnapshotsIgnored(bool ignored);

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
    void updateSelectionCharts(bool firstSample);
    void refreshSelectedCharts();
    // 选中变化：把“当前监控对象”换成这份样本的身份（pid + 创建时间 + 映像名）
    void beginTracking(const ProcessSample& sample);
    // 身份丢失（原进程退出 / PID 被复用）：清空选中与底部曲线，并给出明确提示
    void clearSelectionForIdentityLoss(const QString& message);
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
    // 选中实例唯一键：只存 PID 会在刷新后把监控静默切到复用该 PID 的别的进程上
    ProcessIdentity m_tracked;
    int m_missingTicks = 0;
    bool m_modelUpdating = false;   // 重新装填模型/重建分组树期间的选择清空不算“用户取消选中”
    bool m_ignoreLiveSnapshots = false;   // 离屏冒烟注入假样本时屏蔽真实快照
    QString m_identityWarning;   // 身份丢失提示（原进程退出 / PID 被复用），选中新目标后清除
    int m_totalProcesses = 0;
};

} // namespace Sn
