# Licences

Every third-party source in Overpass and its licence (DESIGN.md 12). Overpass's own code is
under the PolyForm Noncommercial License 1.0.0 (LICENSE); a sold version would need the
non-commercial services below replaced, so nothing GPL or non-commercial goes in the firmware.

## In the firmware
- **lib/sgp4: dnwrnr/sgp4** (github.com/dnwrnr/sgp4 at b915de601a4af0a9c1c61c54efaafb168ba3defb),
  Copyright 2013 Daniel Warner, Apache License 2.0 (lib/sgp4/LICENSE). Unmodified, except
  CsvTleLoader.cpp/.h left out.
- **Orbital elements: CelesTrak** (celestrak.org), fetched by the device at run time, at most
  once a day, with an identifying User-Agent. Not shipped in the firmware or the repo.

## Test data only (never in the firmware)
- test/SGP4-VER.TLE: Vallado, Crawford, Hujsak and Kelso's SGP4 verification set (2006), as
  distributed with dnwrnr/sgp4 (Apache-2.0) and python-sgp4 (MIT).
- test/tcppver.out: Vallado's published C++ results for that set, as distributed with
  python-sgp4 (github.com/brandon-rhodes/python-sgp4, MIT).
- tools/check_skyfield.py uses Skyfield (MIT) and JPL's DE421 ephemeris, on the host only.

## From overhead and the device libraries (M0)
- **lib/overhead_shared: overhead** (github.com/craigdianesmith-glitch/overhead-desktop, desktop
  @ 0af7c1b), Copyright 2026 Craig Smith, MIT. Only files without a PolyForm SPDX header are
  copied (docs/REUSE.md lists them and what was excluded).
- **lib/overhead_shared/src/timezone_table.inc** (overhead's tools/gen_timezones.py): time zone
  boundaries (c) OpenStreetMap contributors and timezone-boundary-builder, **ODbL 1.0** (the
  table is a derived database under the ODbL too, so the credit must ship with the firmware and
  any changes to the table be offered under the ODbL); zone rules from the IANA tz database
  (public domain).
- **M5Unified, M5GFX** (M5Stack, MIT; M5GFX includes LovyanGFX, FreeBSD licence). Fonts: Font0
  (Adafruit GFX, BSD) and FreeSans/FreeSansBold (GNU FreeFont converted by Adafruit, shipped
  under M5GFX's GFXFF BSD notice; FreeFont itself is GPLv3+ with the font exception, which
  permits embedding). Overhead's THIRD-PARTY-NOTICES.txt treats them the same way.
- **ArduinoJson 7.4.3** (Benoit Blanchon, MIT). **Arduino-ESP32** (Espressif, **LGPL-2.1**: the release offers its
  source, with the means to rebuild the firmware, for three years - the written offer in the
  M5Burner text and the release notes) and **ESP-IDF** (Espressif, Apache-2.0 and others), via
  pioarduino platform 55.03.313 (Arduino-ESP32 3.3.13, its package.json LGPL-2.1-or-later as before;
  checked 1 Dec 2026). (Until 30 Nov 2026 this said Apache-2.0 for both.)

## Services the device calls
- **Open-Meteo geocoding API** (the location search; overhead's geocode.cpp). Open-Meteo's
  free API is for **non-commercial use**; a sold Overpass would need its commercial
  subscription or another geocoder. Its place data is from GeoNames (CC BY 4.0: credit due).
- **NTP**: pool.ntp.org and time.google.com.
- Natural Earth is not used yet (the globe, M7).

## Globe (lib/globe, M7)
- **lib/globe/src/coastlines.inc and landmask.inc: Natural Earth 1:110m** coastline and land
  (naturalearthdata.com), **public domain** (Natural Earth's terms: no permission needed, credit
  optional; a "Made with Natural Earth" line in About would be a courtesy). Taken from the GeoJSON
  copies in github.com/nvkelso/natural-earth-vector at ca96624a56bd078437bca8184e78163e5039ad19
  (data v4.1.0) by tools/gen_coastlines.py, which converts the coastlines to unit vectors and
  rasterises the land into a cube map. 31 KB + 48 KB of flash. This replaces the line above
  that says Natural Earth is not used yet.
- **lib/globe/src/countries.inc: Natural Earth 1:10m admin-0 map units** (v5.1.2, the GeoJSON
  copies in github.com/nvkelso/natural-earth-vector at tag v5.1.2), **public domain**, by
  tools/gen_countries.py: each country's name (Natural Earth's NAME, in capitals) and the spot inside
  its outline with the most room for it. 19 KB of source, about 7 KB of flash. Natural Earth's
  default point of view for disputed areas. Credited on the Credits screen with the coastlines.
- **The country names' placer and generator: overhead** (Copyright 2026 Craig Smith, MIT): the
  globe's lib/globe/src/globe_names.cpp and .h are ported from overhead's src/names.cpp and
  include/names.h, and tools/gen_countries.py from its tools/gen_names.py (with its radar's
  src/radar_screen.cpp drawNameLetters() for the letters) - all three in overhead's MIT part (their
  first lines name no PolyForm licence). Font0's glyphs for the letters are M5GFX's glcdfont.h
  (Adafruit GFX, BSD), included from M5GFX at build time, not copied.
