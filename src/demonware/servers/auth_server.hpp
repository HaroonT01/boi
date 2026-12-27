#pragma once

#include "tcp_server.hpp"

#include <array>
#include <atomic>
#include <cstdint>

namespace demonware {
// Emulates ops2-pc-auth.prod.demonware.net:3074 (BDAuth Steam ticket -> session key + tickets).
class auth_server final : public tcp_server {
public:
  explicit auth_server(uint32_t virtual_ip);

  // Current 24-byte 3DES session key shared with lobby_server.
  static std::array<uint8_t, 24> session_key();
  uint32_t auth_count() const { return auth_count_.load(std::memory_order_acquire); }

protected:
  void handle_frame(const uint8_t *data, size_t len) override;

private:
  void send_auth_reply(uint8_t reply_type, uint32_t iv_seed, uint32_t title_id, const uint8_t ticket_key[24]);
  std::atomic<uint32_t> auth_count_{0};
};
} // namespace demonware
