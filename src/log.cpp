#include "log.hpp"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace logging {
namespace {
HANDLE file = INVALID_HANDLE_VALUE;
std::mutex mutex;
std::atomic<sink_fn> active_sink{nullptr};
} // namespace

void open() {
  std::lock_guard lock(mutex);
  wchar_t exe[MAX_PATH]{};
  const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    return;
  }
  std::wstring path{exe};
  const size_t slash = path.find_last_of(L'\\');
  if (slash != std::wstring::npos) {
    path.resize(slash + 1);
  }
  path += L"bo1-client.log";
  file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                     nullptr);
}

void set_sink(const sink_fn sink) { active_sink.store(sink, std::memory_order_release); }

void write(const char *format, ...) {
  char text[1024];
  va_list args;
  va_start(args, format);
  int length = std::vsnprintf(text, sizeof(text) - 3, format, args);
  va_end(args);
  if (length < 0) {
    return;
  }
  if (length > static_cast<int>(sizeof(text)) - 3) {
    length = static_cast<int>(sizeof(text)) - 3;
  }
  text[length] = '\0';

  if (const sink_fn sink = active_sink.load(std::memory_order_acquire)) {
    sink(text);
  }

  std::lock_guard lock(mutex);
  if (file == INVALID_HANDLE_VALUE) {
    return;
  }
  text[length++] = '\r';
  text[length++] = '\n';
  DWORD written = 0;
  WriteFile(file, text, static_cast<DWORD>(length), &written, nullptr);
}

void write_raw(const char *text) {
  if (!text || !*text) {
    return;
  }
  if (const sink_fn sink = active_sink.load(std::memory_order_acquire)) {
    sink(text);
  }
  std::lock_guard lock(mutex);
  if (file == INVALID_HANDLE_VALUE) {
    return;
  }
  DWORD written = 0;
  WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
}
} // namespace logging
