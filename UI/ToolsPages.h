#pragma once

#include <QVector>
#include <QWidget>

#include "Core/WindowManager.h"

class QComboBox;
class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QTimer;
class QTreeWidget;

namespace Sn {

// 窗口管理：枚举顶层窗口 + 窗口缩略图（真截图）+ 类信息 + 窗口属性 + 事件监听
class WindowManagerPage : public QWidget
{
    Q_OBJECT

public:
    explicit WindowManagerPage(QWidget* parent = nullptr);

private:
    void buildUi();
    void refreshWindows();
    void refreshDetails();
    void buildThumbnails();
    void captureNextThumbnail();
    void setThumbnailBarVisible(bool visible);
    void handleAction(WindowAction action);
    quintptr selectedHandle() const;
    void appendEvent(const QString& kind, quint32 pid, const QString& title);

    QTableWidget* m_table = nullptr;
    QTableWidget* m_props = nullptr;
    QListWidget* m_thumbs = nullptr;
    QWidget* m_thumbBar = nullptr;
    QPushButton* m_thumbToggle = nullptr;
    QPlainTextEdit* m_classInfo = nullptr;
    QListWidget* m_eventList = nullptr;
    QLabel* m_summary = nullptr;
    QPushButton* m_listenButton = nullptr;
    QTimer* m_thumbTimer = nullptr;
    QVector<quintptr> m_thumbHandles;
    int m_thumbCursor = 0;
    WindowEventListener* m_listener = nullptr;
};

// 右键菜单管理：读取 ContextMenuHandlers，按 CLSID 屏蔽 / 恢复
class ShellMenuPage : public QWidget
{
    Q_OBJECT

public:
    explicit ShellMenuPage(QWidget* parent = nullptr);

private:
    void buildUi();
    void refreshHandlers();
    void setSelectedBlocked(bool blocked);

    QTableWidget* m_table = nullptr;
    QLabel* m_summary = nullptr;
};

// 注册表管理：键浏览 + 值修改 / 新建 / 删除 + 搜索 + 导出 .reg
class RegistryPage : public QWidget
{
    Q_OBJECT

public:
    explicit RegistryPage(QWidget* parent = nullptr);

private:
    void buildUi();
    void reload();
    void enterKey(const QString& name);
    void goUp();
    void search();
    void exportKey();
    void editValue(int row, int column);
    void newValue();
    void deleteValue();
    void newSubKey();
    void deleteSubKey();
    QString currentHive() const;
    QString currentPath() const;
    QString selectedValueName() const;
    quint32 selectedValueType() const;

    QComboBox* m_hive = nullptr;
    QLineEdit* m_path = nullptr;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_tree = nullptr;
    QTableWidget* m_values = nullptr;
    QLabel* m_summary = nullptr;
};

// 文件提权：对任意文件 / 文件夹取所有权、补 ACL、删拒绝项，并以指定身份启动程序
class FilePrivilegePage : public QWidget
{
    Q_OBJECT

public:
    explicit FilePrivilegePage(QWidget* parent = nullptr);

private:
    void buildUi();
    void browseTarget();
    void browseProgram();
    void refreshAccess();
    void runTakeOwnership();
    void runGrantControl();
    void runRemoveDeny();
    void launchProgram();

    // 提权操作统一走后台线程：递归遍历上万文件时界面不能卡死
    void runPrivilegeTask(int kind, const QString& path, bool recursive);
    void setBusy(bool busy, const QString& text);

    QLineEdit* m_target = nullptr;
    QPlainTextEdit* m_access = nullptr;
    QLabel* m_result = nullptr;
    QCheckBox* m_recursive = nullptr;
    QLabel* m_recursiveHint = nullptr;
    QVector<QPushButton*> m_dangerButtons;
    bool m_busy = false;

    QLineEdit* m_program = nullptr;
    QLineEdit* m_arguments = nullptr;
    QComboBox* m_mode = nullptr;
    QLineEdit* m_user = nullptr;
    QLineEdit* m_domain = nullptr;
    QLineEdit* m_password = nullptr;
    QWidget* m_accountRow = nullptr;
    QLabel* m_launchResult = nullptr;
};

} // namespace Sn
