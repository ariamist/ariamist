#include "storage/diagnostics.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ariamist::diagnostics {
namespace {
std::filesystem::path report_path;
LPTOP_LEVEL_EXCEPTION_FILTER previous_filter = nullptr;

LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS* exception) {
  // No allocator, iostreams or application locks on the faulting thread.
  HANDLE file = CreateFileW(report_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file != INVALID_HANDLE_VALUE) {
    char line[] = "Ariamist " ARIAMIST_VERSION " unhandled SEH 0x00000000\r\n";
    DWORD code = exception->ExceptionRecord->ExceptionCode;
    for (int i = 0; i < 8; ++i, code >>= 4) line[sizeof(line) - 4 - i] = "0123456789ABCDEF"[code & 15];
    DWORD written = 0;
    WriteFile(file, line, sizeof(line) - 1, &written, nullptr);
    CloseHandle(file);
  }
  return previous_filter ? previous_filter(exception) : EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

void InstallWindowsExceptionHandler(const std::filesystem::path& directory) {
  report_path = directory / L"seh.log";
  previous_filter = SetUnhandledExceptionFilter(OnUnhandledException);
}
} // namespace ariamist::diagnostics
