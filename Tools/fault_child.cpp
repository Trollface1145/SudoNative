// SnFaultChild：故意制造故障的隔离子进程。
// 只用于 SudoNative 的「Not my fault」故障实验室：每种故障都在独立进程里发生，
// 崩溃、超时、泄漏都由宿主记录，宿主自身不受影响。
// 它不注入任何其它进程，不修改系统配置，退出即回收。

#include <windows.h>
#include <tlhelp32.h>

#include <intrin.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

HMODULE g_dbghelp = nullptr;
using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
MiniDumpWriteDumpFn g_miniDumpWrite = nullptr;

std::wstring g_kind;
std::wstring g_reportPath;
std::wstring g_dumpPath;

// 报告文件：崩溃时由本进程自报异常码 / 地址 / 模块偏移（同进程内数据，真实可信）。
void writeReportLine(HANDLE file, const char* text)
{
    DWORD written = 0;
    WriteFile(file, text, DWORD(std::strlen(text)), &written, nullptr);
}

std::string narrow(const std::wstring& text)
{
    if (text.empty())
        return std::string();
    const int need = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(size_t(need > 0 ? need - 1 : 0), '\0');
    if (need > 1)
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), need, nullptr, nullptr);
    return out;
}

std::string hex64(unsigned long long value)
{
    char buffer[32] = { 0 };
    std::snprintf(buffer, sizeof(buffer), "0x%llX", value);
    return std::string(buffer);
}

