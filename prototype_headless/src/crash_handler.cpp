#include "crash_handler.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace bridge {
namespace crash {
namespace {

const wchar_t* kLogPath = L"prototype_crash.log";

volatile LONG g_busy = 0;    // re-entrancy guard (reset after each report)
HANDLE g_log = INVALID_HANDLE_VALUE;

// A review, 11-29: every first-chance fault process-wide lands here, the ones a __try catches too, so the
// log is capped: at most this many reports a session, and none once the file is this big.
constexpr LONG kMaxReports = 32;
constexpr LONGLONG kMaxLogBytes = 4 * 1024 * 1024;
volatile LONG g_reports = 0;

struct Range { std::uintptr_t lo; std::uintptr_t hi; };
constexpr int kMaxRanges = 16;   // was 8: the probes in prototype_d3d9 and prototype_recon fill that (a review, 11-29)
Range g_ignore[kMaxRanges] = {};
int g_ignoreCount = 0;
std::uintptr_t g_selfBase = 0;
std::uintptr_t g_engineBase = 0;

typedef PVOID(WINAPI* RtlPcToFileHeaderFn)(PVOID PcValue, PVOID* BaseOfImage);
RtlPcToFileHeaderFn g_pcToFileHeader = nullptr;

char* appendStr(char* p, char* end, const char* s) {
    while (*s != '\0' && p < end) *p++ = *s++;
    return p;
}

char* appendHex(char* p, char* end, std::uint32_t v) {
    static const char kHex[] = "0123456789ABCDEF";
    char tmp[9];
    for (int i = 0; i < 8; ++i) tmp[i] = kHex[(v >> (28 - 4 * i)) & 0xF];
    tmp[8] = '\0';
    int s = 0;
    while (s < 7 && tmp[s] == '0') ++s;
    return appendStr(p, end, tmp + s);
}

char* appendDec(char* p, char* end, std::uint32_t v) {
    char rev[11];
    int n = 0;
    if (v == 0) rev[n++] = '0';
    while (v > 0 && n < 10) { rev[n++] = static_cast<char>('0' + (v % 10)); v /= 10; }
    char tmp[12];
    int i = 0;
    while (n > 0) tmp[i++] = rev[--n];
    tmp[i] = '\0';
    return appendStr(p, end, tmp);
}

// Appends "name+0xRVA" for an address that lives inside a loaded module, or
// "0xADDR" when it does not. Returns the module base (0 if none).
std::uintptr_t describeAddr(char*& p, char* end, std::uintptr_t addr) {
    if (addr == 0) { p = appendStr(p, end, "0"); return 0; }
    PVOID base = nullptr;
    if (g_pcToFileHeader != nullptr) g_pcToFileHeader(reinterpret_cast<PVOID>(addr), &base);
    if (base == nullptr) {
        p = appendStr(p, end, "0x");
        p = appendHex(p, end, static_cast<std::uint32_t>(addr));
        return 0;
    }
    static char name[MAX_PATH];   // static: only the handler calls this, one report at a time (g_busy)
    DWORD n = GetModuleFileNameA(reinterpret_cast<HMODULE>(base), name, MAX_PATH);
    const char* shortName = name;
    if (n > 0) {
        for (DWORD i = 0; i < n; ++i) {
            if (name[i] == '\\' || name[i] == '/') shortName = name + i + 1;
        }
    } else {
        shortName = "?";
    }
    p = appendStr(p, end, shortName);
    p = appendStr(p, end, "+0x");
    p = appendHex(p, end, static_cast<std::uint32_t>(addr - reinterpret_cast<std::uintptr_t>(base)));
    return reinterpret_cast<std::uintptr_t>(base);
}

void flush(char* buf, char* p) {
    if (g_log == INVALID_HANDLE_VALUE || p <= buf) return;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(g_log, &size) && size.QuadPart >= kMaxLogBytes) return;
    DWORD written = 0;
    SetFilePointer(g_log, 0, nullptr, FILE_END);
    WriteFile(g_log, buf, static_cast<DWORD>(p - buf), &written, nullptr);
    FlushFileBuffers(g_log);
}

void addRange(const void* begin, std::size_t len) {
    if (begin == nullptr || len == 0) return;
    const std::uintptr_t lo = reinterpret_cast<std::uintptr_t>(begin);
    const std::uintptr_t hi = lo + len;
    for (int i = 0; i < g_ignoreCount; ++i) {
        if (g_ignore[i].lo == lo && g_ignore[i].hi == hi) return;
    }
    if (g_ignoreCount < kMaxRanges) {
        g_ignore[g_ignoreCount].lo = lo;
        g_ignore[g_ignoreCount].hi = hi;
        ++g_ignoreCount;
    }
}

LONG CALLBACK Handler(PEXCEPTION_POINTERS info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_IN_PAGE_ERROR) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0) return EXCEPTION_CONTINUE_SEARCH;

