#include "ui/CreditsScreen.h"

#include <M5Unified.h>

#include <algorithm>

#include "screen.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

using namespace ui;

namespace {

constexpr int TEXT_X = 40, TEXT_Y = 84, TEXT_W = 1200, LINE_H = 21, PARA_GAP = 9;
constexpr int CHARS = TEXT_W / 12;  // Font0 at size 2: 12 pixels a character
constexpr int BTN_X = 40, BTN_Y = 650, BTN_W = 300, BTN_H = 56;
constexpr int PAGES = 3;

// A paragraph: a heading (shown in the section style) when it starts with '#'.
const char *const kPage1[] = {
    "#THE SKY AND THE SATELLITES",
    "Satellite orbits: elements from CelesTrak (celestrak.org), fetched once a day. SGP4 by "
    "Daniel Warner (github.com/dnwrnr/sgp4), Copyright 2013 Daniel Warner, Apache License 2.0.",
    "Stars: the SAO Star Catalog (Smithsonian Astrophysical Observatory, 1966), public domain. "
    "Star names: the IAU's.",
    "Constellation lines and names' places: d3-celestial, Copyright (c) 2015, Olaf Frohn, "
    "BSD 3-Clause licence (its notice on the next page).",
    "Planets: elements after E.M. Standish (JPL); positions fitted to JPL Horizons "
    "(NASA/JPL-Caltech); magnitudes after Mallama and Hilton (2018).",
    "Satellite facts: Wikidata (CC0).",
    "Time zones: (c) OpenStreetMap contributors and timezone-boundary-builder, ODbL 1.0; zone "
    "rules from the IANA tz database. Place search: Open-Meteo; places from GeoNames (CC BY 4.0).",
    "#SOFTWARE",
    "M5Unified and M5GFX (M5Stack, MIT licence), with LovyanGFX (FreeBSD licence); fonts from "
    "Adafruit GFX (BSD) and GNU FreeFont. ArduinoJson (Benoit Blanchon, MIT licence). "
    "Arduino-ESP32 (Espressif, LGPL 2.1; its source on request) and ESP-IDF (Espressif, Apache "
    "License 2.0).",
};
const char *const kPage2[] = {
    "#THE EARTH",
    "Coastlines, land and country names: made with Natural Earth.",
    "The Earth's colour: Blue Marble: Next Generation, NASA Earth Observatory (Reto Stoeckli). "
    "Night lights, and the sky's Bortle class estimated from them: Black Marble 2016, NASA Earth "
    "Observatory images by Joshua Stevens, using Suomi NPP VIIRS data from Miguel Roman, NASA GSFC.",
    "Relief and sea depths: ETOPO 2022, NOAA National Centers for Environmental Information "
    "(doi:10.25921/fd45-gt74), CC0.",
    "Clouds: derived from the NOAA/NESDIS Global Mosaic of Geostationary Satellite Imagery "
    "(GMGSI), via NOAA nowCOAST. Contains modified EUMETSAT Meteosat data 2026 (CC BY 4.0) "
    "and Himawari data from the Japan Meteorological Agency. When the fallback is used: "
    "Contains modified EUMETSAT data 2026 (EUMETView, CC BY 4.0).",
    "NASA, NOAA, EUMETSAT and JMA do not endorse Overpass.",
};
const char *const kPage3[] = {
    "#D3-CELESTIAL'S LICENCE",
    "Constellation lines from d3-celestial. Copyright (c) 2015, Olaf Frohn. All rights reserved.",
    "Redistribution and use in source and binary forms, with or without modification, are "
    "permitted provided that the following conditions are met: 1. Redistributions of source code "
    "must retain the above copyright notice, this list of conditions and the following "
    "disclaimer. 2. Redistributions in binary form must reproduce the above copyright notice, "
    "this list of conditions and the following disclaimer in the documentation and/or other "
    "materials provided with the distribution. 3. Neither the name of the copyright holder nor "
    "the names of its contributors may be used to endorse or promote products derived from this "
    "software without specific prior written permission.",
    "THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" AND ANY "
    "EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF "
    "MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE "
    "COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, "
    "EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF "
    "SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) "
    "HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR "
    "TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS "
    "SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.",
};

int g_page = 0;

// Words wrapped into lines of CHARS at most; returns the y below the paragraph.
int paragraph(const char *text, int y) {
    auto &c = screen::canvas();
    const bool heading = text[0] == '#';
    if (heading) {
        sectionLabel(text + 1, TEXT_X, y);
        return y + LINE_H + 6;
    }
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(TL_DATUM);
    c.setTextColor(theme::WHITE);
    const String s(text);
    int start = 0;
    const int n = s.length();
    while (start < n) {
        int end = std::min(n, start + CHARS);
        if (end < n) {
            int sp = s.lastIndexOf(' ', end);
            if (sp > start) end = sp;
        }
        c.drawString(s.substring(start, end), TEXT_X, y);
        y += LINE_H;
        start = end;
        while (start < n && s[start] == ' ') ++start;
    }
    return y + PARA_GAP;
}

void draw() {
    screen::clear(theme::BG);
    char sub[16];
    snprintf(sub, sizeof sub, "%d of %d", g_page + 1, PAGES);
    drawTitle("Credits and licences", sub);
    drawBackButton();
    int y = TEXT_Y;
    if (g_page == 0)
        for (const char *p : kPage1) y = paragraph(p, y);
    else if (g_page == 1)
        for (const char *p : kPage2) y = paragraph(p, y);
    else
        for (const char *p : kPage3) y = paragraph(p, y);
    auto &c = screen::canvas();
    c.fillRoundRect(BTN_X, BTN_Y, BTN_W, BTN_H, 10, theme::BTN);
    c.setFont(&fonts::Font0);
    c.setTextSize(2);
    c.setTextDatum(MC_DATUM);
    c.setTextColor(theme::WHITE);
    c.drawString(g_page + 1 < PAGES ? "Next page" : "First page", BTN_X + BTN_W / 2, BTN_Y + BTN_H / 2);
    screen::markAllDirty();
    screen::flush();
}

}  // namespace

void creditsEnter() {
    g_page = 0;
    draw();
}

CreditsAction creditsHandleTouch(int x, int y) {
    if (hitBack(x, y)) return CreditsAction::BACK;
    if (inside(x, y, BTN_X, BTN_Y, BTN_W, BTN_H)) {
        g_page = (g_page + 1) % PAGES;
        draw();
    }
    return CreditsAction::NONE;
}