// 异常地址落在哪个模块里：用 Toolhelp 模块快照算「基址 + 偏移」。
void resolveModule(unsigned long long address, std::wstring* modulePath, unsigned long long* base,
                   unsigned long long* offset)
{
    *modulePath = std::wstring();
    *base = 0;
    *offset = 0;

    const DWORD self = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, self);
    if (snapshot == INVALID_HANDLE_VALUE)
        return;

    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry)) {
        do {
            const unsigned long long start = reinterpret_cast<unsigned long long>(entry.modBaseAddr);
            const unsigned long long end = start + entry.modBaseSize;
            if (address >= start && address < end) {
                *modulePath = entry.szExePath;
                *base = start;
                *offset = address - start;
                break;
            }
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
}

bool writeDump(const std::wstring& path)
{
    if (path.empty())
        return false;
    if (g_miniDumpWrite == nullptr)
        return false;

    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    // MINIDUMP_TYPE = MiniDumpNormal(0) | MiniDumpWithDataSegs(1) | MiniDumpWithHandleData(8)
    const BOOL ok = g_miniDumpWrite(GetCurrentProcess(), GetCurrentProcessId(), file, 0x00000009,
                                    nullptr, nullptr, nullptr);
    CloseHandle(file);
    return ok != FALSE;
}

LONG WINAPI vectorHandler(EXCEPTION_POINTERS* info)
{
    static bool entered = false;
    if (entered)
        return EXCEPTION_CONTINUE_SEARCH;
    entered = true;

    HANDLE file = CreateFileW(g_reportPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return EXCEPTION_CONTINUE_SEARCH;

    const DWORD code = info != nullptr && info->ExceptionRecord != nullptr
                           ? info->ExceptionRecord->ExceptionCode
                           : 0;
    const unsigned long long address = info != nullptr && info->ExceptionRecord != nullptr
                                           ? reinterpret_cast<unsigned long long>(
                                                 info->ExceptionRecord->ExceptionAddress)
                                           : 0;

    std::wstring module;
    unsigned long long base = 0;
    unsigned long long offset = 0;
    resolveModule(address, &module, &base, &offset);

    writeReportLine(file, ("kind=" + narrow(g_kind) + "\n").c_str());
    writeReportLine(file, ("exception=" + hex64(code) + "\n").c_str());
    writeReportLine(file, ("address=" + hex64(address) + "\n").c_str());
    writeReportLine(file, ("module=" + narrow(module) + "\n").c_str());
    writeReportLine(file, ("module_base=" + hex64(base) + "\n").c_str());
    writeReportLine(file, ("module_offset=" + hex64(offset) + "\n").c_str());
    writeReportLine(file, "source=self-reported (vectored exception handler)\n");

    if (writeDump(g_dumpPath))
        writeReportLine(file, ("dump=" + narrow(g_dumpPath) + "\n").c_str());
    else
        writeReportLine(file, "dump=\n");

    CloseHandle(file);
    return EXCEPTION_CONTINUE_SEARCH;   // 让异常继续走默认处理，退出码 = 异常码
}

void writeNormalReport(const char* note)
{
    HANDLE file = CreateFileW(g_reportPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    writeReportLine(file, ("kind=" + narrow(g_kind) + "\n").c_str());
    writeReportLine(file, "exception=0x0\n");
    writeReportLine(file, (std::string("note=") + note + "\n").c_str());
    CloseHandle(file);
}

// ---------------- 具体故障 ----------------
void faultNullPointer()
{
    volatile int* pointer = nullptr;
    *pointer = 1;   // 0xC0000005 访问冲突
}

void faultIllegalInstruction()
{
    __ud2();        // 0xC000001D 非法指令
}

void faultHeapOverflow()
{
    // 私有堆只保留 4 KB，越界写 64 KB 必然踩到未提交页
    HANDLE heap = HeapCreate(0, 0x1000, 0x1000);
    if (heap == nullptr)
        RaiseException(0xC0000017, 0, 0, nullptr);
    char* block = static_cast<char*>(HeapAlloc(heap, 0, 64));
    if (block == nullptr)
        RaiseException(0xC0000017, 0, 0, nullptr);
    std::memset(block, 0x41, 64 * 1024);   // 堆溢出
}

__declspec(noinline) int recurseIntoStackOverflow(int depth)
{
    volatile char padding[4096];
    padding[0] = char(depth);
    padding[sizeof(padding) - 1] = char(depth + 1);
    return recurseIntoStackOverflow(depth + 1) + padding[0];
}

void faultStackOverflow()
{
    recurseIntoStackOverflow(0);   // 0xC00000FD 栈溢出
}

void faultMemoryLeak()
{
    // 128 MB 上限，绝不无限吃内存：4 次 32 MB，写实每一页，随后正常退出
    for (int i = 0; i < 4; ++i) {
        void* block = VirtualAlloc(nullptr, 32u * 1024u * 1024u, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_READWRITE);
        if (block == nullptr)
            break;
        std::memset(block, 0x5A, 32u * 1024u * 1024u);
    }
    writeNormalReport("leaked 4 x 32 MB virtual blocks, never freed");
    Sleep(400);
}

void faultHandleLeak()
{
    for (int i = 0; i < 4000; ++i) {
        HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (handle == nullptr)
            break;
    }
    writeNormalReport("leaked up to 4000 event handles, never closed");
    Sleep(400);
}

DWORD WINAPI sleeperThread(void*)
{
    Sleep(INFINITE);
    return 0;
}

void faultThreadLeak()
{
    for (int i = 0; i < 200; ++i) {
        HANDLE thread = CreateThread(nullptr, 0, sleeperThread, nullptr, 0, nullptr);
        if (thread == nullptr)
            break;
        // 故意不关闭句柄、不结束线程
    }
    writeNormalReport("leaked up to 200 sleeping threads");
    Sleep(400);
}

CRITICAL_SECTION g_lockA;
CRITICAL_SECTION g_lockB;

DWORD WINAPI deadlockWorker(void*)
{
    EnterCriticalSection(&g_lockA);
    Sleep(120);
    EnterCriticalSection(&g_lockB);   // 与主线程相反顺序 → 死锁
    LeaveCriticalSection(&g_lockB);
    LeaveCriticalSection(&g_lockA);
    return 0;
}

void faultDeadlockWait()
{
    InitializeCriticalSection(&g_lockA);
    InitializeCriticalSection(&g_lockB);
    HANDLE thread = CreateThread(nullptr, 0, deadlockWorker, nullptr, 0, nullptr);
    if (thread == nullptr)
        RaiseException(0xC0000017, 0, 0, nullptr);
    EnterCriticalSection(&g_lockB);
    Sleep(220);
    EnterCriticalSection(&g_lockA);   // 永远等不到
    writeNormalReport("deadlock reached (should never be written)");
}

void faultDivideByZero()
{
    volatile int zero = 0;
    volatile int value = 100;
    volatile int result = value / zero;   // 0xC0000094 整数除零
    (void)result;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc < 3) {
        std::fwprintf(stderr, L"usage: SnFaultChild <kind> <report-path> [dump-path]\n");
        return 2;
    }
    g_kind = argv[1];
    g_reportPath = argv[2];
    g_dumpPath = argc > 3 ? argv[3] : std::wstring();

    g_dbghelp = LoadLibraryW(L"dbghelp.dll");
    if (g_dbghelp != nullptr) {
        g_miniDumpWrite = reinterpret_cast<MiniDumpWriteDumpFn>(
            reinterpret_cast<void*>(GetProcAddress(g_dbghelp, "MiniDumpWriteDump")));
    }
    AddVectoredExceptionHandler(1, vectorHandler);

    if (g_kind == L"null-pointer")
        faultNullPointer();
    else if (g_kind == L"illegal-instruction")
        faultIllegalInstruction();
    else if (g_kind == L"heap-overflow")
        faultHeapOverflow();
    else if (g_kind == L"stack-overflow")
        faultStackOverflow();
    else if (g_kind == L"memory-leak")
        faultMemoryLeak();
    else if (g_kind == L"handle-leak")
        faultHandleLeak();
    else if (g_kind == L"thread-leak")
        faultThreadLeak();
    else if (g_kind == L"deadlock-wait")
        faultDeadlockWait();
    else if (g_kind == L"divide-by-zero")
        faultDivideByZero();
    else {
        std::fwprintf(stderr, L"unknown fault kind: %ls\n", g_kind.c_str());
        return 2;
    }

    return 0;
}
