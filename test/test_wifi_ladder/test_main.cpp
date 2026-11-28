// Host unit tests for lib/wifi_ladder, the WiFi watchdog's decisions (wifi_watch.h):
//   ~/.platformio/penv/bin/pio test -e native
// The timings, the steps' spacing (30s apart, 10 an hour), the fetches' count (what is a
// network failure, when a run of them is trouble), and the ladder: rejoin, then the WiFi's
// restart, doubling to a quarter of an hour, the Tab5's restart at 4 minutes (at once for a C6
// that hears nothing, later for restarts in a row), the ends, and the handover to the net
// task's ordinary rejoin. Times start well past 0 and one test runs across millis()' wrap.
#include <unity.h>

#include "wifi_ladder.h"

using namespace wifiwatch::ladder;

void setUp() {}
void tearDown() {}

static constexpr uint32_t S = 1000, MIN = 60000;

// --- the timings ---

void restart_after() {
    TEST_ASSERT_EQUAL_UINT32(0, restartAfterMs(0, true));  // a deaf C6: at once
    TEST_ASSERT_EQUAL_UINT32(4 * MIN, restartAfterMs(0, false));
    TEST_ASSERT_EQUAL_UINT32(20 * MIN, restartAfterMs(1, true));  // deaf, but a restart has already not helped
    TEST_ASSERT_EQUAL_UINT32(20 * MIN, restartAfterMs(1, false));
    TEST_ASSERT_EQUAL_UINT32(60 * MIN, restartAfterMs(2, false));
    TEST_ASSERT_EQUAL_UINT32(120 * MIN, restartAfterMs(3, false));
    TEST_ASSERT_EQUAL_UINT32(120 * MIN, restartAfterMs(50, false));
}

void verify_restart_wifi_doubles_to_a_quarter_hour() {
    TEST_ASSERT_EQUAL_UINT32(1 * MIN, verifyRestartWifiMs(0));
    TEST_ASSERT_EQUAL_UINT32(1 * MIN, verifyRestartWifiMs(1));
    TEST_ASSERT_EQUAL_UINT32(2 * MIN, verifyRestartWifiMs(2));
    TEST_ASSERT_EQUAL_UINT32(4 * MIN, verifyRestartWifiMs(3));
    TEST_ASSERT_EQUAL_UINT32(8 * MIN, verifyRestartWifiMs(4));
    TEST_ASSERT_EQUAL_UINT32(15 * MIN, verifyRestartWifiMs(5));
    TEST_ASSERT_EQUAL_UINT32(15 * MIN, verifyRestartWifiMs(1000));
}

// --- the spacing ---

void spacing_gap_and_hourly_cap() {
    Spacing sp;
    uint32_t t = 5 * MIN;
    TEST_ASSERT_EQUAL_UINT32(0, sp.waitUntil(t));
    sp.note(t);
    TEST_ASSERT_EQUAL_UINT32(t + 30 * S, sp.waitUntil(t + 10 * S));  // never two within 30s
    TEST_ASSERT_EQUAL_UINT32(0, sp.waitUntil(t + 30 * S));
    // Ten in the hour, 31s apart: the eleventh waits for the first's hour to pass.
    for (int i = 1; i < 10; i++) {
        sp.note(t + i * 31 * S);
    }
    const uint32_t last = t + 9 * 31 * S;
    TEST_ASSERT_EQUAL_UINT32(t + 3600 * S, sp.waitUntil(last + 31 * S));
    TEST_ASSERT_EQUAL_UINT32(0, sp.waitUntil(t + 3600 * S));
}

void spacing_forgets_after_an_hour() {
    Spacing sp;
    const uint32_t t = 10 * MIN;
    sp.note(t);
    sp.forget(t + 3600 * S);
    TEST_ASSERT_EQUAL_UINT32(0, sp.lastActionMs);
    for (uint32_t v : sp.times) TEST_ASSERT_EQUAL_UINT32(0, v);
    // A step at millis() == 0 is still counted (kept as 1).
    Spacing z;
    z.note(0);
    TEST_ASSERT_EQUAL_UINT32(1, z.times[0]);
}

