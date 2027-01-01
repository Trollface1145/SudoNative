#include "Core/FilePrivilege.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>

#include <windows.h>
#include <sddl.h>
#include <aclapi.h>

#include "Core/Types.h"

#pragma comment(lib, "advapi32.lib")

namespace Sn {

namespace {

bool enablePrivilege(const wchar_t* name, QString* error)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        if (error)
            *error = win32ErrorText(GetLastError());
        return false;
    }

    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, name, &luid)) {
        const DWORD err = GetLastError();
        CloseHandle(token);
        if (error)
            *error = win32ErrorText(err);
        return false;
    }

    TOKEN_PRIVILEGES privileges{};
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Luid = luid;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    const BOOL ok = AdjustTokenPrivileges(token, FALSE, &privileges, sizeof(privileges), nullptr, nullptr);
    const DWORD err = GetLastError();
    CloseHandle(token);
    if (!ok || err == ERROR_NOT_ALL_ASSIGNED) {
        if (error)
            *error = QStringLiteral("无法启用特权 %1（需要以管理员运行）").arg(QString::fromWCharArray(name));
        return false;
    }
    return true;
}

QString currentUserSidString()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return QString();
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QByteArray buffer(static_cast<int>(size), 0);
    QString result;
    if (size > 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(user->User.Sid, &text)) {
            result = QString::fromWCharArray(text);
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return result;
}

bool isDirectoryPath(const QString& path)
{
    const DWORD attributes = GetFileAttributesW(path.toStdWString().c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// 递归展开的硬上限：整棵子树可能几十万个文件（C:\Windows 尤甚），全量展开既慢又会把
// 界面拖死，所以到上限就停止，并把 “被截断” 的情况如实回报给调用方。
constexpr int kExpandLimit = 5000;

void expandInto(const QString& path, QStringList& out, int& truncated)
{
    if (out.size() >= kExpandLimit) {
        truncated = 1;
        return;
    }
    const DWORD attributes = GetFileAttributesW(QDir::toNativeSeparators(path).toStdWString().c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return;
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
        return;
    // 目录联接 / 符号链接不再跟下去：既防环（WinSxS 里全是联接），也避免跑到别的卷上
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        return;

    QDir dir(path);
    const QFileInfoList children = dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System
                                                     | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const QFileInfo& child : children) {
        if (out.size() >= kExpandLimit) {
            truncated = 1;
            break;
        }
        const QString childPath = child.absoluteFilePath();
        out << childPath;
        if (child.isDir())
            expandInto(childPath, out, truncated);
    }
}

QStringList expandTargets(const QString& path, bool recursive, bool* truncated)
{
    if (truncated)
        *truncated = false;
    QStringList list;
    list << path;
    if (!recursive || !isDirectoryPath(path))
        return list;

    int cut = 0;
    expandInto(path, list, cut);
    if (truncated)
        *truncated = cut != 0;
    return list;
}

FilePrivilegeResult takeOwnershipOne(const QString& path)
{
    FilePrivilegeResult result;
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();

    HANDLE file = CreateFileW(native.c_str(), WRITE_OWNER | READ_CONTROL,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("打开 %1 失败：%2").arg(path, win32ErrorText(result.win32Error));
        return result;
    }

    // 当前进程令牌里的用户 SID
    HANDLE token = nullptr;
    QByteArray tokenBuffer;
    PSID userSid = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        if (size > 0) {
            tokenBuffer.resize(static_cast<int>(size));
            if (GetTokenInformation(token, TokenUser, tokenBuffer.data(), size, &size))
                userSid = reinterpret_cast<TOKEN_USER*>(tokenBuffer.data())->User.Sid;
        }
        CloseHandle(token);
    }
    if (!userSid) {
        CloseHandle(file);
        result.win32Error = GetLastError();
        result.message = QStringLiteral("读取当前用户 SID 失败：%1").arg(win32ErrorText(result.win32Error));
        return result;
    }

    SECURITY_DESCRIPTOR descriptor{};
    if (!InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION)
        || !SetSecurityDescriptorOwner(&descriptor, userSid, FALSE)) {
        CloseHandle(file);
        result.win32Error = GetLastError();
        result.message = QStringLiteral("构造安全描述符失败：%1").arg(win32ErrorText(result.win32Error));
        return result;
    }

    if (!SetSecurityInfo(file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, userSid, nullptr, nullptr, nullptr)) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("设置所有者失败（%1）：%2").arg(path, win32ErrorText(result.win32Error));
        CloseHandle(file);
        return result;
    }

    CloseHandle(file);
    result.ok = true;
    result.message = QStringLiteral("已取得 %1 的所有权").arg(path);
    return result;
}

} // namespace

