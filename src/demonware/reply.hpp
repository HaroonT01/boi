#pragma once

#include "byte_buffer.hpp"

#include <cstdint>
#include <vector>

namespace demonware {
constexpr uint32_t bd_no_error = 0;
constexpr uint32_t bd_handle_task_failed = 2;
constexpr uint32_t bd_no_file = 20000;

// Serializes an unencrypted Demonware TCP frame: [uint32 len][uint8 0][payload].
std::vector<uint8_t> frame_unencrypted(const std::vector<uint8_t> &payload);

// Serializes an encrypted Demonware TCP frame using 3DES-CBC + IV counter + 8-byte HMAC-SHA1:
// [uint32 len][uint8 1][uint32 iv_counter][3DES-CBC(payload)][8-byte HMAC-SHA1].
std::vector<uint8_t> frame_encrypted(const uint8_t session_key[24], uint32_t iv_counter,
                                     const std::vector<uint8_t> &payload);

// Decrypts an encrypted Demonware TCP frame body (starting after [uint32 len][uint8 1]).
bool unframe_encrypted(const uint8_t session_key[24], const uint8_t *body, size_t body_len, uint32_t &out_iv_counter,
                       std::vector<uint8_t> &out_payload);

// Builds a standard Demonware bdRemoteTask service reply payload (opcode 1).
class service_reply {
public:
  service_reply(uint8_t task_type, uint64_t transaction_id, uint32_t error_code = bd_no_error);

  void add_result(const byte_buffer &item);
  void set_error(uint32_t error_code) { error_code_ = error_code; }

  std::vector<uint8_t> serialize() const;

private:
  uint8_t type_;
  uint64_t transaction_id_;
  uint32_t error_code_;
  std::vector<byte_buffer> results_;
};
} // namespace demonware
