#include "diagnostics/CrashDump.h"
#include "core/ThreadName.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QRegularExpression>

#include <algorithm>
#include <exception>
#include <string>

#include <dbghelp.h>
#include <winternl.h>

namespace
{
using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION,
                                          PMINIDUMP_CALLBACK_INFORMATION);
// Straight system calls. Their Win32 wrappers allocate from the process heap,
// whose lock a heap corruption leaves taken for good.
using NtCreateFileFn = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES,
                                        PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG,
                                        ULONG, PVOID, ULONG);
using NtQueryVirtualMemoryFn = NTSTATUS(NTAPI*)(HANDLE, PVOID, int, PVOID, SIZE_T, PSIZE_T);
using NtQueryInformationThreadFn = NTSTATUS(NTAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
using RtlDosPathNameToNtPathNameFn = BOOLEAN(NTAPI*)(PCWSTR, PUNICODE_STRING, PWSTR*, PVOID);
using RtlFreeUnicodeStringFn = VOID(NTAPI*)(PUNICODE_STRING);
constexpr int kMemoryMappedFileName = 2;   // MEMORY_INFORMATION_CLASS
constexpr int kThreadNameInformation = 38;   // THREADINFOCLASS

// Stacks, thread state and the memory those stacks point at: enough to read a
// crash, typically a few MiB at most. Never full process memory - captured
// frames and user data must not land in a file the user may share.
constexpr MINIDUMP_TYPE kDumpType = MINIDUMP_TYPE(
    MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory);

// "gamehq-crash-" + 8 + "-" + 6 + "-" + up to 10 + ".dmp" + NUL.
constexpr std::size_t kMaxFileNameChars = 64;
// Logs folder path, '\\' and the file name. A longer directory skips dumps.
constexpr std::size_t kMaxPathChars = 1024;
// How long a crashing thread waits for the dump writer before the process
// continues dying anyway (a dump that deadlocks must not hang the crash).
// The window is frozen meanwhile; a dump that works takes well under a second.
constexpr DWORD kDumpTimeoutMs = 10000;
constexpr DWORD kHeapCorruption = 0xC0000374;   // STATUS_HEAP_CORRUPTION
// Marks a dump written from std::terminate rather than a hardware exception.
constexpr DWORD kTerminateExceptionCode = 0xE0000001;

// Everything below is prepared by install() so the crash path only reads it.
wchar_t g_directory[kMaxPathChars] = {};
std::size_t g_directoryLength = 0;
char g_version[64] = {};
MiniDumpWriteDumpFn g_writeDump = nullptr;
NtCreateFileFn g_createFile = nullptr;
NtQueryVirtualMemoryFn g_queryMemory = nullptr;
NtQueryInformationThreadFn g_queryThread = nullptr;
HANDLE g_requestEvent = nullptr;
HANDLE g_doneEvent = nullptr;
EXCEPTION_POINTERS* volatile g_exception = nullptr;
volatile DWORD g_crashThreadId = 0;
volatile LONG g_dumpStarted = 0;
LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;
std::terminate_handler g_previousTerminate = nullptr;
bool g_installed = false;

bool appendText(wchar_t* out, std::size_t capacity, std::size_t& used, const wchar_t* text)
{
    for (; *text; ++text) {
        if (used + 1 >= capacity)
            return false;
        out[used++] = *text;
    }
    out[used] = L'\0';
    return true;
}

bool appendNumber(wchar_t* out, std::size_t capacity, std::size_t& used,
                  unsigned long value, int minDigits)
{
    wchar_t digits[12];
    int count = 0;
    do {
        digits[count++] = wchar_t(L'0' + value % 10);
        value /= 10;
    } while (value != 0 && count < 10);
    while (count < minDigits && count < 10)
        digits[count++] = L'0';
    if (used + std::size_t(count) + 1 > capacity)
        return false;
    while (count > 0)
        out[used++] = digits[--count];
    out[used] = L'\0';
    return true;
}

// Text for the crash record, built in place: nothing here allocates.
class Text
{
public:
    explicit Text(HANDLE file) : m_file(file) {}
    ~Text() { flush(); }

    Text& operator<<(const char* text)
    {
        while (*text)
            put(*text++);
        return *this;
    }
    Text& wide(const wchar_t* text, std::size_t length)
    {
        for (std::size_t i = 0; i < length; ++i)
            put(text[i] >= 0x20 && text[i] < 0x7F ? char(text[i]) : '?');
        return *this;
    }
    Text& number(unsigned long long value, unsigned base, int minDigits = 1)
    {
        char digits[24];
        int count = 0;
        do {
            digits[count++] = "0123456789abcdef"[value % base];
            value /= base;
        } while (value != 0);
        while (count < minDigits)
            digits[count++] = '0';
        while (count > 0)
            put(digits[--count]);
        return *this;
    }
    Text& hex(unsigned long long value) { return (*this << "0x").number(value, 16); }

    void flush()
    {
        DWORD written = 0;
        if (m_used)
            WriteFile(m_file, m_buffer, DWORD(m_used), &written, nullptr);
        m_used = 0;
    }

private:
    void put(char c)
    {
        if (m_used == sizeof(m_buffer))
            flush();
        m_buffer[m_used++] = c;
    }

    HANDLE m_file;
    std::size_t m_used = 0;
    char m_buffer[1024];
};

// "module.dll+0x1234", or the bare address when no module owns it. The module's
// folder is left out: it may contain the user's name.
void writeAddress(Text& out, DWORD64 address)
{
    MEMORY_BASIC_INFORMATION region = {};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(address), &region, sizeof(region)) == 0
        || region.Type != MEM_IMAGE) {
        out.hex(address) << " (no module)";
        return;
    }
    struct {
        UNICODE_STRING name;
        wchar_t text[600];
    } mapped = {};
    SIZE_T size = 0;
    if (!g_queryMemory
        || g_queryMemory(GetCurrentProcess(), region.AllocationBase, kMemoryMappedFileName,
                         &mapped, sizeof(mapped) - sizeof(wchar_t), &size) < 0
        || !mapped.name.Buffer) {
        out << "unknown module";
    } else {
        const wchar_t* const end = mapped.name.Buffer + mapped.name.Length / sizeof(wchar_t);
        const wchar_t* start = end;
        while (start != mapped.name.Buffer && start[-1] != L'\\')
            --start;
        out.wide(start, std::size_t(end - start));
    }
    (out << "+").hex(address - reinterpret_cast<DWORD64>(region.AllocationBase));
}

