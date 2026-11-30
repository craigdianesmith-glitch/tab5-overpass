// Host unit tests for the pass alerts (lib/alerts):
//   ~/.platformio/penv/bin/pio test -e native
// The schedule: the filters (brightness, favourites, invisible passes), the lead times, one alert
// a pass when several are due, never the same alert twice across re-predictions (a pass moved
// by seconds, its rise's minute tipping over), the grace for a late one, the development
// command's synthetic pass kept apart; quiet hours across midnight and in other time zones; the
// automatic sky view's idle rule; and the two sounds (their length, no clipping, a click-free
// start and an end at 0, the rise brighter than the chime).
#include <unity.h>

#include <cmath>
#include <cstdlib>
#include <vector>

#include "alert_logic.h"
#include "alert_sound.h"

using namespace alerts;

void setUp() {}
void tearDown() {}

namespace {

constexpr double kMin = 1.0 / 1440.0, kSec = 1.0 / 86400.0;
constexpr double kT0 = 2461373.25;  // 28 Nov 2026, 18:00 UTC

Candidate pass(uint32_t norad, double visStartJd, float mag, bool fav = false, bool visible = true) {
    Candidate c;
    c.norad = norad;
    c.aosJd = visStartJd - 30 * kSec;
    c.visStartJd = visStartJd;
    c.visEndJd = visStartJd + 4 * kMin;
    c.peakMag = mag;
    c.visible = visible;
    c.favourite = fav;
    return c;
}

// Every alert the schedule sounds from `from` to `to`, stepping a second at a time as the UI does.
std::vector<Entry> run(Schedule &s, double from, double to) {
    std::vector<Entry> out;
    Entry e;
    for (double t = from; t <= to; t += kSec)
        while (s.due(t, e)) out.push_back(e);
    return out;
}

}  // namespace

static void filters_brightness_favourites_and_visibility() {
    TEST_ASSERT_TRUE(wanted(pass(1, kT0, 2.0f), 3.0f));
    TEST_ASSERT_TRUE(wanted(pass(1, kT0, 3.0f), 3.0f));
    TEST_ASSERT_FALSE(wanted(pass(1, kT0, 3.5f), 3.0f));
    TEST_ASSERT_TRUE(wanted(pass(25544, kT0, 4.5f, true), 3.0f));       // a favourite, however faint
    TEST_ASSERT_FALSE(wanted(pass(1, kT0, NAN), 3.0f));                 // unknown brightness
    TEST_ASSERT_TRUE(wanted(pass(25544, kT0, NAN, true), 3.0f));
    TEST_ASSERT_FALSE(wanted(pass(25544, kT0, -3.0f, true, false), 3.0f));  // never seen: never
}

static void lead_times_fall_before_the_visible_start() {
    Schedule s;
    std::vector<Candidate> ps = {pass(25544, kT0 + 60 * kMin, -2.0f, true)};
    s.rebuild(ps, kAllLeads, 3.0f, kT0);
    TEST_ASSERT_EQUAL(4, (int)s.waiting());
    const auto &e = s.entries();
    TEST_ASSERT_DOUBLE_WITHIN(0.01 * kSec, kT0 + 45 * kMin, e[0].fireJd);
    TEST_ASSERT_DOUBLE_WITHIN(0.01 * kSec, kT0 + 55 * kMin, e[1].fireJd);
    TEST_ASSERT_DOUBLE_WITHIN(0.01 * kSec, kT0 + 59 * kMin, e[2].fireJd);
    TEST_ASSERT_DOUBLE_WITHIN(0.01 * kSec, kT0 + 60 * kMin, e[3].fireJd);
    TEST_ASSERT_EQUAL(kLeadRise, e[3].lead);
    // The default: 5 minutes and at rise.
    Schedule d;
    d.rebuild(ps, kDefaultLeads, 3.0f, kT0);
    TEST_ASSERT_EQUAL(2, (int)d.waiting());
    const auto fired = run(d, kT0, kT0 + 61 * kMin);
    TEST_ASSERT_EQUAL(2, (int)fired.size());
    TEST_ASSERT_EQUAL(kLead5, fired[0].lead);
    TEST_ASSERT_EQUAL(kLeadRise, fired[1].lead);
    // None of the leads: nothing.
    Schedule n;
    n.rebuild(ps, 0, 3.0f, kT0);
    TEST_ASSERT_EQUAL(0, (int)n.waiting());
}