- The renderer itself (lib/globe) is Overpass's own, written from scratch; none of overhead's
  3D code (scene3d/view3d, partly PolyForm Noncommercial) is in it.
- The star field behind the globe is generated (a fixed pseudo-random scatter), not a catalogue.

## Sky (lib/sky)
Checked 27 Nov 2026. The rule: nothing GPL, share-alike or non-commercial, since Overpass may be
sold and later ported to iOS.

### Stars: the SAO Star Catalog (public domain), 5,054 stars to V 6.0
- **lib/sky/src/stars.inc** (tools/gen_stars.py) is from the **Smithsonian Astrophysical
  Observatory Star Catalog** (SAO Staff 1966) in NASA's Astronomical Data Center J2000 edition
  (CDS/ADC I/131A, 1991), read from the CDS mirror at the Harvard-Smithsonian CfA
  (vizier.cfa.harvard.edu/ftp/cats/1/131A/). Checked 27 Nov 2026; why it is public domain:
  - The 1966 catalogue was published as "Smithsonian Publication 4652 ... For sale by the
    Superintendent of Documents, U.S. Government Printing Office", prepared under NASA grant
    NSG-87-60 (NASA-CR-75430). NASA's scan of Part 3 (ntrs.nasa.gov/citations/19660017608) shows no
    copyright notice in the front matter, and a US work published in 1966 without a notice
    entered the public domain on publication (1909 Act). NASA's Technical Reports Server
    records its copyright status as "Public Use Permitted" (GOV_PUBLIC_USE_PERMITTED). The
    Smithsonian is a trust instrumentality rather than a federal agency, so the case rests on
    the missing notice and NASA's determination, not on 17 USC 105.
  - The machine-readable J2000 edition was made at NASA Goddard's ADC (documentation by N.G.
    Roman and W.H. Warren Jr., NASA GSFC: ntrs.nasa.gov/citations/19910021722 and
    19840015351, both "Public Use Permitted"); its J2000 positions and proper motions are by
    C.A. Smith of the US Naval Observatory (a US government work). The 1979 conversion from
    the original tape (T.A. Nagy, Systems and Applied Sciences Corporation, a contractor) is a
    mechanical transcription, which adds no copyright.
  - HEASARC's page for it (heasarc.gsfc.nasa.gov/W3Browse/catalog/sao.html) carries no
    licensing restriction (unlike its BSC5P page, below), and data.gov lists it as a
    usa.gov/government-works dataset. The catalogue's own sources (AGK2, Yale and Cape zones,
    FK4, the Henry Draper Catalogue, Harvard photometry) are all pre-1966 and none is ESA's.
  - Outside the US: a list of every star in a magnitude range, in RA order, has no original
    selection or arrangement to attract copyright, and the EU's database right needs an EU
    maker and lasts 15 years (the edition is from 1991).
  - Credit (a courtesy): "Stars: Smithsonian Astrophysical Observatory Star Catalog (1966),
    NASA Astronomical Data Center J2000 edition".
- What it means for the data: V to 0.1 mag on the older Harvard scale (Sirius -1.6, Polaris
  2.1), no B-V (the colour comes from the HD spectral type by a coarse table in gen_stars.py,
  plus six composite-spectrum bright stars by hand), J2000 positions to about a second of arc.
  Good for a sky chart; a better V and B-V would need one of the catalogues below.

