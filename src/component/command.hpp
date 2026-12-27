#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace command {
// Wrapper around the engine's active command arguments (mirrors BOIII's command::params).
class params {
public:
  size_t size() const;
  const char *get(size_t index) const;
  const char *operator[](size_t index) const { return get(index); }
  std::string join(size_t start_index = 0) const;
};

using handler_fn = std::function<void(const params &)>;
using simple_handler_fn = std::function<void()>;

// Registers a command with a C++ callback. Can be called during post_unpack()
// (deferred until the engine's command table is initialized) or immediately once ready.
bool add(const char *name, handler_fn callback);
bool add(const char *name, simple_handler_fn callback);

// Low-level registration with a plain function pointer (calls engine immediately).
bool add_raw(const char *name, void (*function)());

// Runs a command line immediately on the current thread.
void run_now(const char *text);

// Queues a command line to execute safely on the game's main thread.
void execute(std::string_view text);
} // namespace command