void writeThread(Text& out, DWORD threadId)
{
    (out << "thread: ").number(threadId, 10);
    const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, threadId);
    if (!thread)
        return;
    struct {
        UNICODE_STRING name;
        wchar_t text[128];
    } info = {};
    ULONG size = 0;
    if (g_queryThread
        && g_queryThread(thread, kThreadNameInformation, &info, sizeof(info), &size) >= 0
        && info.name.Buffer)
        (out << " ").wide(info.name.Buffer, info.name.Length / sizeof(wchar_t));
    CloseHandle(thread);
}

// The crashed thread waits in requestDump() while this runs, so its stack holds still.
void writeStack(Text& out, const CONTEXT& crashed)
{
#if defined(_M_X64) || defined(__x86_64__)
    MEMORY_BASIC_INFORMATION stack = {};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(crashed.Rsp), &stack, sizeof(stack)) == 0)
        return;
    const DWORD64 end = reinterpret_cast<DWORD64>(stack.BaseAddress) + stack.RegionSize;
    CONTEXT context = crashed;
    for (int frame = 0; frame < 64 && context.Rip; ++frame) {
        (out << "  ").number(unsigned(frame), 10, 2) << " ";
        writeAddress(out, context.Rip);
        out << "\r\n";
        out.flush();   // what is known so far survives a damaged stack below
        const DWORD64 before = context.Rsp;
        if (before + sizeof(DWORD64) > end)
            return;
        DWORD64 base = 0;
        if (PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
            PVOID handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context,
                             &handlerData, &establisher, nullptr);
        } else {
            // A function without unwind data (or a jump into nowhere): its
            // return address is on top of the stack.
            context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
            context.Rsp += sizeof(DWORD64);
        }
        if (context.Rsp <= before || context.Rsp >= end)
            return;
    }
