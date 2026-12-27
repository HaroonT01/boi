#pragma once

#include "byte_buffer.hpp"
#include "reply.hpp"

#include <cstdint>
#include <functional>
#include <string_view>
#include <unordered_map>

namespace demonware {
class service_server {
public:
  virtual ~service_server() = default;
  virtual void send_reply(const service_reply &reply) = 0;
  virtual uint64_t next_transaction_id() = 0;
};

// Base class for Demonware RPC services (mirrors BOIII's demonware::service).
class service {
public:
  using task_callback = std::function<void(service_server *server, byte_buffer *buffer)>;

  service(const uint8_t id, const std::string_view name) : id_(id), name_(name) {}
  virtual ~service() = default;

  uint8_t id() const { return id_; }
  std::string_view name() const { return name_; }

  bool exec_task(service_server *server, const uint8_t task_id, byte_buffer *buffer) {
    const auto it = tasks_.find(task_id);
    if (it == tasks_.end()) {
      return false;
    }
    it->second(server, buffer);
    return true;
  }

protected:
  void register_task(const uint8_t task_id, task_callback cb) { tasks_[task_id] = std::move(cb); }

private:
  uint8_t id_;
  std::string_view name_;
  std::unordered_map<uint8_t, task_callback> tasks_;
};
} // namespace demonware
