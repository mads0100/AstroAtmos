// Desktop test of the Wi-Fi recovery decision. No device needed.
//   g++ -std=c++17 -Wall -Wextra -o /tmp/link_recovery_test tests/link_recovery_test.cpp && /tmp/link_recovery_test
#include "../firmware/AstroAtmos/LinkRecovery.h"

#include <cstdio>

static int failures = 0;
#define CHECK(condition)                                              \
  do {                                                                \
    if (!(condition)) {                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #condition);        \
      ++failures;                                                     \
    }                                                                 \
  } while (0)

// Runs one-second steps and counts the actions.
struct Run {
  LinkRecovery state;
  uint32_t now;
  unsigned rejoins = 0;
  unsigned restarts = 0;
  explicit Run(uint32_t start) : now(start) {}
  void seconds(unsigned count, bool linkUp, bool hasAddress, bool hold = false) {
    for (unsigned i = 0; i < count; ++i) {
      now += 1000;
      const LinkAction action = linkRecoveryStep(state, now, linkUp, hasAddress, hold);
      rejoins += action == LinkAction::Rejoin;
      restarts += action == LinkAction::Restart;
    }
  }
};

int main() {
  {  // Online: nothing happens, however long.
    Run run(0);
    run.seconds(3600, true, true);
    CHECK(run.rejoins == 0 && run.restarts == 0);
  }
  {  // Lost link: a fresh join every 30 s, no restart before 15 minutes.
    Run run(0);
    run.seconds(60, true, true);
    run.seconds(301, false, false);
    CHECK(run.rejoins == 10);
    CHECK(run.restarts == 0);
  }
  {  // Link up but no address: recovered the same way.
    Run run(0);
    run.seconds(10, true, true);
    run.seconds(91, true, false);
    CHECK(run.rejoins == 3 && run.restarts == 0);
  }
  {  // Router back after 4 minutes: recovery stops and the next outage starts fresh.
    Run run(0);
    run.seconds(241, false, false);
    CHECK(run.rejoins == 8);
    run.seconds(600, true, true);
    CHECK(run.rejoins == 8 && run.restarts == 0);
    CHECK(run.state.rejoins == 0 && !run.state.offline);
    run.seconds(31, false, false);
    CHECK(run.rejoins == 9);
  }
  {  // Long outage: restart is asked for at 15 minutes, not before.
    Run run(0);
    run.seconds(900, false, false);
    CHECK(run.restarts == 0);
    run.seconds(1, false, false);
    CHECK(run.restarts == 1);
  }
  {  // Hold (someone on the setup network): no join, no restart, then both resume.
    Run run(0);
    run.seconds(1000, false, false, true);
    CHECK(run.rejoins == 0 && run.restarts == 0);
    run.seconds(1, false, false, false);
    CHECK(run.restarts == 1);
  }
  {  // The 49-day millis() rollover does not break the timers.
    Run run(0xFFFFFFFFu - 45000);
    run.seconds(91, false, false);
    CHECK(run.rejoins == 3 && run.restarts == 0);
  }
  if (failures) {
    std::printf("%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("link recovery: all checks passed\n");
  return 0;
}
