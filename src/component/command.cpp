#include "command.hpp"

#include "../engine.hpp"
#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "scheduler.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace command {
namespace {
std::mutex mutex;
std::deque<std::string> owned_names;
std::deque<engine::command> records; // addresses must remain stable for engine linked list
std::unordered_map<std::string, handler_fn> handlers;
std::vector<const char *> pending_registrations;

std::string to_lower(const std::string_view sv) {
  std::string out(sv);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

const engine::command_arguments *current_arguments() {
  const engine::parts &parts = engine::find();
  if (!parts.thread_value) {
    return nullptr;
  }
  return static_cast<const engine::command_arguments *>(parts.thread_value(4));
}

bool engine_commands_ready() {
  const engine::parts &parts = engine::find();
  return parts.add_command && parts.commands && *parts.commands != nullptr;
}

bool register_in_engine(const char *name, void (*function)()) {
  const engine::parts &parts = engine::find();
  if (!parts.add_command || !parts.commands || !name || !*name) {
    return false;
  }
  const std::string want = to_lower(name);
  for (const engine::command *cmd = *parts.commands; cmd; cmd = cmd->next) {
    if (cmd->name && to_lower(cmd->name) == want) {
      return false;
    }
  }
  engine::command &record = records.emplace_back();
  parts.add_command(name, function, &record);
  return *parts.commands == &record;
}

void main_handler() {
  const params args;
  if (args.size() == 0) {
    return;
  }
  const std::string key = to_lower(args.get(0));
  handler_fn callback;
  {
    std::lock_guard lock(mutex);
    const auto it = handlers.find(key);
    if (it != handlers.end()) {
      callback = it->second;
    }
  }
  if (callback) {
    callback(args);
  }
}

void flush_pending() {
  std::lock_guard lock(mutex);
  for (const char *name : pending_registrations) {
    register_in_engine(name, main_handler);
  }
  pending_registrations.clear();
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::console; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    scheduler::schedule(
        []() {
          if (!engine_commands_ready()) {
            return scheduler::evaluation::reschedule;
          }
          flush_pending();
          return scheduler::evaluation::remove;
        },
        scheduler::pipeline::main);
  }
};
} // namespace

size_t params::size() const {
  const engine::command_arguments *args = current_arguments();
  if (!args || args->nesting < 0) {
    return 0;
  }
  const int count = args->count[args->nesting];
  return count > 0 ? static_cast<size_t>(count) : 0;
}

const char *params::get(const size_t index) const {
  if (index >= size()) {
    return "";
  }
  const engine::command_arguments *args = current_arguments();
  const char *value = args->values[args->nesting][index];
  return value ? value : "";
}

std::string params::join(const size_t start_index) const {
  std::string out;
  const size_t count = size();
  for (size_t i = start_index; i < count; ++i) {
    if (i > start_index) {
      out.push_back(' ');
    }
    out += get(i);
  }
  return out;
}

bool add(const char *name, handler_fn callback) {
  if (!name || !*name || !callback) {
    return false;
  }
  const std::string key = to_lower(name);
  std::lock_guard lock(mutex);
  if (handlers.find(key) != handlers.end()) {
    return false;
  }
  const std::string &stored = owned_names.emplace_back(name);
  handlers.emplace(key, std::move(callback));

  if (engine::find().add_command && engine::find().commands) {
    if (*engine::find().commands != nullptr) {
      return register_in_engine(stored.c_str(), main_handler);
    }
    // If called during selftest (before engine registers its own commands) or before Com_Init:
    // register immediately if we have no deferred loop yet, else queue for when engine is ready.
    if (loader::unpacked()) {
      pending_registrations.push_back(stored.c_str());
      return true;
    }
    return register_in_engine(stored.c_str(), main_handler);
  }
  pending_registrations.push_back(stored.c_str());
  return true;
}

bool add(const char *name, simple_handler_fn callback) {
  if (!callback) {
    return false;
  }
  return add(name, [cb = std::move(callback)](const params &) { cb(); });
}

bool add_raw(const char *name, void (*function)()) {
  if (!name || !*name || !function) {
    return false;
  }
  std::lock_guard lock(mutex);
  return register_in_engine(name, function);
}

void run_now(const char *text) {
  const engine::parts &parts = engine::find();
  if (parts.run_command && text) {
    parts.run_command(0, 0, text);
  }
}

void execute(const std::string_view text) {
  std::string line(text);
  scheduler::once([line = std::move(line)] { run_now(line.c_str()); }, scheduler::pipeline::main);
}

REGISTER_COMPONENT(component)
} // namespace command
