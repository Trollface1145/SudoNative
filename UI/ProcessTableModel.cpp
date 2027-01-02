#include "UI/ProcessTableModel.h"

#include <QColor>
#include <QMetaObject>
#include <QPointer>
#include <QRunnable>
#include <QSet>
#include <QThreadPool>
#include <algorithm>

#include <windows.h>

#include "Core/Language.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

// 后台验签任务：WinVerifyTrust 要走一次文件与证书链，几十毫秒到几百毫秒都有，
// 放在绘制路径上会让表第一次出现和滚动时一顿一顿。
class SignatureTask : public QRunnable
{
public:
    SignatureTask(ProcessTableModel* model, const QString& path)
        : m_model(model)
        , m_path(path)
    {
        setAutoDelete(true);
    }

    void run() override
    {
        const SignatureResult result = verifyFileSignature(m_path);
        QPointer<ProcessTableModel> guard(m_model);
        if (!guard)
            return;
        ProcessTableModel* model = guard.data();
        QMetaObject::invokeMethod(
            model,
            [model, path = m_path, result]() { model->applySignatureResult(path, result); },
            Qt::QueuedConnection);
    }

private:
    ProcessTableModel* m_model = nullptr;
    QString m_path;
};

} // namespace

SignatureResult ProcessTableModel::signatureFor(const ProcessSample& sample) const
{
    if (sample.path.isEmpty() || sample.pathDenied) {
        SignatureResult denied;
        denied.detail = QStringLiteral("路径不可读，无法校验签名");
        return denied;
    }

    const auto cached = m_signatureCache.constFind(sample.path);
    if (cached != m_signatureCache.constEnd())
        return cached.value();

    // 未命中也不同步验签：排进后台队列，先显示占位结论，拿到结果再刷新对应行
    if (!m_signaturePending.contains(sample.path) && m_signatureCache.size() < 4096) {
        m_signaturePending.insert(sample.path);
        QThreadPool::globalInstance()->start(new SignatureTask(const_cast<ProcessTableModel*>(this), sample.path));
    }
    SignatureResult pending;
    pending.detail = QStringLiteral("校验中…");
    return pending;
}

void ProcessTableModel::applySignatureResult(const QString& path, const SignatureResult& result)
{
    m_signaturePending.remove(path);
    if (m_signatureCache.size() < 4096)
        m_signatureCache.insert(path, result);

    // 只刷新路径吻合的那几行，不整表重绘
    bool any = false;
    int first = -1;
    int last = -1;
    for (int row = 0; row < m_rows.size(); ++row) {
        if (m_rows.at(row).path != path)
            continue;
        if (first < 0)
            first = row;
        last = row;
        any = true;
    }
    if (any)
        emit dataChanged(index(first, SignatureColumn), index(last, SignatureColumn));
}

