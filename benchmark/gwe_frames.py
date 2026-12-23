"""Phân tích sự kiện khung hình (probe + page-flip của kernel)."""
import bisect, os, re
from pathlib import Path

TRACE = Path("/sys/kernel/tracing")
if not TRACE.exists() and Path("/sys/kernel/debug/tracing").exists():
    TRACE = Path("/sys/kernel/debug/tracing")

FRAME_FIELDS = [
    "mode", "video", "t_in_clip", "arrived_s", "paint_s", "shown_s",
    "new_frames", "paint_latency_ms", "present_latency_ms", "frame_time_ms", "switch_gap_ms",
]


class FlipTrace:
    """Ghi tracepoint drm_vblank_event_delivered (thời điểm page-flip thực tế)."""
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
            print(f"CẢNH BÁO: không bật được tracefs ({e}); chỉ có thời điểm vẽ, không có page-flip.")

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
                print(f"CẢNH BÁO: lỗi đọc tracefs ({e}).")
        if self.dir.exists():
            try:
                os.rmdir(self.dir)
            except OSError:
                pass
        # màn hình có nhiều flip nhất (benchmark nên dùng 1 màn hình)
        return sorted(max(flips.values(), key=len)) if flips else []


def parse_probe(text):
    arrivals, paints = [], []
    for line in text.splitlines():
        p = line.split(",")
        if p[0] == "A" and len(p) >= 2:
            arrivals.append(int(p[1]) / 1e6)
        elif p[0] == "P" and len(p) >= 4:
            paints.append((int(p[1]) / 1e6, int(p[2]), int(p[3]) / 1e6))
    return arrivals, paints


def pct(vals, q):
    return vals[int(q * (len(vals) - 1))]


def analyze(rows, arrivals, paints, flips, mode="", run_start=None):
    """Thêm cột FPS/dropped/presentation vào từng dòng của pha 'run' và trả về danh sách khung đã hiển thị."""
    gaps = sorted(b - a for a, b in zip(flips, flips[1:]) if b > a)
    refresh = round(1 / pct(gaps, 0.05), 2) if gaps else 60.0
    frames = []
    for paint, n, arrived in paints:
        shown = paint
        if flips:
            i = bisect.bisect_right(flips, paint)
            if i == len(flips) or flips[i] - paint > 0.1:
                continue
            shown = flips[i]
        if frames and shown == frames[-1]["_shown"]:
            continue
        frames.append({
            "mode": mode,
            "shown_s": round(shown, 6),
            "paint_s": round(paint, 6),
            "arrived_s": round(arrived, 6),
            "_shown": shown,
            "_paint": paint,
            "_arrived": arrived,
            "new_frames": n,
        })

    shown_times = [f["_shown"] for f in frames]
    prev_video, last, switching = None, None, None
    start = run_start
    for r in rows:
        if r["phase"] != "run":
            continue
        end = float(r["mono_s"])
        begin = start if start is not None else end - 1.0
        start = end
        span = end - begin
        if span <= 0:
            continue
        a = bisect.bisect_right(arrivals, end) - bisect.bisect_right(arrivals, begin)
        lo, hi = bisect.bisect_right(shown_times, begin), bisect.bisect_right(shown_times, end)
        src = float(r["fps"] or 0)
        expected = min(src, refresh) * span if src else 0.0
        stutter = 0
        if r["video"] != prev_video:
            if prev_video is not None and last is not None:
                switching = last
            prev_video, last = r["video"], None
        latencies, frame_times = [], []
        for f in frames[lo:hi]:
            paint_lat = round((f["_paint"] - f["_arrived"]) * 1000, 3)
            present_lat = round((f["_shown"] - f["_arrived"]) * 1000, 3)
            f.update(
                video=r["video"],
                t_in_clip=r["t_in_clip_s"],
                paint_latency_ms=paint_lat,
                present_latency_ms=present_lat,
                frame_time_ms="",
                switch_gap_ms="",
            )
            latencies.append(present_lat)
            if last is not None:
                ft = round((f["_shown"] - last) * 1000, 3)
                f["frame_time_ms"] = ft
                frame_times.append(ft)
                if src and f["_shown"] - last > 1.5 / min(src, refresh):
                    stutter += 1
            elif switching is not None:
                f["switch_gap_ms"] = round((f["_shown"] - switching) * 1000, 3)
                switching = None
            last = f["_shown"]
        r.update(
            delivered_fps=round(a / span, 2),
            presented_fps=round((hi - lo) / span, 2),
            dropped_in_shell=max(a - (hi - lo), 0),
            dropped_vs_source=round(max(expected - (hi - lo), 0.0), 1),
            stutter_count=stutter,
            present_latency_ms=round(sum(latencies) / len(latencies), 3) if latencies else "",
            frame_time_ms=round(sum(frame_times) / len(frame_times), 3) if frame_times else "",
            refresh_hz=refresh,
        )
    return [{k: f[k] for k in FRAME_FIELDS} for f in frames if "video" in f]
