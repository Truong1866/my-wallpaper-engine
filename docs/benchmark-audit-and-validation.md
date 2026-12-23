# Benchmark Correctness Audit & Validation Procedure

**Environment:** CachyOS, GNOME Shell 51.2, Wayland, Intel Iris Xe (i7-1355U), Intel `xe` KMD  
**Scope:** Audit of `benchmark/gwe_bench.py`, `benchmark/gwe_frames.py`, `benchmark/extension.js`, and existing results under `benchmark/results/` (`legacy_20261224_005047*.csv`, `native_20261224_003833*.csv`).  
**Policy:** Measurement correctness and observability only — **no** playback, decoder, `vapostproc`, Cogl, or MPV optimizations were performed.

---

## 1. Metric-by-Metric Audit

| Metric | Source | Frequency | Unit | Nature | Legacy vs Native Equivalent? | Key Limitations / Pitfalls |
|---|---|---|---|---|---|---|
| Source FPS / codec / resolution | `ffprobe` on `1.mp4..9.mp4` | Once pre-run | fps, text | Static | **Yes** | Average stream framerate; VFR clips may vary. |
| Delivered frames (`delivered_fps`) | Probe `A,<us>`: Native `GweFrameClient::frame-received`; Legacy `Meta.WindowActor::damaged` (1 ms merge) | Event-based, binned per 1s | fps | Event count / `span` | **No (approximate)** | Native fires *after* DMA-BUF import + `clutter_content_invalidate()`; Legacy fires on Wayland surface damage with heuristic 1 ms coalescing. |
| Presented frames (`presented_fps`) | Probe `P,<paint_us>,<n>,<last_arr_us>` matched to next kernel `drm_vblank_event_delivered` (fallback: `after-paint`) | Event-based, binned per 1s | fps | Event count / `span` | **Yes (common Shell stage + DRM vblank)** | If tracefs is unavailable, falls back to `after-paint` (now explicitly tagged in `present_source`). |
| Coalesced in Shell (`coalesced_in_shell`) | Sum of `max(new_frames - 1, 0)` per stage paint | Event-based, per 1s | count | Exact per-paint count | **Approximate** (depends on arrival source) | Immune to 1s bucket boundary jitter (unlike `arrivals - presented`). |
| Dropped in Shell (`dropped_in_shell`) | `max(arrivals_in_bin - presented_in_bin, 0)` | Per 1s | count | Binned diff | **Approximate** | 1s boundary jitter can cause false `1` in second `t` and `presented_fps > delivered_fps` in `t+1`. |
| Dropped vs source (`dropped_vs_source`) | `max(min(src_fps, refresh_hz) * span - presented, 0)` | Per 1s | frames | Derived | **Yes** | Assumes CFR source; startup/switch seconds inflate drops without `--warmup`. |
| Stutter events (`stutter_count`) | Count of `frame_time > 1.5 / min(src_fps, refresh_hz)` | Event-based, per 1s | count | Event count | **Yes** (uses common `shown_s`) | First frame after clip switch is tracked via `switch_gap_ms`, not stutter. |
| Paint / Present latency (`paint_latency_ms`, `present_latency_ms`) | `paint_s - arrived_s` / `shown_s - arrived_s` | Per presented frame | ms | Event-based | **No (different start anchors)** | Native `arrived_s` is post-DMA-BUF-import; Legacy `arrived_s` is `damaged`. Compare trends within each backend, not raw absolute ms across backends. |
| Frame time (`frame_time_ms`) | `shown_s[i] - shown_s[i-1]` within same clip | Per presented frame | ms | Event-based | **Yes** (common DRM vblank) | Directly comparable across Legacy and Native when `present_source == drm_vblank`. |
| System-wide GPU engines (`gpu_{rcs,ccs,vcs,vecs,bcs}_pct`) | `/proc/<pid>/fdinfo/<fd>` (`drm-cycles-*` on `xe`; `drm-engine-*` on `i915`), deduplicated by `(drm-pdev, drm-client-id)` | 1 Hz | % busy | Interval average | **Yes** | Never sum RCS + VCS + VECS into one number — engines run concurrently. Previously had a fake 100% spike bug when a new client appeared (fixed). |
| Per-process GPU (`gpu_{shell,renderer}_{rcs,vcs,vecs}_pct`) | Same `fdinfo` grouped by `gnome-shell` vs `mpv`/`gwe-daemon` PIDs | 1 Hz | % busy | Interval average | **Yes** | Original script omitted `gpu_renderer_vecs_pct`, `gpu_shell_vcs_pct`, `gpu_shell_vecs_pct`, and wrote `0` instead of `""` when absent (all fixed). |
| GPU frequency (`gpu_freq_mhz`) | Sysfs `act_freq` | 1 Hz | MHz | Instantaneous | **Yes** | Reads `0` during RC6 sleep on `xe`; previously coerced read errors to `0` (fixed to `""`). |
| GPU memory (`gpu_mem_mb`, `gpu_{shell,renderer}_mem_mb`) | `drm-resident-*` from `fdinfo` | 1 Hz | MiB | Instantaneous | **Approximate** | System-wide `gpu_mem_mb` includes all desktop apps; shared DMA-BUFs imported by both daemon and Shell may be counted in both clients. |
| Package / Uncore power (`pkg_w`, `uncore_w`) | Intel RAPL `energy_uj` counter delta / `dt` | 1 Hz | W | Interval average | **Yes** (with baseline) | Includes entire SoC baseline (`baseline` phase ~2.5 W); never claim delta power without comparing against the run's idle `baseline`. |
| CPU usage (`cpu_pct`) | `/proc/stat` total vs idle+iowait delta | 1 Hz | % system | Interval average | **Yes** | System-wide CPU, not per-process. |

