#include "Core/RegistryBrowser.h"

#include <QDateTime>
#include <QQueue>

#include <windows.h>

#include <cstring>

#include "Core/Types.h"

namespace Sn {

namespace {

HKEY hiveHandle(const QString& hive)
{
    const QString upper = hive.toUpper();
    if (upper == QLatin1String("HKEY_LOCAL_MACHINE") || upper == QLatin1String("HKLM"))
        return HKEY_LOCAL_MACHINE;
    if (upper == QLatin1String("HKEY_CURRENT_USER") || upper == QLatin1String("HKCU"))
        return HKEY_CURRENT_USER;
    if (upper == QLatin1String("HKEY_CLASSES_ROOT") || upper == QLatin1String("HKCR"))
        return HKEY_CLASSES_ROOT;
    if (upper == QLatin1String("HKEY_USERS") || upper == QLatin1String("HKU"))
        return HKEY_USERS;
    if (upper == QLatin1String("HKEY_CURRENT_CONFIG") || upper == QLatin1String("HKCC"))
        return HKEY_CURRENT_CONFIG;
    return nullptr;
}

QString normalizePath(QString path)
{
    path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    while (path.startsWith(QLatin1Char('\\')))
        path.remove(0, 1);
    while (path.endsWith(QLatin1Char('\\')))
        path.chop(1);
    return path;
}

bool openKey(const QString& hive, const QString& path, REGSAM access, HKEY* out, bool* accessible)
{
    const HKEY root = hiveHandle(hive);
    if (!root) {
        if (accessible)
            *accessible = false;
        return false;
    }
    const std::wstring wide = normalizePath(path).toStdWString();
    LSTATUS status = RegOpenKeyExW(root, wide.empty() ? nullptr : wide.c_str(), 0, access, out);
    if (status != ERROR_SUCCESS && access != KEY_READ) {
        // 请求写权限被拒时退回只读，便于展示
        status = RegOpenKeyExW(root, wide.empty() ? nullptr : wide.c_str(), 0, KEY_READ, out);
    }
    if (accessible)
        *accessible = status == ERROR_SUCCESS;
    return status == ERROR_SUCCESS;
}

QString valueTypeName(DWORD type)
{
    switch (type) {
    case REG_SZ: return QStringLiteral("REG_SZ");
    case REG_EXPAND_SZ: return QStringLiteral("REG_EXPAND_SZ");
    case REG_MULTI_SZ: return QStringLiteral("REG_MULTI_SZ");
    case REG_DWORD: return QStringLiteral("REG_DWORD");
    case REG_QWORD: return QStringLiteral("REG_QWORD");
    case REG_BINARY: return QStringLiteral("REG_BINARY");
    case REG_NONE: return QStringLiteral("REG_NONE");
    default: return QStringLiteral("REG_0x%1").arg(type, 1, 16);
    }
}

QString formatValue(DWORD type, const QByteArray& data)
{
    switch (type) {
    case REG_SZ:
    case REG_EXPAND_SZ: {
        const QString text = QString::fromWCharArray(reinterpret_cast<const wchar_t*>(data.constData()),
                                                    static_cast<int>(data.size() / 2));
        return text;
    }
    case REG_MULTI_SZ: {
        QStringList lines;
        const auto* chars = reinterpret_cast<const wchar_t*>(data.constData());
        int count = static_cast<int>(data.size() / 2);
        int start = 0;
        for (int i = 0; i < count; ++i) {
            if (chars[i] == L'\0') {
                if (i == start)
                    break;
                lines << QString::fromWCharArray(chars + start, i - start);
                start = i + 1;
            }
        }
        return lines.join(QStringLiteral("; "));
    }
    case REG_DWORD:
    case REG_DWORD_BIG_ENDIAN: {
        if (data.size() >= 4) {
            quint32 value = 0;
            memcpy(&value, data.constData(), 4);
            return QStringLiteral("0x%1 (%2)").arg(value, 8, 16, QLatin1Char('0')).arg(value);
        }
        break;
    }
    case REG_QWORD: {
        if (data.size() >= 8) {
            quint64 value = 0;
            memcpy(&value, data.constData(), 8);
            return QStringLiteral("0x%1 (%2)").arg(value, 16, 16, QLatin1Char('0')).arg(value);
        }
        break;
    }
    default:
        break;
    }

    if (data.isEmpty())
        return QStringLiteral("(空)");
    QString hex;
    const int limit = qMin<int>(data.size(), 64);
    for (int i = 0; i < limit; ++i)
        hex += QStringLiteral("%1").arg(static_cast<unsigned char>(data.at(i)), 2, 16, QLatin1Char('0'));
    if (data.size() > limit)
        hex += QStringLiteral(" …(%1 字节)").arg(data.size());
    return hex.toUpper();
}

void exportKeyRecursive(const QString& hive, const QString& path, int depth, int maxDepth, QString* out)
{
    const QString full = path.isEmpty() ? hive : hive + QLatin1Char('\\') + path;
    bool accessible = false;
    HKEY key = nullptr;
    if (!openKey(hive, path, KEY_READ, &key, &accessible))
        return;

    *out += QStringLiteral("\n[%1]\n").arg(full);

    DWORD index = 0;
    while (true) {
        wchar_t nameBuffer[512] = {};
        DWORD nameLength = 512;
        DWORD type = 0;
        DWORD dataSize = 0;
        LSTATUS status = RegEnumValueW(key, index, nameBuffer, &nameLength, nullptr, &type, nullptr, &dataSize);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status == ERROR_SUCCESS) {
            QByteArray data(static_cast<int>(dataSize), '\0');
            nameLength = 512;
            if (RegEnumValueW(key, index, nameBuffer, &nameLength, nullptr, &type,
                              reinterpret_cast<LPBYTE>(data.data()), &dataSize)
                == ERROR_SUCCESS) {
                data.resize(static_cast<int>(dataSize));
                const QString valueName = QString::fromWCharArray(nameBuffer, static_cast<int>(nameLength));
                *out += valueName.isEmpty() ? QStringLiteral("@=") : QStringLiteral("\"%1\"=").arg(valueName);
                if (type == REG_SZ || type == REG_EXPAND_SZ) {
                    *out += QStringLiteral("\"%1\"\n").arg(formatValue(type, data));
                } else if (type == REG_DWORD && data.size() >= 4) {
                    quint32 value = 0;
                    memcpy(&value, data.constData(), 4);
                    *out += QStringLiteral("dword:%1\n").arg(value, 8, 16, QLatin1Char('0'));
                } else if (type == REG_QWORD && data.size() >= 8) {
                    QString hex;
                    for (int i = 7; i >= 0; --i)
                        hex += QStringLiteral("%1").arg(static_cast<unsigned char>(data.at(i)), 2, 16,
                                                        QLatin1Char('0'));
                    *out += QStringLiteral("hex(b):%1\n").arg(hex);
                } else if (type == REG_MULTI_SZ) {
                    *out += QStringLiteral("hex(7):");
                    QString hex;
                    for (int i = 0; i < data.size(); ++i)
                        hex += QStringLiteral("%1,").arg(static_cast<unsigned char>(data.at(i)), 2, 16,
                                                         QLatin1Char('0'));
                    if (hex.endsWith(QLatin1Char(',')))
                        hex.chop(1);
                    *out += hex + QLatin1Char('\n');
                } else {
                    *out += QStringLiteral("hex:");
                    QString hex;
                    for (int i = 0; i < data.size(); ++i)
                        hex += QStringLiteral("%1,").arg(static_cast<unsigned char>(data.at(i)), 2, 16,
                                                         QLatin1Char('0'));
                    if (hex.endsWith(QLatin1Char(',')))
                        hex.chop(1);
                    *out += hex + QLatin1Char('\n');
                }
            }
        }
        ++index;
    }

