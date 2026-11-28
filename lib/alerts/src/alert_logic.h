// Pass alerts (docs/DESIGN.md 8), the part that is pure logic: which passes are alerted, when
// each lead time falls, which alert is due now and never twice for the same pass (a
// re-prediction moves a pass by a second or two), quiet hours in the location's local time, and
// when an alert may open the sky dome by itself. Plain C++17 with no Arduino, M5 or ESP code,
// so it builds and is tested on the host (test/test_alerts); src/app/Alerts.cpp is the Tab5's
// side (the sounds, the banner, the screens).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace alerts {

// The lead times (Settings, Alerts): any of them, as bits. "Rise" is the moment the pass can
// first be seen (its visible start: the satellite clear of the horizon's minimum elevation, in
// sunlight, the sky dark), not its geometric rise.
enum Lead : uint8_t { kLead15 = 1, kLead5 = 2, kLead1 = 4, kLeadRise = 8 };
constexpr uint8_t kAllLeads = kLead15 | kLead5 | kLead1 | kLeadRise;
constexpr uint8_t kDefaultLeads = kLead5 | kLeadRise;
// Minutes before the visible start: 15, 5, 1, or 0 for the rise itself.
int leadMinutes(Lead lead);

// A pass as the alerts need it (a row of the predictor's table).
struct Candidate {
    uint32_t norad = 0;
    double aosJd = 0;       // its rise: with norad, what an alert is keyed by
    double visStartJd = 0;  // when it can first be seen
    double visEndJd = 0;
    float peakMag = 0;      // NAN when unknown
    bool visible = false;   // any of it can be seen
    bool favourite = false; // the ISS, Tiangong, Hubble: alerted whatever their brightness
};

// DESIGN.md 6.5 / 8: a visible pass, at least as bright as maxMag at its best - or any visible
// pass of a favourite. A pass of unknown brightness is a favourite's or nothing.
bool wanted(const Candidate &c, float maxMag);

// What an alert is keyed by, so that a re-prediction never repeats one (DESIGN.md 8: "noradId
// + round(aosJd)"): the satellite, its rise to the minute, and the lead time. Two keys are the
// same alert when the satellite and lead agree and the rises are within kSameAosMinutes - the
// rounding can tip either way between runs.
struct Key {
    uint32_t norad = 0;
    int64_t aosMinute = 0;  // round(aosJd * 1440)
    uint8_t lead = 0;
    bool synthetic = false;  // the development command's: never the same as a real one
};
constexpr int kSameAosMinutes = 2;
Key keyOf(uint32_t norad, double aosJd, Lead lead);
bool sameAlert(const Key &a, const Key &b);

struct Entry {
    Key key;
    double fireJd = 0;      // when it goes off
    uint32_t norad = 0;
    double aosJd = 0;       // the pass in the table (for its row and the sky dome)
    double visStartJd = 0;  // when it can be seen (a synthetic pass's own)
    Lead lead = kLeadRise;
    bool synthetic = false; // the development command's (main.cpp "##J")
};

// An alert is still worth sounding this long after its time (a busy loop, a schedule made just
// after it): later than that it is let go unsounded.
constexpr double kGraceSeconds = 90.0;

class Schedule {
public:
    // Every lead time in `leads` of every wanted pass, from now on (or within the grace), by
    // time. What has fired already is remembered across rebuilds; synthetic entries are kept.
    void rebuild(const std::vector<Candidate> &passes, uint8_t leads, float maxMag, double nowJd);
    // The development command's pass: as `c` but seen from `visStartJd`, every lead in `leads`
    // that is still to come; keyed apart from the real pass (its own rise), filters not asked.
    void addSynthetic(const Candidate &c, double visStartJd, uint8_t leads, double nowJd);
    // The alert due at nowJd, if any. When one pass has several due at once (a schedule made
    // late, the clock jumping), the latest lead is the one returned and all of them are marked
    // fired; another pass's wait for the next call. Those past the grace are dropped unsounded.
    bool due(double nowJd, Entry &out);
    // The next not yet fired (nullptr: none), and how many are waiting.
    const Entry *next() const;
    size_t waiting() const;
    const std::vector<Entry> &entries() const { return m_entries; }
    bool fired(const Key &k) const;

private:
    void markFired(const Key &k, double nowJd);
    std::vector<Entry> m_entries;  // by fireJd
    std::vector<Key> m_fired;
};

// Quiet hours, in minutes after local midnight: from `fromMin` until `untilMin`, across
// midnight when from > until; none when off or from == until.
bool quietAt(int localMinute, bool on, int fromMin, int untilMin);
// The local minute of the day of a UTC time (Unix seconds) at a UTC offset in minutes (east
// positive), for the host tests; the Tab5 takes the zone's local time from clock_zone.
int minuteOfDay(int64_t unixSeconds, int offsetMinutes);

// The automatic sky view (Settings, "Sky view on alerts"; the user's request, 28 Nov 2026).
// Where the Tab5 is: idle there means it may be taken to the sky dome.
enum class Where : uint8_t {
    Home,   // the pass table
    Globe,  // a view from space
    Dome,   // the sky dome
    Busy,   // Settings, the WiFi, a location or satellite search (the keyboard), details, credits
};
struct Idle {
    Where where = Where::Busy;
    bool touching = false;
    uint32_t msSinceTouch = 0;
    bool domeIsThisPass = false;  // the dome is up, showing the alert's pass
};
// Untouched this long, the home screen or a globe is idle.
constexpr uint32_t kIdleMs = 60000;
// The pass's own dome goes live at its rise unless touched this lately (a scrub under way).
constexpr uint32_t kDomeIdleMs = 10000;
enum class Auto : uint8_t { None, OpenDome, GoLive };
Auto autoSkyView(bool enabled, bool atRise, const Idle &idle);

}  // namespace alerts
