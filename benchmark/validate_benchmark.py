#!/usr/bin/env python3
"""Validate benchmark CSV outputs and reproduce summary statistics from raw CSV + frames CSV."""
import argparse
import csv
import sys
from pathlib import Path

import gwe_bench
import gwe_frames


def load_csv(path):
    if not path.exists():
        return None, []
    with open(path, newline="") as f:
        reader = csv.DictReader(f)
        return list(reader.fieldnames or []), list(reader)


def validate_run(raw_path, frames_path=None, summary_path=None):
    errors = []
    warnings = []

    raw_fields, raw_rows = load_csv(raw_path)
    if raw_fields is None:
        return [f"Missing raw CSV: {raw_path}"], []
    if not raw_rows:
        return [f"Empty raw CSV: {raw_path}"], []

    # Core columns required in both historical and updated schemas.
    core_required = [
        "mode", "phase", "elapsed_s", "mono_s",
        "gpu_rcs_pct", "gpu_vcs_pct", "gpu_vecs_pct",
        "gpu_shell_rcs_pct", "gpu_renderer_rcs_pct", "gpu_renderer_vcs_pct",
        "gpu_mem_mb", "ram_used_mb", "cpu_pct", "pkg_w", "renderer_alive",
    ]
    missing_core = [c for c in core_required if c not in raw_fields]
    if missing_core:
        errors.append(f"Missing required raw columns: {missing_core}")

    # Extended columns introduced by benchmark correctness hardening.
    extended_cols = [
        "sample_dt_s", "gpu_shell_vcs_pct", "gpu_shell_vecs_pct",
        "gpu_renderer_vecs_pct", "gpu_shell_mem_mb", "gpu_renderer_mem_mb",
        "coalesced_in_shell", "present_source",
    ]
    missing_ext = [c for c in extended_cols if c not in raw_fields]
    if missing_ext:
        warnings.append(f"Legacy CSV schema (missing extended columns): {missing_ext}")

    # Monotonic timestamp and interval checks.
    prev_mono = None
    prev_phase = None
    run_rows = []
    baseline_rows = []
    for idx, row in enumerate(raw_rows, start=2):
        phase = row.get("phase", "")
        if phase == "run":
            run_rows.append(row)
        elif phase == "baseline":
            baseline_rows.append(row)

        mono = gwe_frames.parse_float(row.get("mono_s"))
        if mono is None:
            errors.append(f"Row {idx}: missing or invalid mono_s")
            continue
        if prev_mono is not None:
            dt = mono - prev_mono
            if dt <= 0:
                errors.append(f"Row {idx}: non-monotonic mono_s ({mono} <= {prev_mono})")
            elif phase == prev_phase and (dt < 0.5 or dt > 2.5):
                warnings.append(f"Row {idx}: unusual sample interval dt={dt:.3f}s in phase '{phase}'")
        prev_mono = mono
        prev_phase = phase

        # Check GPU percentage bounds (flag negative as error, >100% as warning).
        for col in ("gpu_rcs_pct", "gpu_vcs_pct", "gpu_vecs_pct",
                    "gpu_shell_rcs_pct", "gpu_renderer_rcs_pct", "gpu_renderer_vcs_pct",
                    "gpu_renderer_vecs_pct"):
            if col in row and row[col] != "":
                val = gwe_frames.parse_float(row[col])
                if val is None or val < 0:
                    errors.append(f"Row {idx}: invalid negative/non-numeric {col}={row[col]}")
                elif val > 100.0:
                    warnings.append(
                        f"Row {idx}: {col}={val}% > 100% "
                        "(multi-client sum or Intel xe delayed counter burst)"
                    )

    if not baseline_rows:
        warnings.append("No 'baseline' rows found (idle baseline missing).")
    if not run_rows:
        errors.append("Incomplete benchmark: 0 'run' rows found.")

    # Check VECS attribution, Shell RCS attribution, and xe VCS burst artifacts on run rows.
    if run_rows:
        sys_rcs = [gwe_frames.parse_float(r.get("gpu_rcs_pct")) for r in run_rows]
        shell_rcs = [gwe_frames.parse_float(r.get("gpu_shell_rcs_pct")) for r in run_rows]
        sys_rcs_valid = [v for v in sys_rcs if v is not None]
        shell_rcs_valid = [v for v in shell_rcs if v is not None]
        if sys_rcs_valid and shell_rcs_valid:
            if (sum(sys_rcs_valid) / len(sys_rcs_valid)) > 1.0 and max(shell_rcs_valid) == 0.0:
                warnings.append(
                    "gpu_shell_rcs_pct is 0.0 across all run rows while system-wide gpu_rcs_pct > 1.0% "
                    "(likely systemd-logind DRM client attribution steal)."
                )

        # Flag potential Intel xe drm-cycles-vcs burst dumps (100% spike adjacent to 0.0%).
        vcs_vals = [gwe_frames.parse_float(r.get("gpu_vcs_pct")) for r in run_rows]
        burst_count = 0
        for i, v in enumerate(vcs_vals):
            if v is not None and v >= 99.9:
                prev_zero = (i > 0 and vcs_vals[i - 1] == 0.0)
                next_zero = (i + 1 < len(vcs_vals) and vcs_vals[i + 1] == 0.0)
                if prev_zero or next_zero:
                    burst_count += 1
        if burst_count:
            warnings.append(
                f"Detected {burst_count} vcs >=99.9% spike(s) adjacent to 0.0% rows "
                "(likely Intel xe KMD delayed drm-cycles-vcs accumulation burst)."
            )

        sys_vecs = [gwe_frames.parse_float(r.get("gpu_vecs_pct")) for r in run_rows]
        sys_vecs_nz = [v for v in sys_vecs if v is not None and v > 0.5]
        if sys_vecs_nz:
            if "gpu_renderer_vecs_pct" not in raw_fields:
                warnings.append(
                    f"System-wide VECS is active ({len(sys_vecs_nz)}/{len(run_rows)} run rows > 0.5%), "
                    "but 'gpu_renderer_vecs_pct' column is missing — VECS cannot be attributed to renderer!"
                )
            else:
                rend_vecs = [gwe_frames.parse_float(r.get("gpu_renderer_vecs_pct")) for r in run_rows]
                rend_vecs_valid = [v for v in rend_vecs if v is not None]
                if not rend_vecs_valid:
                    warnings.append(
                        "System-wide VECS is active, but per-process 'gpu_renderer_vecs_pct' has 0 valid samples."
                    )

    # Validate frames CSV if provided.
    frame_rows = []
    if frames_path and frames_path.exists():
        f_fields, frame_rows = load_csv(frames_path)
        if not frame_rows:
            warnings.append(f"Frames CSV is empty: {frames_path}")
        prev_shown = None
        for idx, fr in enumerate(frame_rows, start=2):
            arr = gwe_frames.parse_float(fr.get("arrived_s"))
            paint = gwe_frames.parse_float(fr.get("paint_s"))
            shown = gwe_frames.parse_float(fr.get("shown_s"))
            if arr is None or paint is None or shown is None:
                errors.append(f"Frames row {idx}: missing timestamp(s)")
                continue
            if paint < arr or shown < paint:
                errors.append(f"Frames row {idx}: inverted timestamps arrived={arr} paint={paint} shown={shown}")
            if prev_shown is not None and shown < prev_shown:
                errors.append(f"Frames row {idx}: non-monotonic shown_s ({shown} < {prev_shown})")
            prev_shown = shown
            for lcol in ("paint_latency_ms", "present_latency_ms"):
                lv = gwe_frames.parse_float(fr.get(lcol))
                if lv is not None and lv < 0:
                    errors.append(f"Frames row {idx}: negative {lcol}={lv}")

    # Verify summary reproducibility if summary CSV exists and uses new schema.
    if summary_path and summary_path.exists():
        s_fields, s_rows = load_csv(summary_path)
        if not s_rows:
            errors.append(f"Summary CSV is empty: {summary_path}")
        elif "mean" in s_fields and "median" in s_fields and "min" in s_fields:
            mode = raw_rows[0].get("mode", "")
            row_metrics = [c for c in gwe_bench.ROW_SUMMARY_METRICS if c in raw_fields]
            reproduced = gwe_frames.generate_summary_rows(
                mode, raw_rows, frame_rows, row_metrics, gwe_bench.FRAME_SUMMARY_METRICS
            )
            repro_map = {(r["group"], r["metric"]): r for r in reproduced}
            for sr in s_rows:
                key = (sr["group"], sr["metric"])
                if key not in repro_map:
                    errors.append(f"Summary entry {key} cannot be reproduced from raw/frames CSV")
                    continue
                exp = repro_map[key]
                if sr.get("resolution", "") != exp.get("resolution", ""):
                    warnings.append(
                        f"Summary metadata mismatch for {key}.resolution: "
                        f"file='{sr.get('resolution', '')}' vs expected='{exp.get('resolution', '')}'"
                    )
                for stat_col in ("samples", "mean", "median", "p95", "min", "max"):
                    if str(sr[stat_col]) != str(exp[stat_col]):
                        errors.append(
                            f"Summary mismatch for {key}.{stat_col}: file={sr[stat_col]} vs reproduced={exp[stat_col]}"
                        )
        else:
            warnings.append("Summary CSV uses legacy schema (missing median/min); skipping exact v2 diff.")

    return errors, warnings


def main():
    ap = argparse.ArgumentParser(description="Validate GWE benchmark CSV files and summary reproducibility.")
    ap.add_argument("raw_csv", type=Path, help="Path to raw <mode>_<stamp>.csv")
    ap.add_argument("--frames", type=Path, default=None, help="Optional path to _frames.csv")
    ap.add_argument("--summary", type=Path, default=None, help="Optional path to _summary.csv")
    args = ap.parse_args()

    stem = args.raw_csv.stem
    frames_path = args.frames or args.raw_csv.with_name(f"{stem}_frames.csv")
    summary_path = args.summary or args.raw_csv.with_name(f"{stem}_summary.csv")

    errors, warnings = validate_run(args.raw_csv, frames_path, summary_path)
    print(f"Validation report for {args.raw_csv.name}:")
    for w in warnings:
        print(f"  [WARN]  {w}")
    for e in errors:
        print(f"  [ERROR] {e}")
    if not errors:
        print(f"  [OK]    0 errors, {len(warnings)} warning(s)")
        return 0
    print(f"  [FAIL]  {len(errors)} error(s), {len(warnings)} warning(s)")
    return 1


if __name__ == "__main__":
    sys.exit(main())
