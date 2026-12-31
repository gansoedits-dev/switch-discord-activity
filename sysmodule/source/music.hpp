// The separate "Listening to" card for sys-tune.
#pragma once
#include <string>
#include "utilities.hpp"

/// Call every poll. Keeps the music card up to date and returns the text to put
/// on the game's status instead (only when the separate card is off).
std::string musicTick(const Settings& cfg, bool online);
/// Removes the card (sleep, logout, shutdown). The next tick posts it again.
void musicStop();
/// Token of the card's session, so the stale-session cleanup leaves it alone.
const std::string& musicSessionToken();
