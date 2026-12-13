# CanalGuard experiment viewer

Open [index.html](index.html) in a current browser. When browsing on GitHub, download the HTML file and open the saved copy. Everything required to explore the archive is embedded in that file, including the six raw logs. The optional tutorial link opens GitHub.

| URL fragment | What it shows |
| --- | --- |
| `#load` | All five matched stress trials. The dropdown isolates one trial at a time. Expand the results to see the idle baselines and the single deadline miss. |
| `#device` | Two separate ESP32 serial excerpts aligned by time since capture start. Use **Jump to fallback** to inspect the first recorded fallback at 20.8 s. |
| `#cloud` | The uploader's process IDs and fault sequence from a dry run, with whole-run statistics. |
| `#forecast` | A reconstructed simulator input ramp, with logged gateway warning levels. |
| `#architecture` | An interactive diagram of the prototype. |

**Raw logs** opens the original text for inspection. The data comes from the [December 10 QNX experiments](../docs/results/). See the [timing methodology](../docs/TIMING.md) for measurement boundaries.

## How to read the evidence

- The 40 ms deadline measures simulator round trip. The 10 ms target measures the interval from QNX network arrival to the return of the reply send call. The first loaded run failed the zero-miss check. All five loaded runs contribute to the reported result.
- The physical replay contains seven timestamped samples per excerpt. Counters cover the longer full-load windows. Values stay at the last observation between events. The logs establish which command the sensor issued. They contain no measurements of mechanical display movement.
- The forecast shows a reconstruction of the [simulator's rising-water input](../gateway/src/cg_sim.c). The 80 cm starting distance decreases by 4 cm per simulated minute. The log records the predictive warning at 69.6 cm and red at 30 cm. The distance between the first warning and the [50 cm threshold](../gateway/src/alert_logic.h) corresponds to 294 simulated seconds. This is a controlled example, without field validation.

## Build and verify

Run from the gateway repository root with Python 3.10 or later. Regeneration needs only the standard library.

```sh
python viewer/build.py
python viewer/build.py --check
```

The compiler validates the six source logs, normalizes line endings, embeds versioned evidence JSON into the HTML template and inlines the CSS, JavaScript and original canal illustration. The assertions deliberately pin these historical observations. Keep future measurements separate so previous experiment results remain reproducible.

For optional browser tests with Python Playwright installed, use the installed Edge channel or omit the channel argument for Playwright Chromium.

```sh
python viewer/test_viewer.py --channel msedge --shots viewer/build
```

The test opens the saved file in offline mode at four viewport sizes, exercises each experiment, checks for horizontal page overflow and fails on JavaScript errors or HTTP requests. The screenshots are optional and ignored by Git. Deploy only `index.html` as the static site.
