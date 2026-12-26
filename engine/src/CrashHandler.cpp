#include "CrashHandler.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <mutex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace openck {
namespace CrashHandler {
namespace {

constexpr size_t kContextFieldCap = 256;
constexpr size_t kMaxLogPathChars = 1024;
constexpr size_t kCrashReportBufCap = 2048;

struct ContextSlot {
    char plugin[kContextFieldCap] = {};
    char cell[kContextFieldCap] = {};
    char glRenderer[kContextFieldCap] = {};
};

ContextSlot g_slots[2];
std::atomic<int> g_activeSlot{0};
std::mutex g_contextWriteMutex;

#ifdef _WIN32
wchar_t g_logPathW[kMaxLogPathChars] = {};
std::atomic<bool> g_installed{false};
#endif

void CopyFixed(char *dst, size_t dstSize, const char *src)
{
    if (dstSize == 0)
        return;
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < dstSize && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

const char *NonEmptyOrDefault(const char *s, const char *fallback)
{
    return (s != nullptr && s[0] != '\0') ? s : fallback;
}

const char *ExceptionCodeName(unsigned long code)
{
    switch (code) {
    case 0xC0000005UL: return "ACCESS_VIOLATION";
    case 0xC0000006UL: return "IN_PAGE_ERROR";
    case 0xC000001DUL: return "ILLEGAL_INSTRUCTION";
    case 0xC000008CUL: return "ARRAY_BOUNDS_EXCEEDED";
    case 0xC000008DUL: return "FLT_DENORMAL_OPERAND";
    case 0xC000008EUL: return "FLT_DIVIDE_BY_ZERO";
    case 0xC000008FUL: return "FLT_INEXACT_RESULT";
    case 0xC0000090UL: return "FLT_INVALID_OPERATION";
    case 0xC0000091UL: return "FLT_OVERFLOW";
    case 0xC0000092UL: return "FLT_STACK_CHECK";
    case 0xC0000093UL: return "FLT_UNDERFLOW";
    case 0xC0000094UL: return "INT_DIVIDE_BY_ZERO";
    case 0xC0000095UL: return "INT_OVERFLOW";
    case 0xC0000096UL: return "PRIV_INSTRUCTION";
    case 0xC00000FDUL: return "STACK_OVERFLOW";
    case 0xC0000409UL: return "STACK_BUFFER_OVERRUN";
    case 0x80000002UL: return "DATATYPE_MISALIGNMENT";
    case 0x80000003UL: return "BREAKPOINT";
    case 0x80000004UL: return "SINGLE_STEP";
    case 0xE06D7363UL: return "CXX_EXCEPTION";
    default: return "UNKNOWN_EXCEPTION";
    }
}

int FormatCrashReportInto(char *buf, size_t bufSize, unsigned long exceptionCode, const void *faultAddress,
                          const char *plugin, const char *cell, const char *glRenderer, const char *timestampUtc)
{
    if (buf == nullptr || bufSize == 0)
        return 0;
    const unsigned long long addrValue = static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(faultAddress));
    const int written = std::snprintf(
        buf, bufSize,
        "=== OpenCK Engine Crash Report ===\n"
        "Timestamp (UTC): %s\n"
        "Exception: %s (0x%08lX)\n"
        "Fault Address: 0x%016llX\n"
        "Plugin: %s\n"
        "Cell: %s\n"
        "GL Renderer: %s\n"
        "==================================\n",
        NonEmptyOrDefault(timestampUtc, "(unknown)"), ExceptionCodeName(exceptionCode), exceptionCode, addrValue,
        NonEmptyOrDefault(plugin, "(none)"), NonEmptyOrDefault(cell, "(none)"),
        NonEmptyOrDefault(glRenderer, "(unknown)"));
    if (written <= 0) {
        buf[0] = '\0';
        return 0;
    }
    if (static_cast<size_t>(written) >= bufSize)
        return static_cast<int>(bufSize - 1);
    return written;
}

#ifdef _WIN32
void BuildDefaultLogPathW(wchar_t *outPath, size_t outCap)
{
    if (outPath == nullptr || outCap == 0)
        return;
    outPath[0] = L'\0';
    const wchar_t kLeaf[] = L"openck_engine_crash.log";
    constexpr size_t kLeafLen = (sizeof(kLeaf) / sizeof(kLeaf[0])) - 1;

    wchar_t exePath[kMaxLogPathChars] = {};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(kMaxLogPathChars - 1));
    if (len == 0 || len >= kMaxLogPathChars - 1) {
        if (kLeafLen < outCap)
            std::wmemcpy(outPath, kLeaf, kLeafLen + 1);
        return;
    }
    exePath[len] = L'\0';