The candidates checked first, none of them clear for a commercial app:
- **Yale Bright Star Catalogue, 5th revised ed.** (Hoffleit and Warren 1991; CDS V/50; NASA
  HEASARC "BSC5P"): **not clear.** HEASARC's own page
  (heasarc.gsfc.nasa.gov/W3Browse/catalog/bsc5p.html, "A Note on Licensing"): "The HEASARC
  provides this catalog as a resource to the astronomical community solely for the purposes of
  scientific research. The HEASARC does not own the copyright and, therefore, does not control
  the licensing for commercial usage ... It is possible that Yale University Observatory and/or
  the authors listed in the References section still retain the copyright and intellectual
  property rights on this 5th edition." (The 4th edition is "copyright by Yale University
  Observatory".) The data.gov record (catalog.data.gov/dataset/bright-star-catalog) labels the
  table usa.gov/government-works, which HEASARC's note contradicts. The catalogue's ReadMe (CDS
  V/50, read from the mirror vizier.cfa.harvard.edu/ftp/cats/5/50/ReadMe) states no licence and
  says the preliminary 5th edition "has been made available only for dissemination on the
  Astronomical Data Center CD ROM". Debian ships the same data in non-free.
- **CDS / VizieR** in general: the rules page (cds.unistra.fr/vizier-org/licences_vizier.html)
  says, as quoted by search engines, that free access is "essentially dedicated to a scientific
  usage" and that "the commercial usage of the data is subject to rules depending of the origin".
  Every CDS server answered "Page unavailable" on 27 Nov 2026, so this wording is to be re-read
  at the source.
- **Hipparcos and Tycho (Tycho-2 included)**, ESA: **non-commercial.**
  cosmos.esa.int/web/hipparcos/catalogues: "The Hipparcos and Tycho Catalogues are distributed
  under the CC BY-NC 3.0 IGO licence", credit "Credit: ESA". ESA's Space Science Archives terms
  (cosmos.esa.int/web/esdc/terms-and-conditions): "Prior to any commercial use by the User of any
  Data or Data Product, including any use or application that directly or indirectly generates
  a financial gain, a detailed request for authorisation/licence shall be made by the User by
  sending email to data.licences@esa.int", and the data may not be used "to state or imply the
  endorsement by ESA". **Gaia** is the same (CC BY-NC 3.0 IGO, cosmos.esa.int/web/gaia-users/license).
- **HYG** (CC BY-SA): excluded (share-alike). **USNO Bright Star Catalog** (Zacharias et al. 2022,
  AJ 164, 36): only 1,423 stars and astrometry only, so not enough on its own.
- **The IAU Working Group on Star Names' Naked Eye Catalogue (NEC, DR1, May 2025)**, ase.exopla.net/index.php/Naked_Eye_Catalog, CSV at
  exopla.net/wp-content/uploads/2025/05/NEC.csv: every object brighter than V 6.5 "extracted ...
  from the CDS database" (SIMBAD), with HIP, HR, J2000 position, V, B-V and the IAU names. The
  wiki's footer: "Content is available under Creative Commons Attribution unless otherwise
  noted"; exopla.net: IAU star names "are free to use and not subject to copyright or
  intellectual property licensing ... belong to the public domain", and WGSN's own documentation
  is "CC BY normally, with a few exceptions that are CC0". Not cleared because the CSV itself
  carries no licence statement and it is an extract of SIMBAD, whose commercial terms depend on
  the data's origin (above). (Its better V and B-V could replace SAO's if the WGSN and CDS
  confirm it may ship in a paid app.)
- **SKY2000 Master Star Catalog, v5** (Myers, Sande, Miller, Warren and Tracewell, NASA GSFC
  Flight Dynamics Division, 2006; CDS V/145, ReadMe at vizier.cfa.harvard.edu/ftp/cats/5/145/
  ReadMe): **not clear.** The ReadMe and its description (sky2kv5r4.pdf) state no licence or
  rights at all; HEASARC has no page for it (W3Browse sky2kv4/sky2kv5: 404). Its lineage is
  partly contractor work (the SKYMAP Master Catalog's documentation is "Computer Sciences
  Corporation, 554-FDD-89/001R3UD1"; Warren was a contractor, "ST Systems Corporation", in the
  BSC5 ReadMe). And for the bright stars its data are ESA's: the source breakdown (notes.txt)
  gives positions from the Hipparcos Main catalogue for 95,332 stars, Hipparcos Components
  12,111 and Tycho 12,015, and Johnson V from Tycho for 265,641 (the rest mostly Mermilliod's
  UBV compilation). A NASA compilation cannot relicense ESA's CC BY-NC data, so it brings
  those terms along.
