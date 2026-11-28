// The WiFi watchdog's decisions, as plain logic the net task drives and the host tests check:
// its timings, the spacing of its steps, the count of how Overpass's own fetches end, and the
// ladder - when a step is taken, which, when the restart is asked for, when it all ends.
// Lifted out of overhead's src/wifi_watch.cpp (MIT; overhead-cpp release-1.6.0 @ bf5b201,
// the same file as desktop @ 0af7c1b), its logic, names and comments kept; the device side -
// asking the C6, the steps themselves, the log - is lib/overhead_shared/src/wifi_watch.cpp.
//
// Times are millis(): unsigned, compared by difference, so they stay right as millis() comes
// round every 49.7 days.
#pragma once

#include <cstddef>
#include <cstdint>

namespace wifiwatch {
namespace ladder {

// --- the timings ---------------------------------------------------------------

// The link's truth asked of the C6 this often, and not within this long of any of the link's
// events or a step of the ladder: the framework answers an event with requests of its own to
// the C6, and two requests from two tasks at once can get each other's answers in ESP-Hosted
// 2.12.13.
constexpr uint32_t PROBE_EVERY_MS = 10000;
constexpr uint32_t PROBE_QUIET_MS = 8000;
// A request to the C6 that fails after this long went unanswered: ESP-Hosted gives each 5s,
// and says ESP_FAIL whether it timed out or was refused.
constexpr uint32_t NO_ANSWER_MS = 4000;
// Answers of "not on the network" in a row that mean it, 10s apart: one could be the moment
// of a roam.
constexpr int OFF_AP_RUN = 2;
// Requests unanswered in a row that mean the C6 hears nothing at all: the link check's, and
// then the rejoin's own. Had the first only been slow, its late answer would have come in the
// second's five seconds and been taken by it - so two in a row is ten seconds of silence, not
// one slow reply. And every step after is another request that cannot reach it.
constexpr uint32_t DEAF_RUN = 2;

// The fetches - CelesTrak's, the clouds', the place search's, and NTP's answers - failing at
// the network this many times in a row, over at least this long, while the link looks up.
// Overhead's feed asks every 30s and wants three over a minute; Overpass's fetches are hours
// apart (the clouds' retries 1, 2, 5 and 15 minutes after a failure, CelesTrak's 15 minutes
// or more), so two, still a minute apart at least. The router asked at most this often while
// it lasts.
constexpr uint32_t FETCH_FAILS = 2;
constexpr uint32_t FETCH_MIN_MS = 60000;
constexpr uint32_t ROUTER_RECHECK_MS = 120000;
constexpr uint32_t ROUTER_WAIT_MS = 2500;  // per port asked

// How long a step is given before it is judged: the rejoin 45s, the WiFi's restart a minute
// and then twice as long each time it is done again, to a quarter of an hour.
constexpr uint32_t VERIFY_REJOIN_MS = 45000;
constexpr uint32_t VERIFY_RESTART_WIFI_MS = 60000;
constexpr uint32_t VERIFY_MOST_MS = 15 * 60000;
// Joining waited on as the net task's rejoin waits.
constexpr uint32_t JOIN_WAIT_MS = 12000;
// Overpass's own: a step that leaves the link plainly down - the Tab5 knows it, the WiFi not
// left stopped, not taken back without an address - is handed to the net task's ordinary
// rejoin this long after it, its join given its time, rather than at the step's judging,
// which can be a quarter of an hour off. The net task's rejoin waits while the watchdog has
// the link, so the two never both rejoin.
constexpr uint32_t HANDOVER_MS = 20000;
// Trouble back within this long of the last ending starts the ladder a step up: the first
// step was not enough to keep it away.
constexpr uint32_t RECUR_MS = 10 * 60000;
// Never two steps closer than this, nor more than this many in an hour, whatever brings them
// on.
constexpr uint32_t MIN_ACTION_GAP_MS = 30000;
constexpr size_t MAX_ACTIONS_PER_HOUR = 10;

// The restart, after this long of failed recovery - longer for each restart in a row that has
// not brought the link back, as a restart that did not help once is unlikely to the next time
// either.
constexpr uint32_t RESTART_AFTER_MS[] = {4 * 60000, 20 * 60000, 60 * 60000, 120 * 60000};

// The restart at a quiet moment, for a request that went unanswered: not made again in the
// boot after one until that boot has been up this long - a C6 slow to answer now and then
// would otherwise have the Tab5 restarting every time it was left alone.
constexpr int64_t QUIET_AGAIN_US = 12LL * 3600 * 1000000;

// How far into an episode its restart is asked for: 4 minutes, and longer for each restart in
// a row that has not brought the link back. At once for a C6 that hears nothing - see
// DEAF_RUN - unless restarts in a row have not been helping, when it waits its turn like any
// other.
uint32_t restartAfterMs(uint32_t restartsInARow, bool deaf);

// How long the n-th restart of the WiFi in a row is given: a minute, then twice as long each
// time, to a quarter of an hour.
uint32_t verifyRestartWifiMs(uint32_t n);

// --- the steps' spacing ----------------------------------------------------------

struct Spacing {
    uint32_t lastActionMs = 0;
    uint32_t times[MAX_ACTIONS_PER_HOUR] = {};
    size_t next = 0;

