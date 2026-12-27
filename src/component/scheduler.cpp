#include "scheduler.hpp"

#include "../engine.hpp"
#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace scheduler {
namespace {
struct task {
  task_fn handler;
  std::chrono::milliseconds interval{};
  std::chrono::steady_clock::time_point last_call{};
};

class task_queue {
public:
  void add(task item) {
    std::lock_guard lock(mutex_);
    pending_.push_back(std::move(item));
  }

  void run() {
    std::vector<task> ready;
    {
      std::lock_guard lock(mutex_);
      if (!pending_.empty()) {
        for (auto &item : pending_) {
          active_.push_back(std::move(item));
        }
        pending_.clear();
      }
      ready.swap(active_);
    }

    const auto now = std::chrono::steady_clock::now();
    std::vector<task> keep;
    keep.reserve(ready.size());
    for (auto &item : ready) {
      if (now - item.last_call < item.interval) {
        keep.push_back(std::move(item));
        continue;
      }
      item.last_call = now;
      if (item.handler && item.handler() == evaluation::reschedule) {
        keep.push_back(std::move(item));
      }
    }

    if (!keep.empty()) {
      std::lock_guard lock(mutex_);
      for (auto &item : keep) {
        active_.push_back(std::move(item));
      }
    }
  }

  void clear() {
    std::lock_guard lock(mutex_);
    pending_.clear();
    active_.clear();
  }

private:
  std::mutex mutex_;
  std::vector<task> pending_;
  std::vector<task> active_;
};

task_queue &queue_for(const pipeline type) {
  static task_queue main_queue;
  static task_queue async_queue;
  return type == pipeline::main ? main_queue : async_queue;
}

void (*original_com_frame)() = nullptr;
std::atomic<bool> stop_async{false};
std::thread async_thread;

void com_frame_stub() {
  if (original_com_frame) {
    original_com_frame();
  }
  execute(pipeline::main);
}

bool text_patches_disabled() { return GetEnvironmentVariableW(L"BO1_CLIENT_NO_TEXT_PATCH", nullptr, 0) != 0; }

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::scheduler; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    const engine::parts &parts = engine::find();
    if (parts.com_frame_call && parts.com_frame && !text_patches_disabled()) {
      uintptr_t orig = 0;
      if (hook::call(parts.com_frame_call, reinterpret_cast<void *>(com_frame_stub), &orig)) {
        original_com_frame = reinterpret_cast<void (*)()>(orig);
        logging::write("[scheduler] hooked Com_Frame at %#x", static_cast<unsigned>(parts.com_frame_call));
      }
    }

    stop_async.store(false, std::memory_order_release);
    async_thread = std::thread([] {
      while (!stop_async.load(std::memory_order_acquire)) {
        execute(pipeline::async);
        Sleep(10);
      }
    });
  }

  void pre_destroy() override {
    stop_async.store(true, std::memory_order_release);
    if (async_thread.joinable()) {
      async_thread.join();
    }
    queue_for(pipeline::main).clear();
    queue_for(pipeline::async).clear();
  }
};
} // namespace

void schedule(task_fn callback, const pipeline type, const std::chrono::milliseconds delay) {
  task item;
  item.handler = std::move(callback);
  item.interval = delay;
  item.last_call = std::chrono::steady_clock::now();
  queue_for(type).add(std::move(item));
}

void loop(void_fn callback, const pipeline type, const std::chrono::milliseconds delay) {
  schedule(
      [cb = std::move(callback)]() {
        cb();
        return evaluation::reschedule;
      },
      type, delay);
}

void once(void_fn callback, const pipeline type, const std::chrono::milliseconds delay) {
  schedule(
      [cb = std::move(callback)]() {
        cb();
        return evaluation::remove;
      },
      type, delay);
}

void execute(const pipeline type) { queue_for(type).run(); }

REGISTER_COMPONENT(component)
} // namespace scheduler
