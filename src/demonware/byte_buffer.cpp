#include "byte_buffer.hpp"

#include <cstring>

namespace demonware {
byte_buffer::byte_buffer(std::vector<uint8_t> data, const bool use_types)
    : buffer_(std::move(data)), use_types_(use_types) {}

byte_buffer::byte_buffer(const uint8_t *data, const size_t len, const bool use_types)
    : buffer_(data, data + len), use_types_(use_types) {}

bool byte_buffer::check_type(const data_type expected) {
  if (!use_types_) {
    return true;
  }
  if (pos_ >= buffer_.size() || buffer_[pos_] != static_cast<uint8_t>(expected)) {
    return false;
  }
  ++pos_;
  return true;
}

void byte_buffer::emit_type(const data_type type) {
  if (use_types_) {
    buffer_.push_back(static_cast<uint8_t>(type));
  }
}

bool byte_buffer::read_raw(void *out, const size_t len) {
  if (pos_ + len > buffer_.size()) {
    return false;
  }
  if (len > 0) {
    std::memcpy(out, buffer_.data() + pos_, len);
    pos_ += len;
  }
  return true;
}

void byte_buffer::write_raw(const void *data, const size_t len) {
  if (len == 0) {
    return;
  }
  const auto *bytes = static_cast<const uint8_t *>(data);
  buffer_.insert(buffer_.end(), bytes, bytes + len);
}

bool byte_buffer::read_bool(bool &out) {
  uint8_t v = 0;
  if (!check_type(data_type::boolean) || !read_raw(&v, 1)) {
    return false;
  }
  out = v != 0;
  return true;
}

bool byte_buffer::read_byte(uint8_t &out) {
  return check_type(data_type::uint8) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_int16(int16_t &out) {
  return check_type(data_type::int16) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_uint16(uint16_t &out) {
  return check_type(data_type::uint16) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_int32(int32_t &out) {
  return check_type(data_type::int32) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_uint32(uint32_t &out) {
  return check_type(data_type::uint32) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_int64(int64_t &out) {
  return check_type(data_type::int64) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_uint64(uint64_t &out) {
  return check_type(data_type::uint64) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_float(float &out) {
  return check_type(data_type::float32) && read_raw(&out, sizeof(out));
}

bool byte_buffer::read_string(std::string &out) {
  if (!check_type(data_type::string)) {
    return false;
  }
  const size_t start = pos_;
  while (pos_ < buffer_.size() && buffer_[pos_] != 0) {
    ++pos_;
  }
  if (pos_ >= buffer_.size()) {
    return false;
  }
  out.assign(reinterpret_cast<const char *>(buffer_.data() + start), pos_ - start);
  ++pos_; // consume NUL
  return true;
}

bool byte_buffer::read_blob(std::vector<uint8_t> &out) {
  if (!check_type(data_type::blob)) {
    return false;
  }
  uint32_t len = 0;
  if (!read_uint32(len) || pos_ + len > buffer_.size()) {
    return false;
  }
  out.assign(buffer_.begin() + static_cast<std::ptrdiff_t>(pos_),
             buffer_.begin() + static_cast<std::ptrdiff_t>(pos_ + len));
  pos_ += len;
  return true;
}

void byte_buffer::write_bool(const bool v) {
  emit_type(data_type::boolean);
  buffer_.push_back(v ? 1 : 0);
}

void byte_buffer::write_byte(const uint8_t v) {
  emit_type(data_type::uint8);
  buffer_.push_back(v);
}

void byte_buffer::write_int16(const int16_t v) {
  emit_type(data_type::int16);
  write_raw(&v, sizeof(v));
}

void byte_buffer::write_uint16(const uint16_t v) {
  emit_type(data_type::uint16);
  write_raw(&v, sizeof(v));
}

void byte_buffer::write_int32(const int32_t v) {
  emit_type(data_type::int32);
  write_raw(&v, sizeof(v));
}

void byte_buffer::write_uint32(const uint32_t v) {
  emit_type(data_type::uint32);
  write_raw(&v, sizeof(v));
}

void byte_buffer::write_int64(const int64_t v) {
  emit_type(data_type::int64);
  write_raw(&v, sizeof(v));
}

void byte_buffer::write_uint64(const uint64_t v) {
  emit_type(data_type::uint64);
  write_raw(&v, sizeof(v));
}

void byte_buffer::write_float(const float v) {
  emit_type(data_type::float32);
  write_raw(&v, sizeof(v));
}

void byte_buffer::write_string(const std::string_view v) {
  emit_type(data_type::string);
  write_raw(v.data(), v.size());
  buffer_.push_back(0);
}

void byte_buffer::write_blob(const void *data, const size_t len) {
  emit_type(data_type::blob);
  write_uint32(static_cast<uint32_t>(len));
  write_raw(data, len);
}

void byte_buffer::write_blob(const std::vector<uint8_t> &data) { write_blob(data.data(), data.size()); }
} // namespace demonware