namespace {

QString deniedOrDash(bool denied)
{
    return denied ? QStringLiteral("拒绝访问") : QStringLiteral("—");
}

QString pathText(const ProcessSample& sample)
{
    if (sample.pathDenied || sample.path.isEmpty())
        return deniedOrDash(sample.pathDenied);
    return sample.path;
}

QString commandLineText(const ProcessSample& sample)
{
    if (!sample.commandLine.isEmpty())
        return sample.commandLine;
    return deniedOrDash(sample.commandLineDenied);
}

QString architectureText(const ProcessSample& sample)
{
    if (!sample.architecture.isEmpty())
        return sample.architecture;
    return deniedOrDash(sample.accessDenied);
}

QString integrityText(const ProcessSample& sample)
{
    if (sample.integrity != IntegrityLevel::Unknown)
        return integrityLevelText(sample.integrity);
    return deniedOrDash(sample.accessDenied);
}

QString userText(const ProcessSample& sample)
{
    if (!sample.userName.isEmpty())
        return sample.userName;
    return deniedOrDash(sample.accessDenied);
}

QString startTimeText(const ProcessSample& sample)
{
    if (sample.startTimeSec > 0)
        return formatDateTime(sample.startTimeSec);
    return deniedOrDash(sample.accessDenied);
}

QString handlesText(const ProcessSample& sample)
{
    if (sample.handleCountKnown)
        return QString::number(sample.handleCount);
    return deniedOrDash(sample.accessDenied);
}

QString workingSetText(const ProcessSample& sample)
{
    if (sample.memoryKnown)
        return formatBytes(sample.workingSetBytes);
    return deniedOrDash(!sample.memoryKnown);
}

QString privateBytesText(const ProcessSample& sample)
{
    if (sample.memoryKnown)
        return formatBytes(sample.privateBytes);
    return deniedOrDash(!sample.memoryKnown);
}

QString cpuText(const ProcessSample& sample)
{
    if (sample.cpuKnown)
        return QStringLiteral("%1%").arg(sample.cpuPercent, 0, 'f', 1);
    if (sample.accessDenied)
        return QStringLiteral("拒绝访问");
    return QStringLiteral("—");
}

QString sessionText(const ProcessSample& sample)
{
    if (sample.sessionKnown)
        return QString::number(sample.sessionId);
    return QStringLiteral("—");
}

QString protectionText(const ProcessSample& sample)
{
    if (sample.isProtected)
        return QStringLiteral("PPL");
    return QStringLiteral("—");
}

QString gdiText(const ProcessSample& sample)
{
    if (sample.guiResourcesKnown)
        return QString::number(sample.gdiObjects);
    return deniedOrDash(!sample.guiResourcesKnown && sample.accessDenied);
}

QString userObjectsText(const ProcessSample& sample)
{
    if (sample.guiResourcesKnown)
        return QString::number(sample.userObjects);
    return deniedOrDash(!sample.guiResourcesKnown && sample.accessDenied);
}

QString peakWorkingSetText(const ProcessSample& sample)
{
    if (sample.peakWorkingSetBytes > 0)
        return formatBytes(sample.peakWorkingSetBytes);
    return deniedOrDash(!sample.memoryKnown);
}

QString virtualSizeText(const ProcessSample& sample)
{
    if (sample.vmKnown)
        return formatBytes(sample.virtualSizeBytes);
    return deniedOrDash(!sample.memoryKnown);
}

QString pageFaultsText(const ProcessSample& sample)
{
    if (sample.memoryKnown)
        return QString::number(sample.pageFaultCount);
    return deniedOrDash(!sample.memoryKnown);
}

QString categoryText(const ProcessSample& sample)
{
    return processCategoryText(classifyProcess(sample));
}

// 数字签名列：有效时直接显示签名者，其余显示结论
QString signatureText(const SignatureResult& result)
{
    if (!result.checked)
        return result.detail.isEmpty() ? QStringLiteral("—") : result.detail;
    if (!result.hasSignature)
        return QStringLiteral("无签名");
    if (result.valid)
        return result.signer.isEmpty() ? QStringLiteral("有效") : result.signer;
    return result.signer.isEmpty() ? QStringLiteral("不受信任")
                                   : QStringLiteral("不受信任 · %1").arg(result.signer);
}

int signatureRank(const SignatureResult& result)
{
    if (!result.checked)
        return -1;
    if (!result.hasSignature)
        return 0;
    return result.valid ? 2 : 1;
}

} // namespace

ProcessTableModel::ProcessTableModel(QObject* parent)
    : QAbstractTableModel(parent)
{
}

int ProcessTableModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

int ProcessTableModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

bool ProcessTableModel::sameRow(const ProcessSample& a, const ProcessSample& b)
{
    return a.pid == b.pid && a.ppid == b.ppid && a.name == b.name && a.path == b.path
           && a.pathDenied == b.pathDenied && a.commandLine == b.commandLine
           && a.commandLineDenied == b.commandLineDenied && a.architecture == b.architecture
           && a.userName == b.userName && a.integrity == b.integrity
           && a.startTimeSec == b.startTimeSec && a.threadCount == b.threadCount
           && a.handleCount == b.handleCount && a.handleCountKnown == b.handleCountKnown
           && a.workingSetBytes == b.workingSetBytes && a.privateBytes == b.privateBytes
           && a.memoryKnown == b.memoryKnown
           && qFuzzyCompare(a.cpuPercent + 1.0, b.cpuPercent + 1.0) && a.cpuKnown == b.cpuKnown
           && a.accessDenied == b.accessDenied && a.isProtected == b.isProtected
           && a.sessionKnown == b.sessionKnown && a.sessionId == b.sessionId
           && a.priorityText == b.priorityText && a.gdiObjects == b.gdiObjects
           && a.userObjects == b.userObjects && a.guiResourcesKnown == b.guiResourcesKnown
           && a.virtualSizeBytes == b.virtualSizeBytes && a.vmKnown == b.vmKnown
           && a.peakWorkingSetBytes == b.peakWorkingSetBytes && a.pageFaultCount == b.pageFaultCount
           && a.description == b.description && a.company == b.company && a.parentName == b.parentName
           && a.ioReadBytes == b.ioReadBytes && a.ioWriteBytes == b.ioWriteBytes && a.ioKnown == b.ioKnown
           && a.hasVisibleWindow == b.hasVisibleWindow && a.isForeground == b.isForeground
           && a.suspended == b.suspended && a.threadStateKnown == b.threadStateKnown;
}

