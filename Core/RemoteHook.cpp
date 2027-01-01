#include "Core/RemoteHook.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

#include <windows.h>
#include <psapi.h>

#include "Core/Injection.h"
#include "Core/Privilege.h"
#include "Core/Types.h"

namespace Sn {

namespace {

HANDLE openRemote(quint32 pid, DWORD access, QString* error)
{
    QString privilegeError;
    enableDebugPrivilege(&privilegeError);  // 失败也继续尝试，权限不足时 OpenProcess 会给出准确错误
    HANDLE process = OpenProcess(access, FALSE, pid);
    if (!process && error)
        *error = QStringLiteral("OpenProcess(%1) 失败：%2").arg(pid).arg(win32ErrorText(GetLastError()));
    return process;
}

bool readRemote(HANDLE process, quint64 address, void* buffer, SIZE_T size, QString* error)
{
    SIZE_T read = 0;
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), buffer, size, &read)
        || read != size) {
        if (error)
            *error = QStringLiteral("ReadProcessMemory(0x%1) 失败：%2")
                         .arg(address, 0, 16)
                         .arg(win32ErrorText(GetLastError()));
        return false;
    }
    return true;
}

} // namespace

QByteArray parseHexBytes(const QString& text, QString* error)
{
    QString cleaned = text;
    cleaned.remove(QRegularExpression(QStringLiteral("0[xX]")));
    cleaned.remove(QRegularExpression(QStringLiteral("[\\s,;]")));
    if (cleaned.isEmpty()) {
        if (error)
            *error = QStringLiteral("字节串为空");
        return {};
    }
    if (cleaned.size() % 2 != 0) {
        if (error)
            *error = QStringLiteral("字节串长度必须是偶数（每字节两位十六进制）");
        return {};
    }
    static const QRegularExpression hexOnly(QStringLiteral("^[0-9a-fA-F]+$"));
    if (!hexOnly.match(cleaned).hasMatch()) {
        if (error)
            *error = QStringLiteral("包含非十六进制字符");
        return {};
    }
    return QByteArray::fromHex(cleaned.toLatin1());
}

bool parseAddress(const QString& text, quint64* out)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return false;
    bool ok = false;
    if (trimmed.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
        *out = trimmed.mid(2).toULongLong(&ok, 16);
        return ok;
    }
    *out = trimmed.toULongLong(&ok, 10);
    if (ok)
        return true;
    *out = trimmed.toULongLong(&ok, 16);
    return ok;
}

QVector<RemoteModule> enumerateRemoteModules(quint32 pid, QString* error)
{
    QVector<RemoteModule> modules;
    if (error)
        error->clear();

    HANDLE process = openRemote(pid, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, error);
    if (!process)
        return modules;

    HMODULE handles[1024]{};
    DWORD needed = 0;
    if (EnumProcessModulesEx(process, handles, sizeof(handles), &needed, LIST_MODULES_ALL)) {
        const int count = static_cast<int>(needed / sizeof(HMODULE));
        for (int i = 0; i < count; ++i) {
            RemoteModule module;
            wchar_t path[MAX_PATH * 2]{};
            if (GetModuleFileNameExW(process, handles[i], path, MAX_PATH * 2) > 0) {
                module.path = QString::fromWCharArray(path);
                module.name = QFileInfo(module.path).fileName();
            }
            module.base = reinterpret_cast<quint64>(handles[i]);

            MODULEINFO info{};
            if (GetModuleInformation(process, handles[i], &info, sizeof(info)))
                module.size = info.SizeOfImage;

            if (!module.name.isEmpty())
                modules.push_back(module);
        }
    } else if (error) {
        *error = QStringLiteral("EnumProcessModulesEx 失败：%1").arg(win32ErrorText(GetLastError()));
    }

    CloseHandle(process);
    return modules;
}