static void filtered_passes_are_not_scheduled() {
    Schedule s;
    std::vector<Candidate> ps = {pass(1, kT0 + 10 * kMin, 4.0f), pass(2, kT0 + 20 * kMin, 1.0f),
                                 pass(3, kT0 + 30 * kMin, 1.0f, false, false), pass(48274, kT0 + 40 * kMin, 5.0f, true)};
    s.rebuild(ps, kLeadRise, 3.0f, kT0);
    TEST_ASSERT_EQUAL(2, (int)s.waiting());
    TEST_ASSERT_EQUAL_UINT32(2, s.entries()[0].norad);
    TEST_ASSERT_EQUAL_UINT32(48274, s.entries()[1].norad);
    // A fainter limit lets the first in.
    s.rebuild(ps, kLeadRise, 4.0f, kT0);
    TEST_ASSERT_EQUAL(3, (int)s.waiting());
}

static void a_re_prediction_never_repeats_an_alert() {
    Schedule s;
    // The rise at 18:29:59.5: its minute tips over when the next run puts it a second later.
    const double vis = kT0 + 30 * kMin - 0.5 * kSec;
    std::vector<Candidate> ps = {pass(25544, vis, -2.0f, true)};
    s.rebuild(ps, kDefaultLeads, 3.0f, kT0);
    auto fired = run(s, kT0, vis - 4 * kMin);  // the 5-minute alert
    TEST_ASSERT_EQUAL(1, (int)fired.size());
    // Predicted again, the pass a second (then three) later: the 5-minute alert stays fired.
    for (double shift : {1.0, 3.0, -2.0}) {
        std::vector<Candidate> again = {pass(25544, vis + shift * kSec, -2.0f, true)};
        s.rebuild(again, kDefaultLeads, 3.0f, vis - 4 * kMin);
        TEST_ASSERT_EQUAL(1, (int)s.waiting());  // only the rise to come
        TEST_ASSERT_EQUAL(kLeadRise, s.next()->lead);
    }
    fired = run(s, vis - 4 * kMin, vis + 2 * kMin);
    TEST_ASSERT_EQUAL(1, (int)fired.size());
    TEST_ASSERT_EQUAL(kLeadRise, fired[0].lead);
    // And once more after the rise: nothing again.
    std::vector<Candidate> late = {pass(25544, vis + 2 * kSec, -2.0f, true)};
    s.rebuild(late, kDefaultLeads, 3.0f, vis + 10 * kSec);
    TEST_ASSERT_EQUAL(0, (int)run(s, vis + 10 * kSec, vis + 5 * kMin).size());
    // The same satellite's next pass (an orbit on) is its own.
    std::vector<Candidate> nextOrbit = {pass(25544, vis + 93 * kMin, -2.0f, true)};
    s.rebuild(nextOrbit, kDefaultLeads, 3.0f, vis + 10 * kSec);
    TEST_ASSERT_EQUAL(2, (int)s.waiting());
}

static void one_alert_a_pass_when_several_are_due() {
    // Made at 3 minutes before: 15 and 5 are long gone (dropped), the 1 and the rise to come.
    Schedule s;
    const double vis = kT0 + 3 * kMin;
    std::vector<Candidate> ps = {pass(25544, vis, -2.0f, true)};
    s.rebuild(ps, kAllLeads, 3.0f, kT0);
    TEST_ASSERT_EQUAL(2, (int)s.waiting());
    // Made 40 s after the 5-minute point with 15/5/1 due (5 within the grace): one alert, the 5.
    Schedule t;
    const double vis2 = kT0 + 5 * kMin - 40 * kSec;
    std::vector<Candidate> ps2 = {pass(20580, vis2, 1.0f)};
    t.rebuild(ps2, kAllLeads, 3.0f, kT0);
    Entry e;
    TEST_ASSERT_TRUE(t.due(kT0, e));
    TEST_ASSERT_EQUAL(kLead5, e.lead);
    TEST_ASSERT_FALSE(t.due(kT0, e));
    // The clock jumping past the 1-minute point and the rise together: one, the rise.
    TEST_ASSERT_TRUE(t.due(vis2 + 5 * kSec, e));
    TEST_ASSERT_EQUAL(kLeadRise, e.lead);
    TEST_ASSERT_FALSE(t.due(vis2 + 6 * kSec, e));
    TEST_ASSERT_EQUAL(0, (int)t.waiting());
    // Two passes due together: one now, the other at the next call.
    Schedule u;
    std::vector<Candidate> two = {pass(1, kT0 + 10 * kSec, 1.0f), pass(2, kT0 + 10 * kSec, 1.0f)};
    u.rebuild(two, kLeadRise, 3.0f, kT0);
    TEST_ASSERT_TRUE(u.due(kT0 + 11 * kSec, e));
    const uint32_t first = e.norad;
    TEST_ASSERT_TRUE(u.due(kT0 + 12 * kSec, e));
    TEST_ASSERT_NOT_EQUAL(first, e.norad);
}

