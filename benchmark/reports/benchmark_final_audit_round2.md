# Benchmark Final Audit — Round 2

**Repository:** `Truong1866/my-wallpaper-engine` (`dev`)  
**Environment:** CachyOS Linux, GNOME Shell 51.2, Wayland, Intel Iris Xe (i7-1355U), Intel `xe` KMD  
**Reference Dataset Audited (preserved untouched):**
- `benchmark/results/legacy_20261224_012127.csv` (333 rows: 30 baseline, 3 warmup, 300 run)
- `benchmark/results/legacy_20261224_012127_frames.csv` (13,247 presented frames)
- `benchmark/results/legacy_20261224_012127_summary.csv`
- `benchmark/results/native_20261224_012733.csv` (333 rows: 30 baseline, 3 warmup, 300 run)
- `benchmark/results/native_20261224_012733_frames.csv` (13,439 presented frames)
- `benchmark/results/native_20261224_012733_summary.csv`

*(RAM usage is excluded from performance conclusions in this audit because background desktop applications, including Zalo, were active during collection.)*

---

## A. Executive Summary

- **Overall reliability:** The Round 1 harness successfully fixed baseline separation, `--warmup` isolation, `present_source` tagging (`drm_vblank` on 100% of frames), per-process VECS attribution (`gpu_renderer_vecs_pct`), and summary reproducibility (`mean`, `median`, `p95`, `min`, `max`). However, **Round 2 uncovered 3 remaining measurement defects** that directly affected the `012127`/`012733` dataset:
  1. **`gpu_shell_* = 0.0` bug:** `drm_clients()` assigned GNOME Shell's `/dev/dri/card0` DRM client to `systemd-logind` (lower PID holding a duplicate FD from `TakeDevice`).
  2. **Intel `xe` KMD `drm-cycles-vcs` burst-dumping:** Native `1.mp4` rows 1–27 show `0.0%` for 4–18 consecutive seconds followed by `100.0%` clamped spikes (`t=5`, `t=26`), biasing `1.mp4`'s first-pass VCS mean downward.
  3. **System-wide vs. per-process denominator mismatch on transition seconds:** When a new DRM client opened (9 video switches in Legacy; 9 switches + 14 EOS loops = 23 in Native), `gpu_renderer_*` was `""` (`n=291` / `n=277`), while system-wide `gpu_*` recorded `0.0` from idle clients (`n=300`), making `gpu_vecs_pct` (19.80%) artificially lower than `gpu_renderer_vecs_pct` (21.44%).
- **Trustworthy right now:** `pkg_w`, `uncore_w` (relative to idle baseline), `cpu_pct`, `gpu_rcs_pct`, `gpu_renderer_rcs_pct`, `gpu_renderer_vecs_pct` (confirmed 100% of system VECS comes from `gwe-daemon`), `presented_fps`, `frame_time_ms`, `stutter_count`, `switch_gap_ms`.
- **Needs remeasurement after Round 2 fixes:** `gpu_shell_rcs_pct`, `gpu_shell_mem_mb`, and aligned system-wide `gpu_vecs_pct` / `gpu_vcs_pct`.
- **Currently approximate / incomparable across backends:** Raw `present_latency_ms` / `paint_latency_ms` (different arrival anchors) and `gpu_vcs_pct` during `xe` KMD counter-stall windows.

---

## B. GPU Attribution Findings (Audit Item A)

### Root Cause of `gpu_shell_* = 0.0` and `gpu_shell_mem_mb = 0.0`

