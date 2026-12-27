#include "bit_buffer.hpp"

namespace demonware {
bit_buffer::bit_buffer(const uint8_t *data, const size_t len, const bool use_types)
    : buffer_(data, data + len), use_types_(use_types) {}

bool bit_buffer::read_bits(const unsigned int bits, uint32_t &out) {
  if (bits > 32 || bit_pos_ + bits > buffer_.size() * 8) {
    return false;
  }
  uint32_t value = 0;
  for (unsigned int i = 0; i < bits; ++i) {
    const size_t byte_idx = bit_pos_ / 8;
    const unsigned int bit_idx = 7 - static_cast<unsigned int>(bit_pos_ % 8);
    value = (value << 1) | ((buffer_[byte_idx] >> bit_idx) & 1U);
    ++bit_pos_;
  }
  out = value;
  return true;
}

void bit_buffer::write_bits(const unsigned int bits, const uint32_t value) {
  for (unsigned int i = 0; i < bits; ++i) {
    const size_t byte_idx = bit_pos_ / 8;
    if (byte_idx >= buffer_.size()) {
      buffer_.push_back(0);
    }
    const unsigned int bit_idx = 7 - static_cast<unsigned int>(bit_pos_ % 8);
    const uint32_t bit = (value >> (bits - 1 - i)) & 1U;
    if (bit) {
      buffer_[byte_idx] |= static_cast<uint8_t>(1U << bit_idx);
    }
    ++bit_pos_;
  }
}

bool bit_buffer::read_type(const data_type expected) {
  if (!use_types_) {
    return true;
  }
  uint32_t tag = 0;
  return read_bits(5, tag) && tag == static_cast<uint32_t>(expected);
}

void bit_buffer::write_type(const data_type type) {
  if (use_types_) {
    write_bits(5, static_cast<uint32_t>(type));
  }
}

bool bit_buffer::read_bytes(const size_t count, uint8_t *out) {
  for (size_t i = 0; i < count; ++i) {
    uint32_t b = 0;
    if (!read_bits(8, b)) {
      return false;
    }
    out[i] = static_cast<uint8_t>(b);
  }
  return true;
}

void bit_buffer::write_bytes(const uint8_t *data, const size_t count) {
  for (size_t i = 0; i < count; ++i) {
    write_bits(8, data[i]);
  }
}

bool bit_buffer::read_uint32(uint32_t &out) {
  if (!read_type(data_type::uint32)) {
    return false;
  }
  uint8_t raw[4]{};
  if (!read_bytes(4, raw)) {
    return false;
  }
  out = static_cast<uint32_t>(raw[0]) | (static_cast<uint32_t>(raw[1]) << 8) | (static_cast<uint32_t>(raw[2]) << 16) |
        (static_cast<uint32_t>(raw[3]) << 24);
  return true;
}

void bit_buffer::write_uint32(const uint32_t value) {
  write_type(data_type::uint32);
  const uint8_t raw[4] = {
      static_cast<uint8_t>(value & 0xFF),
      static_cast<uint8_t>((value >> 8) & 0xFF),
      static_cast<uint8_t>((value >> 16) & 0xFF),
      static_cast<uint8_t>((value >> 24) & 0xFF),
  };
  write_bytes(raw, 4);
}

bool bit_buffer::read_uint64(uint64_t &out) {
  if (!read_type(data_type::uint64)) {
    return false;
  }
  uint8_t raw[8]{};
  if (!read_bytes(8, raw)) {
    return false;
  }
  out = 0;
  for (int i = 0; i < 8; ++i) {
    out |= static_cast<uint64_t>(raw[i]) << (i * 8);
  }
  return true;
}

void bit_buffer::write_uint64(const uint64_t value) {
  write_type(data_type::uint64);
  uint8_t raw[8];
  for (int i = 0; i < 8; ++i) {
    raw[i] = static_cast<uint8_t>((value >> (i * 8)) & 0xFF);
  }
  write_bytes(raw, 8);
}

bool bit_buffer::read_bool(bool &out) {
  if (!read_type(data_type::boolean)) {
    return false;
  }
  uint32_t v = 0;
  if (!read_bits(1, v)) {
    return false;
  }
  out = v != 0;
  return true;
}

void bit_buffer::write_bool(const bool value) {
  write_type(data_type::boolean);
  write_bits(1, value ? 1U : 0U);
}

bool bit_buffer::read_blob(std::vector<uint8_t> &out) {
  if (!read_type(data_type::blob)) {
    return false;
  }
  uint32_t bit_len = 0;
  if (!read_uint32(bit_len)) {
    return false;
  }
  const size_t byte_len = bit_len / 8;
  out.resize(byte_len);
  return read_bytes(byte_len, out.data());
}

void bit_buffer::write_blob(const uint8_t *data, const size_t count) {
  write_type(data_type::blob);
  write_uint32(static_cast<uint32_t>(count * 8));
  write_bytes(data, count);
}
} // namespace demonware