// --- the fetches ---

void classify_codes() {
    const char *what = nullptr;
    TEST_ASSERT_EQUAL(Outcome::ANSWERED, classify(200, &what));
    TEST_ASSERT_EQUAL(Outcome::ANSWERED, classify(404));  // the server was reached
    TEST_ASSERT_EQUAL(Outcome::ANSWERED, classify(429));
    TEST_ASSERT_EQUAL(Outcome::NET_FAIL, classify(HTTP_CONNECTION_REFUSED, &what));
    TEST_ASSERT_EQUAL_STRING("no connection made", what);
    TEST_ASSERT_EQUAL(Outcome::NET_FAIL, classify(HTTP_READ_TIMEOUT, &what));
    TEST_ASSERT_EQUAL_STRING("no reply in time", what);
    TEST_ASSERT_EQUAL(Outcome::NET_FAIL, classify(HTTP_CONNECTION_LOST, &what));
    TEST_ASSERT_EQUAL_STRING("the connection lost", what);
    TEST_ASSERT_EQUAL(Outcome::NET_FAIL, classify(HTTP_SEND_HEADER_FAILED));
    TEST_ASSERT_EQUAL(Outcome::NET_FAIL, classify(HTTP_SEND_PAYLOAD_FAILED));
    TEST_ASSERT_EQUAL(Outcome::NET_FAIL, classify(HTTP_NOT_CONNECTED));
    TEST_ASSERT_EQUAL(Outcome::NEITHER, classify(-8));  // HTTPC_ERROR_TOO_LESS_RAM: this device's own
    TEST_ASSERT_EQUAL(Outcome::NEITHER, classify(0));
}

void fetch_run_needs_two_over_a_minute() {
    FetchHealth h;
    const uint32_t t = 20 * MIN;
    note(h, HTTP_CONNECTION_REFUSED, "clouds", t);
    TEST_ASSERT_EQUAL_UINT32(1, h.netFails);
    TEST_ASSERT_EQUAL_STRING("clouds", h.lastWho);
    TEST_ASSERT_FALSE(fetchesFailing(h, t + 5 * MIN, 0));  // one is not a run
    note(h, HTTP_READ_TIMEOUT, "CelesTrak", t + 30 * S);
    TEST_ASSERT_EQUAL_UINT32(2, h.netFails);
    TEST_ASSERT_FALSE(fetchesFailing(h, t + 59 * S, 0));  // two, but not over a minute yet
    TEST_ASSERT_TRUE(fetchesFailing(h, t + 60 * S, 0));
    // An address got since: the minute counts from it.
    TEST_ASSERT_FALSE(fetchesFailing(h, t + 90 * S, t + 45 * S));
    TEST_ASSERT_TRUE(fetchesFailing(h, t + 105 * S, t + 45 * S));
    // An answer ends the run; device trouble neither ends nor counts.
    note(h, -8, "clouds", t + 2 * MIN);
    TEST_ASSERT_EQUAL_UINT32(2, h.netFails);
    TEST_ASSERT_EQUAL_UINT32(2, h.requests);
    note(h, 200, "NTP", t + 3 * MIN);
    TEST_ASSERT_EQUAL_UINT32(0, h.netFails);
    TEST_ASSERT_EQUAL_UINT32(2, h.netFailsEver);
    TEST_ASSERT_EQUAL_UINT32(1, h.answers);
    TEST_ASSERT_EQUAL_UINT32(t + 3 * MIN, h.lastAnswerMs);
    TEST_ASSERT_FALSE(fetchesFailing(h, t + 10 * MIN, 0));
    // A new run starts its own clock.
    note(h, HTTP_CONNECTION_REFUSED, "place search", t + 4 * MIN);
    TEST_ASSERT_EQUAL_UINT32(t + 4 * MIN, h.netFailsSinceMs);
}

