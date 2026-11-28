#include "alert_logic.h"

#include <algorithm>
#include <cmath>

namespace alerts {

namespace {
constexpr Lead kLeads[4] = {kLead15, kLead5, kLead1, kLeadRise};
constexpr double kSecondsPerDay = 86400.0;
}  // namespace

int leadMinutes(Lead lead) {
    switch (lead) {
    case kLead15: return 15;
    case kLead5: return 5;
    case kLead1: return 1;
    default: return 0;
    }
}

bool wanted(const Candidate &c, float maxMag) {
    if (!c.visible) return false;
    if (c.favourite) return true;
    return !std::isnan(c.peakMag) && c.peakMag <= maxMag;
}

Key keyOf(uint32_t norad, double aosJd, Lead lead) {
    Key k;
    k.norad = norad;
    k.aosMinute = (int64_t)std::llround(aosJd * 1440.0);
    k.lead = (uint8_t)lead;
    return k;
}

bool sameAlert(const Key &a, const Key &b) {
    const int64_t d = a.aosMinute - b.aosMinute;
    return a.norad == b.norad && a.lead == b.lead && a.synthetic == b.synthetic && d <= kSameAosMinutes && d >= -kSameAosMinutes;
}

bool Schedule::fired(const Key &k) const {
    for (const Key &f : m_fired)
        if (sameAlert(f, k)) return true;
    return false;
}

void Schedule::markFired(const Key &k, double nowJd) {
    if (!fired(k)) m_fired.push_back(k);
    // Forgotten two days after: the table only reaches 48 hours ahead.
    const int64_t old = (int64_t)std::llround(nowJd * 1440.0) - 2 * 1440;
    m_fired.erase(std::remove_if(m_fired.begin(), m_fired.end(), [old](const Key &f) { return f.aosMinute < old; }),
                  m_fired.end());
}

void Schedule::rebuild(const std::vector<Candidate> &passes, uint8_t leads, float maxMag, double nowJd) {
    const double oldest = nowJd - kGraceSeconds / kSecondsPerDay;
    std::vector<Entry> kept;
    for (const Entry &e : m_entries)
        if (e.synthetic && e.fireJd >= oldest && !fired(e.key)) kept.push_back(e);
    m_entries.swap(kept);
    for (const Candidate &c : passes) {
        if (!wanted(c, maxMag)) continue;
        for (Lead lead : kLeads) {
            if (!(leads & lead)) continue;
            Entry e;
            e.key = keyOf(c.norad, c.aosJd, lead);
            e.fireJd = c.visStartJd - leadMinutes(lead) / 1440.0;
            if (e.fireJd < oldest || fired(e.key)) continue;
            e.norad = c.norad;
            e.aosJd = c.aosJd;
            e.visStartJd = c.visStartJd;
            e.lead = lead;
            m_entries.push_back(e);
        }
    }
    std::stable_sort(m_entries.begin(), m_entries.end(),
                     [](const Entry &a, const Entry &b) { return a.fireJd < b.fireJd; });
}

void Schedule::addSynthetic(const Candidate &c, double visStartJd, uint8_t leads, double nowJd) {
    for (Lead lead : kLeads) {
        if (!(leads & lead)) continue;
        Entry e;
        e.fireJd = visStartJd - leadMinutes(lead) / 1440.0;
        if (e.fireJd < nowJd) continue;
        // Keyed by its own rise, so it neither stops nor is stopped by the real pass's alerts.
        e.key = keyOf(c.norad, visStartJd - (c.visStartJd - c.aosJd), lead);
        e.key.synthetic = true;
        e.norad = c.norad;
        e.aosJd = c.aosJd;
        e.visStartJd = visStartJd;
        e.lead = lead;
        e.synthetic = true;
        m_entries.push_back(e);
    }
    std::stable_sort(m_entries.begin(), m_entries.end(),
                     [](const Entry &a, const Entry &b) { return a.fireJd < b.fireJd; });
}

bool Schedule::due(double nowJd, Entry &out) {
    const double grace = kGraceSeconds / kSecondsPerDay;
    const Entry *pick = nullptr;
    for (const Entry &e : m_entries) {
        if (e.fireJd > nowJd) break;  // by time: the rest are later
        if (fired(e.key)) continue;
        if (nowJd - e.fireJd > grace) {
            markFired(e.key, nowJd);  // too late to be of use: let go unsounded
            continue;
        }
        if (!pick) {
            pick = &e;
        } else if (e.norad == pick->norad && e.key.aosMinute == pick->key.aosMinute && e.key.synthetic == pick->key.synthetic) {
            pick = &e;  // the same pass's later lead: the one that says how near it is now
        }
    }
    if (!pick) return false;
    out = *pick;
    // Every lead of that pass due by now, fired with it.
    for (const Entry &e : m_entries) {
        if (e.fireJd > nowJd) break;
        if (e.norad == out.norad && e.key.aosMinute == out.key.aosMinute && e.key.synthetic == out.key.synthetic)
            markFired(e.key, nowJd);
    }
    return true;
}

const Entry *Schedule::next() const {
    for (const Entry &e : m_entries)
        if (!fired(e.key)) return &e;
    return nullptr;
}

size_t Schedule::waiting() const {
    size_t n = 0;
    for (const Entry &e : m_entries)
        if (!fired(e.key)) ++n;
    return n;
}

bool quietAt(int localMinute, bool on, int fromMin, int untilMin) {
    if (!on || fromMin == untilMin) return false;
    if (fromMin < untilMin) return localMinute >= fromMin && localMinute < untilMin;
    return localMinute >= fromMin || localMinute < untilMin;  // across midnight
}

int minuteOfDay(int64_t unixSeconds, int offsetMinutes) {
    int64_t m = unixSeconds / 60 - (unixSeconds % 60 < 0 ? 1 : 0) + offsetMinutes;  // floor
    m %= 1440;
    if (m < 0) m += 1440;
    return (int)m;
}

Auto autoSkyView(bool enabled, bool atRise, const Idle &idle) {
    if (!enabled || idle.touching) return Auto::None;
    if (idle.where == Where::Dome) {
        // Its own dome: live as it rises (if not being scrubbed); another pass's: left alone.
        return idle.domeIsThisPass && atRise && idle.msSinceTouch >= kDomeIdleMs ? Auto::GoLive : Auto::None;
    }
    if ((idle.where == Where::Home || idle.where == Where::Globe) && idle.msSinceTouch >= kIdleMs) return Auto::OpenDome;
    return Auto::None;
}

}  // namespace alerts