static void an_alert_past_the_grace_is_let_go() {
    Schedule s;
    std::vector<Candidate> ps = {pass(1, kT0 + 2 * kMin, 1.0f)};
    s.rebuild(ps, kLeadRise, 3.0f, kT0);
    Entry e;
    TEST_ASSERT_FALSE(s.due(kT0 + 2 * kMin + (kGraceSeconds + 5) * kSec, e));
    TEST_ASSERT_EQUAL(0, (int)s.waiting());
    // Within it: sounded late.
    Schedule t;
    t.rebuild(ps, kLeadRise, 3.0f, kT0);
    TEST_ASSERT_TRUE(t.due(kT0 + 2 * kMin + (kGraceSeconds - 5) * kSec, e));
}

static void the_synthetic_pass_is_kept_apart() {
    Schedule s;
    const Candidate real = pass(25544, kT0 + 1.5 * kMin, -2.0f, true);  // a real pass due soon too
    std::vector<Candidate> ps = {real};
    s.rebuild(ps, kDefaultLeads, 3.0f, kT0);
    s.addSynthetic(real, kT0 + 70 * kSec, kLead1 | kLeadRise, kT0);
    TEST_ASSERT_EQUAL(3, (int)s.waiting());  // the real rise (its 5 min is past), synthetic 1 min + rise
    // A rebuild keeps the synthetic ones.
    s.rebuild(ps, kDefaultLeads, 3.0f, kT0 + kSec);
    TEST_ASSERT_EQUAL(3, (int)s.waiting());
    const auto fired = run(s, kT0, kT0 + 3 * kMin);
    TEST_ASSERT_EQUAL(3, (int)fired.size());
    TEST_ASSERT_TRUE(fired[0].synthetic);
    TEST_ASSERT_EQUAL(kLead1, fired[0].lead);
    TEST_ASSERT_DOUBLE_WITHIN(1.5 * kSec, kT0 + 10 * kSec, fired[0].fireJd);
    TEST_ASSERT_TRUE(fired[1].synthetic);
    TEST_ASSERT_EQUAL(kLeadRise, fired[1].lead);
    TEST_ASSERT_FALSE(fired[2].synthetic);
    TEST_ASSERT_EQUAL(kLeadRise, fired[2].lead);
    // It names the real pass (for its row and the dome).
    TEST_ASSERT_EQUAL_DOUBLE(real.aosJd, fired[0].aosJd);
}

static void quiet_hours_across_midnight() {
    const int from = 23 * 60, until = 7 * 60;
    TEST_ASSERT_TRUE(quietAt(23 * 60, true, from, until));
    TEST_ASSERT_TRUE(quietAt(0, true, from, until));
    TEST_ASSERT_TRUE(quietAt(3 * 60 + 15, true, from, until));
    TEST_ASSERT_TRUE(quietAt(6 * 60 + 59, true, from, until));
    TEST_ASSERT_FALSE(quietAt(7 * 60, true, from, until));
    TEST_ASSERT_FALSE(quietAt(22 * 60 + 59, true, from, until));
    TEST_ASSERT_FALSE(quietAt(12 * 60, true, from, until));
    TEST_ASSERT_FALSE(quietAt(3 * 60, false, from, until));  // off
    // Within a day.
    TEST_ASSERT_TRUE(quietAt(13 * 60, true, 12 * 60, 14 * 60));
    TEST_ASSERT_FALSE(quietAt(14 * 60, true, 12 * 60, 14 * 60));
    TEST_ASSERT_FALSE(quietAt(11 * 60, true, 12 * 60, 14 * 60));
    // From and until the same: none.
    TEST_ASSERT_FALSE(quietAt(5 * 60, true, 5 * 60, 5 * 60));
}