    if (depth < maxDepth) {
        index = 0;
        while (true) {
            wchar_t subKey[512] = {};
            DWORD subLength = 512;
            const LSTATUS status = RegEnumKeyExW(key, index, subKey, &subLength, nullptr, nullptr, nullptr, nullptr);
            if (status == ERROR_NO_MORE_ITEMS)
                break;
            if (status == ERROR_SUCCESS) {
                const QString child = path.isEmpty() ? QString::fromWCharArray(subKey, static_cast<int>(subLength))
                                                     : path + QLatin1Char('\\')
                                                           + QString::fromWCharArray(subKey,
                                                                                     static_cast<int>(subLength));
                exportKeyRecursive(hive, child, depth + 1, maxDepth, out);
            }
            ++index;
        }
    }

    RegCloseKey(key);
}

} // namespace

QStringList registryHiveNames()
{
    return {QStringLiteral("HKEY_LOCAL_MACHINE"), QStringLiteral("HKEY_CURRENT_USER"),
            QStringLiteral("HKEY_CLASSES_ROOT"), QStringLiteral("HKEY_USERS"), QStringLiteral("HKEY_CURRENT_CONFIG")};
}

QVector<RegKeyEntry> listRegistrySubKeys(const QString& hive, const QString& path, bool* accessible)
{
    QVector<RegKeyEntry> entries;
    HKEY key = nullptr;
    if (!openKey(hive, path, KEY_READ, &key, accessible))
        return entries;

    DWORD index = 0;
    while (true) {
        wchar_t name[512] = {};
        DWORD length = 512;
        const LSTATUS status = RegEnumKeyExW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status == ERROR_SUCCESS) {
            RegKeyEntry entry;
            entry.name = QString::fromWCharArray(name, static_cast<int>(length));

            HKEY child = nullptr;
            if (RegOpenKeyExW(key, name, 0, KEY_READ, &child) == ERROR_SUCCESS) {
                DWORD subKeys = 0;
                DWORD maxSubKey = 0;
                if (RegQueryInfoKeyW(child, nullptr, nullptr, nullptr, &subKeys, &maxSubKey, nullptr, nullptr, nullptr,
                                     nullptr, nullptr, nullptr)
                    == ERROR_SUCCESS) {
                    entry.hasChildren = subKeys > 0;
                }
                RegCloseKey(child);
            }
            entries.push_back(entry);
        }
        ++index;
    }

    RegCloseKey(key);
    return entries;
}

