#pragma once

namespace selftest {
// Tries the console on the engine's own code, before the game has started, then
// ends the program. Only when BO2_CLIENT_SELFTEST is set.
void run_if_asked();
} // namespace selftest