static void quiet_hours_in_the_locations_time_zone() {
    const int from = 23 * 60, until = 7 * 60;
    // 22:30 UTC on 28 Nov 2026.
    const int64_t t = 1795905000;
    TEST_ASSERT_EQUAL(22 * 60 + 30, minuteOfDay(t, 0));
    TEST_ASSERT_FALSE(quietAt(minuteOfDay(t, 0), true, from, until));      // London (GMT): 22:30, not yet
    TEST_ASSERT_TRUE(quietAt(minuteOfDay(t, 60), true, from, until));      // Paris (CET): 23:30
    TEST_ASSERT_TRUE(quietAt(minuteOfDay(t, 330), true, from, until));     // India (+5:30): 04:00 next day
    TEST_ASSERT_EQUAL(4 * 60, minuteOfDay(t, 330));
    TEST_ASSERT_FALSE(quietAt(minuteOfDay(t, -300), true, from, until));   // New York (EST): 17:30
    TEST_ASSERT_EQUAL(17 * 60 + 30, minuteOfDay(t, -300));
}

static void quiet_hours_in_the_locations_time_zone_far_east() {
    const int from = 23 * 60, until = 7 * 60;
    const int64_t t = 1795905000;  // 22:30 UTC
    TEST_ASSERT_EQUAL(11 * 60 + 30, minuteOfDay(t, 780));  // Auckland, NZDT: 11:30 the next day
    TEST_ASSERT_FALSE(quietAt(minuteOfDay(t, 780), true, from, until));
    TEST_ASSERT_EQUAL(12 * 60 + 30, minuteOfDay(t, -600));  // Honolulu, HST: 12:30
    // Before the epoch's floor rounding: a negative time still lands in [0, 1440).
    TEST_ASSERT_EQUAL(23 * 60 + 59, minuteOfDay(-1, 0));
}

static void auto_sky_view_only_when_idle() {
    Idle idle;
    idle.where = Where::Home;
    idle.msSinceTouch = kIdleMs;
    TEST_ASSERT_EQUAL((int)Auto::OpenDome, (int)autoSkyView(true, false, idle));
    TEST_ASSERT_EQUAL((int)Auto::OpenDome, (int)autoSkyView(true, true, idle));
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(false, true, idle));  // the switch off
    idle.msSinceTouch = kIdleMs - 1;  // touched within the minute
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(true, true, idle));
    idle.msSinceTouch = kIdleMs * 10;
    idle.touching = true;  // a finger on it now
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(true, true, idle));
    idle.touching = false;
    idle.where = Where::Globe;
    TEST_ASSERT_EQUAL((int)Auto::OpenDome, (int)autoSkyView(true, false, idle));
    idle.where = Where::Busy;  // Settings, the WiFi, a keyboard
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(true, true, idle));
    // The dome: another pass's is left alone; its own goes live at the rise only.
    idle.where = Where::Dome;
    idle.domeIsThisPass = false;
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(true, true, idle));
    idle.domeIsThisPass = true;
    TEST_ASSERT_EQUAL((int)Auto::GoLive, (int)autoSkyView(true, true, idle));
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(true, false, idle));  // a lead alert: it's there
    idle.msSinceTouch = kDomeIdleMs - 1;  // being scrubbed
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(true, true, idle));
    idle.msSinceTouch = kDomeIdleMs;
    TEST_ASSERT_EQUAL((int)Auto::GoLive, (int)autoSkyView(true, true, idle));
    TEST_ASSERT_EQUAL((int)Auto::None, (int)autoSkyView(false, true, idle));
}

namespace {

std::vector<int16_t> make(Sound s) {
    std::vector<int16_t> v(soundSamples(s, kSoundRate));
    synthSound(s, v.data(), v.size(), kSoundRate);
    return v;
}

double rms(const std::vector<int16_t> &v, size_t from, size_t n) {
    double sum = 0;
    for (size_t i = from; i < from + n; ++i) sum += (double)v[i] * v[i];
    return sqrt(sum / n);
}

// Sign changes a second: a rough measure of how bright (high) a sound is.
double crossings(const std::vector<int16_t> &v) {
    int n = 0;
    for (size_t i = 1; i < v.size(); ++i) n += (v[i - 1] < 0) != (v[i] < 0);
    return n / (v.size() / (double)kSoundRate);
}

}  // namespace

