// Wi-Fi link recovery decision. Pure logic, no Arduino dependencies, so the
// same file is compiled by tests/link_recovery_test.cpp on a desktop.
//
// The ESP32 core's automatic reconnect is a chain of single attempts, each
// started by the previous attempt's failure event. The chain ends for good on
// a voluntary-disconnect event or a reason code outside the core's retry list.
// This supervisor does not depend on that chain: while the station is offline
// it asks for a fresh join at a fixed interval, and after a long outage it
// asks for a restart as the last resort.
#pragma once

#include <stdint.h>

enum class LinkAction { None, Rejoin, Restart };

struct LinkRecovery {
  bool offline = false;
  uint32_t offlineSinceMs = 0;
  uint32_t lastRejoinMs = 0;
  uint32_t rejoins = 0;
};

constexpr uint32_t linkRejoinIntervalMs = 30000;
constexpr uint32_t linkRestartAfterMs = 900000;

// linkUp: associated with the access point. hasAddress: an IPv4 address is
// assigned. Both are needed to count as online, so a lost address with the
// link still up is recovered the same way as a lost link.
// hold: something must not be disturbed (a person is using the setup network,
// a Wi-Fi change or firmware upload is in progress). No action while held,
// but the outage clock keeps running.
inline LinkAction linkRecoveryStep(LinkRecovery& state, uint32_t nowMs,
                                   bool linkUp, bool hasAddress, bool hold) {
  if (linkUp && hasAddress) {
    state.offline = false;
    state.rejoins = 0;
    return LinkAction::None;
  }
  if (!state.offline) {
    state.offline = true;
    state.offlineSinceMs = nowMs;
    state.lastRejoinMs = nowMs;
    return LinkAction::None;
  }
  if (hold) {
    return LinkAction::None;
  }
  if (nowMs - state.offlineSinceMs >= linkRestartAfterMs) {
    return LinkAction::Restart;
  }
  if (nowMs - state.lastRejoinMs >= linkRejoinIntervalMs) {
    state.lastRejoinMs = nowMs;
    ++state.rejoins;
    return LinkAction::Rejoin;
  }
  return LinkAction::None;
}
