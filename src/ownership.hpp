#pragma once

#include <string_view>

namespace ownership {
enum class result { not_checked, owned, not_owned };

// Placeholder client-side check. The real check will be a separate closed module.
result check();

// Placeholder server-side ticket validation hook called when a client connects to a
// dedicated server. Returns not_checked while no closed ownership validator is attached.
result verify_ticket(std::string_view ticket);
} // namespace ownership