QString describeFileAccess(const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists())
        return QStringLiteral("路径不存在：%1").arg(path);

    const std::wstring native = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD result = GetNamedSecurityInfoW(const_cast<LPWSTR>(native.c_str()), SE_FILE_OBJECT,
                                               OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner,
                                               nullptr, nullptr, nullptr, &descriptor);
    if (result != ERROR_SUCCESS)
        return QStringLiteral("读取安全信息失败：%1").arg(win32ErrorText(result));

    QString ownerText;
    if (owner) {
        wchar_t name[256] = {};
        wchar_t domain[256] = {};
        DWORD nameSize = 256;
        DWORD domainSize = 256;
        SID_NAME_USE use = SidTypeUnknown;
        if (LookupAccountSidW(nullptr, owner, name, &nameSize, domain, &domainSize, &use))
            ownerText = domain[0] ? QStringLiteral("%1\\%2").arg(QString::fromWCharArray(domain),
                                                                QString::fromWCharArray(name))
                                  : QString::fromWCharArray(name);
        else
            ownerText = QStringLiteral("(未知 SID)");
    }

    ACL* acl = nullptr;
    DWORD aclSize = 0;
    GetSecurityDescriptorDacl(descriptor, nullptr, &acl, nullptr);
    int aceCount = 0;
    int denyCount = 0;
    if (acl) {
        ACL_SIZE_INFORMATION aclInfo{};
        if (GetAclInformation(acl, &aclInfo, sizeof(aclInfo), AclSizeInformation)) {
            aceCount = static_cast<int>(aclInfo.AceCount);
            for (DWORD i = 0; i < aclInfo.AceCount; ++i) {
                void* ace = nullptr;
                if (GetAce(acl, i, &ace)) {
                    auto* header = static_cast<ACE_HEADER*>(ace);
                    if (header->AceType == ACCESS_DENIED_ACE_TYPE)
                        ++denyCount;
                }
            }
        }
    }
    LocalFree(descriptor);

    QStringList lines;
    lines << QStringLiteral("类型：%1").arg(info.isDir() ? QStringLiteral("文件夹") : QStringLiteral("文件"));
    lines << QStringLiteral("所有者：%1").arg(ownerText.isEmpty() ? QStringLiteral("—") : ownerText);
    lines << QStringLiteral("ACE 数：%1（其中拒绝项 %2）").arg(aceCount).arg(denyCount);
    lines << QStringLiteral("当前用户 SID：%1").arg(currentUserSidString());
    lines << QStringLiteral("可写：%1").arg(info.isWritable() ? QStringLiteral("是") : QStringLiteral("否"));
    return lines.join(QLatin1Char('\n'));
}

FilePrivilegeResult takeOwnership(const QString& path, bool recursive)
{
    FilePrivilegeResult result;
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        result.message = QStringLiteral("路径为空。");
        return result;
    }
    if (!QFileInfo::exists(trimmed)) {
        result.message = QStringLiteral("路径不存在：%1").arg(trimmed);
        return result;
    }

    QString error;
    if (!enablePrivilege(SE_TAKE_OWNERSHIP_NAME, &error)) {
        result.message = error;
        return result;
    }
    // 备份/还原特权能让 SetSecurityInfo 在 DACL 不允许时仍然写入（典型“拒绝访问的文件”场景）
    enablePrivilege(SE_RESTORE_NAME, &error);

    bool truncated = false;
    const QStringList targets = expandTargets(trimmed, recursive, &truncated);
    int okCount = 0;
    QStringList failures;
    for (const QString& target : targets) {
        const FilePrivilegeResult one = takeOwnershipOne(target);
        if (one.ok) {
            ++okCount;
        } else {
            failures << one.message;
        }
    }

    result.ok = okCount > 0;
    if (failures.isEmpty()) {
        result.message = QStringLiteral("已取得 %1 个对象的所有权。").arg(okCount);
    } else {
        result.message = QStringLiteral("成功 %1 个，失败 %2 个：\n%3")
                             .arg(okCount)
                             .arg(failures.size())
                             .arg(failures.mid(0, 6).join(QLatin1Char('\n')));
    }
    if (truncated)
        result.message += QStringLiteral("\n注意：递归超过 %1 个对象上限，本次只处理了前 %1 个。").arg(kExpandLimit);
    return result;
}

