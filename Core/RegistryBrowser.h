#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace Sn {

struct RegValueEntry {
    QString name;      // "(默认)" 表示默认值
    QString typeName;  // REG_SZ / REG_DWORD …
    QString data;
    quint32 typeCode = 0;
    quint32 sizeBytes = 0;
};

struct RegKeyEntry {
    QString name;
    bool hasChildren = false;
};

QStringList registryHiveNames();

// 枚举子键（hive 形如 "HKEY_LOCAL_MACHINE"，path 形如 "SOFTWARE\Microsoft"）
QVector<RegKeyEntry> listRegistrySubKeys(const QString& hive, const QString& path, bool* accessible = nullptr);
QVector<RegValueEntry> listRegistryValues(const QString& hive, const QString& path, bool* accessible = nullptr);

// 按关键字递归搜索键名（广度优先、限制数量，避免在 HKLM\SYSTEM 里卡死）
QStringList searchRegistryKeys(const QString& hive, const QString& startPath, const QString& keyword, int maxResults,
                               QString* error = nullptr);

// 导出某个键为 .reg 文本（只导出该键的值与该层子键，递归深度有限）
QString exportRegistryKey(const QString& hive, const QString& path, int maxDepth, QString* error = nullptr);

struct RegWriteResult {
    bool ok = false;
    long status = 0;   // RegXxx 返回的 LSTATUS
    QString message;
};

// 写值：typeCode 取 REG_SZ / REG_EXPAND_SZ / REG_DWORD / REG_QWORD / REG_BINARY；
// text 对字符串是原文，对 DWORD/QWORD 支持 "0x1F4" 或 "500"，对 BINARY 是十六进制串。
RegWriteResult writeRegistryValue(const QString& hive, const QString& path, const QString& valueName,
                                  quint32 typeCode, const QString& text);

RegWriteResult deleteRegistryValue(const QString& hive, const QString& path, const QString& valueName);

// 新建 / 删除子键（path 为完整键路径，hive 用 HKEY_xxx）
RegWriteResult createRegistryKey(const QString& hive, const QString& path);
RegWriteResult deleteRegistryKey(const QString& hive, const QString& path);

} // namespace Sn