In Round 1, `drm_clients()` in [gwe_bench.py](file:///home/truong/Documents/projects/gnome-wallpaper-engine/benchmark/gwe_bench.py) iterated `for p in sorted(pids(), key=int)` with `if key not in clients: clients[key] = (p, info)`.

On Wayland, `gnome-shell` (Mutter) obtains its KMS master `/dev/dri/card0` FD from **`systemd-logind`** via `TakeDevice`. Because `systemd-logind` has a **lower PID** (~400–700) than `gnome-shell` (~1000+), both processes hold FDs referencing the **exact same `(drm-pdev, drm-client-id)`**. First-write-wins attributed GNOME Shell's entire compositor GPU workload (`drm-cycles-rcs` and `drm-resident-*`) to `systemd-logind`. Meanwhile, `gnome-shell` also held a secondary idle DRM FD (`0.0%` / `0.0 MiB`), causing `aggregate_proc_engine` to report **`0.0`** instead of GNOME Shell's true `~9–15%` RCS utilization.

- **Direct proof:** In `native_20261224_012733.csv` (`run,1..11`), system-wide `gpu_rcs_pct` is `10.67–14.97%` while `gpu_renderer_rcs_pct = 0.0%` and `gpu_shell_rcs_pct = 0.0%`. In the prior dataset (`003833`, before `sorted(pids())`), `gpu_shell_rcs_pct` was `10.25–15.23%`, matching `gpu_rcs_pct` within 0.02%.

### Per-Process VECS Attribution Confirmed

In `native_20261224_012733.csv`, on every single one of the 277 valid rows, `gpu_renderer_vecs_pct` (`gwe-daemon`) matched system-wide `gpu_vecs_pct` to 2 decimal places (mean **21.44%**, P95 **38.18%**, max **44.46%**), while Legacy `gpu_renderer_vecs_pct` was **0.00%** across all 291 valid rows. This proves with per-process evidence that Native's VECS workload originates **100% from `gwe-daemon`** (`vapostproc`).

### Fix Implemented

Added `deduplicate_drm_clients()` + `client_owner_priority()` in [gwe_bench.py](file:///home/truong/Documents/projects/gnome-wallpaper-engine/benchmark/gwe_bench.py): deprioritizes `systemd-logind`/`logind`/`systemd` below real graphics clients (`gnome-shell`, `gwe-daemon`, `mpv`) while still counting each `(drm-pdev, drm-client-id)` **exactly once** system-wide.

---

## C. VCS Utilization Spikes Analysis (Audit Item B)

| Backend | Metric | Valid `n` | Missing | Mean (%) | P95 (%) | Max (%) | Rows `>= 50%` |
|---|---|---:|---:|---:|---:|---:|---:|
| Legacy | `gpu_vcs_pct` | 300 | 0 | 13.56 | 26.15 | 28.00 | 0 |
| Legacy | `gpu_renderer_vcs_pct` | 291 | 9 | 13.98 | 26.15 | 28.00 | 0 |
| Native | `gpu_vcs_pct` | 300 | 0 | 9.25 | 18.75 | **100.00** | **2** (`t=5`, `t=26`) |
| Native | `gpu_renderer_vcs_pct` | 277 | 23 | 10.02 | 18.77 | **100.00** | **2** (`t=5`, `t=26`) |

### Root Cause of the `100.0%` Spikes (`native,run,5` and `native,run,26`)

Inspecting `1.mp4` (4K60 H.264) raw time-series reveals:
- **First pass (`t=1..27`):** `vcs` is `0.0%` for `t=1..4`, spikes to `100.0%` at `t=5`, `19.64%` at `t=6`, then `0.0%` for `t=7..25` (19 consecutive seconds!), then `100.0%` at `t=26`, then `0.0%` at `t=27`.
- **Second pass (`t=272..300`, exact same file `1.mp4`):** `vcs` is completely steady at **`11.20%–16.96%` every single second** with zero spikes and zero `0.0%` readings.

**Conclusion:** The `100.0%` peaks are **NOT** genuine 1-second GPU saturation events and **NOT** a Python division bug — they are an **Intel `xe` KMD `drm-cycles-vcs` counter-accumulation quirk** where the VCS exec_queue's reported cycles stall at `delta=0` for multiple seconds and then dump accumulated cycles in a single burst (exceeding 100% and getting clamped to `100.0%`). Clamping also discards excess accumulated cycles from those bursts, biasing `1.mp4`'s first-pass VCS mean downward.

- **Fix implemented:** `Gpu.sample()` now records `last_clamped` whenever `raw_pct > 105.0%`, and [validate_benchmark.py](file:///home/truong/Documents/projects/gnome-wallpaper-engine/benchmark/validate_benchmark.py) explicitly flags `>= 99.9%` VCS spikes adjacent to `0.0%` rows.

---

## D. Missing Per-Process Samples Analysis (Audit Item C)

- **Legacy (`291/300` valid, 9 missing):** Missing rows are `t = 31, 61, 91, 121, 151, 181, 211, 241, 271` — **all 9 video switches** (`t_in_clip_s == 1`), where a new `mpv` PID opens a new DRM client and its first sample is skipped to establish a baseline.
- **Native (`277/300` valid, 23 missing):** Missing rows are the **9 video switches** (`t = 31, 61, ...`) **plus 14 EOS loop restarts** (`t = 28, 45, 59, 79, 102, 114, 134, 147, 162, 174, ...`), because `GStreamerPlayer` creates a new GStreamer pipeline (and thus a new VA-API DRM client ID) on every EOS loop.
- **Aggregation bug found & fixed:** On those 23 transition ticks, `gpu_renderer_vecs_pct` was `""` (excluded from mean → `21.44%` over `n=277`), whereas system-wide `gpu_vecs_pct` was `0.0` (from GNOME Shell's idle client → `19.80%` over `n=300`, note `19.80 / (277/300) = 21.44%`!).
- **Fix implemented:** In [gwe_bench.py](file:///home/truong/Documents/projects/gnome-wallpaper-engine/benchmark/gwe_bench.py), when any active client's engine is skipped as a first-sample baseline (`dt > 0`), that engine is marked incomplete for that tick and system-wide `gpu_{e}_pct` emits `""` instead of `0.0`, keeping system-wide and per-process denominators aligned.

---

## E. 4K Presentation Latency Analysis (Audit Item D)

All 13,247 Legacy frames and 13,439 Native frames used real kernel DRM vblank timestamps (`present_source = drm_vblank`).

### Resolution Breakdown

| Resolution | Backend | Frames (`n`) | Present Mean (ms) | Median (ms) | P95 (ms) | P99 (ms) | Max (ms) | Paint Mean (ms) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **3840×2160 (4K)** | Legacy | 9,669 | 13.232 | 12.850 | 20.935 | 27.964 | 49.528 | 4.026 |
| **3840×2160 (4K)** | Native | 9,839 | **16.676** | **16.425** | 26.719 | 29.669 | 42.809 | **7.579** |
| **1920×1080 (FHD)** | Legacy | 3,578 | 15.274 | 16.851 | 21.783 | 22.046 | 105.585 | 7.970 |
| **1920×1080 (FHD)** | Native | 3,600 | **11.339** | **10.947** | 21.711 | 29.041 | 55.790 | **2.760** |

### Per-Video Breakdown (All Clips Are H.264)

| Video | Res & FPS | Legacy Present Mean (Med / P95 / P99) | Legacy Paint | Native Present Mean (Med / P95 / P99) | Native Paint | Drops/Stutter (L vs N) |
|---|---|---:|---:|---:|---:|---|
| `1.mp4` | 4K **60fps** | 13.009 (12.657 / 20.118 / 23.292) | 4.063 | **16.007** (16.135 / 27.450 / 31.518) | **6.991** | 19/25 vs 9/9 |
| `3.mp4` | 4K **60fps** | 12.578 (11.780 / 18.811 / 28.303) | 3.586 | **20.377** (20.238 / 22.645 / 22.757) | **11.310** | 6/14 vs 6/8 |
| `6.mp4` | 4K **60fps** | 14.689 (14.811 / 20.346 / 21.740) | 4.535 | **14.997** (12.493 / 23.639 / 28.363) | **5.820** | 14/19 vs 10/11 |
| `7.mp4` | 4K **60fps** | 13.698 (13.552 / 20.324 / 34.517) | 4.203 | **18.837** (18.882 / 22.214 / 32.244) | **8.819** | 58/67 vs 7/10 |
| **`5.mp4`** | **4K 30fps** | 11.639 (9.982 / 25.997 / 26.519) | 3.402 | **11.010** (7.283 / 18.011 / 18.221) | **3.528** | 4/17 vs 1/5 |
| `2.mp4` | FHD 30fps | 17.328 (17.032 / 18.499 / 31.483) | 9.362 | **15.019** (15.882 / 16.533 / 16.665) | 4.485 | 1/10 vs 1/2 |
| `4.mp4` | FHD 30fps | 14.097 (13.441 / 17.820 / 19.310) | 3.746 | **7.870** (7.275 / 9.632 / 22.422) | 1.493 | 1/8 vs 0/5 |
| `8.mp4` | FHD 30fps | 17.735 (18.456 / 21.163 / 21.612) | 11.478 | **13.205** (11.992 / 28.797 / 29.212) | 3.064 | 1/14 vs 1/7 |
| `9.mp4` | FHD 30fps | 11.924 (5.922 / 21.936 / 22.124) | 7.287 | **9.268** (7.848 / 24.332 / 24.823) | 2.003 | 7/29 vs 1/10 |

### Interpretation

1. **It is a 4K 60fps phase-alignment regression, NOT a general 4K regression:** `5.mp4` (4K 30fps) is actually **lower** latency on Native (`11.010 ms`, median `7.283 ms`) than Legacy (`11.639 ms`). All 4 regressed clips (`1.mp4`, `3.mp4`, `6.mp4`, `7.mp4`) are **4K 60fps** — and Native still had **far fewer drops and stutters** than Legacy on those same clips (e.g. `7.mp4`: 7 drops / 10 stutters vs Legacy 58 drops / 67 stutters).
2. **Proof of vblank phase-locking in raw time-series (`native_20261224_012733.csv`, `run,1..11`):**
   - `run,1..6`: `present_latency_ms` holds at **`27.3 ms`** (~1.64 refresh periods).
   - `run,7`: 2 frames drop/stutter (phase slips by 1 refresh).
   - `run,8..11`: `present_latency_ms` immediately drops to **`11.1 ms`** (~0.67 refresh periods) — lower than Legacy (`13.0 ms`)!
   - Cause: Legacy `mpv` synchronizes frame submission to Wayland `wl_surface.frame` callbacks, whereas Native `gwe-daemon` paces `appsink sync=TRUE` on an unsynchronized monotonic clock (60.00 Hz vs 60.25 Hz display). When phase drifts past Mutter's paint deadline (and 4K60 `paint_latency_ms` is 6–11 ms), frames wait one extra 16.6 ms vblank.
3. **What `present_latency_ms` actually measures:** `(kernel drm_vblank_event_delivered) - (backend-specific Shell arrival)`. It does **not** include daemon decode, `vapostproc`, IPC, or `gwe_dmabuf_content_update_dmabuf` (Native `frame-received` fires *after* DMA-BUF import), nor `mpv` decode/render (Legacy `damaged` fires on Wayland commit).
4. **Next diagnostic step (without changing playback):** Log `arrived_s - paint_deadline` (or `after-paint` phase offset modulo 16.6 ms) and measure `gwe_dmabuf_content_update_dmabuf()` duration separately at 4K60 vs FHD30.

---

## F. Aggregation Audit (Audit Item E)

- **Verified correct:** `sample_dt_s` is tight (`0.9998–1.0003 s`), `warmup` (3s) is excluded from `ALL_RUN`, `compute_stats()` excludes `""` and `NaN`, engines are never summed, and `validate_benchmark.py` reproduces every `summary.csv` row from raw + frames CSV with 0 mismatches.
- **Defects fixed in Round 2:**
  - `drm_clients()` `systemd-logind` steal (`gpu_shell_*` fixed).
  - System-wide `gpu_{e}_pct` now emits `""` on new-client baseline ticks so system-wide and per-process denominators match.
  - `validate_benchmark.py` now automatically detects `gpu_shell_rcs_pct == 0` misattribution and `xe` VCS burst-clamping.

---

## G. Final Benchmark Assessment

| Metric | Classification | Notes |
|---|---|---|
| `pkg_w`, `uncore_w` | **`TRUSTED`** | Reproducible RAPL deltas with matching idle `baseline`. |
| `cpu_pct` | **`TRUSTED`** | System-wide `/proc/stat` delta; valid for idle-desktop comparison. |
| `gpu_rcs_pct`, `gpu_renderer_rcs_pct` | **`TRUSTED`** | Consistent across runs; no counter-stall artifacts observed. |
| `gpu_vecs_pct`, `gpu_renderer_vecs_pct` | **`TRUSTED`** | 100% of Native VECS attributed to `gwe-daemon` (`vapostproc`); denominator bug fixed for next run. |
| `presented_fps`, `frame_time_ms`, `stutter_count`, `switch_gap_ms` | **`TRUSTED`** | Common GNOME Shell stage + kernel `drm_vblank_event_delivered` on 100% of frames. |
| `renderer_pss_mb`, `shell_pss_mb` | **`TRUSTED_WITH_LIMITATIONS`** | Process-specific PSS is reliable; exclude system `ram_used_mb` when background apps (Zalo) run. |
| `gpu_mem_mb`, `gpu_renderer_mem_mb` | **`TRUSTED_WITH_LIMITATIONS`** | Shared DMA-BUFs imported by both daemon and Shell can be counted in both clients. |
| `present_latency_ms`, `paint_latency_ms`, `delivered_fps` | **`TRUSTED_WITH_LIMITATIONS`** | Valid for within-backend analysis and phase diagnosis; different arrival anchors across Legacy vs Native. |
| `gpu_vcs_pct`, `gpu_renderer_vcs_pct` | **`TRUSTED_WITH_LIMITATIONS`** | Reliable on steady runs, but Intel `xe` KMD exhibits occasional multi-second stall + `100%` burst dumps on newly opened VCS exec_queues. |
| `gpu_shell_rcs_pct`, `gpu_shell_mem_mb` | **`NEEDS_REMEASUREMENT`** | `0.0` in `012127`/`012733` due to `systemd-logind` steal; fixed in `gwe_bench.py` — collect 1 fresh pair to confirm. |
| `gpu_ccs_pct` | **`UNAVAILABLE`** | Not exposed by Intel Iris Xe `xe` `fdinfo` (correctly emitted as `""`). |

---

## H. Next Steps Before Native Backend Optimization

1. **Collect 1 fresh validated Legacy + Native pair** using the Round 2 fixed `gwe_bench.py` (with background apps like Zalo closed) and verify `gpu_shell_rcs_pct` (~9–15%) and `gpu_shell_mem_mb` are non-zero and `validate_benchmark.py` reports 0 errors.
2. **Verify `gpu_vecs_pct` == `gpu_renderer_vecs_pct`** with aligned sample counts (`n=277` for both) on the fresh Native run.
3. **Run 2–3 short repeatability checks** (120s each) on `1.mp4` (4K60) to quantify run-to-run variance of `pkg_w`, `gpu_rcs_pct`, and `gpu_vcs_pct` under `xe`.
4. **Only after step 1–3 pass**, begin targeted Native optimizations (e.g., removing `vapostproc` VECS conversion, caching `EGLImage`/`CoglTexture2D`, and compositor-synchronized frame pacing for 4K60).