#else
    Q_UNUSED(out);
    Q_UNUSED(crashed);
#endif
}

void writeRecord(HANDLE file, const EXCEPTION_POINTERS* exception, DWORD threadId,
                 const SYSTEMTIME& now)
{
    Text out(file);
    out << "GameHQ " << g_version << " crash\r\ntime: ";
    (out.number(now.wYear, 10, 4) << "-").number(now.wMonth, 10, 2) << "-";
    (out.number(now.wDay, 10, 2) << " ").number(now.wHour, 10, 2) << ":";
    (out.number(now.wMinute, 10, 2) << ":").number(now.wSecond, 10, 2) << "\r\n";
    if (exception && exception->ExceptionRecord) {
        const EXCEPTION_RECORD& record = *exception->ExceptionRecord;
        (out << "exception: ").hex(record.ExceptionCode) << " at ";
        writeAddress(out, reinterpret_cast<DWORD64>(record.ExceptionAddress));
        out << "\r\n";
        if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
            const ULONG_PTR kind = record.ExceptionInformation[0];
            out << (kind == 0 ? "reading " : kind == 1 ? "writing " : "executing ");
            out.hex(record.ExceptionInformation[1]) << "\r\n";
        }
    }
    writeThread(out, threadId);
    out << "\r\nstack:\r\n";
    out.flush();
    if (exception && exception->ContextRecord)
        writeStack(out, *exception->ContextRecord);
}

HANDLE createCrashFile(const SYSTEMTIME& now, const wchar_t* extension)
{
    static wchar_t path[kMaxPathChars + kMaxFileNameChars];   // one writer thread
    std::size_t used = g_directoryLength;
    std::copy(g_directory, g_directory + g_directoryLength + 1, path);
    if (!appendText(path, sizeof(path) / sizeof(path[0]), used, L"\\")
        || !CrashDump::formatFileName(path + used, sizeof(path) / sizeof(path[0]) - used, now,
                                      GetCurrentProcessId(), extension))
        return nullptr;
    UNICODE_STRING name;
    name.Buffer = path;
    name.Length = USHORT(wcslen(path) * sizeof(wchar_t));
    name.MaximumLength = USHORT(name.Length + sizeof(wchar_t));
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    IO_STATUS_BLOCK status = {};
    HANDLE file = nullptr;
    const NTSTATUS result = g_createFile(&file, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
                                         &attributes, &status, nullptr, FILE_ATTRIBUTE_NORMAL, 0,
                                         FILE_OVERWRITE_IF,
                                         FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                                         nullptr, 0);
    return result >= 0 ? file : nullptr;
}

// Runs on the dump writer thread (normal stack, even after a stack overflow).
void writeCrash(EXCEPTION_POINTERS* exception, DWORD threadId)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    if (const HANDLE file = createCrashFile(now, L".txt")) {
        writeRecord(file, exception, threadId, now);
        CloseHandle(file);
    }
    if (!g_writeDump)
        return;
    const HANDLE file = createCrashFile(now, L".dmp");
    if (!file)
        return;
    MINIDUMP_EXCEPTION_INFORMATION info;
    info.ThreadId = threadId;
    info.ExceptionPointers = exception;
    info.ClientPointers = FALSE;
    g_writeDump(GetCurrentProcess(), GetCurrentProcessId(), file, kDumpType,
                exception ? &info : nullptr, nullptr, nullptr);
    CloseHandle(file);
}

DWORD WINAPI dumpWriterThread(LPVOID)
{
    nameCurrentThread(L"GameHQ crash dump");
    WaitForSingleObject(g_requestEvent, INFINITE);
    writeCrash(g_exception, g_crashThreadId);
    SetEvent(g_doneEvent);
    return 0;
}