#if defined(_M_IX86)
    const CONTEXT* c = info->ContextRecord;
    // Expected SEH probes (readU32At/readElements): skip without logging.
    for (int i = 0; i < g_ignoreCount; ++i) {
        if (c->Eip >= g_ignore[i].lo && c->Eip < g_ignore[i].hi) {
            InterlockedExchange(&g_busy, 0);
            return EXCEPTION_CONTINUE_SEARCH;
        }
    }
    if (g_reports >= kMaxReports) {
        InterlockedExchange(&g_busy, 0);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    InterlockedIncrement(&g_reports);
    // Static, not on the faulting thread's stack (a review, 11-29: 16 KiB there, also for a stack
    // overflow). Reports are serialised by g_busy.
    static char buf[16384];
    char* p = buf;
    char* end = buf + sizeof(buf) - 64;

    p = appendStr(p, end, "\n==== CRASH code=0x");
    p = appendHex(p, end, code);
    p = appendStr(p, end, " tid=0x");
    p = appendHex(p, end, GetCurrentThreadId());
    p = appendStr(p, end, " tick=");
    p = appendDec(p, end, static_cast<std::uint32_t>(GetTickCount64()));
    p = appendStr(p, end, " ====\n  exceptionAddress=");
    describeAddr(p, end, reinterpret_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionAddress));
    if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
        p = appendStr(p, end, "  access=");
        p = appendStr(p, end, info->ExceptionRecord->ExceptionInformation[0] == 0 ? "read" : "write");
        p = appendStr(p, end, " faultAddr=");
        describeAddr(p, end, static_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionInformation[1]));
    }
    p = appendStr(p, end, "\n  EIP=");
    describeAddr(p, end, c->Eip);
    p = appendStr(p, end, "  ESP=0x");
    p = appendHex(p, end, c->Esp);
    p = appendStr(p, end, "  EBP=0x");
    p = appendHex(p, end, c->Ebp);
    p = appendStr(p, end, "\n  EAX=0x");
    p = appendHex(p, end, c->Eax);
    p = appendStr(p, end, " EBX=0x");
    p = appendHex(p, end, c->Ebx);
    p = appendStr(p, end, " ECX=0x");
    p = appendHex(p, end, c->Ecx);
    p = appendStr(p, end, " EDX=0x");
    p = appendHex(p, end, c->Edx);
    p = appendStr(p, end, " ESI=0x");
    p = appendHex(p, end, c->Esi);
    p = appendStr(p, end, " EDI=0x");
    p = appendHex(p, end, c->Edi);
    p = appendStr(p, end, "\n");

    // Scan the faulting thread's stack. ContextRecord->Esp points at the faulting
    // frame; walk upward until the committed region ends or the buffer fills.
    MEMORY_BASIC_INFORMATION mbi{};
    const std::uintptr_t sp = c->Esp;
    std::size_t safe = 0;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(sp), &mbi, sizeof(mbi)) != 0 &&
        mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_GUARD)) {
        const std::uintptr_t regionEnd =
            reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (regionEnd > sp) safe = static_cast<std::size_t>(regionEnd - sp);
    }
    const std::size_t want = safe < 0x400 ? safe : 0x400;  // 256 dwords
    const std::size_t count = want / 4;
    p = appendStr(p, end, "  stack (Esp+0x0 .. Esp+0x");
    p = appendHex(p, end, static_cast<std::uint32_t>(count * 4));
    p = appendStr(p, end, "):\n");
    const std::uint32_t* stackWords = reinterpret_cast<const std::uint32_t*>(sp);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uintptr_t word = stackWords[i];
        p = appendStr(p, end, "   +0x");
        p = appendHex(p, end, static_cast<std::uint32_t>(i * 4));
        p = appendStr(p, end, " = 0x");
        p = appendHex(p, end, static_cast<std::uint32_t>(word));
        if (word >= 0x10000) {
            p = appendStr(p, end, "  ");
            describeAddr(p, end, word);
        }
        p = appendStr(p, end, "\n");
        if (p > end - 128) break;
    }
    flush(buf, p);
#endif

    InterlockedExchange(&g_busy, 0);
    return EXCEPTION_CONTINUE_SEARCH;  // let the normal handler (and WER) proceed
}

}  // namespace

void install() {
    if (g_log == INVALID_HANDLE_VALUE) {
        g_log = CreateFileW(kLogPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&install), &self);
    g_selfBase = reinterpret_cast<std::uintptr_t>(self);
    g_engineBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleA("prototypeenginef.dll"));
    if (g_pcToFileHeader == nullptr) {
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        if (ntdll != nullptr) {
            g_pcToFileHeader = reinterpret_cast<RtlPcToFileHeaderFn>(
                GetProcAddress(ntdll, "RtlPcToFileHeader"));
        }
    }
    AddVectoredExceptionHandler(1, &Handler);
}

void addIgnoredRange(const void* begin, std::size_t len) { addRange(begin, len); }

}  // namespace crash
}  // namespace bridge