// --- the ladder ---

// An episode begun at `t`, as startEpisode() begins one.
static Episode begin(uint32_t t, Cause cause, bool recur = false) {
    Episode ep;
    ep.active = true;
    ep.cause = cause;
    ep.startMs = t;
    ep.lastStepMs = t;
    ep.firstStep = firstStep(cause, recur);
    return ep;
}

// A step taken at `t`, lasting `took`, as takeStep() takes one.
static void step(Episode &ep, Spacing &sp, int n, uint32_t t, uint32_t took, bool deaf = false, uint32_t inARow = 0) {
    TEST_ASSERT_TRUE(stepAllowed(ep, sp, t));
    sp.note(t);
    stepTaken(ep, n, t);
    sp.lastActionMs = t + took;
    stepDone(ep, n, t + took, deaf, inARow);
}

void first_step() {
    TEST_ASSERT_EQUAL_INT(1, firstStep(Cause::OFF_AP, false));
    TEST_ASSERT_EQUAL_INT(1, firstStep(Cause::NO_ANSWER, false));
    TEST_ASSERT_EQUAL_INT(1, firstStep(Cause::FETCH, false));
    TEST_ASSERT_EQUAL_INT(2, firstStep(Cause::WIFI_OFF, false));  // its WiFi not running: restart it
    TEST_ASSERT_EQUAL_INT(2, firstStep(Cause::OFF_AP, true));     // back within 10 minutes
}

// The whole ladder for a link that stays down: rejoin, WiFi restarted at 45s, again at 1 and 2
// minutes, then the restart asked for at 4 minutes, and nothing done to the WiFi after.
void ladder_escalates_to_the_restart() {
    Spacing sp;
    const uint32_t t0 = 30 * MIN;
    Episode ep = begin(t0, Cause::OFF_AP);
    step(ep, sp, 1, t0, 4 * S);
    TEST_ASSERT_EQUAL_UINT32(t0 + 4 * S + 45 * S, ep.nextMs);  // the rejoin given 45s

    uint32_t now = ep.nextMs;
    Decision d = decide(ep, now, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::STEP, d.act);
    TEST_ASSERT_EQUAL_INT(2, d.step);
    TEST_ASSERT_TRUE(d.still);
    step(ep, sp, 2, now, 6 * S);
    TEST_ASSERT_EQUAL_UINT32(1, ep.wifiRestarts);
    TEST_ASSERT_EQUAL_UINT32(now + 6 * S + 1 * MIN, ep.nextMs);  // the WiFi's restart given a minute

    now = ep.nextMs;  // t0 + 1m55s
    d = decide(ep, now, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::STEP, d.act);
    TEST_ASSERT_EQUAL_INT(2, d.step);
    step(ep, sp, 2, now, 6 * S);
    TEST_ASSERT_EQUAL_UINT32(2, ep.wifiRestarts);
    // Two minutes for the second, but the restart's time (t0 + 4m) comes first.
    TEST_ASSERT_EQUAL_UINT32(t0 + 4 * MIN, ep.nextMs);

    now = ep.nextMs;
    d = decide(ep, now, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::ASK_RESTART, d.act);
    TEST_ASSERT_TRUE(ep.restartAsked);
    TEST_ASSERT_EQUAL_UINT32(now + 30 * S, ep.nextMs);

    // Asked, and waiting for the loop: the WiFi restarted again as its own (doubled) time
    // comes - the second's two minutes were up at 3m55s - and the restart never asked twice.
    now = ep.nextMs;  // t0 + 4m30s
    d = decide(ep, now, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::STEP, d.act);
    TEST_ASSERT_EQUAL_INT(2, d.step);
    step(ep, sp, 2, now, 6 * S);
    TEST_ASSERT_EQUAL_UINT32(3, ep.wifiRestarts);
    TEST_ASSERT_EQUAL_UINT32(now + 6 * S + 4 * MIN, ep.nextMs);  // four minutes for the third
    TEST_ASSERT_EQUAL(Act::WAIT, decide(ep, now + 3 * MIN, Verdict::BAD, false, 0).act);
    TEST_ASSERT_EQUAL_UINT32(now + 4 * MIN, ep.nextMs);
    d = decide(ep, ep.nextMs, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::STEP, d.act);
}