QVector<RegValueEntry> listRegistryValues(const QString& hive, const QString& path, bool* accessible)
{
    QVector<RegValueEntry> entries;
    HKEY key = nullptr;
    if (!openKey(hive, path, KEY_READ, &key, accessible))
        return entries;

    DWORD index = 0;
    while (true) {
        wchar_t name[512] = {};
        DWORD nameLength = 512;
        DWORD type = 0;
        DWORD dataSize = 0;
        const LSTATUS status = RegEnumValueW(key, index, name, &nameLength, nullptr, &type, nullptr, &dataSize);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status == ERROR_SUCCESS) {
            QByteArray data(static_cast<int>(dataSize) + 2, '\0');
            nameLength = 512;
            DWORD readSize = static_cast<DWORD>(data.size());
            if (RegEnumValueW(key, index, name, &nameLength, nullptr, &type,
                              reinterpret_cast<LPBYTE>(data.data()), &readSize)
                == ERROR_SUCCESS) {
                data.resize(static_cast<int>(readSize));
                RegValueEntry entry;
                const QString rawName = QString::fromWCharArray(name, static_cast<int>(nameLength));
                entry.name = rawName.isEmpty() ? QStringLiteral("(默认)") : rawName;
                entry.typeCode = type;
                entry.typeName = valueTypeName(type);
                entry.sizeBytes = readSize;
                entry.data = formatValue(type, data);
                entries.push_back(entry);
            }
        }
        ++index;
    }

    RegCloseKey(key);
    return entries;
}

