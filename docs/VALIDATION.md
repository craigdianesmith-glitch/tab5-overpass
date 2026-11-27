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
