# Validation

## M1: the predictor against Heavens-Above and Skyfield (27 Nov 2026, on the host)

Observer: the Glasgow test point, 55.8642 N, 4.2518 W, 40 m (DESIGN.md section 11). Elements:
CelesTrak's, fetched 27 Nov 2026 about 16:30 UTC (not committed). Settings: minimum
elevation 10 degrees, Sun at or below -6 degrees.

**Heavens-Above, ISS, six visible passes** (their own elements; their heights are whole
degrees). Acceptance (DESIGN.md M1): +-10 s and +-1 degree.

| Date | Visible from, HA / ours | Highest, HA / ours | Visible to, HA / ours | Mag, HA / ours |
|---|---|---|---|---|
| 27 Nov | 17:37:54 / 17:37:54 | 17:40:41 25 / 17:40:42 24.7 | 17:43:29 / 17:43:29 | -1.7 / -1.8 |
| 28 Nov | 16:49:49 / 16:49:49 | 16:52:48 30 / 16:52:48 29.7 | 16:55:45 / 16:55:46 | -1.9 / -1.9 |
| 28 Nov | 18:27:34 / 18:27:35 | 18:28:49 12 / 18:28:49 11.6 | 18:30:03 / 18:30:04 | -0.7 / -0.4 |
| 29 Nov | 17:38:54 / 17:38:54 | 17:40:59 16 / 17:41:00 15.7 | 17:43:05 / 17:43:05 | -0.9 / -0.7 |
| 30 Nov | 16:50:35 / 16:50:35 | 16:53:07 20 / 16:53:07 20.2 | 16:55:39 / 16:55:40 | -1.0 / -0.9 |
| 2 Dec | 16:51:56 / 16:51:57 | 16:53:17 12 / 16:53:17 11.9 | 16:54:37 / 16:54:37 | -0.4 / +0.5 |

Within 1 s and 0.4 degrees: passed.

**Skyfield 1.55, CelesTrak's whole visual group (156 objects), 48 hours, the same elements**
(tools/check_skyfield.py): 2,489 of Skyfield's 2,490 passes found; rise, highest and set
within 0.9 s; highest elevation within 0.07 degrees; visible start and end within 2.3 s.
The one not found grazed the horizon for 14 s at 0.00 degrees. 24 passes only in ours are at
the window's edges (already up at its start, or setting after its end), which ours includes
on purpose. Four passes visible to Skyfield for 1 to 5 seconds are not visible in ours (its
visibility is sampled every 5 s): too brief to see.

Speed: on the host 0.28 s of CPU for the visual group's 48 hours. On the Tab5, the double
search took 693 s; the float search (docs/DECISIONS.md) 7.5 s, within the 10 s budget
(DESIGN.md 9), with the same ISS passes to the second (27 Nov 2026, Glasgow test point).

**The float search against the double reference** (tools/compare_search.cpp, the visual
group, 48 hours): all 1,684 passes reaching 10 degrees found; rise and set within 0.46 s,
peak within 1.14 s and 0.065 degrees, visible start and end within 1.9 s, peak magnitude
within 0.18; visibility differs only on six slivers of 4 to 6 s at a shadow's edge.

## M2: host unit tests

`pio test -e native` (test/test_astro): SGP4 against Vallado's published results for the 31
orbits of his verification set (test/SGP4-VER.TLE, test/tcppver.out: near-Earth within 2 mm,
deep-space within 0.96 km) and his two error-code cases failing safely; GMST (J2000 and
Vallado example 3-5); the WGS-84 observer; look angles; the Sun (Vallado example 5-1, within
2e-5 AU); the Earth's shadow; the magnitude laws; and the pass search against Skyfield for an
invented ISS-like orbit (12 passes, times within 1 to 2 s, heights within 0.05 degrees).

## The float search's exact C and its assembly (27 Nov 2026, on the host and under qemu)

The C of the float search changed so the Tab5's assembly could match it bit for bit
(docs/DECISIONS.md, "The search's orbit and elevation in RV32 assembly"): fastAsin for asinf,
a floor-based wrap for fmodf, a two-part fused reduction in fastSinCos, explicit fused
multiply-adds throughout. Before and after, the same elements and settings as M1:

- `pio test -e native`: all pass, with a new test of the float functions (test_astro
  fast_math_accuracy): sin and cos within 9.3e-8 over |x| < 1000, asin within 1.7e-7 rad
  (2.4 ulp), its ends exact, the wrap fmodf's exactly for angles not negative.
- The float model against the double one, the whole visual group every 7.2 minutes for 3 days
  from the Glasgow test point: worst 0.425 km before, 0.344 km after; elevations (above -5
  degrees) within 0.0138 degrees before, 0.0143 after.
- tools/compare_search.cpp against the double reference (visual group, 48 h): all 1,684
  passes reaching 10 degrees found, before and after; rise within 0.46 s (0.46 before), set
  0.46 s (0.45), peak 0.89 s (1.14), peak elevation 0.065 degrees (0.065), visible start and
  end 1.91 and 0.86 s (1.90, 0.86), peak magnitude 0.18 (0.18); visibility differs on five
  slivers of 4 to 6 s (six before).