static void sounds_have_their_length_and_no_clipping() {
    for (Sound s : {Sound::Chime, Sound::Rise, Sound::Sputnik}) {
        const auto v = make(s);
        TEST_ASSERT_EQUAL((int)lround(soundSeconds(s) * kSoundRate), (int)v.size());
        int peak = 0;
        for (int16_t x : v) peak = std::max(peak, std::abs((int)x));
        TEST_ASSERT_INT_WITHIN(2, (int)lround(soundPeak(s) * 32767), peak);  // scaled to its peak exactly
        TEST_ASSERT_TRUE(peak < 32767);                              // never at full scale
    }
    TEST_ASSERT_TRUE(soundSeconds(Sound::Chime) >= 0.7f && soundSeconds(Sound::Chime) <= 0.9f);
}

static void sounds_start_softly_and_end_at_zero() {
    for (Sound s : {Sound::Chime, Sound::Rise, Sound::Sputnik}) {
        const auto v = make(s);
        TEST_ASSERT_EQUAL_INT16(0, v.front());
        TEST_ASSERT_EQUAL_INT16(0, v.back());
        // The first 0.2 ms (inside the attack) far below the peak: no click.
        for (size_t i = 0; i < 10; ++i) TEST_ASSERT_TRUE(std::abs((int)v[i]) < 2000);
        // The envelope ends at 0: the last 5 ms are near silent beside the first 100 ms.
        const double head = rms(v, 0, kSoundRate / 10), tail = rms(v, v.size() - kSoundRate / 200, kSoundRate / 200);
        TEST_ASSERT_TRUE(head > 3000);
        TEST_ASSERT_TRUE(tail < head / 100);
        for (size_t i = v.size() - 20; i < v.size(); ++i) TEST_ASSERT_TRUE(std::abs((int)v[i]) < 40);
    }
}

static void the_rise_is_brighter_than_the_chime() {
    const auto chime = make(Sound::Chime), rise = make(Sound::Rise);
    TEST_ASSERT_TRUE(crossings(rise) > 1.3 * crossings(chime));
    TEST_ASSERT_TRUE(rise.size() > chime.size());
}

static void sputnik_is_four_beeps() {
    // 0.3 s on, 0.3 s off: each beep's middle far louder than the gap after it (only the hiss),
    // and a pure 700 Hz tone (about 140 zero crossings in its 0.1 s middle: the hiss adds few).
    const auto v = make(Sound::Sputnik);
    for (int k = 0; k < 4; ++k) {
        const size_t on = (size_t)((0.6 * k + 0.1) * kSoundRate), off = (size_t)((0.6 * k + 0.4) * kSoundRate);
        const double beep = rms(v, on, kSoundRate / 10), gap = rms(v, off, kSoundRate / 10);
        TEST_ASSERT_TRUE(beep > 3000);
        TEST_ASSERT_TRUE(gap < beep / 10);
        TEST_ASSERT_TRUE(gap > 0);  // the hiss
    }
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(filters_brightness_favourites_and_visibility);
    RUN_TEST(lead_times_fall_before_the_visible_start);
    RUN_TEST(filtered_passes_are_not_scheduled);
    RUN_TEST(a_re_prediction_never_repeats_an_alert);
    RUN_TEST(one_alert_a_pass_when_several_are_due);
    RUN_TEST(an_alert_past_the_grace_is_let_go);
    RUN_TEST(the_synthetic_pass_is_kept_apart);
    RUN_TEST(quiet_hours_across_midnight);
    RUN_TEST(quiet_hours_in_the_locations_time_zone);
    RUN_TEST(quiet_hours_in_the_locations_time_zone_far_east);
    RUN_TEST(auto_sky_view_only_when_idle);
    RUN_TEST(sounds_have_their_length_and_no_clipping);
    RUN_TEST(sounds_start_softly_and_end_at_zero);
    RUN_TEST(the_rise_is_brighter_than_the_chime);
    RUN_TEST(sputnik_is_four_beeps);
    return UNITY_END();
}