- **USNO catalogues**: **UCAC4** (CDS I/322A, ReadMe at vizier.cfa.harvard.edu/ftp/cats/1/322A/
  ReadMe) says "All bright stars not observed with the astrograph have been added to UCAC4 from
  a set of Hipparcos and Tycho-2 stars", and "For bright stars the Bmag and Vmag columns contain
  the Hipparcos/Tycho Bt and Vt": ESA's data again. The **USNO Bright Star Catalog** (Zacharias
  et al. 2022, AJ 164, 36) is astrometry for 1,423 stars, built on the Hipparcos Intermediate
  Astrometry Data, with no colours. No USNO bright-star list with magnitudes and colours was
  found that stands free of Hipparcos/Tycho.
- **Star names** (Sirius, Polaris ...): IAU WGSN names, facts in the public domain (exopla.net,
  above), attached in tools/gen_stars.py by Henry Draper number (a hand list of 60).

### Constellation lines: d3-celestial, BSD 3-Clause (credit must ship)
- **lib/sky/src/constellations.inc** (tools/gen_constellations.py) from d3-celestial
  (github.com/ofrohn/d3-celestial at 7e720a3de062059d4c5400a379146a601d9010e0, data/
  constellations.lines.json and constellations.json), **BSD 3-Clause**: the repository's only
  licence (GitHub: bsd-3-clause; no separate data licence). Its readme: the lines and name
  positions follow the "IAU Constellation page, name positions and some line modifications by
  me". The binary-redistribution clause means this notice and the disclaimer must ship with the
  firmware (About, or the documentation):

      Constellation lines from d3-celestial. Copyright (c) 2015, Olaf Frohn. All rights reserved.
      Redistribution and use in source and binary forms, with or without modification, are
      permitted provided that the following conditions are met: 1. Redistributions of source
      code must retain the above copyright notice, this list of conditions and the following
      disclaimer. 2. Redistributions in binary form must reproduce the above copyright notice,
      this list of conditions and the following disclaimer in the documentation and/or other
      materials provided with the distribution. 3. Neither the name of the copyright holder nor
      the names of its contributors may be used to endorse or promote products derived from this
      software without specific prior written permission. THIS SOFTWARE IS PROVIDED BY THE
      COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
      INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
      PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS
      BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
      (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
      DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
      WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
      IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
      DAMAGE.

- The lines' 757 end points are star positions d3-celestial took from XHIP (Anderson and
  Francis 2012, CDS V/137D, a Hipparcos compilation). Positions are facts and d3-celestial
  distributes them under BSD; if that is not thought enough, the SAO positions of the same stars
  can replace them (nearest match, a change to tools/gen_constellations.py).
- Stellarium's lines were not looked at (GPL). Constellation names and abbreviations: the IAU's
  (facts).