    // 0 if a step may be taken now; otherwise when one may.
    uint32_t waitUntil(uint32_t now) const;
    // A step taken at `now`.
    void note(uint32_t now);
    // The times that only matter for an hour, let go once they are past it - before millis()
    // can come round to where an old one reads as new, and holds a step off for an hour for
    // nothing.
    void forget(uint32_t now);
};

// --- the fetches -------------------------------------------------------------------

// HTTPClient's codes for a request that failed (HTTPClient.h's HTTPC_ERROR_*; the device side
// checks they match).
constexpr int HTTP_CONNECTION_REFUSED = -1;
constexpr int HTTP_SEND_HEADER_FAILED = -2;
constexpr int HTTP_SEND_PAYLOAD_FAILED = -3;
constexpr int HTTP_NOT_CONNECTED = -4;
constexpr int HTTP_CONNECTION_LOST = -5;
constexpr int HTTP_READ_TIMEOUT = -11;

// How one request ended: answered (any HTTP status at all - the server was reached), failed
// at the network, or neither - out of memory and the like, which are this device's own trouble
// and no sign of the network's.
enum class Outcome : uint8_t { ANSWERED, NET_FAIL, NEITHER };
// `what`, if given, says a network failure in words.
Outcome classify(int code, const char **what = nullptr);

// overhead's AdsbFeedHealth, for Overpass's fetches.
struct FetchHealth {
    uint32_t requests = 0;         // requests made since boot
    uint32_t answers = 0;          // of them answered, since boot
    uint32_t lastAnswerMs = 0;     // millis() one last answered; 0 never
    uint32_t netFails = 0;         // network failures in a row since then
    uint32_t netFailsEver = 0;     // network failures since boot
    uint32_t netFailsSinceMs = 0;  // when the first of the run was
    uint32_t lastNetFailMs = 0;
    const char *lastNetFail = "";  // the last one, in words
    const char *lastWho = "";      // whose it was: "CelesTrak", "clouds", ...
};

// A request's end, counted: `code` HTTPClient's (an HTTP status, or a negative error).
void note(FetchHealth &h, int code, const char *who, uint32_t now);

// Whether the fetches say the link may be stuck: FETCH_FAILS in a row, over at least
// FETCH_MIN_MS - from the run's first failure, or from an address got since (`gotIpSeenMs`,
// 0 for none known), the link a new one then. Ages compared, not times.
bool fetchesFailing(const FetchHealth &h, uint32_t now, uint32_t gotIpSeenMs);

// --- the ladder -----------------------------------------------------------------

enum class Cause : uint8_t { OFF_AP, WIFI_OFF, NO_ANSWER, FETCH };

struct Episode {
    bool active = false;
    Cause cause = Cause::OFF_AP;
    uint32_t startMs = 0;
    int firstStep = 1;
    int lastStep = 0;  // 1 rejoined, 2 the WiFi restarted; 0 none yet
    // When the last step was taken - or the trouble began, before one has been - and the
    // counts then: what has changed since is what judges it. The counts, not times, decide
    // whether anything has.
    uint32_t lastStepMs = 0;
    uint32_t assocsAtStep = 0, gotIpsAtStep = 0, answersAtStep = 0, netFailsAtStep = 0;
    uint32_t nextMs = 0;  // when it is next judged
    uint32_t wifiRestarts = 0;
    bool restartAsked = false;
};

// The step an episode starts at: 2, the WiFi restarted, for a C6 whose WiFi is not running or
// for trouble back within RECUR_MS of the last; 1, the network rejoined, otherwise.
int firstStep(Cause cause, bool recur);

// How the link is, at a step's time: back, still down, out of the watchdog's hands (the Tab5
// knows the link is down, for a reason the ordinary reconnect is for), or nothing to judge it
// by yet.
enum class Verdict : uint8_t { GOOD, BAD, UNKNOWN, WAIT };

// What decide() says to do. WAIT: nothing now, ep.nextMs set to when it is judged again.
enum class Act : uint8_t { WAIT, END_RECOVERED, END_LEFT, END_GAVE_UP, ASK_RESTART, STEP };
struct Decision {
    Act act = Act::WAIT;
    int step = 0;        // for STEP
    bool still = false;  // for STEP: "still down after step N" to be said first
};

// overhead's decide(), the verdict given: judged at ep.nextMs while an episode is active.
// ASK_RESTART sets ep.restartAsked and judges again a MIN_ACTION_GAP_MS later; the steps are
// the caller's, through stepAllowed() and stepDone().
Decision decide(Episode &ep, uint32_t now, Verdict v, bool deaf, uint32_t restartsInARow);

// Whether a step may be taken now, by the spacing: if not, ep.nextMs is set to when it may
// and false returned.
bool stepAllowed(Episode &ep, const Spacing &sp, uint32_t now);

// After a step that started at `startMs` and ended at `done`: what it was, and when it is
// judged - straight away for a C6 that has answered neither of the last two requests (the
// restart's to mend, and nothing else's); after its time otherwise, but never past the
// restart's own time, which isn't put off by the steps' spacing.
void stepTaken(Episode &ep, int step, uint32_t startMs);
void stepDone(Episode &ep, int step, uint32_t done, bool deaf, uint32_t restartsInARow);

// Overpass's handover (see HANDOVER_MS): whether an active episode should end now, left to the
// net task's ordinary rejoin. `knownDown`: WiFi.status() is not connected; `badDown`: and
// that is a state the ordinary rejoin cannot mend - the WiFi left stopped, or the network
// taking the Tab5 back without an address - which stays the ladder's.
bool handOver(const Episode &ep, uint32_t now, bool knownDown, bool badDown);

}  // namespace ladder
}  // namespace wifiwatch
