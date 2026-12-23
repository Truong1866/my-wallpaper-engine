"""Frame event analysis (GNOME Shell probe + kernel DRM page-flip tracepoints) and summary statistics."""
import bisect
import math
import os
import re
from pathlib import Path

TRACE = Path("/sys/kernel/tracing")
if not TRACE.exists() and Path("/sys/kernel/debug/tracing").exists():
    TRACE = Path("/sys/kernel/debug/tracing")

FRAME_FIELDS = [
    "mode", "video", "t_in_clip", "arrival_source", "present_source",
    "arrived_s", "paint_s", "shown_s", "new_frames",
    "paint_latency_ms", "present_latency_ms", "frame_time_ms", "switch_gap_ms",
]

SUMMARY_FIELDS = [
    "mode", "group", "resolution", "metric",
    "samples", "mean", "median", "p95", "min", "max",
]

ARRIVAL_SOURCES = {
    "native": "frame_received",
    "legacy": "damaged_1ms_coalesced",
}


class FlipTrace:
    """Record drm_vblank_event_delivered tracepoints (actual DRM vblank/page-flip delivery)."""

    def __init__(self):
        self.dir = TRACE / "instances/gwe_bench"
        self.ok = False
        self._stopped = False
        try:
            if self.dir.exists():
                os.rmdir(self.dir)
            os.mkdir(self.dir)
            (self.dir / "trace_clock").write_text("mono")
            (self.dir / "buffer_size_kb").write_text("8192")
            (self.dir / "events/drm/drm_vblank_event_delivered/enable").write_text("1")
            self.ok = True
        except OSError as e:
            print(
                f"WARNING: unable to enable DRM tracefs ({e}); falling back to GNOME Shell "
                "after-paint timestamps (NOT actual display presentation timestamps)."
            )

    def stop(self):
        if self._stopped:
            return []
        self._stopped = True
        flips = {}
        if self.ok:
            try:
                (self.dir / "events/drm/drm_vblank_event_delivered/enable").write_text("0")
                for line in (self.dir / "trace").read_text().splitlines():
                    m = re.search(r"\s(\d+\.\d+): drm_vblank_event_delivered:.*?crtc=(\d+)", line)
                    if m:
                        flips.setdefault(m.group(2), []).append(float(m.group(1)))
            except OSError as e:
                print(f"WARNING: error reading tracefs ({e}); falling back to after-paint timestamps.")
        if self.dir.exists():
            try:
                os.rmdir(self.dir)
            except OSError:
                pass
        # Select the CRTC with the most vblank events (benchmark should run on a single active display).
        return sorted(max(flips.values(), key=len)) if flips else []


def parse_probe(text):
    """Parse A,<us> (arrival) and P,<paint_us>,<n_new>,<last_arrival_us> lines from gwe-bench-probe."""
    arrivals, paints = [], []
    for line in text.splitlines():
        if not line:
            continue
        p = line.split(",")
        try:
            if p[0] == "A" and len(p) >= 2:
                arrivals.append(int(p[1]) / 1e6)
            elif p[0] == "P" and len(p) >= 4:
                paints.append((int(p[1]) / 1e6, int(p[2]), int(p[3]) / 1e6))
        except ValueError:
            continue
    return arrivals, paints


def pct(vals, q):
    """Nearest-rank percentile on a non-empty sorted sequence."""
    if not vals:
        return None
    idx = int(q * (len(vals) - 1))
    idx = max(0, min(idx, len(vals) - 1))
    return vals[idx]


def median(vals):
    """Exact median on a non-empty sorted sequence."""
    if not vals:
        return None
    n = len(vals)
    mid = n // 2
    if n % 2 == 1:
        return vals[mid]
    return (vals[mid - 1] + vals[mid]) / 2.0


def parse_float(val):
    """Convert raw CSV value to finite float, or None if missing/invalid."""
    if val is None or val == "":
        return None
    try:
        f = float(val)
    except (TypeError, ValueError):
        return None
    if not math.isfinite(f):
        return None
    return f


def compute_stats(raw_values, digits=2):
    """Compute mean, median, p95, min, max over valid numeric values (missing values excluded)."""
    vals = sorted(v for v in (parse_float(x) for x in raw_values) if v is not None)
    if not vals:
        return None
    return {
        "samples": len(vals),
        "mean": round(sum(vals) / len(vals), digits),
        "median": round(median(vals), digits),
        "p95": round(pct(vals, 0.95), digits),
        "min": round(vals[0], digits),
        "max": round(vals[-1], digits),
    }


