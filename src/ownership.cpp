#include "ownership.hpp"

namespace ownership {
result check() { return result::not_checked; }

result verify_ticket(std::string_view /*ticket*/) { return result::not_checked; }
} // namespace ownership
