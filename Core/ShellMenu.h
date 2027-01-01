#pragma once

#include <QString>
#include <QVector>

namespace Sn {

struct ShellMenuEntry {
    QString scope;      // *、Directory、Directory\Background、Drive、Folder …
    QString name;       // ContextMenuHandlers 下的键名
    QString clsid;
    QString modulePath; // InprocServer32
    QString moduleName;
    QString description;
    bool blocked = false;
};

// 右键菜单处理器（HKCR\<scope>\shellex\ContextMenuHandlers\*）
QVector<ShellMenuEntry> queryShellMenuHandlers(QString* error = nullptr);

// 通过 Shell Extensions\Blocked 屏蔽 / 恢复（写 HKLM，需要管理员）
bool setShellMenuBlocked(const QString& clsid, bool blocked, QString* error = nullptr);

} // namespace Sn
