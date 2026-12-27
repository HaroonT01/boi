#include "reply.hpp"

#include "crypto.hpp"

#include <cstring>

namespace demonware {
std::vector<uint8_t> frame_unencrypted(const std::vector<uint8_t> &payload) {
  byte_buffer out;
  out.set_use_data_types(false);
  const uint32_t size = static_cast<uint32_t>(1 + payload.size());
  out.write_uint32(size);
  out.write_byte(0);
  out.write_raw(payload.data(), payload.size());
  return out.bytes();
}

std::vector<uint8_t> frame_encrypted(const uint8_t session_key[24], const uint32_t iv_counter,
                                     const std::vector<uint8_t> &payload) {
  const auto iv = crypto::derive_iv(iv_counter);
  const std::vector<uint8_t> cipher = crypto::des3_cbc_encrypt(session_key, iv.data(), payload.data(), payload.size());
  const auto mac = crypto::hmac_sha1(session_key, 24, cipher.data(), cipher.size());

  byte_buffer out;
  out.set_use_data_types(false);
  const uint32_t size = static_cast<uint32_t>(1 + 4 + cipher.size() + 8);
  out.write_uint32(size);
  out.write_byte(1);
  out.write_uint32(iv_counter);
  out.write_raw(cipher.data(), cipher.size());
  out.write_raw(mac.data(), 8);
  return out.bytes();
}

bool unframe_encrypted(const uint8_t session_key[24], const uint8_t *body, const size_t body_len,
                       uint32_t &out_iv_counter, std::vector<uint8_t> &out_payload) {
  if (body_len < 4 + 8 + 8) { // iv_counter(4) + at least 1 block(8) + mac(8)
    return false;
  }
  std::memcpy(&out_iv_counter, body, sizeof(out_iv_counter));
  const uint8_t *cipher = body + 4;
  const size_t cipher_len = body_len - 4 - 8;
  if (cipher_len % 8 != 0) {
    return false;
  }
  const uint8_t *mac_in = body + body_len - 8;
  const auto expected_mac = crypto::hmac_sha1(session_key, 24, cipher, cipher_len);
  if (std::memcmp(mac_in, expected_mac.data(), 8) != 0) {
    return false;
  }
  const auto iv = crypto::derive_iv(out_iv_counter);
  out_payload = crypto::des3_cbc_decrypt(session_key, iv.data(), cipher, cipher_len);
  return true;
}

service_reply::service_reply(const uint8_t task_type, const uint64_t transaction_id, const uint32_t error_code)
    : type_(task_type), transaction_id_(transaction_id), error_code_(error_code) {}

void service_reply::add_result(const byte_buffer &item) { results_.push_back(item); }

std::vector<uint8_t> service_reply::serialize() const {
  byte_buffer out;
  out.set_use_data_types(false);
  out.write_byte(type_);
  out.write_uint64(transaction_id_);
  out.write_uint32(error_code_);
  if (error_code_ == bd_no_error) {
    const uint32_t count = static_cast<uint32_t>(results_.size());
    out.write_uint32(count);
    out.write_uint32(count);
    for (const byte_buffer &item : results_) {
      out.write_raw(item.bytes().data(), item.bytes().size());
    }
  }
  return out.bytes();
}
} // namespace demonware
