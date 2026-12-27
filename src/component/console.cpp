#include "console.hpp"

#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"
#include "command.hpp"
#include "scheduler.hpp"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace console {
namespace {
HANDLE stdout_handle = INVALID_HANDLE_VALUE;
HANDLE stdin_handle = INVALID_HANDLE_VALUE;
std::mutex console_mutex;
std::atomic<bool> stop_input{false};
std::atomic<bool> commands_added{false};
bool console_allocated = false;
std::thread input_thread;

void (*original_conbuf_append)(const char *text) = nullptr;

void write_to_console(const char *line) {
  if (!line || !*line) {
    return;
  }
  std::lock_guard lock(console_mutex);
  if (stdout_handle == INVALID_HANDLE_VALUE) {
    return;
  }
  DWORD written = 0;
  const size_t len = std::strlen(line);
  WriteFile(stdout_handle, line, static_cast<DWORD>(len), &written, nullptr);
  if (len == 0 || line[len - 1] != '\n') {
    WriteFile(stdout_handle, "\r\n", 2, &written, nullptr);
  }
}

void conbuf_append_stub(const char *text) {
  if (text && *text) {
    logging::write_raw(text);
  }
  if (original_conbuf_append) {
    original_conbuf_append(text);
  }
}

void show(const engine::setting &setting) {
  char value[256] = "(another type)";
  switch (setting.type) {
  case engine::setting_type::boolean:
    std::snprintf(value, sizeof(value), "%d", setting.current.boolean);
    break;
  case engine::setting_type::integer:
    std::snprintf(value, sizeof(value), "%d", setting.current.integer);
    break;
  case engine::setting_type::decimal:
    std::snprintf(value, sizeof(value), "%g", static_cast<double>(setting.current.decimal));
    break;
  case engine::setting_type::string:
    std::snprintf(value, sizeof(value), "\"%s\"", setting.current.string ? setting.current.string : "");
    break;
  }
  logging::write("[console] %s = %s", setting.name, value);
}

int count_commands() {
  const engine::parts &parts = engine::find();
  int count = 0;
  for (const engine::command *cmd = parts.commands ? *parts.commands : nullptr; cmd; cmd = cmd->next) {
    ++count;
  }
  return count;
}

void client_info() {
  const engine::parts &parts = engine::find();
  const int settings = parts.setting_count ? *parts.setting_count : 0;
  logging::write("[console] bo1-client in %s: %d settings, %d commands", game::identify().name, settings,
                 count_commands());
}

void client_settings() {
  const char *filter = argument(1);
  const engine::parts &parts = engine::find();
  int shown = 0;
  for (int i = 0; parts.setting_count && i < *parts.setting_count; ++i) {
    const engine::setting &setting = *parts.settings[i];
    if (setting.name && std::strstr(setting.name, filter)) {
      show(setting);
      ++shown;
    }
  }
  logging::write("[console] %d settings shown", shown);
}

void client_commands() {
  const char *filter = argument(1);
  const engine::parts &parts = engine::find();
  int shown = 0;
  for (const engine::command *cmd = parts.commands ? *parts.commands : nullptr; cmd; cmd = cmd->next) {
    if (cmd->name && std::strstr(cmd->name, filter)) {
      logging::write("[console] cmd: %s", cmd->name);
      ++shown;
    }
  }
  logging::write("[console] %d commands shown", shown);
}

void client_quit() {
  logging::write("[console] exiting on client_quit");
  ExitProcess(0);
}

void run_autocmd_if_set() {
  char buf[2048]{};
  const DWORD len = GetEnvironmentVariableA("BO1_CLIENT_AUTOCMD", buf, sizeof(buf));
  if (len == 0 || len >= sizeof(buf)) {
    return;
  }
  logging::write("[console] running BO1_CLIENT_AUTOCMD: %s", buf);
  std::string_view remaining(buf, len);
  while (!remaining.empty()) {
    const size_t sep = remaining.find(';');
    std::string_view part = (sep == std::string_view::npos) ? remaining : remaining.substr(0, sep);
    while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) {
      part.remove_prefix(1);
    }
    while (!part.empty() && (part.back() == ' ' || part.back() == '\t')) {
      part.remove_suffix(1);
    }
    if (!part.empty()) {
      std::string cmd(part);
      run(cmd.c_str());
    }
    if (sep == std::string_view::npos) {
      break;
    }
    remaining.remove_prefix(sep + 1);
  }
}

