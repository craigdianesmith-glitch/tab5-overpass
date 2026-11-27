// Offline facts for the satellites of CelesTrak's visual group (DESIGN.md 5.6, 7.3): what an
// object is, who runs it, when and how it was launched, its size, and one short line about it,
// for the Detail screen when a satellite is tapped.
//
// Every field comes from Wikidata (CC0) or from the documented rocket-body rule (a rocket body
// is described from the payload of the same launch); see tools/gen_facts.py, which generates
// facts.inc, and docs/DECISIONS.md. An empty string or 0 means Wikidata had nothing.
//
// Pure C++17: no Arduino, no allocation; the table is constant data in flash.
#pragma once

#include <cstddef>
#include <cstdint>

namespace facts {

// How areaM2 was estimated, roughest first. Only Dimensions and StageTable come from a size.
enum AreaQuality : uint8_t {
    AreaNone = 0,        // no size known: areaM2 is 0
    AreaFromMass = 1,    // a sphere of the mass at a typical satellite density (300 kg/m^3)
    AreaOneDimension = 2,  // a disc of the diameter, or the square of the one length known
    AreaDimensions = 3,  // length x diameter, or the two largest of length/width/height (an
                         // envelope: open structures such as the ISS overestimated)
    AreaStageTable = 4,  // a rocket stage, length x diameter from a checked size table
};

struct Facts {
    uint32_t norad;            // NORAD catalogue number (the key)
    uint32_t qid;              // Wikidata item number (Q25271 -> 25271), 0 if none
    const char* name;          // English label ("International Space Station"); may be empty
    const char* kind;          // what it is an instance of ("space telescope", "rocket body")
    const char* description;   // Wikidata's short description, or the rocket-body line
                               // ("Upper stage of the Zenit-2 that launched Cosmos 1833 on ...")
    const char* operatorName;  // operators, " / " between ("CSA / ESA / JAXA / NASA / ...")
    const char* country;       // country (P17), else country of origin (P495)
    const char* manufacturer;
    const char* launchDate;    // ISO 8601 at Wikidata's precision: "1998-11-20", "1998-11", "1998"
    const char* launchVehicle;
    const char* launchSite;
    const char* endDate;       // end of service (P730 / P582 / P576), ISO as launchDate
    const char* areaMethod;    // how areaM2 was estimated
    const char* storyLine;     // one short line ("Named after Edwin Hubble"), or empty
    const char* source;        // "Wikidata Q2513", or the payload's item for a rocket body
    float massKg;              // 0 if unknown
    float lengthM, widthM, heightM, diameterM;  // 0 if unknown
    float areaM2;              // estimated cross-section, m^2, for a size -> magnitude estimate
    uint8_t areaQuality;       // AreaQuality
};

// The facts for a NORAD number, or nullptr. A binary search of a sorted constant table.
const Facts* find(uint32_t norad);

// The whole table, sorted by NORAD number (for tests and listings).
size_t count();
const Facts& at(size_t i);

// Flash taken by the table and its strings on this build (pointers are 4 bytes on the Tab5).
size_t dataBytes();

}  // namespace facts
