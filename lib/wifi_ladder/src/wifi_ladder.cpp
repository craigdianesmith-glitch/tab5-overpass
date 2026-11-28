// See wifi_ladder.h. Each function is the part of overhead's src/wifi_watch.cpp (release-1.6.0
// @ bf5b201, MIT) named beside it, with the device's calls taken out.
#include "wifi_ladder.h"

#include <algorithm>

namespace wifiwatch {
namespace ladder {

// overhead: restartAfterMs().
uint32_t restartAfterMs(uint32_t restartsInARow, bool deaf) {
    if (deaf && restartsInARow == 0) {
        return 0;
    }
    constexpr uint32_t LAST = sizeof RESTART_AFTER_MS / sizeof RESTART_AFTER_MS[0] - 1;
    return RESTART_AFTER_MS[std::min(restartsInARow, LAST)];
}

// overhead: verifyRestartWifiMs().
uint32_t verifyRestartWifiMs(uint32_t n) {
    return std::min(VERIFY_RESTART_WIFI_MS << std::min<uint32_t>(n > 0 ? n - 1 : 0, 4), VERIFY_MOST_MS);
}

// overhead: actionWaitUntil().
uint32_t Spacing::waitUntil(uint32_t now) const {
    if (lastActionMs != 0 && now - lastActionMs < MIN_ACTION_GAP_MS) {
        return lastActionMs + MIN_ACTION_GAP_MS;
    }
    uint32_t oldest = times[next];  // the slot written longest ago
    if (oldest != 0 && now - oldest < 3600000) {
        return oldest + 3600000;
    }
    return 0;
}

// overhead: noteAction().
void Spacing::note(uint32_t now) {
    times[next] = now != 0 ? now : 1;
    next = (next + 1) % MAX_ACTIONS_PER_HOUR;
    lastActionMs = now;
}

// overhead: forgetOldTimes(), its spacing part.
void Spacing::forget(uint32_t now) {
    for (uint32_t &t : times) {
        if (t != 0 && now - t >= 3600000) {
            t = 0;
        }
    }
    if (lastActionMs != 0 && now - lastActionMs >= 3600000) {
        lastActionMs = 0;
    }
}

// overhead: adsb_client.cpp's noteOutcome().
Outcome classify(int code, const char **what) {
    const char *w = "";
    Outcome o = Outcome::NEITHER;
    if (code > 0) {
        o = Outcome::ANSWERED;
    } else {
        switch (code) {
        case HTTP_CONNECTION_REFUSED:
            // The name not looked up, the server not reached, or the TLS handshake not made:
            // HTTPClient says the same for all three.
            w = "no connection made";
            o = Outcome::NET_FAIL;
            break;
        case HTTP_READ_TIMEOUT:
            w = "no reply in time";
            o = Outcome::NET_FAIL;
            break;
        case HTTP_SEND_HEADER_FAILED:
        case HTTP_SEND_PAYLOAD_FAILED:
        case HTTP_NOT_CONNECTED:
        case HTTP_CONNECTION_LOST:
            w = "the connection lost";
            o = Outcome::NET_FAIL;
            break;
        default:
            break;
        }
    }
    if (what) {
        *what = w;
    }
    return o;
}

// overhead: adsb_client.cpp's noteOutcome(), noteAnswered() and noteNetFail().
void note(FetchHealth &h, int code, const char *who, uint32_t now) {
    const char *what = "";
    Outcome o = classify(code, &what);
    if (o == Outcome::NEITHER) {
        return;  // never made, or this device's own trouble: not counted at all
    }
    h.requests++;
    if (o == Outcome::ANSWERED) {
        h.answers++;
        h.lastAnswerMs = now != 0 ? now : 1;
        h.netFails = 0;
        return;
    }
    if (h.netFails == 0) {
        h.netFailsSinceMs = now;
    }
    h.netFails++;
    h.netFailsEver++;
    h.lastNetFailMs = now;
    h.lastNetFail = what;
    h.lastWho = who ? who : "";
}

// overhead: checkFeed(), its threshold.
bool fetchesFailing(const FetchHealth &h, uint32_t now, uint32_t gotIpSeenMs) {
    if (h.netFails < FETCH_FAILS) {
        return false;
    }
    uint32_t age = now - h.netFailsSinceMs;
    if (gotIpSeenMs != 0 && now - gotIpSeenMs < age) {
        age = now - gotIpSeenMs;
    }
    return age >= FETCH_MIN_MS;
}

// overhead: startEpisode(), its first step.
int firstStep(Cause cause, bool recur) { return cause == Cause::WIFI_OFF || recur ? 2 : 1; }

// overhead: decide().
Decision decide(Episode &ep, uint32_t now, Verdict v, bool deaf, uint32_t restartsInARow) {
    Decision d;
    if (v == Verdict::GOOD) {
        d.act = Act::END_RECOVERED;
        return d;
    }
    if (v == Verdict::UNKNOWN) {
        d.act = Act::END_LEFT;
        return d;
    }
    if (v == Verdict::WAIT) {
        // Nothing to judge it by - the router could not be asked, and no request has gone
        // since the step. Asked again shortly; not for ever.
        if (now - ep.lastStepMs > RECUR_MS) {
            d.act = Act::END_GAVE_UP;
        } else {
            ep.nextMs = now + MIN_ACTION_GAP_MS;
        }
        return d;
    }
    const uint32_t after = restartAfterMs(restartsInARow, deaf);
    if (!ep.restartAsked && now - ep.startMs >= after) {
        // The loop takes it within a pass unless it has to wait; nothing is done to the WiFi
        // in the meantime.
        ep.restartAsked = true;
        ep.nextMs = now + MIN_ACTION_GAP_MS;
        d.act = Act::ASK_RESTART;
        return d;
    }
    const uint32_t restartAt = ep.startMs + after;
    if (deaf) {
        // No step - each is another request to a C6 that has answered none of the last two -
        // only the restart, when its time comes; once it is asked for, another look each
        // minute while the loop holds it, for the router answering again.
        ep.nextMs = ep.restartAsked ? now + VERIFY_RESTART_WIFI_MS : restartAt;
        return d;
    }
    if (ep.lastStep == 0) {
        d.act = Act::STEP;  // held off by the spacing when the trouble began
        d.step = ep.firstStep;
        return d;
    }
    if (ep.lastStep == 1) {
        d.act = Act::STEP;
        d.step = 2;
        d.still = true;
        return d;
    }
    if (!ep.restartAsked && (int32_t)(restartAt - now) > 0 && restartAt - now <= VERIFY_RESTART_WIFI_MS) {
        ep.nextMs = restartAt;  // the restart's time is near: no restart of the WiFi just before it
        return d;
    }
    const uint32_t again = ep.lastStepMs + verifyRestartWifiMs(ep.wifiRestarts);
    if ((int32_t)(now - again) >= 0) {
        d.act = Act::STEP;
        d.step = 2;
        d.still = true;
    } else {
        ep.nextMs = again;  // woken early for the restart's time; the next restart of the WiFi when it is due
    }
    return d;
}

// overhead: takeStep(), its spacing.
bool stepAllowed(Episode &ep, const Spacing &sp, uint32_t now) {
    const uint32_t until = sp.waitUntil(now);
    if (until != 0) {
        ep.nextMs = until;
        return false;
    }
    return true;
}

// overhead: takeStep(), as the step starts. Judged from the step's start: a joining it makes
// itself that gets no address is the network taking the Tab5 back like any other.
void stepTaken(Episode &ep, int step, uint32_t startMs) {
    ep.lastStep = step;
    ep.lastStepMs = startMs;
}

// overhead: takeStep(), once the step is done.
void stepDone(Episode &ep, int step, uint32_t done, bool deaf, uint32_t restartsInARow) {
    if (step == 2) {
        ep.wifiRestarts++;
    }
    if (deaf) {
        ep.nextMs = done;
        return;
    }
    ep.nextMs = done + (step == 2 ? verifyRestartWifiMs(ep.wifiRestarts) : VERIFY_REJOIN_MS);
    const uint32_t restartAt = ep.startMs + restartAfterMs(restartsInARow, deaf);
    if (!ep.restartAsked && (int32_t)(restartAt - done) > 0 && (int32_t)(restartAt - ep.nextMs) < 0) {
        ep.nextMs = restartAt;
    }
}

bool handOver(const Episode &ep, uint32_t now, bool knownDown, bool badDown) {
    return ep.active && knownDown && !badDown && now - ep.lastStepMs >= HANDOVER_MS;
}

}  // namespace ladder
}  // namespace wifiwatch
