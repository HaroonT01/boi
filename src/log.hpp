#pragma once

namespace logging {
using sink_fn = void (*)(const char *line);

// Opens bo1-client.log next to the game's exe, replacing the last one.
void open();

// Optional extra output sink (e.g. external console window).
void set_sink(sink_fn sink);

[[gnu::format(printf, 1, 2)]] void write(const char *format, ...);
void write_raw(const char *text);
} // namespace logging