// Only the first crash writes a dump; a second one (another thread, or the
// writer itself failing) just continues dying.
void requestDump(EXCEPTION_POINTERS* exception)
{
    if (InterlockedCompareExchange(&g_dumpStarted, 1, 0) != 0)
        return;
    g_exception = exception;
    g_crashThreadId = GetCurrentThreadId();
    SetEvent(g_requestEvent);
    WaitForSingleObject(g_doneEvent, kDumpTimeoutMs);
}

LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS* exception)
{
    requestDump(exception);
    // The MinGW runtime registers its own filter before main(); keep its
    // behaviour (and Windows Error Reporting after it) unchanged.
    if (g_previousFilter)
        return g_previousFilter(exception);
    return EXCEPTION_CONTINUE_SEARCH;
}

// Windows ends the process on heap corruption without asking the filter above;
// a vectored handler is the only one that sees it.
LONG CALLBACK heapCorruptionHandler(EXCEPTION_POINTERS* exception)
{
    if (exception->ExceptionRecord->ExceptionCode == kHeapCorruption)
        requestDump(exception);
    return EXCEPTION_CONTINUE_SEARCH;
}

// An uncaught C++ exception ends in std::terminate -> abort(), which never
// reaches the exception filter. Record the terminating thread's context so
// the dump still shows where it happened.
[[noreturn]] void terminateHandler()
{
    CONTEXT context;
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record = {};
    record.ExceptionCode = kTerminateExceptionCode;
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
#if defined(_M_X64) || defined(__x86_64__)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Rip);
#endif
    EXCEPTION_POINTERS pointers = {&record, &context};
    requestDump(&pointers);
    if (g_previousTerminate)
        g_previousTerminate();
    std::abort();
}

const QRegularExpression& crashFileName()
{
    static const QRegularExpression pattern(
        QStringLiteral("^(gamehq-crash-[0-9]{8}-[0-9]{6}-[0-9]{1,10})\\.(dmp|txt)$"));
    return pattern;
}

void pruneDumps(const QString& logsDir)
{
    QDir dir(logsDir);
    // Room is left for this session's crash, so the files of at most
    // kRetainedDumps crashes ever exist.
    const QStringList names = dir.entryList(QDir::Files);
    const QStringList old = CrashDump::namesToPrune(names, CrashDump::kRetainedDumps - 1);
    for (const QString& name : old) {
        if (!QFile::remove(dir.filePath(name)))
            qWarning().noquote() << "Crash dump: could not delete old" << name;
    }
    const QStringList all = CrashDump::namesToPrune(names, 0);
    if (!all.isEmpty()) {
        qInfo().noquote() << "Crash files kept locally:" << all.size() - old.size()
                          << "- newest" << all.first();
    }
}

bool ntPath(const std::wstring& directory)
{
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto find = [ntdll](const char* name) {
        return reinterpret_cast<void*>(GetProcAddress(ntdll, name));
    };
    g_createFile = reinterpret_cast<NtCreateFileFn>(find("NtCreateFile"));
    g_queryMemory = reinterpret_cast<NtQueryVirtualMemoryFn>(find("NtQueryVirtualMemory"));
    g_queryThread = reinterpret_cast<NtQueryInformationThreadFn>(find("NtQueryInformationThread"));
    const auto convert = reinterpret_cast<RtlDosPathNameToNtPathNameFn>(
        find("RtlDosPathNameToNtPathName_U"));
    const auto release = reinterpret_cast<RtlFreeUnicodeStringFn>(find("RtlFreeUnicodeString"));
    UNICODE_STRING path = {};
    if (!g_createFile || !convert || !release
        || !convert(directory.c_str(), &path, nullptr, nullptr))
        return false;
    const std::size_t length = path.Length / sizeof(wchar_t);
    const bool fits = length > 0 && length < kMaxPathChars - kMaxFileNameChars;
    if (fits) {
        std::copy(path.Buffer, path.Buffer + length, g_directory);
        g_directory[length] = L'\0';
        g_directoryLength = length;
    }
    release(&path);
    return fits;
}
} // namespace