### Planets, Moon and frames: published methods and numbers, credited
- **Planet elements: E.M. Standish, "Keplerian Elements for Approximate Positions of the Major
  Planets"**, ssd.jpl.nasa.gov/planets/approx_pos.html (Tables 1, 2a, 2b). Correction to the
  brief: this is **not a US government work** - JPL is run by Caltech for NASA - and the page
  says its content "is from an article written by E.M. Standish and J.G. Williams in 1992 ... It
  has been published here with permission from the author"; JPL's notices
  (jpl.nasa.gov/caltechjpl-privacy-policies-and-important-notices): "All documents available
  from this server may be protected under the U.S. and Foreign Copyright Laws. Permission to
  reproduce may be required." lib/sky takes only the elements (72 numbers plus Table 2b's 8)
  and the published method (Kepler's equation), which are numerical facts and a method rather
  than the article's expression, and credits them. Low risk; noted.
- **Corrections fitted to JPL Horizons** (lib/sky/src/planet_terms.inc, lib/sky/fit/
  fit_planets.py): sine and cosine terms fitted by Overpass to heliocentric positions from the
  Horizons API (ssd.jpl.nasa.gov/api/horizons.api; JPL's DE440 ephemeris, Park et al. 2021, AJ
  161, 105), 1900-2100. The coefficients are Overpass's own fit; Horizons' output (positions) is
  data. Credit: "Planet positions fitted to JPL Horizons (NASA/JPL-Caltech)".
- **Planet magnitudes**: the formulas of Mallama, A. and Hilton, J.L. (2018), "Computing apparent
  planetary magnitudes for The Astronomical Almanac", Astronomy and Computing 25, 10-24
  (arXiv:1808.01973), Eqs. 2-4, 6-8 and 10: formulas, cited. Saturn's pole: the IAU WGCCRE value
  (RA 40.589, Dec 83.537 degrees). Precession: IAU 1976 (Lieske et al. 1977) constants.
- The dome's fast arctangent: Abramowitz and Stegun, Handbook of Mathematical Functions, 4.4.49
  (US National Bureau of Standards, 1964: a US government work, public domain).
- The Moon and Sun: lib/astro's (Astronomical Almanac low-precision formulas), as before.
- Test values only (test/test_sky): JPL Horizons outputs (queries in the test's comments), Meeus's
  Astronomical Algorithms example 21.b, and SIMBAD's J2000 coordinates for Sirius, Vega, Polaris,
  Betelgeuse and Rigel (a handful of facts).

## Facts pack (lib/facts)
- **lib/facts/src/facts.inc: Wikidata** (wikidata.org), generated by tools/gen_facts.py from
  query.wikidata.org (SPARQL, a handful of batched queries, an identifying User-Agent, answers
  cached on the build machine). Wikidata:Licensing (read 27 Nov 2026, page last edited 24 Sep
  2026): "All structured data (i.e. the main, Property, Lexeme, and EntitySchema namespaces) is
  released into the public domain under Creative Commons Zero. Text in other namespaces is
  copyrighted and available under the Creative Commons Attribution-ShareAlike 4.0 License."
  Items' labels, descriptions and statements are in the main namespace, so **CC0**: no
  attribution required and commercial use allowed ("Facts from Wikidata" in About would be a
  courtesy). Only those are used: no Wikipedia article text (CC BY-SA), no talk-page text.
  32.6 KB of flash on the Tab5 (riscv32-esp-elf-size of facts.o: .rodata 32,583 bytes).
- Which objects are in it (their NORAD numbers) follows CelesTrak's visual group; CelesTrak's
  CSV itself, and its object names, are not in the repo or the table (the CelesTrak licence
  question above stands).
- The rocket-body names in tools/gen_facts.py's STAGE_NAMES (SL-16 = Zenit-2 and so on) are
  general knowledge (the US designations of the rockets), used only when Wikidata gives the
  payload no launch vehicle.

## Earth texture (docs/EARTH_TEXTURE.md; tools/gen_earth.py)
Checked 28 Nov 2026. A generated file (earth.bin), not yet in the firmware; the downloads are
never committed (tools/gen_earth.py pins each by URL and SHA-256).

- **Colour: NASA Blue Marble: Next Generation**, base map, August 2004, 5400 x 2700
  (science.nasa.gov/earth/earth-observatory/blue-marble-next-generation/, page last updated
  19 Dec 2025): "Blue Marble: Next Generation was produced by Reto Stöckli, NASA Earth
  Observatory (NASA Goddard Space Flight Center) ... Anyone using or republishing Blue Marble:
  Next Generation please credit “NASA Earth Observatory.”" No other restriction is stated there.
- **Night lights: NASA Black Marble 2016**, grayscale, 3 km (science.nasa.gov/earth/
  earth-observatory/earth-at-night/maps/, last updated 11 Dec 2025; the maps page states no terms
  of its own). The story it comes from (science.nasa.gov/earth/earth-observatory/
  night-light-maps-open-up-new-applications-90008/, last updated 31 Jan 2026) credits: "NASA
  Earth Observatory images by Joshua Stevens, using Suomi NPP VIIRS data from Miguel Román,
  NASA GSFC."
- Both NASA images fall under **NASA's Images and Media Usage Guidelines**
  (nasa.gov/nasa-brand-center/images-and-media/, last updated 27 Oct 2026): "NASA content –
  images, audio, video, and media files used in the rendition of 3-dimensional models, such as
  texture maps and polygon data in any format – generally are not subject to copyright in the
  United States." "NASA should be acknowledged as the source of the material." Commercial use:
  "If the NASA material is to be used for commercial purposes, including advertisements, it
  must not explicitly or implicitly convey NASA’s endorsement of commercial goods or services."
  So: commercial use allowed, with credit, without NASA's name or logo used to suggest
  endorsement (no NASA logo is used; the images show no people). Third-party material would be
  marked as such; neither image is. "Generally not subject to copyright in the United States":
  outside the US NASA claims no rights either; the residual risk is small and usual for these
  images (they ship in many commercial products).
- **Relief, sea depths and the water mask's below-sea-level test: NOAA ETOPO 2022**, 60
  arc-second surface elevation (ncei.noaa.gov/products/etopo-global-relief-model; the metadata
  record gov.noaa.ngdc.mgg.dem:etopo_2022 at ncei.noaa.gov/access/metadata/landing-page/bin/iso):
  "These data were produced by NOAA and are not subject to copyright protection in the United
  States. NOAA waives any potential copyright and related rights in these data worldwide through
  the Creative Commons Zero 1.0 Universal Public Domain Dedication (CC0-1.0)." "SPDX License:
  Creative Commons Zero v1.0 Universal (CC0-1.0)". Its liability notes ("NOAA and NCEI make no
  warranty ...") are disclaimers, not conditions. Requested citation: "NOAA National Centers for
  Environmental Information. 2022: ETOPO 2022 15 Arc-Second Global Relief Model. NOAA National
  Centers for Environmental Information. https://doi.org/10.25921/fd45-gt74".
- **Credits screen** (src/ui/CreditsScreen.cpp, under "#THE SKY AND THE SATELLITES" or a new
  "#THE EARTH" heading; ASCII, as the screen's fonts have no accents):

      "Earth's colour: Blue Marble: Next Generation, NASA Earth Observatory (Reto Stoeckli).",
      "Night lights: Black Marble 2016, NASA Earth Observatory images by Joshua Stevens, using "
      "Suomi NPP VIIRS data from Miguel Roman, NASA GSFC.",
      "Relief and sea depths: ETOPO 2022, NOAA National Centers for Environmental Information "
      "(doi:10.25921/fd45-gt74), CC0.",
      "NASA and NOAA do not endorse Overpass.",

## Live clouds (docs/CLOUDS.md; tools/clouds_fetch.py)
Checked 28 Nov 2026. A service the device calls (src/data/CloudData.cpp, from 28 Nov 2026): the
image is fetched at run time and never shipped; the app keeps the cloud map it derives in its
own flash. Downloads made while developing are not committed, but for one small test fixture:
test/test_clouds/fixture/frame.png, NOAA GMGSI's longwave mosaic of 28 Nov 2026 02:00 UTC as
nowCOAST's WMS served it at 1024 x 512 (218 KB, unaltered), under the same terms as below (NOAA
open data, attribution requested; its Meteosat and Himawari parts as below), with
fixture/ref.bin.z, the cloud map tools/clouds_fetch.py derives from it (CLOUDS.md 10).
lib/clouds' PNG decode and inflate are Overpass's own: no third-party code.

- **NOAA/NESDIS Global Mosaic of Geostationary Satellite Imagery (GMGSI)**, longwave infrared,
  through NOAA nowCOAST's WMS (nowcoast.noaa.gov/geoserver/satellite/wms, layer
  `global_longwave_imagery_mosaic`). The service's capabilities document (fetched 28 Nov 2026):
  `<AccessConstraints>NONE</AccessConstraints>`, `<Fees>NONE</Fees>`; its abstract: "Source data
  includes NOAA/NESDIS Global Mosaic of Geostationary Satellite Imagery (GMGSI) products ...
  GMGSI composites data from five geostationary satellites, Himawari-9, GOES-18, GOES-19,
  Meteosat-9 and Meteosat-10". The same product's terms in NOAA's Open Data Dissemination
  programme (registry.opendata.aws/noaa-gmgsi, fetched 28 Nov 2026): "NOAA data disseminated
  through NODD are open to the public and can be used as desired." "NOAA requests attribution
  for the use or dissemination of unaltered NOAA data." "it is not permissible to state or imply
  endorsement by or affiliation with NOAA." "If you modify NOAA data, you may not state or imply
  that it is original, unaltered NOAA data." Overpass modifies it (cloudiness from brightness
  temperature), so the credit says "derived from". No key, no account; no stated rate limit
  (the device asks once an hour: CLOUDS.md 3).
