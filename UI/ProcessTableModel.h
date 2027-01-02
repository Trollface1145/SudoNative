#pragma once

#include <QAbstractTableModel>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QVector>

#include "Core/SignatureCheck.h"
#include "Core/Types.h"

namespace Sn {

// 进程表模型：QAbstractTableModel + 增量更新（不 reset，保留选中 PID 与滚动位置）
class ProcessTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column {
        PidColumn = 0,
        PpidColumn,
        ParentColumn,
        NameColumn,
        CategoryColumn,
        PathColumn,
        CommandLineColumn,
        ArchitectureColumn,
        SessionColumn,
        IntegrityColumn,
        ProtectionColumn,
        UserColumn,
        StartTimeColumn,
        ThreadsColumn,
        HandlesColumn,
        GdiColumn,
        UserObjectsColumn,
        WorkingSetColumn,
        PeakWorkingSetColumn,
        PrivateBytesColumn,
        VirtualSizeColumn,
        PageFaultsColumn,
        CpuColumn,
        PriorityColumn,
        DescriptionColumn,
        CompanyColumn,
        SignatureColumn,
        ColumnCount
    };

    static constexpr int SortValueRole = Qt::UserRole + 1;
    static constexpr int PidRole = Qt::UserRole + 2;

    explicit ProcessTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    void setSamples(const QVector<ProcessSample>& samples);
    void clearSamples();

    // 语言切换后重发一次表头（表头文案过词典）
    void refreshHeaders();

    const ProcessSample* sampleAt(int row) const;
    const ProcessSample* sampleForPid(quint32 pid) const;
    int rowForPid(quint32 pid) const;
    QVector<ProcessSample> samples() const { return m_rows; }

    // 后台验签完成后回填（SignatureTask 通过队列调用，永远落在 UI 线程）
    void applySignatureResult(const QString& path, const SignatureResult& result);

private:
    static bool sameRow(const ProcessSample& a, const ProcessSample& b);
    SignatureResult signatureFor(const ProcessSample& sample) const;

    QVector<ProcessSample> m_rows;
    QHash<quint32, int> m_rowByPid;
    // 数字签名按文件路径缓存：同一镜像每次采样不重复走 WinVerifyTrust
    mutable QHash<QString, SignatureResult> m_signatureCache;
    // 正在后台验签的路径：同一个文件不重复排队
    mutable QSet<QString> m_signaturePending;
};

} // namespace Sn