void ProcessTableModel::setSamples(const QVector<ProcessSample>& samples)
{
    QVector<ProcessSample> incoming = samples;
    std::sort(incoming.begin(), incoming.end(), [](const ProcessSample& a, const ProcessSample& b) {
        return a.pid < b.pid;
    });

    // 1. 移除已消失的进程（从后往前，保持索引有效）
    QSet<quint32> incomingPids;
    for (const ProcessSample& sample : incoming)
        incomingPids.insert(sample.pid);

    for (int row = m_rows.size() - 1; row >= 0; --row) {
        const quint32 pid = m_rows.at(row).pid;
        if (!incomingPids.contains(pid)) {
            beginRemoveRows(QModelIndex(), row, row);
            m_rows.removeAt(row);
            m_rowByPid.remove(pid);
            endRemoveRows();
        }
    }

    // 2. 插入新出现的进程
    for (const ProcessSample& sample : incoming) {
        if (m_rowByPid.contains(sample.pid))
            continue;
        int position = 0;
        while (position < m_rows.size() && m_rows.at(position).pid < sample.pid)
            ++position;
        beginInsertRows(QModelIndex(), position, position);
        m_rows.insert(position, sample);
        for (int i = position; i < m_rows.size(); ++i)
            m_rowByPid.insert(m_rows.at(i).pid, i);
        endInsertRows();
    }

    // 3. 原地更新字段，仅对变化的行发 dataChanged
    if (m_rows.size() != incoming.size()) {
        beginResetModel();
        m_rows = incoming;
        m_rowByPid.clear();
        for (int i = 0; i < m_rows.size(); ++i)
            m_rowByPid.insert(m_rows.at(i).pid, i);
        endResetModel();
        return;
    }

    int changedStart = -1;
    int changedEnd = -1;
    for (int row = 0; row < m_rows.size(); ++row) {
        if (sameRow(m_rows.at(row), incoming.at(row))) {
            if (changedStart >= 0) {
                emit dataChanged(index(changedStart, 0), index(changedEnd, ColumnCount - 1));
                changedStart = -1;
            }
            continue;
        }
        m_rows[row] = incoming.at(row);
        if (changedStart < 0)
            changedStart = row;
        changedEnd = row;
    }
    if (changedStart >= 0)
        emit dataChanged(index(changedStart, 0), index(changedEnd, ColumnCount - 1));
}

void ProcessTableModel::clearSamples()
{
    if (m_rows.isEmpty())
        return;
    beginResetModel();
    m_rows.clear();
    m_rowByPid.clear();
    endResetModel();
}

const ProcessSample* ProcessTableModel::sampleAt(int row) const
{
    if (row < 0 || row >= m_rows.size())
        return nullptr;
    return &m_rows.at(row);
}

const ProcessSample* ProcessTableModel::sampleForPid(quint32 pid) const
{
    const auto it = m_rowByPid.constFind(pid);
    if (it == m_rowByPid.constEnd())
        return nullptr;
    return &m_rows.at(it.value());
}

int ProcessTableModel::rowForPid(quint32 pid) const
{
    return m_rowByPid.value(pid, -1);
}