---

## 2. Critical Bugs Found in the Original Benchmark (and Fixes Applied)

1. **Missing `gpu_renderer_vecs_pct` (and Shell VCS/VECS):**
   - `native_20261224_003833.csv` showed **21.15% average system-wide VECS** (33.3% on 4K60 `1.mp4`), while `legacy` showed `0.0%` VECS. Because `gpu_renderer_vecs_pct` was omitted, VECS could not be attributed to `gwe-daemon`.
   - **Fix:** Added `gpu_shell_vcs_pct`, `gpu_shell_vecs_pct`, and `gpu_renderer_vecs_pct` using exact per-PID `fdinfo` attribution.
2. **Artificial `100.0%` VCS spike on new DRM clients:**
   - In `native_20261224_003833.csv` row `native,run,9`, `gpu_vcs_pct` and `gpu_renderer_vcs_pct` spiked to `100.0%` because `Gpu.sample()` set `old = 0` for newly seen `(client, engine)` keys.
   - **Fix:** First observation of any `(client, engine)` only establishes a baseline; no delta is emitted until the second sample.
3. **Missing values silently coerced to `0`:**
   - Unexposed engines (`ccs`, `bcs`), absent renderer processes during `baseline`, and unreadable sysfs/RAPL counters previously wrote `0` / `0.0`.
   - **Fix:** Missing/unsupported values are written as `""` and excluded from statistics.
4. **Silent `after-paint` fallback & no invalid-timestamp guard:**
   - **Fix:** Added `present_source` (`drm_vblank` vs `after_paint_fallback`), `arrival_source`, negative-latency filtering, and `coalesced_in_shell`.
5. **Startup transient contaminating `run` second 1:**
   - Both existing CSVs showed dropped frames and stutter in `run,1` immediately after process launch.
   - **Fix:** Added `--warmup` (default 3s, recorded as `phase="warmup"`, excluded from `ALL_RUN`) and `sample_dt_s`.
6. **Incomplete summary statistics & non-importable script:**
   - `summary.csv` lacked `median` and `min`, and `gwe_bench.py` executed `sys.exit()` at import time.
   - **Fix:** `summary.csv` now outputs `samples,mean,median,p95,min,max` via `gwe_frames.generate_summary_rows()` and can be reproduced 100% from raw + frames CSV.

---

## 3. Reproducible Validation Procedure

### A. Automated Unit Tests (no GPU or root required)

```bash
python3 -m unittest discover -s benchmark -p 'test_*.py' -v
```

### B. Basic CSV & Summary Validation

Validate any existing or newly collected run:

```bash
python3 benchmark/validate_benchmark.py benchmark/results/native_20261224_003833.csv
python3 benchmark/validate_benchmark.py benchmark/results/legacy_20261224_005047.csv
```