// No restart of the WiFi just before the restart's own time.
void no_wifi_restart_just_before_the_restart() {
    Spacing sp;
    const uint32_t t0 = 30 * MIN;
    Episode ep = begin(t0, Cause::OFF_AP);
    step(ep, sp, 1, t0, 1 * S);
    step(ep, sp, 2, t0 + 2 * MIN + 30 * S, 1 * S);  // a late first restart of the WiFi
    // Its minute is up at 3m31s; the restart is due at 4m, under a minute away: wait for it.
    const uint32_t now = t0 + 3 * MIN + 31 * S;
    const Decision d = decide(ep, now, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::WAIT, d.act);
    TEST_ASSERT_EQUAL_UINT32(t0 + 4 * MIN, ep.nextMs);
}

// A C6 that answers nothing: judged at once after the step, and the restart asked for at once.
void deaf_c6_restarts_at_once() {
    Spacing sp;
    const uint32_t t0 = 30 * MIN;
    Episode ep = begin(t0, Cause::NO_ANSWER);
    step(ep, sp, 1, t0, 5 * S, true);
    TEST_ASSERT_EQUAL_UINT32(t0 + 5 * S, ep.nextMs);
    const Decision d = decide(ep, ep.nextMs, Verdict::BAD, true, 0);
    TEST_ASSERT_EQUAL(Act::ASK_RESTART, d.act);
    // Then no step: another look a minute on.
    const uint32_t now = ep.nextMs;
    TEST_ASSERT_EQUAL(Act::WAIT, decide(ep, now, Verdict::BAD, true, 0).act);
    TEST_ASSERT_EQUAL_UINT32(now + 1 * MIN, ep.nextMs);
}

// Deaf again after a restart that did not help: it waits its 20 minutes, taking no step.
void deaf_after_a_restart_waits_its_turn() {
    Spacing sp;
    const uint32_t t0 = 30 * MIN;
    Episode ep = begin(t0, Cause::NO_ANSWER);
    step(ep, sp, 1, t0, 5 * S, true, 1);
    const Decision d = decide(ep, ep.nextMs, Verdict::BAD, true, 1);
    TEST_ASSERT_EQUAL(Act::WAIT, d.act);
    TEST_ASSERT_EQUAL_UINT32(t0 + 20 * MIN, ep.nextMs);
    TEST_ASSERT_EQUAL(Act::ASK_RESTART, decide(ep, ep.nextMs, Verdict::BAD, true, 1).act);
}

void ends() {
    Spacing sp;
    const uint32_t t0 = 30 * MIN;
    Episode ep = begin(t0, Cause::FETCH);
    step(ep, sp, 1, t0, 3 * S);
    TEST_ASSERT_EQUAL(Act::END_RECOVERED, decide(ep, ep.nextMs, Verdict::GOOD, false, 0).act);
    TEST_ASSERT_EQUAL(Act::END_LEFT, decide(ep, ep.nextMs, Verdict::UNKNOWN, false, 0).act);
    // Nothing to judge by: asked again every 30s, given up 10 minutes after the step.
    uint32_t now = ep.nextMs;
    TEST_ASSERT_EQUAL(Act::WAIT, decide(ep, now, Verdict::WAIT, false, 0).act);
    TEST_ASSERT_EQUAL_UINT32(now + 30 * S, ep.nextMs);
    TEST_ASSERT_EQUAL(Act::WAIT, decide(ep, t0 + 10 * MIN, Verdict::WAIT, false, 0).act);
    TEST_ASSERT_EQUAL(Act::END_GAVE_UP, decide(ep, t0 + 10 * MIN + 1, Verdict::WAIT, false, 0).act);
}

