// OpenCK v4.0 M49: zero-Qt Win32 unhandled exception crash handler.
#pragma once

#include <string>

namespace openck {
namespace CrashHandler {

// Installs the process crash handler. When logPath is empty, defaults to
// <exeDir>/openck_engine_crash.log (resolved via GetModuleFileNameW on Windows).
// No-op on non-Windows platforms.
void Install(const std::string &logPath = std::string());

// Updates the diagnostic context emitted in crash reports. Safe to call from
// any thread; stores into fixed-size static double-buffered slots so the crash
// filter itself performs zero heap allocations and cannot deadlock.
void SetContext(const std::string &plugin, const std::string &cell, const std::string &glRenderer);

// Pure testable formatter for crash report text.
std::string FormatCrashReport(unsigned long exceptionCode, const void *faultAddress,
                              const std::string &plugin, const std::string &cell,
                              const std::string &glRenderer, const std::string &timestampUtc);

} // namespace CrashHandler
} // namespace openck