- **The satellites in it.** EUMETSAT's (Meteosat-9, -10) and JMA's (Himawari-9) images are in
  the mosaic NOAA makes and publishes:
  - **EUMETSAT Data Policy** (www-cdn.eumetsat.int/files/2026-01/45173 - Data_Policy.pdf, "Last
    amended on 25 November 2025"): Article 4 lists as "Core" "All SEVIRI, FCI, IRS and LI Advanced
    Image Products" and "All Level 1 Hourly SEVIRI, FCI and IRS data with a Latency of more than
    or equal to 1 hour"; Annex II: "'Advanced Image Product': the combination of different
    channels allocating a colour to each channel (i.e. RGB), visualisations of individual
    channels (e.g. used in Web Map Services) or the mathematical blending of several image
    layers." Article 5.1: "Access to Core Data and Products is granted to all users world-wide on
    a Free and Unrestricted basis under a CC-BY-4.0 licence, regardless of when and how these
    are made available to the user." Article 6.1: "Users may redistribute all Core Data and
    Products." Article 6.3: "Users are required to include the following attribution to
    EUMETSAT in relation to EUMETSAT Data and Products, adapted as appropriate: '[Contains
    modified] EUMETSAT [Meteosat/Metop] [data/product] [Year of publication or distribution]'."
    Article 7.2: "The intellectual property rights to Value Added Services, including the
    generation of images based on EUMETSAT Data and Products, are considered to be owned by the
    Service Provider or Broadcaster generating the Value Added Service." (CC BY 4.0: commercial
    use allowed, attribution, no share-alike.) Only Recommended Level 1 data under 1 hour old
    carries fees (Article 14.2); an image product is Core whatever its age.
  - **JMA** (Meteorological Satellite Center, ds.data.jma.go.jp/mscweb/en/general/note.html,
    fetched 28 Nov 2026): "Commercial use of Content is also permitted." "The user must cite the
    source when using the Content." "The Terms of Use is based on the Public Data License
    (Version 1.0)." "The Terms of Use are compatible with the Creative Commons Attribution
    License 4.0." Those are JMA's website terms; the Himawari data in GMGSI reach NOAA through
    WMO exchange, not JMA's website, so they are quoted as JMA's stance, and JMA is credited.
  - So: the mosaic is NOAA's value-added image (open, attribution requested), and each
    satellite operator's terms allow commercial use with credit. The residual risk is that a
    contributor objects to a commercial product built on NOAA's mosaic; it is low (all three
    publish the imagery openly and the credits ship), and a relay fed from EUMETSAT's own
    EUMETView (below) or NOAA-only GOES data would be the fallback.