FilePrivilegeResult grantFullControl(const QString& path, bool recursive)
{
    FilePrivilegeResult result;
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || !QFileInfo::exists(trimmed)) {
        result.message = QStringLiteral("路径无效或不存在：%1").arg(trimmed);
        return result;
    }

    QString error;
    enablePrivilege(SE_RESTORE_NAME, &error);
    enablePrivilege(SE_TAKE_OWNERSHIP_NAME, &error);

    const QString sidText = currentUserSidString();
    if (sidText.isEmpty()) {
        result.message = QStringLiteral("读取当前用户 SID 失败。");
        return result;
    }
    PSID userSid = nullptr;
    if (!ConvertStringSidToSidW(sidText.toStdWString().c_str(), &userSid)) {
        result.win32Error = GetLastError();
        result.message = QStringLiteral("转换 SID 失败：%1").arg(win32ErrorText(result.win32Error));
        return result;
    }

    bool truncated = false;
    const QStringList targets = expandTargets(trimmed, recursive, &truncated);
    int okCount = 0;
    QStringList failures;

    for (const QString& target : targets) {
        const std::wstring native = QDir::toNativeSeparators(target).toStdWString();

        // 需要写 DACL，先用 WRITE_DAC 打开（拿不到就提示先取所有权）
        HANDLE file = CreateFileW(native.c_str(), WRITE_DAC | READ_CONTROL,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            failures << QStringLiteral("%1：%2").arg(target, win32ErrorText(GetLastError()));
            continue;
        }

        // 允许 + 完全控制（含继承，方便文件夹递归生效）
        EXPLICIT_ACCESSW access{};
        access.grfAccessPermissions = FILE_ALL_ACCESS;
        access.grfAccessMode = GRANT_ACCESS;
        access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        access.Trustee.TrusteeType = TRUSTEE_IS_USER;
        access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(userSid);

        PACL oldAcl = nullptr;
        PACL newAcl = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        DWORD status = GetSecurityInfo(file, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldAcl,
                                       nullptr, &descriptor);
        if (status == ERROR_SUCCESS) {
            status = SetEntriesInAclW(1, &access, oldAcl, &newAcl);
            if (status == ERROR_SUCCESS) {
                status = SetSecurityInfo(file, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, newAcl,
                                         nullptr);
            }
        }
        if (newAcl)
            LocalFree(newAcl);
        if (descriptor)
            LocalFree(descriptor);
        CloseHandle(file);

        if (status == ERROR_SUCCESS)
            ++okCount;
        else
            failures << QStringLiteral("%1：%2").arg(target, win32ErrorText(status));
    }

    LocalFree(userSid);

    result.win32Error = failures.isEmpty() ? 0 : ERROR_ACCESS_DENIED;
    result.ok = okCount > 0;
    if (failures.isEmpty()) {
        result.message = QStringLiteral("已为 %1 个对象授予当前用户完全控制。").arg(okCount);
    } else {
        result.message = QStringLiteral("成功 %1 个，失败 %2 个：\n%3")
                             .arg(okCount)
                             .arg(failures.size())
                             .arg(failures.mid(0, 6).join(QLatin1Char('\n')));
    }
    if (truncated)
        result.message += QStringLiteral("\n注意：递归超过 %1 个对象上限，本次只处理了前 %1 个。").arg(kExpandLimit);
    return result;
}

FilePrivilegeResult removeDenyEntries(const QString& path, bool recursive)
{
    FilePrivilegeResult result;
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || !QFileInfo::exists(trimmed)) {
        result.message = QStringLiteral("路径无效或不存在：%1").arg(trimmed);
        return result;
    }

    bool truncated = false;
    const QStringList targets = expandTargets(trimmed, recursive, &truncated);
    int removed = 0;
    QStringList failures;

    for (const QString& target : targets) {
        const std::wstring native = QDir::toNativeSeparators(target).toStdWString();
        HANDLE file = CreateFileW(native.c_str(), WRITE_DAC | READ_CONTROL,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            failures << QStringLiteral("%1：%2").arg(target, win32ErrorText(GetLastError()));
            continue;
        }

        PSECURITY_DESCRIPTOR descriptor = nullptr;
        PACL oldAcl = nullptr;
        if (GetSecurityInfo(file, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldAcl, nullptr,
                            &descriptor) == ERROR_SUCCESS) {
            ACL_SIZE_INFORMATION info{};
            bool changed = false;
            if (oldAcl && GetAclInformation(oldAcl, &info, sizeof(info), AclSizeInformation)) {
                for (DWORD i = info.AceCount; i > 0; --i) {
                    void* ace = nullptr;
                    if (GetAce(oldAcl, i - 1, &ace)) {
                        auto* header = static_cast<ACE_HEADER*>(ace);
                        if (header->AceType == ACCESS_DENIED_ACE_TYPE) {
                            if (DeleteAce(oldAcl, i - 1)) {
                                ++removed;
                                changed = true;
                            }
                        }
                    }
                }
            }
            if (changed)
                SetSecurityInfo(file, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, oldAcl, nullptr);
            if (descriptor)
                LocalFree(descriptor);
        }
        CloseHandle(file);
    }

    result.ok = removed > 0;
    result.message = result.ok ? QStringLiteral("已删除 %1 条拒绝 ACE。").arg(removed)
                               : QStringLiteral("没有删除任何拒绝 ACE。%1")
                                     .arg(failures.isEmpty() ? QString() : failures.mid(0, 4).join(QLatin1Char('\n')));
    if (truncated)
        result.message += QStringLiteral("\n注意：递归超过 %1 个对象上限，本次只处理了前 %1 个。").arg(kExpandLimit);
    return result;
}

} // namespace Sn
