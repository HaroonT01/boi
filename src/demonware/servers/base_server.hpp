#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace demonware {
class base_server {
public:
  base_server(std::string name, uint32_t virtual_ip_host_order)
      : name_(std::move(name)), virtual_ip_(virtual_ip_host_order) {}
  virtual ~base_server() = default;

  const std::string &name() const { return name_; }
  uint32_t virtual_ip() const { return virtual_ip_; }

private:
  std::string name_;
  uint32_t virtual_ip_;
};
} // namespace demonware
