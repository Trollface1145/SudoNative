#pragma once

#include <QDialog>
#include <QVector>

#include "Core/Types.h"

class QLabel;
class QComboBox;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace Sn {

class HexEditView;

// 进程内存查看 / 枚举 / 修改（纯用户态：VirtualQueryEx + ReadProcessMemory + WriteProcessMemory）。
// 十六进制视图支持原地改字节：改动先留在本地（黄色标出），点“保存并重载”才真正写进目标进程并回读校验。
class MemoryEditorDialog : public QDialog
{
    Q_OBJECT

public:
    MemoryEditorDialog(quint32 pid, const QString& processName, bool fullMode, QWidget* parent = nullptr);
    ~MemoryEditorDialog() override;

private:
    struct Region {
        quint64 base = 0;
        quint64 size = 0;
        quint32 protect = 0;
        quint32 state = 0;
        quint32 type = 0;
    };

    void buildUi();
    void openTarget();
    void enumerateRegions();
    void refreshModuleList();
    void jumpToModule();
    void searchMemory();
    void locateAddress(quint64 address);
    void refreshHexView();
    void jumpToOffset();
    void applyPendingEdits();
    void reloadFromTarget();
    void saveDump();
    void copyPage();
    void updatePendingState(int count);
    bool ensureReadable();
    bool ensureWritable();

    static QString protectionText(quint32 protect);
    static QString typeText(quint32 type);
    static QString stateText(quint32 state);

    quint32 m_pid = 0;
    QString m_processName;
    bool m_fullMode = false;

    void* m_handle = nullptr;                 // HANDLE，保持 void* 以免头文件拉进 windows.h
    QVector<Region> m_regions;
    int m_selectedRegion = -1;
    quint64 m_viewBase = 0;
    quint64 m_viewSize = 0;
    QByteArray m_buffer;

    QLabel* m_targetLabel = nullptr;
    QLabel* m_statusLabel = nullptr;
    QLabel* m_pendingLabel = nullptr;
    QTableWidget* m_regionTable = nullptr;
    HexEditView* m_hexView = nullptr;
    QPushButton* m_applyButton = nullptr;
    QPushButton* m_saveButton = nullptr;

    // 模块枚举 / 内存查找
    QComboBox* m_moduleBox = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QComboBox* m_searchType = nullptr;
    quint64 m_lastSearchHit = 0;
};

} // namespace Sn