namespace CrashDump
{
bool formatFileName(wchar_t* out, std::size_t capacity, const SYSTEMTIME& time,
                    DWORD processId, const wchar_t* extension)
{
    if (!out || capacity == 0)
        return false;
    std::size_t used = 0;
    out[0] = L'\0';
    return appendText(out, capacity, used, L"gamehq-crash-")
        && appendNumber(out, capacity, used, time.wYear, 4)
        && appendNumber(out, capacity, used, time.wMonth, 2)
        && appendNumber(out, capacity, used, time.wDay, 2)
        && appendText(out, capacity, used, L"-")
        && appendNumber(out, capacity, used, time.wHour, 2)
        && appendNumber(out, capacity, used, time.wMinute, 2)
        && appendNumber(out, capacity, used, time.wSecond, 2)
        && appendText(out, capacity, used, L"-")
        && appendNumber(out, capacity, used, processId, 1)
        && appendText(out, capacity, used, extension);
}

bool isDumpFileName(const QString& name)
{
    const QRegularExpressionMatch match = crashFileName().match(name);
    return match.hasMatch() && match.capturedView(2) == QLatin1String("dmp");
}

QStringList namesToPrune(const QStringList& names, int keep)
{
    struct File {
        QString name;
        QString crash;   // the name without its extension: one crash, two files
    };
    QList<File> files;
    for (const QString& name : names) {
        const QRegularExpressionMatch match = crashFileName().match(name);
        if (match.hasMatch())
            files.append({name, match.captured(1)});
    }
    // Newest first: by timestamp, then by process id (several crashes in one
    // second). The process id has no fixed width, so compare it numerically.
    constexpr qsizetype kStampAt = 13;  // after "gamehq-crash-"
    constexpr qsizetype kStampLength = 15;
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) {
        const int stamp = QStringView(a.crash).mid(kStampAt, kStampLength)
                              .compare(QStringView(b.crash).mid(kStampAt, kStampLength));
        if (stamp != 0)
            return stamp > 0;
        const qsizetype pidAt = kStampAt + kStampLength + 1;
        const qulonglong aPid = QStringView(a.crash).mid(pidAt).toULongLong();
        const qulonglong bPid = QStringView(b.crash).mid(pidAt).toULongLong();
        return aPid != bPid ? aPid > bPid : a.name < b.name;
    });
    QStringList old;
    int crashes = 0;
    for (qsizetype i = 0; i < files.size(); ++i) {
        if (i == 0 || files[i].crash != files[i - 1].crash)
            ++crashes;
        if (crashes > keep)
            old.append(files[i].name);
    }
    return keep >= 0 ? old : QStringList{};
}

void install(const QString& logsDir, const QString& version)
{
    if (g_installed)
        return;
    g_installed = true;

    pruneDumps(logsDir);

    const std::wstring directory = QDir::toNativeSeparators(logsDir).toStdWString();
    if (directory.empty() || !ntPath(directory)) {
        qWarning() << "Crash dump: logs folder path not usable, dumps disabled";
        return;
    }
    const QByteArray versionText = version.toLatin1().left(qsizetype(sizeof(g_version)) - 1);
    std::copy(versionText.begin(), versionText.end(), g_version);

    // System32 only: the process search path excludes the CWD and PATH, and
    // this makes the intent explicit (core/DllSearchPolicy.h).
    const HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr,
                                           LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dbghelp) {
        g_writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(
            reinterpret_cast<void*>(GetProcAddress(dbghelp, "MiniDumpWriteDump")));
    }
    if (!g_writeDump)
        qWarning() << "Crash dump: dbghelp.dll unavailable, only the text record is written";

    // The files are written by their own idle thread: a crashing thread may
    // have no stack left (stack overflow) and cannot safely start one then.
    g_requestEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE worker = (g_requestEvent && g_doneEvent)
        ? CreateThread(nullptr, 0, dumpWriterThread, nullptr, 0, nullptr)
        : nullptr;
    if (!worker) {
        qWarning() << "Crash dump: writer thread unavailable, dumps disabled";
        return;
    }
    CloseHandle(worker);

    g_previousFilter = SetUnhandledExceptionFilter(unhandledExceptionFilter);
    AddVectoredExceptionHandler(0, heapCorruptionHandler);
    g_previousTerminate = std::set_terminate(terminateHandler);
}
} // namespace CrashDump