QVariant ProcessTableModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return QVariant();

    const ProcessSample& sample = m_rows.at(index.row());

    if (role == PidRole)
        return sample.pid;

    if (role == Qt::TextAlignmentRole) {
        switch (index.column()) {
        case PidColumn:
        case PpidColumn:
        case SessionColumn:
        case ThreadsColumn:
        case HandlesColumn:
        case GdiColumn:
        case UserObjectsColumn:
        case PageFaultsColumn:
        case IntegrityColumn:
        case CpuColumn:
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        case WorkingSetColumn:
        case PeakWorkingSetColumn:
        case PrivateBytesColumn:
        case VirtualSizeColumn:
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        default:
            return QVariant(Qt::AlignLeft | Qt::AlignVCenter);
        }
    }

    if (role == Qt::ForegroundRole) {
        if (index.column() == CpuColumn && sample.cpuKnown && sample.cpuPercent >= 30.0)
            return QVariant(Theme::warning());
        if (index.column() == PathColumn && sample.pathDenied)
            return QVariant(Theme::textSecondary());
        if (index.column() == SignatureColumn) {
            const SignatureResult signature = signatureFor(sample);
            if (signature.checked && signature.hasSignature && !signature.valid)
                return QVariant(Theme::warning());
            if (signature.checked && !signature.hasSignature)
                return QVariant(Theme::textSecondary());
        }
        if (index.column() == CategoryColumn && classifyProcess(sample) == ProcessCategory::Suspended)
            return QVariant(Theme::warning());
    }

    if (role == Qt::FontRole && index.column() == NameColumn) {
        return QVariant();
    }

    if (role == SortValueRole) {
        switch (index.column()) {
        case PidColumn:          return sample.pid;
        case PpidColumn:         return sample.ppid;
        case ParentColumn:       return sample.parentName.toLower();
        case NameColumn:         return sample.name.toLower();
        case PathColumn:         return pathText(sample).toLower();
        case CommandLineColumn:  return commandLineText(sample).toLower();
        case ArchitectureColumn: return architectureText(sample);
        case SessionColumn:      return sample.sessionKnown ? static_cast<int>(sample.sessionId) : -1;
        case IntegrityColumn:    return static_cast<int>(sample.integrity);
        case ProtectionColumn:   return sample.isProtected ? 1 : 0;
        case UserColumn:         return userText(sample).toLower();
        case StartTimeColumn:    return sample.startTimeSec;
        case ThreadsColumn:      return sample.threadCount;
        case HandlesColumn:      return sample.handleCountKnown ? static_cast<qlonglong>(sample.handleCount) : -1;
        case GdiColumn:          return sample.guiResourcesKnown ? static_cast<qlonglong>(sample.gdiObjects) : -1;
        case UserObjectsColumn:  return sample.guiResourcesKnown ? static_cast<qlonglong>(sample.userObjects) : -1;
        case WorkingSetColumn:   return sample.memoryKnown ? static_cast<qlonglong>(sample.workingSetBytes) : -1;
        case PeakWorkingSetColumn: return sample.peakWorkingSetBytes > 0 ? static_cast<qlonglong>(sample.peakWorkingSetBytes) : -1;
        case PrivateBytesColumn: return sample.memoryKnown ? static_cast<qlonglong>(sample.privateBytes) : -1;
        case VirtualSizeColumn:  return sample.vmKnown ? static_cast<qlonglong>(sample.virtualSizeBytes) : -1;
        case PageFaultsColumn:   return sample.memoryKnown ? static_cast<qlonglong>(sample.pageFaultCount) : -1;
        case CpuColumn:          return sample.cpuPercent;
        case PriorityColumn:     return sample.priorityText;
        case DescriptionColumn:  return sample.description.toLower();
        case CompanyColumn:      return sample.company.toLower();
        case CategoryColumn:      return static_cast<int>(classifyProcess(sample));
        case SignatureColumn:     return signatureRank(signatureFor(sample));
        default:                 return QVariant();
        }
    }

    if (role != Qt::DisplayRole && role != Qt::ToolTipRole)
        return QVariant();

    if (role == Qt::ToolTipRole) {
        if (index.column() == SignatureColumn) {
            const SignatureResult signature = signatureFor(sample);
            QStringList lines;
            lines << QStringLiteral("结论：%1").arg(signature.detail);
            if (!signature.signer.isEmpty())
                lines << QStringLiteral("签名者：%1").arg(signature.signer);
            lines << QStringLiteral("文件：%1").arg(pathText(sample));
            return lines.join(QLatin1Char('\n'));
        }
        if (index.column() == CategoryColumn)
            return processCategoryText(classifyProcess(sample));
        if (index.column() == PathColumn || index.column() == CommandLineColumn
            || index.column() == DescriptionColumn || index.column() == CompanyColumn)
            return data(index, Qt::DisplayRole);
        return QVariant();
    }

    switch (index.column()) {
    case PidColumn:          return sample.pid;
    case PpidColumn:         return sample.ppid;
    case ParentColumn:       return sample.parentName.isEmpty() ? QStringLiteral("—") : sample.parentName;
    case NameColumn:         return sample.name;
    case PathColumn:         return pathText(sample);
    case CommandLineColumn:  return commandLineText(sample);
    case ArchitectureColumn: return architectureText(sample);
    case SessionColumn:      return sessionText(sample);
    case IntegrityColumn:    return integrityText(sample);
    case ProtectionColumn:   return protectionText(sample);
    case UserColumn:         return userText(sample);
    case StartTimeColumn:    return startTimeText(sample);
    case ThreadsColumn:      return sample.threadCount;
    case HandlesColumn:      return handlesText(sample);
    case GdiColumn:          return gdiText(sample);
    case UserObjectsColumn:  return userObjectsText(sample);
    case WorkingSetColumn:   return workingSetText(sample);
    case PeakWorkingSetColumn: return peakWorkingSetText(sample);
    case PrivateBytesColumn: return privateBytesText(sample);
    case VirtualSizeColumn:  return virtualSizeText(sample);
    case PageFaultsColumn:   return pageFaultsText(sample);
    case CpuColumn:          return cpuText(sample);
    case PriorityColumn:     return sample.priorityText.isEmpty() ? QStringLiteral("—") : sample.priorityText;
    case DescriptionColumn:  return sample.description.isEmpty() ? QStringLiteral("—") : sample.description;
    case CompanyColumn:      return sample.company.isEmpty() ? QStringLiteral("—") : sample.company;
    case CategoryColumn:     return categoryText(sample);
    case SignatureColumn:    return signatureText(signatureFor(sample));
    default:                 return QVariant();
    }
}

