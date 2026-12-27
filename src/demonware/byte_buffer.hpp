#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace demonware {
// Demonware bdByteBuffer wire types.
enum class data_type : uint8_t {
  boolean = 1,
  int8 = 2,
  uint8 = 3,
  int16 = 5,
  uint16 = 6,
  int32 = 7,
  uint32 = 8,
  int64 = 9,
  uint64 = 10,
  float32 = 13,
  float64 = 14,
  string = 16,
  blob = 19,
  struct_val = 21,
  nan_val = 31,
};

// Typed binary stream compatible with Demonware's bdByteBuffer.
class byte_buffer {
public:
  byte_buffer() = default;
  explicit byte_buffer(std::vector<uint8_t> data, bool use_types = true);
  byte_buffer(const uint8_t *data, size_t len, bool use_types = true);

  void set_use_data_types(bool enabled) { use_types_ = enabled; }
  bool use_data_types() const { return use_types_; }

  size_t remaining() const { return pos_ <= buffer_.size() ? buffer_.size() - pos_ : 0; }
  const std::vector<uint8_t> &bytes() const { return buffer_; }
  std::vector<uint8_t> &bytes() { return buffer_; }

  bool read_bool(bool &out);
  bool read_byte(uint8_t &out);
  bool read_int16(int16_t &out);
  bool read_uint16(uint16_t &out);
  bool read_int32(int32_t &out);
  bool read_uint32(uint32_t &out);
  bool read_int64(int64_t &out);
  bool read_uint64(uint64_t &out);
  bool read_float(float &out);
  bool read_string(std::string &out);
  bool read_blob(std::vector<uint8_t> &out);
  bool read_raw(void *out, size_t len);

  void write_bool(bool v);
  void write_byte(uint8_t v);
  void write_int16(int16_t v);
  void write_uint16(uint16_t v);
  void write_int32(int32_t v);
  void write_uint32(uint32_t v);
  void write_int64(int64_t v);
  void write_uint64(uint64_t v);
  void write_float(float v);
  void write_string(std::string_view v);
  void write_blob(const void *data, size_t len);
  void write_blob(const std::vector<uint8_t> &data);
  void write_raw(const void *data, size_t len);

private:
  bool check_type(data_type expected);
  void emit_type(data_type type);

  std::vector<uint8_t> buffer_;
  size_t pos_{0};
  bool use_types_{true};
};
} // namespace demonware
