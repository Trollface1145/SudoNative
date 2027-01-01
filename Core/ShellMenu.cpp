#include "Core/ShellMenu.h"

#include <QFileInfo>
#include <QSet>

#include <windows.h>

#include "Core/Types.h"

namespace Sn {

namespace {

QString readDefaultString(HKEY root, const std::wstring& path)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return QString();
    wchar_t buffer[1024] = {};
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    QString result;
    if (RegQueryValueExW(key, nullptr, nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size) == ERROR_SUCCESS
        && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        result = QString::fromWCharArray(buffer);
    }
    RegCloseKey(key);
    return result;
}

QStringList listSubKeyNames(HKEY root, const std::wstring& path)
{
    QStringList names;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return names;
    DWORD index = 0;
    while (true) {
        wchar_t name[512] = {};
        DWORD length = 512;
        const LSTATUS status = RegEnumKeyExW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status == ERROR_SUCCESS)
            names << QString::fromWCharArray(name, static_cast<int>(length));
        ++index;
    }
    RegCloseKey(key);
    return names;
}

QSet<QString> blockedShellExtensions()
{
    QSet<QString> blocked;
    HKEY key = nullptr;
    const std::wstring path = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Blocked";
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return blocked;
    DWORD index = 0;
    while (true) {
        wchar_t name[256] = {};
        DWORD length = 256;
        const LSTATUS status = RegEnumValueW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status == ERROR_SUCCESS)
            blocked.insert(QString::fromWCharArray(name, static_cast<int>(length)).toUpper());
        ++index;
    }
    RegCloseKey(key);
    return blocked;
}

} // namespace

QVector<ShellMenuEntry> queryShellMenuHandlers(QString* error)
{
    QVector<ShellMenuEntry> entries;
    const QSet<QString> blockedSet = blockedShellExtensions();

    static const QStringList scopes = {
        QStringLiteral("*"), QStringLiteral("AllFilesystemObjects"), QStringLiteral("Directory"),
        QStringLiteral("Directory\\Background"), QStringLiteral("Drive"), QStringLiteral("Folder"),
        QStringLiteral("DesktopBackground"), QStringLiteral("Directory\\shellex"), QStringLiteral("txtfile"),
    };

    QSet<QString> seen;
    for (const QString& scope : scopes) {
        const std::wstring handlerPath = (scope + QStringLiteral("\\shellex\\ContextMenuHandlers")).toStdWString();
        const QStringList names = listSubKeyNames(HKEY_CLASSES_ROOT, handlerPath);
        for (const QString& name : names) {
            const QString keyPath = scope + QStringLiteral("\\shellex\\ContextMenuHandlers\\") + name;
            const QString clsid = readDefaultString(HKEY_CLASSES_ROOT, keyPath.toStdWString()).trimmed();
            if (clsid.isEmpty())
                continue;

            ShellMenuEntry entry;
            entry.scope = scope;
            entry.name = name;
            entry.clsid = clsid;
            entry.blocked = blockedSet.contains(clsid.toUpper());

            const QString inproc = QStringLiteral("CLSID\\%1\\InprocServer32").arg(clsid);
            entry.modulePath = readDefaultString(HKEY_CLASSES_ROOT, inproc.toStdWString());
            if (!entry.modulePath.isEmpty())
                entry.moduleName = QFileInfo(entry.modulePath).fileName();
            entry.description = readDefaultString(HKEY_CLASSES_ROOT,
                                                 QStringLiteral("CLSID\\%1").arg(clsid).toStdWString());

            const QString unique = entry.scope + QLatin1Char('|') + entry.clsid;
            if (seen.contains(unique))
                continue;
            seen.insert(unique);
            entries.push_back(entry);
        }
    }

    if (error && entries.isEmpty())
        *error = QStringLiteral("没有读到右键菜单处理器（可能被系统策略限制）");
    return entries;
}

bool setShellMenuBlocked(const QString& clsid, bool blocked, QString* error)
{
    const QString normalized = clsid.trimmed();
    if (normalized.isEmpty()) {
        if (error)
            *error = QStringLiteral("CLSID 为空");
        return false;
    }

    HKEY key = nullptr;
    const std::wstring path = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Blocked";
    LSTATUS status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE | KEY_READ,
                                     nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS) {
        if (error)
            *error = win32ErrorText(status);
        return false;
    }

    const std::wstring name = normalized.toStdWString();
    if (blocked) {
        const wchar_t empty[] = L"";
        status = RegSetValueExW(key, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(empty),
                                static_cast<DWORD>(sizeof(empty)));
    } else {
        status = RegDeleteValueW(key, name.c_str());
        if (status == ERROR_FILE_NOT_FOUND)
            status = ERROR_SUCCESS;
    }
    RegCloseKey(key);

    if (status != ERROR_SUCCESS) {
        if (error)
            *error = win32ErrorText(status);
        return false;
    }
    return true;
}

} // namespace Sn