- tools/check_skyfield.py (tools/predict, --all): with the minimum elevation at 0, all 2,490
  of Skyfield's passes matched before and after, rise 0.75 s, highest 1.25 s (1.24), set
  0.76 s, elevation 0.04 degrees; at 10 degrees (visibility as Skyfield's), all 1,669 passes
  reaching it matched (Skyfield's other 821 peak lower, which the search leaves out), rise 0.74 s, highest 1.12 s, set 0.81 s, elevation 0.04 degrees (0.03),
  visible start and end 2.13 and 2.29 s (the same); visibility agrees on 1,666 of 1,669 (1,667
  before): the new one is a 2-second sliver at a shadow's edge (SL-16 R/B), under the 10 s
  between visibility checks.

**The assembly against the C** (tools/astro_asm_check/run.sh, RV32 under qemu, the C built with
-ffp-contract=off and with GCC's default, the visual group's elements as well as invented
ones), in each of the two builds: 0 differences in 3,960,000 positions (292,673 refused by both C and assembly: decayed
or nonsense elements, invented on purpose), 6,418,027 elevations (satellites, the Sun and Moon,
points at and near the observer and the zenith), and 306 satellites' whole findPasses runs
(2,397 passes, 667 visible, every field and track point). And the host's C (x86) against the
P4's C from the same constants: 86,300 positions and elevations, the same bits.

## The whole prediction in float, the sample and the path in assembly (27 Nov 2026, host and qemu)

docs/DECISIONS.md, "The whole prediction in float". The same elements, observer (Glasgow test
point) and window as M1 (27 Nov 2026 16:31:25 UTC, 48 h), before -> after:

| Check | Before | After |
|---|---|---|
| `pio test -e native` | all pass | all 63 pass (test_astro 18: new fast_sun_moon_matches_double, brightness_matches_double; fast_math_accuracy covers acos, ln, exp, atan2) |
| compare_search: passes reaching 10 degrees found | 1,684 of 1,684 | 1,684 of 1,684 |
| rise, set | 0.46, 0.46 s | 0.45, 0.44 s |
| peak time, peak elevation | 0.89 s, 0.065 degrees | 0.76 s, 0.054 degrees |
| visible start, end | 1.91, 0.86 s | 1.90, 0.87 s |
| peak magnitude | 0.18 | 0.18 |
| visibility differs | 5 slivers of 4-5 s | 7: the same 5, a 4 s sliver more (SPACEMOBILE-006) and a 2 s one the reference's 5 s track misses (SL-16 R/B) |
| Skyfield, minimum 0: matched | 2,490 of 2,490 | 2,490 of 2,490 |
| rise, highest, set, elevation | 0.75, 1.25, 0.76 s, 0.04 degrees | 0.79, 1.29, 0.81 s, 0.03 degrees |
| Skyfield, minimum 10: matched | 1,669 | 1,669 |
| rise, highest, set, elevation | 0.74, 1.12, 0.81 s, 0.04 degrees | 0.71, 1.09, 0.81 s, 0.06 degrees |
| visible start, end; agreeing | 2.13, 2.29 s; 1,666 of 1,669 | 2.13, 2.29 s; 1,666 of 1,669 (one sliver for another) |
| the device's prediction (ISS -1.8, others 4.0, Bortle 5): passes, visible, naked-eye | 1,685, 562, 241 | 1,685, 562, 241 |
| watch_it_vanish (shadow entry vs Skyfield within 1 s) | passes | passes |

Pass by pass against the old search (the device's settings): two visibility flips (the
slivers above), no naked-eye flips; times within 0.48 s, peak magnitude within 0.11 and
margin within 0.11 (a pass peaking at 10.07 degrees, its few samples moved by its edges'
half-second shifts), the 50 tracks' magnitudes within 0.006.

**Invented orbits** (a scratch tool on tools/astro_asm_check's generator: random observers,
minimum elevations 0-30 degrees, the Sun's limit -18 to 0, 48 h, against findPassesReference),
3 x 600 satellites: every reference pass reaching the minimum found, 3,971, 4,026 and 4,312
(the old search missed 14, 19 and 6: low orbits peaking between samples); rise and set within
0.47 s, peak within 2.4 s and 0.13 degrees (flat peaks of invented orbits).

**The assembly against the C** (tools/astro_asm_check/run.sh with the visual group, both C
builds): 0 differences, now also in FastSky::seen - every position, its points near the
observer and one on the line through the Sun, at levels 0-2 with random Suns, Moons and
settings (19M looks over the two invented runs and the visual group in each build, 3.3M seen, 0.67M with a margin)
- and in 600,000 random path interpolations; whole findPasses runs (brightness and naked eye
included) the same as before, 0 lists differ. Mutations of the new assembly (a polynomial's
last coefficient's last bit, the exponent's rounding mode, a range's term, the Moon's sign and
test, the judgement, the Sun's test, level 0's early return, the observer's sign, the twilight
limit) are each caught; flips at exact equalities (sunEl = -12, the shadow's edge, el = 0.5)
can't be hit by random inputs.

**Instructions under qemu** (run.sh COUNT=1 with the OMM: Predictor's run, less reading it):
1,061M -> 143M (assembly on; the C 157M); the search without brightness 585M -> 128M.