quint64 resolveRemoteExport(quint32 pid, const QString& moduleName, const QString& exportName,
                            QString* error)
{
    if (error)
        error->clear();

    const QVector<RemoteModule> modules = enumerateRemoteModules(pid, error);
    RemoteModule target;
    bool found = false;
    for (const RemoteModule& module : modules) {
        if (module.name.compare(moduleName, Qt::CaseInsensitive) == 0) {
            target = module;
            found = true;
            break;
        }
    }
    if (!found) {
        if (error)
            *error = QStringLiteral("目标进程未加载模块 %1").arg(moduleName);
        return 0;
    }

    HANDLE process = openRemote(pid, PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, error);
    if (!process)
        return 0;

    IMAGE_DOS_HEADER dos{};
    if (!readRemote(process, target.base, &dos, sizeof(dos), error) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
        if (error && error->isEmpty())
            *error = QStringLiteral("远端 DOS 头无效");
        CloseHandle(process);
        return 0;
    }

    IMAGE_NT_HEADERS64 nt{};
    const quint64 ntAddress = target.base + static_cast<quint64>(dos.e_lfanew);
    if (!readRemote(process, ntAddress, &nt, sizeof(nt), error)
        || nt.Signature != IMAGE_NT_SIGNATURE) {
        if (error && error->isEmpty())
            *error = QStringLiteral("远端 NT 头无效");
        CloseHandle(process);
        return 0;
    }

    const auto& directory = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (directory.VirtualAddress == 0) {
        if (error)
            *error = QStringLiteral("%1 没有导出表").arg(moduleName);
        CloseHandle(process);
        return 0;
    }

    IMAGE_EXPORT_DIRECTORY exports{};
    const quint64 exportBase = target.base + directory.VirtualAddress;
    if (!readRemote(process, exportBase, &exports, sizeof(exports), error)) {
        CloseHandle(process);
        return 0;
    }

    QVector<DWORD> names(exports.NumberOfNames);
    if (names.isEmpty()
        || !readRemote(process, target.base + exports.AddressOfNames,
                       names.data(), DWORD(names.size() * sizeof(DWORD)), error)) {
        CloseHandle(process);
        return 0;
    }

    QVector<WORD> ordinals(exports.NumberOfNames);
    if (!readRemote(process, target.base + exports.AddressOfNameOrdinals, ordinals.data(),
                    WORD(ordinals.size() * sizeof(WORD)), error)) {
        CloseHandle(process);
        return 0;
    }

    QVector<DWORD> functions(exports.NumberOfFunctions);
    if (!readRemote(process, target.base + exports.AddressOfFunctions, functions.data(),
                    DWORD(functions.size() * sizeof(DWORD)), error)) {
        CloseHandle(process);
        return 0;
    }

    const QByteArray wanted = exportName.toLatin1();
    for (int i = 0; i < names.size(); ++i) {
        char nameBuffer[256]{};
        if (!readRemote(process, target.base + names.at(i), nameBuffer, sizeof(nameBuffer) - 1, error))
            continue;
        if (qstrcmp(nameBuffer, wanted.constData()) != 0)
            continue;

        const WORD ordinal = ordinals.at(i);
        if (ordinal >= functions.size())
            break;
        const quint64 address = target.base + functions.at(ordinal);
        // 转发导出：地址落在导出段内部
        const quint64 exportEnd = exportBase + directory.Size;
        if (address >= exportBase && address < exportEnd) {
            char forwarder[256]{};
            readRemote(process, address, forwarder, sizeof(forwarder) - 1, error);
            if (error)
                *error = QStringLiteral("%1 是转发导出：%2").arg(exportName, QString::fromLatin1(forwarder));
            CloseHandle(process);
            return 0;
        }
        CloseHandle(process);
        return address;
    }

    if (error)
        *error = QStringLiteral("%1!%2 未找到").arg(moduleName, exportName);
    CloseHandle(process);
    return 0;
}

PatchOutcome writeRemoteCode(quint32 pid, quint64 address, const QByteArray& code)
{
    PatchOutcome outcome;
    outcome.address = address;

    HANDLE process = openRemote(pid, PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE
                                         | PROCESS_QUERY_INFORMATION,
                                &outcome.message);
    if (!process)
        return outcome;

    outcome.originalBytes.resize(code.size());
    SIZE_T read = 0;
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), outcome.originalBytes.data(),
                           static_cast<SIZE_T>(code.size()), &read)) {
        outcome.message = QStringLiteral("读取原字节失败：%1").arg(win32ErrorText(GetLastError()));
        CloseHandle(process);
        return outcome;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtectEx(process, reinterpret_cast<LPVOID>(address), static_cast<SIZE_T>(code.size()),
                          PAGE_EXECUTE_READWRITE, &oldProtect)) {
        outcome.message = QStringLiteral("VirtualProtectEx 失败：%1").arg(win32ErrorText(GetLastError()));
        CloseHandle(process);
        return outcome;
    }

    SIZE_T written = 0;
    const BOOL ok = WriteProcessMemory(process, reinterpret_cast<LPVOID>(address), code.constData(),
                                       static_cast<SIZE_T>(code.size()), &written);
    const DWORD writeError = GetLastError();

    DWORD ignored = 0;
    VirtualProtectEx(process, reinterpret_cast<LPVOID>(address), static_cast<SIZE_T>(code.size()),
                     oldProtect, &ignored);
    FlushInstructionCache(process, reinterpret_cast<LPCVOID>(address), static_cast<SIZE_T>(code.size()));
    CloseHandle(process);

    if (!ok) {
        outcome.message = QStringLiteral("WriteProcessMemory 失败：%1").arg(win32ErrorText(writeError));
        return outcome;
    }

    outcome.ok = true;
    outcome.patchedBytes = code;
    outcome.message = QStringLiteral("已在 0x%1 写入 %2 字节").arg(address, 0, 16).arg(code.size());
    return outcome;
}

PatchOutcome installInlineJump(quint32 pid, quint64 address, quint64 destination)
{
    PatchOutcome outcome;
    if (QString arch = remoteProcessArchitecture(pid); arch != QStringLiteral("x64")) {
        outcome.message = QStringLiteral("目标为 %1，内联跳转补丁只支持 x64 目标。").arg(arch);
        return outcome;
    }

    // FF 25 00 00 00 00  -> jmp qword ptr [rip+0]
    // 紧跟 8 字节绝对地址
    QByteArray patch;
    patch.append(char(0xFF));
    patch.append(char(0x25));
    patch.append(QByteArray(4, 0));
    for (int i = 0; i < 8; ++i)
        patch.append(char((destination >> (i * 8)) & 0xFF));

    outcome = writeRemoteCode(pid, address, patch);
    if (outcome.ok)
        outcome.message = QStringLiteral("已安装内联跳转：0x%1 → 0x%2（原字节已备份，可回滚）")
                              .arg(address, 0, 16)
                              .arg(destination, 0, 16);
    return outcome;
}

bool restoreRemoteCode(quint32 pid, quint64 address, const QByteArray& original, QString* error)
{
    const PatchOutcome outcome = writeRemoteCode(pid, address, original);
    if (!outcome.ok && error)
        *error = outcome.message;
    return outcome.ok;
}

} // namespace Sn

