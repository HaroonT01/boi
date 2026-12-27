#pragma once

#include "../service.hpp"
#include "tcp_server.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <unordered_map>

namespace demonware {
// Emulates ops2-pc-lobby.prod.demonware.net:3074 (LSG handshake + 3DES-CBC encrypted RPC router).
class lobby_server final : public tcp_server, public service_server {
public:
  explicit lobby_server(uint32_t virtual_ip);

  void register_service(std::unique_ptr<service> svc);

  // service_server interface
  void send_reply(const service_reply &reply) override;
  uint64_t next_transaction_id() override;

  uint32_t tasks_handled() const { return tasks_handled_.load(std::memory_order_acquire); }
  bool handshake_complete() const { return handshake_complete_.load(std::memory_order_acquire); }

protected:
  void handle_frame(const uint8_t *data, size_t len) override;

private:
  void handle_unencrypted(const uint8_t *payload, size_t len);
  void handle_rpc(const uint8_t *payload, size_t len);

  std::unordered_map<uint8_t, std::unique_ptr<service>> services_;
  std::atomic<uint64_t> transaction_id_{1};
  std::atomic<uint32_t> iv_counter_{1};
  std::atomic<uint32_t> tasks_handled_{0};
  std::atomic<bool> handshake_complete_{false};
};
} // namespace demonware