Checks: required columns, monotonic `mono_s`, reasonable `sample_dt_s`, GPU percentage bounds, VECS attribution presence, frame timestamp ordering/non-negative latency, and exact reproduction of `_summary.csv` from raw + `_frames.csv`.

### C. Collecting New Comparable Legacy & Native Benchmarks

Run under identical conditions (single monitor, idle desktop, AC power, same `1.mp4..9.mp4` playlist, release build for Native):

```bash
cmake --preset release && cmake --build --preset release
sudo ./benchmark/bench_legacy.sh --baseline 30 --warmup 3 --duration 300 --switch 30
sudo ./benchmark/bench_native.sh --baseline 30 --warmup 3 --duration 300 --switch 30
```

Then validate both newly generated CSV sets:

```bash
python3 benchmark/validate_benchmark.py benchmark/results/legacy_<STAMP>.csv
python3 benchmark/validate_benchmark.py benchmark/results/native_<STAMP>.csv
```

### D. GPU Attribution Validation (Verifying VECS Source)

After collecting a new Native run:
1. Compare `gpu_vecs_pct` (system-wide) against `gpu_renderer_vecs_pct` (`gwe-daemon`) and `gpu_shell_vecs_pct` (`gnome-shell`).
2. If `gpu_renderer_vecs_pct ≈ gpu_vecs_pct` while `gpu_shell_vecs_pct ≈ 0.0`, VECS activity is **directly confirmed** to originate from `gwe-daemon` (`vapostproc`).
3. If `gpu_renderer_vecs_pct` is `""` while `gpu_vecs_pct > 0`, inspect `/proc/$(pidof gwe-daemon)/fdinfo/*` to verify whether the `xe` kernel driver exposes `drm-cycles-vecs` on `gwe-daemon`'s render node FD.

### E. Optional Pipeline Diagnostic (NOT for normal benchmarking)

Verbose GStreamer logging impacts performance and must **only** be used as a standalone diagnostic to verify VA-API decoding and `vapostproc` activity:

```bash
GST_DEBUG="va*:6" ./build/release/gwe-decode-probe /path/to/1.mp4 --decoder vah264dec --postproc --drm-format XB24:0x0100000000000002 --max-frames 10 2>&1 | grep -E 'vah264dec|vapostproc|DMABuf|XB24' | head -n 40
```

### F. Repeatability Check

Run 3 iterations of each backend back-to-back with identical `--baseline 30 --warmup 3 --duration 120 --switch 30` and compare `ALL_RUN` `mean` and `median` across runs. Any metric with >10% run-to-run drift on idle baseline (e.g., `pkg_w` if background indexing/thermal throttling occurs) should be excluded or re-measured on a cool, idle system.

---

## 4. Technical Assessment

**Can we trust the current benchmark to compare Legacy and Native performance, and what evidence supports that conclusion?**

- **For the *existing* CSVs (`20261224_003833` and `20261224_005047`):** **Partially — directional conclusions are strong, but exact numbers have known measurement defects:**
  - **Reliable today:** System-wide `pkg_w` (Native 6.20 W vs Legacy 12.28 W on nearly identical baselines of 2.55 W vs 2.50 W), `gpu_rcs_pct` (8.69% vs 47.74%), `cpu_pct` (1.81% vs 3.77%), `renderer_pss_mb` (34.3 MiB vs 146.0 MiB), `presented_fps`, `frame_time_ms`, and `stutter_count` (all measured at the common Shell stage + DRM vblank).
  - **Not trustworthy in the old CSVs:** `gpu_renderer_vcs_pct` max (`100.0%` artificial spike in `native,run,9` from the `old=0` bug), VECS attribution (`gpu_renderer_vecs_pct` missing), `present_latency_ms` cross-backend absolute comparison (different arrival anchors: `damaged` vs `frame-received`), `dropped_in_shell` (1s bucket boundary jitter), and `run,1` startup contamination.
- **With the updated harness (`gwe_bench.py`, `gwe_frames.py`, `validate_benchmark.py`):** **Yes — once you collect one fresh Legacy + Native pair and pass `validate_benchmark.py`**, the benchmark is sufficiently reliable to guide performance optimizations (such as eliminating `vapostproc` VECS conversion or caching Cogl textures).