QStringList searchRegistryKeys(const QString& hive, const QString& startPath, const QString& keyword, int maxResults,
                               QString* error)
{
    QStringList results;
    if (keyword.trimmed().isEmpty())
        return results;

    struct Node {
        QString path;
        int depth;
    };

    QQueue<Node> queue;
    queue.enqueue({normalizePath(startPath), 0});

    while (!queue.isEmpty() && results.size() < maxResults) {
        const Node node = queue.dequeue();
        if (node.depth > 6)
            continue;

        bool accessible = false;
        HKEY key = nullptr;
        if (!openKey(hive, node.path, KEY_READ, &key, &accessible))
            continue;
        RegCloseKey(key);

        const QVector<RegKeyEntry> children = listRegistrySubKeys(hive, node.path);
        for (const RegKeyEntry& child : children) {
            const QString childPath = node.path.isEmpty() ? child.name : node.path + QLatin1Char('\\') + child.name;
            if (child.name.contains(keyword, Qt::CaseInsensitive)) {
                results << childPath;
                if (results.size() >= maxResults)
                    break;
            }
            if (child.hasChildren)
                queue.enqueue({childPath, node.depth + 1});
        }
    }

    if (error && results.isEmpty())
        *error = QStringLiteral("没有匹配的键（搜索范围：%1\\%2，深度 ≤6）").arg(hive, startPath);
    return results;
}

QString exportRegistryKey(const QString& hive, const QString& path, int maxDepth, QString* error)
{
    bool accessible = false;
    HKEY key = nullptr;
    if (!openKey(hive, path, KEY_READ, &key, &accessible)) {
        if (error)
            *error = QStringLiteral("无法打开键（权限不足或不存在）：%1\\%2").arg(hive, path);
        return QString();
    }
    RegCloseKey(key);

    QString out = QStringLiteral("Windows Registry Editor Version 5.00\n");
    exportKeyRecursive(hive, normalizePath(path), 0, qMax(0, maxDepth), &out);
    return out;
}

namespace {

RegWriteResult failure(LSTATUS status, const QString& what)
{
    RegWriteResult result;
    result.status = status;
    result.message = QStringLiteral("%1 失败：%2（%3）").arg(what, win32ErrorText(static_cast<DWORD>(status)))
                         .arg(status);
    return result;
}

bool parseInteger(const QString& text, quint64* value)
{
    QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return false;
    bool ok = false;
    if (trimmed.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        *value = trimmed.mid(2).toULongLong(&ok, 16);
    else
        *value = trimmed.toULongLong(&ok, 10);
    return ok;
}

} // namespace

RegWriteResult writeRegistryValue(const QString& hive, const QString& path, const QString& valueName,
                                  quint32 typeCode, const QString& text)
{
    HKEY key = nullptr;
    if (!openKey(hive, path, KEY_SET_VALUE, &key, nullptr)) {
        RegWriteResult result;
        result.message = QStringLiteral("没有写权限：%1\\%2（需要以管理员运行）").arg(hive, path);
        return result;
    }

    const std::wstring wideName = (valueName == QLatin1String("(默认)") ? QString() : valueName).toStdWString();

    QByteArray data;
    DWORD size = 0;
    switch (typeCode) {
    case REG_DWORD: {
        quint64 value = 0;
        if (!parseInteger(text, &value)) {
            RegCloseKey(key);
            RegWriteResult result;
            result.message = QStringLiteral("DWORD 需要十进制或 0x 开头的十六进制数值。");
            return result;
        }
        const quint32 narrowed = static_cast<quint32>(value);
        data.resize(4);
        memcpy(data.data(), &narrowed, 4);
        size = 4;
        break;
    }
    case REG_QWORD: {
        quint64 value = 0;
        if (!parseInteger(text, &value)) {
            RegCloseKey(key);
            RegWriteResult result;
            result.message = QStringLiteral("QWORD 需要十进制或 0x 开头的十六进制数值。");
            return result;
        }
        data.resize(8);
        memcpy(data.data(), &value, 8);
        size = 8;
        break;
    }
    case REG_BINARY: {
        QString hex = text;
        hex.remove(QLatin1Char(' '));
        hex.remove(QLatin1Char(','));
        hex.remove(QLatin1Char('-'));
        if (hex.size() % 2 != 0) {
            RegCloseKey(key);
            RegWriteResult result;
            result.message = QStringLiteral("二进制值需要偶数个十六进制字符。");
            return result;
        }
        data = QByteArray::fromHex(hex.toLatin1());
        size = static_cast<DWORD>(data.size());
        break;
    }
    case REG_MULTI_SZ: {
        QStringList parts = text.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString& part : parts) {
            const std::wstring wide = part.trimmed().toStdWString();
            data.append(reinterpret_cast<const char*>(wide.c_str()),
                        static_cast<int>((wide.size() + 1) * sizeof(wchar_t)));
        }
        data.append('\0');
        data.append('\0');
        size = static_cast<DWORD>(data.size());
        break;
    }
    case REG_SZ:
    case REG_EXPAND_SZ:
    default: {
        const std::wstring wide = text.toStdWString();
        data.append(reinterpret_cast<const char*>(wide.c_str()),
                    static_cast<int>((wide.size() + 1) * sizeof(wchar_t)));
        size = static_cast<DWORD>(data.size());
        break;
    }
    }