def analyze(rows, arrivals, paints, flips, mode="", run_start=None):
    """
    Correlate probe arrival/paint events with DRM vblank flips and populate per-second 'run' rows.

    Returns a list of per-presented-frame dicts (matching FRAME_FIELDS).
    If `flips` is empty, explicitly marks `present_source = "after_paint_fallback"`.
    """
    using_drm_flips = bool(flips)
    present_source = "drm_vblank" if using_drm_flips else "after_paint_fallback"
    arrival_source = ARRIVAL_SOURCES.get(mode, "unknown")

    if not using_drm_flips and paints:
        print(
            "WARNING: no DRM vblank tracepoints available; 'shown_s' and 'present_latency_ms' "
            "use GNOME Shell after-paint timestamps (fallback), NOT actual display presentation."
        )

    gaps = sorted(b - a for a, b in zip(flips, flips[1:]) if b > a)
    refresh = round(1.0 / pct(gaps, 0.05), 2) if gaps else ""

    frames = []
    invalid_latency_count = 0
    for paint, n, arrived in paints:
        if n <= 0 or paint < arrived:
            invalid_latency_count += 1
            continue
        shown = paint
        if using_drm_flips:
            i = bisect.bisect_right(flips, paint)
            if i == len(flips) or flips[i] - paint > 0.1:
                continue
            shown = flips[i]
        if shown < paint:
            invalid_latency_count += 1
            continue
        if frames and shown <= frames[-1]["_shown"]:
            # Duplicate presentation on the same vblank or non-monotonic flip timestamp.
            continue
        frames.append({
            "mode": mode,
            "arrival_source": arrival_source,
            "present_source": present_source,
            "shown_s": round(shown, 6),
            "paint_s": round(paint, 6),
            "arrived_s": round(arrived, 6),
            "_shown": shown,
            "_paint": paint,
            "_arrived": arrived,
            "new_frames": n,
        })

    if invalid_latency_count:
        print(f"WARNING: skipped {invalid_latency_count} frame event(s) with invalid/negative timestamps.")

    shown_times = [f["_shown"] for f in frames]
    prev_video, last, switching = None, None, None
    start = run_start
    for r in rows:
        if r.get("phase") != "run":
            continue
        end = parse_float(r.get("mono_s"))
        if end is None:
            continue
        begin = start if start is not None else end - 1.0
        start = end
        span = end - begin
        if span <= 0:
            continue

        a = bisect.bisect_right(arrivals, end) - bisect.bisect_right(arrivals, begin)
        lo = bisect.bisect_right(shown_times, begin)
        hi = bisect.bisect_right(shown_times, end)
        presented = hi - lo

        src = parse_float(r.get("fps")) or 0.0
        eff_refresh = refresh if isinstance(refresh, (int, float)) else 60.0
        expected = min(src, eff_refresh) * span if src else 0.0

        stutter = 0
        if r.get("video") != prev_video:
            if prev_video is not None and last is not None:
                switching = last
            prev_video, last = r.get("video"), None

        latencies, frame_times = [], []
        coalesced = 0
        for f in frames[lo:hi]:
            paint_lat = round((f["_paint"] - f["_arrived"]) * 1000.0, 3)
            present_lat = round((f["_shown"] - f["_arrived"]) * 1000.0, 3)
            coalesced += max(int(f["new_frames"]) - 1, 0)
            f.update(
                video=r.get("video", ""),
                t_in_clip=r.get("t_in_clip_s", ""),
                paint_latency_ms=paint_lat,
                present_latency_ms=present_lat,
                frame_time_ms="",
                switch_gap_ms="",
            )
            latencies.append(present_lat)
            if last is not None:
                ft = round((f["_shown"] - last) * 1000.0, 3)
                if ft > 0:
                    f["frame_time_ms"] = ft
                    frame_times.append(ft)
                    if src and (f["_shown"] - last) > 1.5 / min(src, eff_refresh):
                        stutter += 1
            elif switching is not None:
                gap_ms = round((f["_shown"] - switching) * 1000.0, 3)
                if gap_ms >= 0:
                    f["switch_gap_ms"] = gap_ms
                switching = None
            last = f["_shown"]

        r.update(
            delivered_fps=round(a / span, 2),
            presented_fps=round(presented / span, 2),
            coalesced_in_shell=coalesced,
            dropped_in_shell=max(a - presented, 0),
            dropped_vs_source=round(max(expected - presented, 0.0), 1) if src else "",
            stutter_count=stutter,
            present_latency_ms=round(sum(latencies) / len(latencies), 3) if latencies else "",
            frame_time_ms=round(sum(frame_times) / len(frame_times), 3) if frame_times else "",
            refresh_hz=refresh,
            present_source=present_source,
        )

    return [{k: f[k] for k in FRAME_FIELDS} for f in frames if "video" in f]


def generate_summary_rows(mode, rows, frames, row_metrics, frame_metrics, resolutions=None):
    """
    Reproduce summary rows directly from raw per-second rows and per-frame rows.

    Excludes warmup rows from ALL_RUN so startup transients do not contaminate summary statistics.
    """
    resolutions = resolutions or {}
    videos = []
    for r in rows:
        v = r.get("video", "")
        if r.get("phase") == "run" and v and v not in videos:
            videos.append(v)

    groups = [
        ("baseline", [r for r in rows if r.get("phase") == "baseline"], []),
        ("ALL_RUN", [r for r in rows if r.get("phase") == "run"], frames),
    ]
    for v in videos:
        groups.append((
            v,
            [r for r in rows if r.get("phase") == "run" and r.get("video") == v],
            [fr for fr in frames if fr.get("video") == v],
        ))

    out = []
    for group_name, rs, frs in groups:
        res = resolutions.get(group_name, "")
        if not res and rs:
            unique_res = sorted({r.get("resolution", "") for r in rs if r.get("resolution", "")})
            if len(unique_res) == 1:
                res = unique_res[0]
            elif len(unique_res) > 1:
                res = "MIXED"
            else:
                res = ""
        for col in row_metrics:
            st = compute_stats([r.get(col, "") for r in rs], digits=2)
            if st:
                out.append({
                    "mode": mode,
                    "group": group_name,
                    "resolution": res,
                    "metric": col,
                    **st,
                })
        for col in frame_metrics:
            st = compute_stats([fr.get(col, "") for fr in frs], digits=3)
            if st:
                out.append({
                    "mode": mode,
                    "group": group_name,
                    "resolution": res,
                    "metric": col,
                    **st,
                })
    return out