- **Fallback: EUMETSAT EUMETView WMS** (view.eumetsat.int/geoserver/wms, layer
  `mumi:worldcloudmap_ir108`, "Geostationary Ring IR10.8 um Image - Multimission"): a
  visualisation in a Web Map Service, so an Advanced Image Product, Core, CC BY 4.0 under the
  Data Policy above (its capabilities: `<AccessConstraints>none</AccessConstraints>`,
  `<Fees>none</Fees>`). Its rate limit is in its headers (20 requests, excess delayed 1 s, 8
  concurrent). The ring includes other operators' satellites; their parts fall under those
  operators' policies (EUMETSAT's terms of use, eumetsat.int/about-us/terms-use, fetched 28 Nov
  2026: "Satellite data and products are not released under Creative Commons licence and remain
  subject to the rules of EUMETSAT's Data Policy and/or applicable third party data policies."):
  the same NOAA/JMA credits cover them. EUMETSAT's website content itself (pages, pictures) is
  not used: "Unless otherwise noted, you may download and copy content from the EUMETSAT
  website(s) for your own personal and non-commercial use." Nor its logo.
- Not used: NASA GIBS (its geostationary layers lack Meteosat; its true colour is daily, day
  side only), the MTG disc alone (no Pacific).
- **Credits screen** (src/ui/CreditsScreen.cpp, under "#THE EARTH"; ASCII):

      "Clouds: derived from the NOAA/NESDIS Global Mosaic of Geostationary Satellite Imagery "
      "(GMGSI), via NOAA nowCOAST. Contains modified EUMETSAT Meteosat data 2026 (CC BY 4.0) "
      "and Himawari data from the Japan Meteorological Agency.",
      "When the fallback is used: Contains modified EUMETSAT data 2026 (EUMETView, CC BY 4.0).",
      "NOAA, EUMETSAT and JMA do not endorse Overpass.",

  On the globe, small, by the clouds' age (CLOUDS.md 8): "Clouds 02:00 UTC: NOAA GMGSI" (or
  "EUMETSAT" for the fallback). The year in "EUMETSAT ... 2026" is the year of distribution:
  the firmware's build year will do.
