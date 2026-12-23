# Benchmark Revalidation — Round 3

**Repository:** `Truong1866/my-wallpaper-engine` (`dev`, after commit `20cc3cc`)  
**Environment:** CachyOS Linux, GNOME Shell 51.2, Wayland, Intel Iris Xe (i7-1355U), Intel `xe` KMD  
**Reference Datasets Audited (preserved untouched):**
- `benchmark/results/legacy_20261224_014607.csv`, `_frames.csv`, `_summary.csv`
- `benchmark/results/native_20261224_015234.csv`, `_frames.csv`, `_summary.csv`
- Prior report: [benchmark_final_audit_round2.md](file:///home/truong/Documents/projects/gnome-wallpaper-engine/benchmark/reports/benchmark_final_audit_round2.md)

---

## 1. Executive Summary

Round 3 confirmed that the Round 2 fixes **fully resolved GNOME Shell GPU attribution** (`gpu_shell_rcs_pct` now reads `12.30%` Legacy / `12.00%` Native; `gpu_shell_mem_mb` reads `810.24 MiB` / `743.46 MiB`) and **aligned system-wide vs. per-process denominators** (`n=291` Legacy, `n=277` Native across all active engine columns).

Four remaining issues were audited and resolved in Round 3:
1. **VCS values exceeding 100% (`130.15%`, `108.47%` in Legacy):** Root-caused to summing per-client `fdinfo` ratios across multiple concurrent DRM clients when a background client experienced an Intel `xe` delayed `drm-cycles-vcs` burst. Removed silent per-client clamping to `100.0%` so burst magnitudes are preserved transparently and flagged by `validate_benchmark.py`.
2. **`ALL_RUN` summary metadata:** Fixed `generate_summary_rows()` so multi-resolution runs label `ALL_RUN` as `MIXED` instead of inheriting the first row's `3840x2160`.
3. **Package power interpretation:** Separated absolute playback power, elevated baseline power (`8.74 W` Legacy vs `10.37 W` Native), and estimated incremental power (`+8.78 W` Legacy vs `+2.14 W` Native).
4. **Repository hygiene:** Confirmed tracked `benchmark/__pycache__/*.pyc` files were already removed in commit `20cc3cc` and updated `.gitignore` with `__pycache__/` and `*.py[cod]`.

---

## 2. VCS Counter Semantics & Root Cause (Audit A)

### Exact Semantics of `gpu_<eng>_pct` in `gwe_bench.py`

`gwe_bench.py` reads `/proc/<pid>/fdinfo/<fd>` per deduplicated `(drm-pdev, drm-client-id)` and computes:

```text
client_eng_pct = (Δdrm-cycles-<eng> / Δdrm-total-cycles-<eng>) / drm-engine-capacity-<eng> * 100
system_eng_pct = Σ client_eng_pct   (summed across all deduplicated DRM clients)
```

This is a **sum of per-DRM-client normalized busy-cycle ratios**, NOT a direct hardware PMU physical-engine occupancy counter.

### Root Cause of Legacy `130.15%` (`t=77`, Row 111) and `108.47%` (`t=134`, Row 168)

| Row | Clip | `gpu_vcs_pct` (System) | `gpu_shell_vcs_pct` | `gpu_renderer_vcs_pct` (`mpv`) | Unattributed Background Client(s) |
|---|---|---:|---:|---:|---:|
| `t=76` | `3.mp4` | 26.81% | 0.0% | 26.81% | 0.00% |
| **`t=77`** | `3.mp4` | **130.15%** | 0.0% | **30.15%** | **+100.00%** (clamped burst) |
| `t=78` | `3.mp4` | 26.74% | 0.0% | 26.74% | 0.00% |
| `t=133` | `5.mp4` | 8.61% | 0.0% | 8.61% | 0.00% |
| **`t=134`** | `5.mp4` | **108.47%** | 0.0% | **8.47%** | **+100.00%** (clamped burst) |
| `t=135` | `5.mp4` | 8.28% | 0.0% | 8.28% | 0.00% |

1. **Background VCS activity:** Both runs had active background VCS decoding during baseline (`2.25%` Legacy baseline, `0.72%` Native baseline).
2. **Delayed `xe` burst + multi-client sum:** On `t=77` and `t=134`, that background DRM client hit an Intel `xe` KMD delayed `drm-cycles-vcs` accumulation dump (previously clamped at `100.0%`). Summing `mpv` (`30.15%` / `8.47%`) + background client (`100.00%`) produced `130.15%` and `108.47%`.
3. **Native `56.94%` max (`t=1`, `1.mp4`):** `gpu_vcs_pct = 56.94%` matched `gpu_renderer_vcs_pct = 56.94%` (`gwe-daemon`), reflecting a short `xe` burst / initial decode catch-up without exceeding 100%.

### Correction Implemented
- Removed silent `min(..., 100.0)` clamping in [gwe_bench.py](file:///home/truong/Documents/projects/gnome-wallpaper-engine/benchmark/gwe_bench.py) so raw unclamped client ratios (`> 100%`) are preserved transparently and recorded in `Gpu.last_over_100`.
- Updated [validate_benchmark.py](file:///home/truong/Documents/projects/gnome-wallpaper-engine/benchmark/validate_benchmark.py) to flag any `gpu_*_pct > 100.0%` as an explicit warning.

---

## 3. GPU Attribution Validation (Audit C)

| Metric | Legacy (`014607`) Base / Run Mean (`n`) | Native (`015234`) Base / Run Mean (`n`) | Verification |
|---|---|---|---|
| `gpu_rcs_pct` (system) | 3.21% / 55.26% (`n=291`) | 4.63% / 14.56% (`n=277`) | `TRUSTED` |
| `gpu_shell_rcs_pct` | **0.92% / 12.30%** (`n=300`) | **1.73% / 12.00%** (`n=300`) | **`TRUSTED`** (fixed from 0.0%) |
| `gpu_renderer_rcs_pct` | N/A / **41.63%** (`n=291`) | N/A / **0.00%** (`n=277`) | **`TRUSTED`** (`12.30 + 41.63 = 53.93%` vs `55.26%` system; `~1.3%` background) |
| `gpu_vcs_pct` (system) | 2.25% / 16.30% (`n=291`) | 0.72% / **10.80%** (`n=277`) | `TRUSTED_WITH_LIMITATIONS` (`xe` bursts + background app) |
| `gpu_renderer_vcs_pct` | N/A / **15.19%** (`n=291`) | N/A / **10.80%** (`n=277`) | `TRUSTED_WITH_LIMITATIONS` (matches Native system VCS exactly) |
| `gpu_vecs_pct` (system) | 0.00% / 0.00% (`n=291`) | 0.00% / **20.74%** (`n=277`) | **`TRUSTED`** |
| `gpu_renderer_vecs_pct` | N/A / **0.00%** (`n=291`) | N/A / **20.74%** (`n=277`) | **`TRUSTED`** (100% of Native VECS attributed to `gwe-daemon`) |
| `gpu_shell_mem_mb` | 679.90 / **810.24 MiB** (`n=300`) | 700.61 / **743.46 MiB** (`n=300`) | `TRUSTED_WITH_LIMITATIONS` (shared DMA-BUFs) |
| `gpu_renderer_mem_mb` | N/A / **296.82 MiB** (`n=300`) | N/A / **190.35 MiB** (`n=300`) | `TRUSTED_WITH_LIMITATIONS` (shared DMA-BUFs) |
| `gpu_ccs_pct` | — | — | `UNAVAILABLE` (not exposed by `xe` `fdinfo`) |

- **Deduplication verified:** Each `(drm-pdev, drm-client-id)` is counted once system-wide; `systemd-logind` no longer steals `gnome-shell`'s KMS client; missing values (`""`) remain distinct from genuine `0.0%`.

---

## 4. `ALL_RUN` Metadata Correction (Audit B)

- **Bug found:** In `benchmark/gwe_frames.py::generate_summary_rows()`, `ALL_RUN` inherited `rs[0]["resolution"]` (`3840x2160`) even though `ALL_RUN` mixes `3840x2160` and `1920x1080` clips.
- **Fix implemented:** Collect all distinct non-empty resolutions across `rs`; emit `"MIXED"` when `len > 1`, the single resolution when `len == 1`, and `""` when `0`.
- **Validator updated:** `validate_benchmark.py` now checks `resolution` metadata when reproducing `_summary.csv`.
- **Other metadata checked:** `baseline` has `""` (correct — no video playing); per-video groups (`1.mp4..9.mp4`) each have a single exact resolution (correct).

---

## 5. Package Power Interpretation (Audit D)

| Metric | Legacy (`014607`) | Native (`015234`) | Classification |
|---|---:|---:|---|
| Baseline `pkg_w` (30s) | 8.74 W | 10.37 W | `TRUSTED_WITH_LIMITATIONS` (elevated background load vs ~2.5 W idle) |
| Playback `pkg_w` (300s `ALL_RUN`) | 17.52 W | 12.52 W | `TRUSTED_WITH_LIMITATIONS` |
| **Estimated incremental `pkg_w`** (`playback - baseline`) | **+8.78 W** | **+2.14 W** | `TRUSTED_WITH_LIMITATIONS` (estimate only — background state can vary) |
| Baseline → Playback `uncore_w` | 0.03 W → 4.11 W (**+4.08 W**) | 0.05 W → 0.64 W (**+0.59 W**) | `TRUSTED` |

> **Important caveat:** Incremental package power (`playback_power - baseline_power`) is an **estimate**, not a direct isolated measurement of wallpaper energy, because background applications were active (`baseline` was `8.74–10.37 W` instead of an idle `~2.5 W`).

---

## 6. Unit Test & Validator Results

- `python3 -m unittest discover -s benchmark -p 'test_*.py' -v` → **15/15 passed (`0.006s`)**
- `python3 benchmark/validate_benchmark.py benchmark/results/legacy_20261224_014607.csv` → exit `0` (`0` errors, `32` warnings: 2 `gpu_vcs_pct > 100%` rows + 30 legacy `ALL_RUN` `resolution='3840x2160' vs expected='MIXED'` warnings)
- `python3 benchmark/validate_benchmark.py benchmark/results/native_20261224_015234.csv` → exit `0` (`0` errors, `30` warnings: 30 legacy `ALL_RUN` `resolution='3840x2160' vs expected='MIXED'` warnings)

---

## 7. Remaining Measurement Limitations

1. **Intel `xe` KMD `drm-cycles-vcs` delayed bursts:** Kernel-side GuC accounting can stall and burst-dump cycles (`> 100%`), now preserved unclamped and warned by `validate_benchmark.py`.
2. **Background desktop noise in Round 3 data:** Elevated baselines (`8.74 W` / `10.37 W`) and a background VCS client (`2.25%` / `0.72%` baseline) added noise to system-wide `pkg_w`, `gpu_mem_mb`, and `gpu_vcs_pct`.
3. **Cross-backend `present_latency_ms` / `paint_latency_ms` anchors:** Legacy (`damaged` 1 ms merge) vs Native (`frame-received` post-DMA-BUF-import) remain backend-specific anchors; `frame_time_ms`, `presented_fps`, and `stutter_count` remain directly comparable via `drm_vblank`.
4. **Shared DMA-BUF resident memory:** `drm-resident-*` may count imported DMA-BUFs in both `gwe-daemon` and `gnome-shell`.

---

## 8. Is a Fresh Benchmark Pair Required? & Phase Closure Recommendation

- **Fresh clean-idle benchmark pair:** **Recommended (1 quick clean pair with background apps closed)** strictly to establish a clean `~2.5 W` idle baseline and regenerate `_summary.csv` with `ALL_RUN = MIXED` and unclamped VCS tracking before recording pre-optimization baseline numbers.
- **Can the benchmark validation phase be closed?** **Yes — the benchmark tooling, attribution, validation, and unit test suite are now reliable and verified.** After collecting one clean-idle Legacy + Native baseline pair (no browser/Zalo/video apps running), you are ready to begin Native backend performance optimization.
