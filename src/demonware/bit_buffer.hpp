#pragma once

#include "byte_buffer.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace demonware {
// Bit-packed stream compatible with Demonware's bdBitBuffer (used in Auth packets).
class bit_buffer {
public:
  bit_buffer() = default;
  bit_buffer(const uint8_t *data, size_t len, bool use_types = true);

  void set_use_data_types(bool enabled) { use_types_ = enabled; }
  const std::vector<uint8_t> &bytes() const { return buffer_; }

  bool read_bits(unsigned int bits, uint32_t &out);
  bool read_bytes(size_t count, uint8_t *out);
  bool read_uint32(uint32_t &out);
  bool read_uint64(uint64_t &out);
  bool read_bool(bool &out);
  bool read_blob(std::vector<uint8_t> &out);

  void write_bits(unsigned int bits, uint32_t value);
  void write_bytes(const uint8_t *data, size_t count);
  void write_uint32(uint32_t value);
  void write_uint64(uint64_t value);
  void write_bool(bool value);
  void write_blob(const uint8_t *data, size_t count);

private:
  bool read_type(data_type expected);
  void write_type(data_type type);

  std::vector<uint8_t> buffer_;
  size_t bit_pos_{0};
  bool use_types_{true};
};
} // namespace demonware