    size_t slashPos = len;
    while (slashPos > 0 && exePath[slashPos - 1] != L'\\' && exePath[slashPos - 1] != L'/')
        --slashPos;

    if (slashPos + kLeafLen + 1 > outCap) {
        if (kLeafLen < outCap)
            std::wmemcpy(outPath, kLeaf, kLeafLen + 1);
        return;
    }
    if (slashPos > 0)
        std::wmemcpy(outPath, exePath, slashPos);
    std::wmemcpy(outPath + slashPos, kLeaf, kLeafLen + 1);
}

LONG WINAPI UnhandledExceptionFilterCallback(EXCEPTION_POINTERS *info)
{
    if (g_logPathW[0] != L'\0') {
        SYSTEMTIME st{};
        GetSystemTime(&st);
        char timestamp[32] = {};
        std::snprintf(timestamp, sizeof(timestamp), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                      static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
                      static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
                      static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond));

        unsigned long code = 0;
        const void *faultAddr = nullptr;
        if (info != nullptr && info->ExceptionRecord != nullptr) {
            code = static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode);
            faultAddr = info->ExceptionRecord->ExceptionAddress;
        }

        const ContextSlot &ctx = g_slots[g_activeSlot.load(std::memory_order_acquire)];
        char report[kCrashReportBufCap] = {};
        const int reportLen = FormatCrashReportInto(report, sizeof(report), code, faultAddr, ctx.plugin, ctx.cell,
                                                    ctx.glRenderer, timestamp);
        if (reportLen > 0) {
            HANDLE file = CreateFileW(g_logPathW, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                DWORD bytesWritten = 0;
                WriteFile(file, report, static_cast<DWORD>(reportLen), &bytesWritten, nullptr);
                CloseHandle(file);
            }
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

} // namespace

void Install(const std::string &logPath)
{
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(g_contextWriteMutex);
    if (!logPath.empty()) {
        const int wideLen = MultiByteToWideChar(CP_UTF8, 0, logPath.c_str(), -1, g_logPathW,
                                                static_cast<int>(kMaxLogPathChars));
        if (wideLen <= 0) {
            g_logPathW[0] = L'\0';
            BuildDefaultLogPathW(g_logPathW, kMaxLogPathChars);
        } else {
            g_logPathW[kMaxLogPathChars - 1] = L'\0';
        }
    } else {
        BuildDefaultLogPathW(g_logPathW, kMaxLogPathChars);
    }
    SetUnhandledExceptionFilter(UnhandledExceptionFilterCallback);
    g_installed.store(true, std::memory_order_release);
#else
    (void)logPath;
#endif
}

void SetContext(const std::string &plugin, const std::string &cell, const std::string &glRenderer)
{
    std::lock_guard<std::mutex> lock(g_contextWriteMutex);
    const int current = g_activeSlot.load(std::memory_order_relaxed);
    const int next = 1 - current;
    CopyFixed(g_slots[next].plugin, kContextFieldCap, plugin.c_str());
    CopyFixed(g_slots[next].cell, kContextFieldCap, cell.c_str());
    CopyFixed(g_slots[next].glRenderer, kContextFieldCap, glRenderer.c_str());
    g_activeSlot.store(next, std::memory_order_release);
}

std::string FormatCrashReport(unsigned long exceptionCode, const void *faultAddress,
                              const std::string &plugin, const std::string &cell,
                              const std::string &glRenderer, const std::string &timestampUtc)
{
    const size_t needed = 256 + plugin.size() + cell.size() + glRenderer.size() + timestampUtc.size();
    std::string out(needed, '\0');
    const int len = FormatCrashReportInto(&out[0], out.size(), exceptionCode, faultAddress, plugin.c_str(),
                                          cell.c_str(), glRenderer.c_str(), timestampUtc.c_str());
    out.resize(static_cast<size_t>(len > 0 ? len : 0));
    return out;
}

} // namespace CrashHandler
} // namespace openck