QVariant ProcessTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return QAbstractTableModel::headerData(section, orientation, role);

    // 表头文案过词典：切到 English 后表头跟着变
    switch (section) {
    case PidColumn:          return QStringLiteral("PID");
    case PpidColumn:         return QStringLiteral("PPID");
    case ParentColumn:       return Language::t(QStringLiteral("父进程"));
    case NameColumn:         return Language::t(QStringLiteral("进程名"));
    case PathColumn:         return Language::t(QStringLiteral("路径"));
    case CommandLineColumn:  return Language::t(QStringLiteral("命令行"));
    case ArchitectureColumn: return Language::t(QStringLiteral("架构"));
    case SessionColumn:      return Language::t(QStringLiteral("会话"));
    case IntegrityColumn:    return Language::t(QStringLiteral("完整性"));
    case ProtectionColumn:   return Language::t(QStringLiteral("保护"));
    case UserColumn:         return Language::t(QStringLiteral("用户名"));
    case StartTimeColumn:    return Language::t(QStringLiteral("启动时间"));
    case ThreadsColumn:      return Language::t(QStringLiteral("线程"));
    case HandlesColumn:      return Language::t(QStringLiteral("句柄"));
    case GdiColumn:          return QStringLiteral("GDI");
    case UserObjectsColumn:  return QStringLiteral("USER");
    case WorkingSetColumn:   return Language::t(QStringLiteral("工作集"));
    case PeakWorkingSetColumn: return Language::t(QStringLiteral("峰值工作集"));
    case PrivateBytesColumn: return Language::t(QStringLiteral("私有字节"));
    case VirtualSizeColumn:  return Language::t(QStringLiteral("虚拟大小"));
    case PageFaultsColumn:   return Language::t(QStringLiteral("页错误"));
    case CpuColumn:          return QStringLiteral("CPU");
    case PriorityColumn:     return Language::t(QStringLiteral("优先级"));
    case DescriptionColumn:  return Language::t(QStringLiteral("文件说明"));
    case CompanyColumn:      return Language::t(QStringLiteral("公司"));
    case CategoryColumn:     return Language::t(QStringLiteral("分类"));
    case SignatureColumn:    return Language::t(QStringLiteral("数字签名"));
    default:                 return QVariant();
    }
}

void ProcessTableModel::refreshHeaders()
{
    emit headerDataChanged(Qt::Horizontal, 0, ColumnCount - 1);
}

} // namespace Sn