// A step held off by the spacing is taken when the spacing allows.
void held_off_step_is_taken_later() {
    Spacing sp;
    const uint32_t t0 = 30 * MIN;
    sp.note(t0 - 10 * S);  // a step of the last episode, 10s ago
    Episode ep = begin(t0, Cause::OFF_AP, true);
    TEST_ASSERT_FALSE(stepAllowed(ep, sp, t0));
    TEST_ASSERT_EQUAL_UINT32(t0 + 20 * S, ep.nextMs);
    const Decision d = decide(ep, ep.nextMs, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::STEP, d.act);
    TEST_ASSERT_EQUAL_INT(2, d.step);  // recurring: the first step is 2
    TEST_ASSERT_FALSE(d.still);
}

// The handover to the net task's rejoin: only for a link plainly down, after the join's time.
void handover() {
    Spacing sp;
    const uint32_t t0 = 30 * MIN;
    Episode ep = begin(t0, Cause::OFF_AP);
    step(ep, sp, 1, t0, 14 * S);
    TEST_ASSERT_FALSE(handOver(ep, t0 + 19 * S, true, false));  // the join still has its time
    TEST_ASSERT_TRUE(handOver(ep, t0 + 20 * S, true, false));
    TEST_ASSERT_FALSE(handOver(ep, t0 + 60 * S, false, false));  // the Tab5 believes it is up: the ladder's
    TEST_ASSERT_FALSE(handOver(ep, t0 + 60 * S, true, true));    // stopped, or taken back: the ladder's
    Episode none;
    TEST_ASSERT_FALSE(handOver(none, t0 + 60 * S, true, false));
}

// The ladder across millis()' wrap: every comparison by difference.
void ladder_across_the_wrap() {
    Spacing sp;
    const uint32_t t0 = 0xFFFFFFFFu - 20 * S;
    Episode ep = begin(t0, Cause::OFF_AP);
    step(ep, sp, 1, t0, 4 * S);
    TEST_ASSERT_EQUAL_UINT32(t0 + 49 * S, ep.nextMs);  // past the wrap
    TEST_ASSERT_TRUE(ep.nextMs < t0);
    TEST_ASSERT_EQUAL_UINT32(t0 + 34 * S, sp.waitUntil(t0 + 10 * S));  // 30s from the step's end
    const Decision d = decide(ep, ep.nextMs, Verdict::BAD, false, 0);
    TEST_ASSERT_EQUAL(Act::STEP, d.act);
    TEST_ASSERT_EQUAL_INT(2, d.step);
    step(ep, sp, 2, ep.nextMs, 6 * S);
    TEST_ASSERT_EQUAL(Act::WAIT, decide(ep, ep.lastStepMs + 30 * S, Verdict::BAD, false, 0).act);
    TEST_ASSERT_EQUAL(Act::ASK_RESTART, decide(ep, t0 + 4 * MIN, Verdict::BAD, false, 0).act);
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(restart_after);
    RUN_TEST(verify_restart_wifi_doubles_to_a_quarter_hour);
    RUN_TEST(spacing_gap_and_hourly_cap);
    RUN_TEST(spacing_forgets_after_an_hour);
    RUN_TEST(classify_codes);
    RUN_TEST(fetch_run_needs_two_over_a_minute);
    RUN_TEST(first_step);
    RUN_TEST(ladder_escalates_to_the_restart);
    RUN_TEST(no_wifi_restart_just_before_the_restart);
    RUN_TEST(deaf_c6_restarts_at_once);
    RUN_TEST(deaf_after_a_restart_waits_its_turn);
    RUN_TEST(ends);
    RUN_TEST(held_off_step_is_taken_later);
    RUN_TEST(handover);
    RUN_TEST(ladder_across_the_wrap);
    return UNITY_END();
}
