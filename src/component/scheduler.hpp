#pragma once

#include <chrono>
#include <functional>

namespace scheduler {
enum class pipeline {
  main,  // Game main thread (Com_Frame / controller poll fallback)
  async, // Background worker thread
};

enum class evaluation : bool {
  reschedule = false,
  remove = true,
};

using task_fn = std::function<evaluation()>;
using void_fn = std::function<void()>;

void schedule(task_fn callback, pipeline type = pipeline::main, std::chrono::milliseconds delay = {});
void loop(void_fn callback, pipeline type = pipeline::main, std::chrono::milliseconds delay = {});
void once(void_fn callback, pipeline type = pipeline::main, std::chrono::milliseconds delay = {});

// Pumps pending tasks for a pipeline (called from Com_Frame hook or controller poll).
void execute(pipeline type);
} // namespace scheduler