    const LSTATUS status = RegSetValueExW(key, wideName.empty() ? nullptr : wideName.c_str(), 0, typeCode,
                                         reinterpret_cast<const BYTE*>(data.constData()), size);
    RegCloseKey(key);

    RegWriteResult result;
    if (status != ERROR_SUCCESS)
        return failure(status, QStringLiteral("写入注册表值"));
    result.ok = true;
    result.message = QStringLiteral("已写入 %1\%2 = %3").arg(path, valueName.isEmpty() ? QStringLiteral("(默认)")
                                                                                      : valueName,
                                                           text);
    return result;
}

RegWriteResult deleteRegistryValue(const QString& hive, const QString& path, const QString& valueName)
{
    HKEY key = nullptr;
    if (!openKey(hive, path, KEY_SET_VALUE, &key, nullptr)) {
        RegWriteResult result;
        result.message = QStringLiteral("没有写权限：%1\\%2").arg(hive, path);
        return result;
    }
    const std::wstring wideName = (valueName == QLatin1String("(默认)") ? QString() : valueName).toStdWString();
    const LSTATUS status = RegDeleteValueW(key, wideName.empty() ? nullptr : wideName.c_str());
    RegCloseKey(key);

    RegWriteResult result;
    if (status != ERROR_SUCCESS)
        return failure(status, QStringLiteral("删除注册表值"));
    result.ok = true;
    result.message = QStringLiteral("已删除值 %1").arg(valueName);
    return result;
}

RegWriteResult createRegistryKey(const QString& hive, const QString& path)
{
    const HKEY root = hiveHandle(hive);
    if (!root) {
        RegWriteResult result;
        result.message = QStringLiteral("未知根键：%1").arg(hive);
        return result;
    }
    const std::wstring wide = normalizePath(path).toStdWString();
    HKEY created = nullptr;
    const LSTATUS status = RegCreateKeyExW(root, wide.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &created, nullptr);
    if (created)
        RegCloseKey(created);

    RegWriteResult result;
    if (status != ERROR_SUCCESS)
        return failure(status, QStringLiteral("新建注册表键"));
    result.ok = true;
    result.message = QStringLiteral("已新建键 %1\\%2").arg(hive, path);
    return result;
}

RegWriteResult deleteRegistryKey(const QString& hive, const QString& path)
{
    const HKEY root = hiveHandle(hive);
    const QString normalized = normalizePath(path);
    if (!root || normalized.isEmpty()) {
        RegWriteResult result;
        result.message = QStringLiteral("不能删除根键。");
        return result;
    }
    const std::wstring wide = normalized.toStdWString();
    // RegDeleteKeyExW 删除带子键的键（Windows 10+ 支持 REG_DELETE_... 语义）
    LSTATUS status = RegDeleteKeyExW(root, wide.c_str(), KEY_WOW64_64KEY, 0);
    if (status != ERROR_SUCCESS)
        status = RegDeleteKeyW(root, wide.c_str());

    RegWriteResult result;
    if (status != ERROR_SUCCESS)
        return failure(status, QStringLiteral("删除注册表键"));
    result.ok = true;
    result.message = QStringLiteral("已删除键 %1\\%2").arg(hive, path);
    return result;
}

} // namespace Sn