void input_loop() {
  std::string line;
  char ch = 0;
  while (!stop_input.load(std::memory_order_acquire)) {
    DWORD read = 0;
    if (!ReadFile(stdin_handle, &ch, 1, &read, nullptr) || read == 0) {
      break;
    }
    if (ch == '\r') {
      continue;
    }
    if (ch == '\n') {
      if (!line.empty()) {
        logging::write("[console] > %s", line.c_str());
        enqueue(line);
        line.clear();
      }
      continue;
    }
    if (line.size() < 1024) {
      line.push_back(ch);
    }
  }
}

bool env_set(const wchar_t *name) { return GetEnvironmentVariableW(name, nullptr, 0) != 0; }

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::console; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    const engine::parts &parts = engine::find();
    if (!parts.complete()) {
      return;
    }

    if (parts.sys_print_conbuf_call && !env_set(L"BO1_CLIENT_NO_TEXT_PATCH")) {
      uintptr_t orig = 0;
      if (hook::call(parts.sys_print_conbuf_call, reinterpret_cast<void *>(conbuf_append_stub), &orig)) {
        original_conbuf_append = reinterpret_cast<void (*)(const char *)>(orig);
        logging::write("[console] hooked Sys_Print output at %#x", static_cast<unsigned>(parts.sys_print_conbuf_call));
      }
    }

    if (!env_set(L"BO1_CLIENT_SELFTEST") && !env_set(L"BO1_CLIENT_NOCONSOLE")) {
      if (AllocConsole()) {
        console_allocated = true;
        const char *title = game::identify().which == game::mode::singleplayer ? "BO1 Client - SP / Zombies"
                                                                               : "BO1 Client - Multiplayer";
        SetConsoleTitleA(title);
        stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
        stdin_handle = GetStdHandle(STD_INPUT_HANDLE);
        logging::set_sink(write_to_console);
        logging::write("[console] external console ready");

        if (stdin_handle != INVALID_HANDLE_VALUE && stdin_handle != nullptr) {
          stop_input.store(false, std::memory_order_release);
          input_thread = std::thread(input_loop);
        }
      }
    }

    scheduler::schedule(
        []() {
          const engine::parts &p = engine::find();
          if (!p.commands || !*p.commands) {
            return scheduler::evaluation::reschedule;
          }
          add_client_commands();
          run_autocmd_if_set();
          return scheduler::evaluation::remove;
        },
        scheduler::pipeline::main);
  }

  void pre_destroy() override {
    stop_input.store(true, std::memory_order_release);
    logging::set_sink(nullptr);
    if (console_allocated) {
      FreeConsole();
      console_allocated = false;
    }
    if (input_thread.joinable()) {
      input_thread.detach();
    }
  }
};
} // namespace

bool add(const char *name, void (*function)()) { return command::add_raw(name, function); }

int argument_count() { return static_cast<int>(command::params{}.size()); }

const char *argument(const int index) {
  return index >= 0 ? command::params{}.get(static_cast<size_t>(index)) : "";
}

void run(const char *text) { command::run_now(text); }

void enqueue(const std::string_view text) { command::execute(text); }

engine::setting *find_setting(const std::string_view name) {
  const engine::parts &parts = engine::find();
  for (int i = 0; parts.settings && parts.setting_count && i < *parts.setting_count; ++i) {
    if (parts.settings[i]->name && name == parts.settings[i]->name) {
      return parts.settings[i];
    }
  }
  return nullptr;
}

void add_client_commands() {
  if (commands_added.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  const bool added = add("client_info", client_info) && add("client_settings", client_settings) &&
                     add("client_commands", client_commands) && add("client_quit", client_quit);
  logging::write("[console] %s",
                 added ? "added client_info, client_settings, client_commands, client_quit" : "could not add our commands");
}

REGISTER_COMPONENT(component)
} // namespace console
