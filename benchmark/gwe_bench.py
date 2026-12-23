#!/usr/bin/env python3
"""Shared benchmark harness for Legacy (MPV) and Native (GStreamer/DMA-BUF) extensions."""
import argparse
import csv
import glob
import json
import os
import pwd
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

import gwe_frames

UUIDS = {"native": "native-wallpaper", "legacy": "gnome-wallpaper-engine@gjs.com"}
PROBE_UUID = "gwe-bench-probe@local"
SCHEMA = "org.gnome.shell.extensions.gnome-wallpaper-engine"
ENGINES = ["rcs", "ccs", "vcs", "vecs", "bcs"]  # render, compute, video, video-enhance, copy
I915 = {"render": "rcs", "compute": "ccs", "video": "vcs", "video-enhance": "vecs", "copy": "bcs"}

RAW_FIELDS = [
    "mode", "phase", "elapsed_s", "mono_s", "sample_dt_s",
    "video", "resolution", "codec", "fps", "t_in_clip_s",
    *[f"gpu_{e}_pct" for e in ENGINES],
    "gpu_shell_rcs_pct", "gpu_shell_vcs_pct", "gpu_shell_vecs_pct",
    "gpu_renderer_rcs_pct", "gpu_renderer_vcs_pct", "gpu_renderer_vecs_pct",
    "gpu_freq_mhz", "gpu_mem_mb", "gpu_shell_mem_mb", "gpu_renderer_mem_mb",
    "ram_used_mb", "shell_pss_mb", "renderer_pss_mb",
    "cpu_pct", "pkg_w", "uncore_w", "renderer_alive",
    "delivered_fps", "presented_fps", "coalesced_in_shell",
    "dropped_in_shell", "dropped_vs_source", "stutter_count",
    "present_latency_ms", "frame_time_ms", "refresh_hz", "present_source",
]

ROW_SUMMARY_METRICS = [
    *[f"gpu_{e}_pct" for e in ENGINES],
    "gpu_shell_rcs_pct", "gpu_shell_vcs_pct", "gpu_shell_vecs_pct",
    "gpu_renderer_rcs_pct", "gpu_renderer_vcs_pct", "gpu_renderer_vecs_pct",
    "gpu_freq_mhz", "gpu_mem_mb", "gpu_shell_mem_mb", "gpu_renderer_mem_mb",
    "ram_used_mb", "shell_pss_mb", "renderer_pss_mb",
    "cpu_pct", "pkg_w", "uncore_w",
    "delivered_fps", "presented_fps", "coalesced_in_shell",
    "dropped_in_shell", "dropped_vs_source", "stutter_count",
]

FRAME_SUMMARY_METRICS = [
    "paint_latency_ms", "present_latency_ms", "frame_time_ms", "switch_gap_ms",
]


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def pids():
    return [p for p in os.listdir("/proc") if p.isdigit()]


def find_procs(target_uid):
    found = {"shell": [], "mpv": [], "daemon": []}
    for p in pids():
        comm = read(f"/proc/{p}/comm").strip()
        if comm == "gnome-shell":
            try:
                if os.stat(f"/proc/{p}").st_uid in (target_uid, 0):
                    found["shell"].append(p)
            except OSError:
                continue
        elif comm == "gwe-daemon":
            found["daemon"].append(p)
        elif comm == "mpv" and "gwe-wallpaper-" in read(f"/proc/{p}/cmdline"):
            found["mpv"].append(p)
    return found


def pss_mb(plist):
    if not plist:
        return ""
    total = 0
    found_any = False
    for p in plist:
        m = re.search(r"^Pss:\s+(\d+)", read(f"/proc/{p}/smaps_rollup"), re.M)
        if m:
            total += int(m.group(1))
            found_any = True
    return round(total / 1024.0, 1) if found_any else ""


def parse_fdinfo_text(text):
    info = {}
    for line in text.splitlines():
        if ":" in line:
            k, v = line.split(":", 1)
            info[k.strip()] = v.strip()
    return info


LOW_PRIORITY_DRM_COMMS = {"systemd-logind", "logind", "systemd"}
PREFERRED_DRM_COMMS = {"gnome-shell", "gwe-daemon", "mpv"}


def client_owner_priority(pid, comm):
    """Lower tuple wins ownership when multiple PIDs share the same (drm-pdev, drm-client-id)."""
    if comm in PREFERRED_DRM_COMMS:
        tier = 0
    elif comm in LOW_PRIORITY_DRM_COMMS:
        tier = 2
    else:
        tier = 1
    return (tier, int(pid))


def deduplicate_drm_clients(entries):
    """
    Deduplicate raw (pid, comm, info) DRM fdinfo entries by (drm-pdev, drm-client-id).

    Prevents systemd-logind (which opens /dev/dri/card0 via TakeDevice at a lower PID)
    from stealing GNOME Shell's KMS DRM client attribution, while still counting each
    DRM client exactly once system-wide.
    """
    best = {}
    for pid, comm, info in entries:
        if "drm-client-id" not in info:
            continue
        key = (info.get("drm-pdev", ""), info["drm-client-id"])
        prio = client_owner_priority(pid, comm)
        if key not in best or prio < best[key][0]:
            best[key] = (prio, pid, info)
    return {k: (pid, info) for k, (_, pid, info) in best.items()}


def drm_clients():
    """Read DRM fdinfo across all processes, deduplicating by (drm-pdev, drm-client-id)."""
    entries = []
    for p in sorted(pids(), key=int):
        comm = read(f"/proc/{p}/comm").strip()
        try:
            fds = os.listdir(f"/proc/{p}/fd")
        except OSError:
            continue
        for fd in fds:
            try:
                if not os.readlink(f"/proc/{p}/fd/{fd}").startswith("/dev/dri/"):
                    continue
            except OSError:
                continue
            info = parse_fdinfo_text(read(f"/proc/{p}/fdinfo/{fd}"))
            if "drm-client-id" in info:
                entries.append((p, comm, info))
    return deduplicate_drm_clients(entries)


class Gpu:
    """
    DRM fdinfo GPU utilization and resident memory sampler.

    Key correctness guarantees:
    - Never fabricates old=0 for newly-observed (client, engine) pairs; the first sample
      only establishes a baseline, preventing artificial 100% spikes on PID/client creation.
    - Distinguishes missing/unexposed engines (None -> '') from genuine 0.0% utilization.
    - Reports per-engine utilization separately (never sums RCS + VCS + VECS).
    - Tracks system-wide and per-PID drm-resident-* memory separately.
    """

    def __init__(self, clients_fn=None, clock_ns_fn=None):
        self._clients_fn = clients_fn or drm_clients
        self._clock_ns_fn = clock_ns_fn or time.monotonic_ns
        self.prev = {}
        self.t = None

    def sample(self):
        now = self._clock_ns_fn()
        clients = self._clients_fn()
        dt = (now - self.t) if self.t is not None else 0

        busy = {}
        incomplete_engines = set()
        per_pid = {}
        mem_total = 0
        mem_seen = False
        per_pid_mem = {}
        cur = {}
        self.last_over_100 = []

        for key, (pid, info) in clients.items():
            for k, v in info.items():
                if k.startswith("drm-resident-"):
                    parts = v.split()
                    if parts and parts[0].isdigit():
                        unit = parts[1] if len(parts) > 1 else ""
                        bytes_val = int(parts[0]) * {"KiB": 1024, "MiB": 1024 ** 2, "GiB": 1024 ** 3}.get(unit, 1)
                        mem_total += bytes_val
                        mem_seen = True
                        per_pid_mem[pid] = per_pid_mem.get(pid, 0) + bytes_val
                    continue

                if k.startswith("drm-cycles-"):  # Intel xe driver
                    eng, kind = k[11:], "cycles"
                elif k.startswith("drm-engine-") and not k.startswith("drm-engine-capacity-"):
                    eng, kind = k[11:], "ns"     # Intel i915 / amdgpu
                else:
                    continue

                parts = v.split()
                if not parts:
                    continue
                try:
                    value = int(parts[0])
                except ValueError:
                    continue

                total_str = info.get(f"drm-total-cycles-{eng}", "0").split()
                try:
                    total = int(total_str[0]) if total_str else 0
                except ValueError:
                    total = 0

                cap_str = info.get(f"drm-engine-capacity-{eng}", "1").split()
                try:
                    cap = max(int(cap_str[0]), 1) if cap_str else 1
                except ValueError:
                    cap = 1

                name = I915.get(eng, "rcs" if eng == "gfx" else eng)
                cur[(key, eng)] = (value, total)

                if dt <= 0 or (key, eng) not in self.prev:
                    # First observation for this (client, engine): establish baseline only.
                    # Mark system-wide engine incomplete on transition ticks so idle clients
                    # do not bias system-wide means downward with 0.0%.
                    if dt > 0 and name in ENGINES:
                        incomplete_engines.add(name)
                    continue

                old_val, old_total = self.prev[(key, eng)]
                delta_val = value - old_val
                if delta_val < 0:
                    if name in ENGINES:
                        incomplete_engines.add(name)
                    continue

                span = dt if kind == "ns" else (total - old_total)
                if span <= 0:
                    continue

                # Preserve unclamped ratio: do not silently clamp >100% (e.g. xe delayed burst dumps).
                raw_pct = (delta_val / span) / cap * 100.0
                if raw_pct < 0.0:
                    continue
                if raw_pct > 100.0:
                    self.last_over_100.append((pid, name, round(raw_pct, 2)))
                if name in ENGINES:
                    busy[name] = busy.get(name, 0.0) + raw_pct
                    per_pid.setdefault(pid, {})
                    per_pid[pid][name] = per_pid[pid].get(name, 0.0) + raw_pct

        self.prev = cur
        self.t = now

        # Normalize system-wide engine values: missing/incomplete -> "", observed -> rounded float.
        busy_out = {
            e: ("" if (e not in busy or e in incomplete_engines) else round(busy[e], 2))
            for e in ENGINES
        }
        mem_out = round(mem_total / (1024.0 ** 2), 1) if mem_seen else ""
        per_pid_mem_mb = {p: round(b / (1024.0 ** 2), 1) for p, b in per_pid_mem.items()}
        return busy_out, per_pid, mem_out, per_pid_mem_mb


def aggregate_proc_engine(per_pid, proc_pids, engine):
    """
    Aggregate per-process engine utilization across `proc_pids`.

    Returns "" if no target process is running OR none of them exposed a valid sample
    for `engine` (distinguishing missing/unsupported from genuine 0.0%).
    """
    if not proc_pids:
        return ""
    vals = [per_pid[p][engine] for p in proc_pids if p in per_pid and engine in per_pid[p]]
    if not vals:
        return ""
    return round(sum(vals), 2)


def aggregate_proc_mem(per_pid_mem_mb, proc_pids):
    """Aggregate per-process DRM resident memory (MiB); returns '' when unavailable."""
    if not proc_pids:
        return ""
    vals = [per_pid_mem_mb[p] for p in proc_pids if p in per_pid_mem_mb]
    if not vals:
        return ""
    return round(sum(vals), 1)


def gpu_freq():
    paths = (
        glob.glob("/sys/class/drm/card*/device/tile*/gt0/freq0/act_freq")
        or glob.glob("/sys/class/drm/card*/gt_act_freq_mhz")
    )
    if not paths:
        return ""
    raw = read(paths[0]).strip()
    if not raw:
        return ""
    try:
        return int(raw)
    except ValueError:
        return ""


class Power:
    """Intel RAPL energy-counter sampler: package (whole SoC) and uncore (iGPU proxy, if present)."""

    def __init__(self, zones=None, read_fn=None, clock_fn=None):
        self._read_fn = read_fn or read
        self._clock_fn = clock_fn or time.monotonic
        self.prev = {}
        if zones is not None:
            self.zones = dict(zones)
        else:
            self.zones = {}
            for d in glob.glob("/sys/class/powercap/intel-rapl:*"):
                name = self._read_fn(f"{d}/name").strip()
                if name.startswith("package") or name == "uncore":
                    self.zones["pkg_w" if name.startswith("package") else "uncore_w"] = d

    def sample(self):
        out = {"pkg_w": "", "uncore_w": ""}
        for col, d in self.zones.items():
            raw_e = self._read_fn(f"{d}/energy_uj").strip()
            if not raw_e:
                continue
            try:
                e = int(raw_e)
            except ValueError:
                continue
            t = self._clock_fn()
            if col in self.prev:
                pe, pt = self.prev[col]
                dt = t - pt
                if dt > 0:
                    de = e - pe
                    if de < 0:
                        raw_max = self._read_fn(f"{d}/max_energy_range_uj").strip()
                        try:
                            max_e = int(raw_max) if raw_max else 0
                        except ValueError:
                            max_e = 0
                        de += max_e
                    if de >= 0:
                        out[col] = round(de / 1e6 / dt, 2)
            self.prev[col] = (e, t)
        return out


def cpu_times():
    first_line = read("/proc/stat").split("\n")[0]
    parts = first_line.split()[1:9]
    if len(parts) < 5:
        return 0, 0
    v = [int(x) for x in parts]
    return sum(v), v[3] + v[4]


def mem_used_mb():
    m = dict(re.findall(r"^(\w+):\s+(\d+)", read("/proc/meminfo"), re.M))
    if "MemTotal" not in m or "MemAvailable" not in m:
        return ""
    return round((int(m["MemTotal"]) - int(m["MemAvailable"])) / 1024.0, 1)


def main():
    if os.geteuid() != 0 or not os.environ.get("SUDO_UID"):
        sys.exit("Please run with: sudo ./bench_native.sh (or sudo ./bench_legacy.sh)")

    uid = int(os.environ["SUDO_UID"])
    user = pwd.getpwuid(uid)
    env = {
        "HOME": user.pw_dir,
        "USER": user.pw_name,
        "PATH": "/usr/local/bin:/usr/bin:/bin",
        "XDG_RUNTIME_DIR": f"/run/user/{uid}",
        "DBUS_SESSION_BUS_ADDRESS": f"unix:path=/run/user/{uid}/bus",
    }

    def as_user(*cmd, check=True):
        r = subprocess.run(
            cmd,
            user=uid,
            group=user.pw_gid,
            extra_groups=os.getgrouplist(user.pw_name, user.pw_gid),
            env=env,
            capture_output=True,
            text=True,
        )
        if check and r.returncode:
            sys.exit(f"Command failed ({' '.join(cmd)}):\n{r.stderr.strip()}")
        return r.stdout.strip()

    def probe(path):
        out = as_user(
            "ffprobe", "-v", "error", "-select_streams", "v:0",
            "-show_entries", "stream=codec_name,width,height,avg_frame_rate",
            "-of", "json", str(path),
        )
        s = json.loads(out)["streams"][0]
        a, b = s["avg_frame_rate"].split("/")
        return {
            "resolution": f"{s['width']}x{s['height']}",
            "codec": s["codec_name"],
            "fps": round(int(a) / int(b), 2) if int(b) else 0,
        }

    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=UUIDS)
    ap.add_argument("--duration", type=int, default=300)
    ap.add_argument("--switch", type=int, default=30)
    ap.add_argument("--baseline", type=int, default=30)
    ap.add_argument("--warmup", type=int, default=3,
                    help="warm-up seconds after renderer starts before recording 'run' phase")
    ap.add_argument("--native-timer", action="store_true",
                    help="use native extension AutoSwitch instead of script-driven switching")
    args = ap.parse_args()
    if args.native_timer and args.mode != "native":
        sys.exit("--native-timer is only supported for native mode")

    uuid = UUIDS[args.mode]
    here = Path(__file__).resolve().parent
    data = Path(user.pw_dir, ".local/share")
    ext_root = data / "gnome-shell/extensions"
    ext = ext_root / uuid
    probe_ext = ext_root / PROBE_UUID
    bg = data / "gnome-wallpaper-engine/backgrounds"
    if not (ext / "schemas/gschemas.compiled").exists():
        sys.exit(f"Missing {ext}/schemas/gschemas.compiled (install UUID and run glib-compile-schemas)")
    if args.mode == "native":
        if not any((ext / "build" / b / "gwe-daemon").exists() for b in ("release", "debug")):
            sys.exit(f"Native binary not built under {ext}/build/release (extension would fall back to mpv).")
        if not (ext / "build/release/gwe-daemon").exists():
            print("WARNING: using debug native build; build release preset before final performance runs.")

    probe_ext.mkdir(parents=True, exist_ok=True)
    os.chown(probe_ext, uid, user.pw_gid)
    for fname in ("extension.js", "metadata.json"):
        src_file, dst_file = here / fname, probe_ext / fname
        if not src_file.exists():
            sys.exit(f"Missing probe file {src_file}")
        if not dst_file.exists() or src_file.read_bytes() != dst_file.read_bytes():
            shutil.copy2(src_file, dst_file)
            os.chown(dst_file, uid, user.pw_gid)

    installed = as_user("gnome-extensions", "list").split()
    if uuid not in installed:
        sys.exit(f"GNOME Shell has not discovered {uuid}. Log out and back in once.")
    if PROBE_UUID not in installed:
        sys.exit(f"Installed probe into {probe_ext}. Log out and back in once so GNOME discovers {PROBE_UUID}.")

    videos = sorted((p for p in bg.glob("*.mp4") if p.stem.isdigit()), key=lambda p: int(p.stem))
    if not videos:
        sys.exit(f"No 1.mp4, 2.mp4... files found in {bg}")
    meta = {p.name: probe(p) for p in videos}
    for n, m in meta.items():
        print(f"  {n}: {m['resolution']} {m['codec']} {m['fps']}fps")

    def gs(*a):
        return as_user("gsettings", "--schemadir", str(ext / "schemas"), *a)

    def disable_all():
        for u in (*UUIDS.values(), PROBE_UUID):
            as_user("gnome-extensions", "disable", u, check=False)

    keys = ["current-wallpaper", "autostart", "pause-on-fullscreen", "pause-on-battery"]
    if args.mode == "native":
        keys += ["auto-switch-enabled", "switch-interval-seconds", "shuffle-playlist"]

    disable_all()
    time.sleep(3)
    left = find_procs(uid)
    if left["mpv"] or left["daemon"]:
        sys.exit("Stale mpv/gwe-daemon processes still running; stop them before benchmarking.")

    saved = {k: gs("get", SCHEMA, k) for k in keys}
    out = here / "results"
    out.mkdir(exist_ok=True)
    os.chown(out, uid, user.pw_gid)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    raw = out / f"{args.mode}_{stamp}.csv"
    frames_csv = out / f"{args.mode}_{stamp}_frames.csv"
    summary = out / f"{args.mode}_{stamp}_summary.csv"
    probe_csv = Path(env["XDG_RUNTIME_DIR"]) / "gwe-bench-probe.csv"

    gpu, power, rows = Gpu(), Power(), []

    def record(writer, f, phase, seconds, on_tick=None):
        gpu.sample()
        power.sample()
        prev_cpu = cpu_times()
        start = time.monotonic()
        prev_mono = start
        for i in range(1, seconds + 1):
            time.sleep(max(0.0, start + i - time.monotonic()))
            mono_now = time.monotonic()
            sample_dt = round(mono_now - prev_mono, 6)
            prev_mono = mono_now

            busy, per_pid, gmem, per_pid_mem = gpu.sample()
            procs = find_procs(uid)
            cpu = cpu_times()
            rend = procs["mpv"] + procs["daemon"]
            dtot = cpu[0] - prev_cpu[0]
            video, t_clip = on_tick(i) if on_tick else ("", "")
            m = meta.get(video, {})

            row = {
                "mode": args.mode,
                "phase": phase,
                "elapsed_s": i,
                "mono_s": round(mono_now, 6),
                "sample_dt_s": sample_dt,
                "video": video,
                "resolution": m.get("resolution", ""),
                "codec": m.get("codec", ""),
                "fps": m.get("fps", ""),
                "t_in_clip_s": t_clip,
                **{f"gpu_{e}_pct": busy[e] for e in ENGINES},
                "gpu_shell_rcs_pct": aggregate_proc_engine(per_pid, procs["shell"], "rcs"),
                "gpu_shell_vcs_pct": aggregate_proc_engine(per_pid, procs["shell"], "vcs"),
                "gpu_shell_vecs_pct": aggregate_proc_engine(per_pid, procs["shell"], "vecs"),
                "gpu_renderer_rcs_pct": aggregate_proc_engine(per_pid, rend, "rcs"),
                "gpu_renderer_vcs_pct": aggregate_proc_engine(per_pid, rend, "vcs"),
                "gpu_renderer_vecs_pct": aggregate_proc_engine(per_pid, rend, "vecs"),
                "gpu_freq_mhz": gpu_freq(),
                "gpu_mem_mb": gmem,
                "gpu_shell_mem_mb": aggregate_proc_mem(per_pid_mem, procs["shell"]),
                "gpu_renderer_mem_mb": aggregate_proc_mem(per_pid_mem, rend),
                "ram_used_mb": mem_used_mb(),
                "shell_pss_mb": pss_mb(procs["shell"]),
                "renderer_pss_mb": pss_mb(rend),
                "cpu_pct": round(100.0 * (1.0 - (cpu[1] - prev_cpu[1]) / dtot), 2) if dtot > 0 else "",
                **power.sample(),
                "renderer_alive": int(bool(rend)),
                "delivered_fps": "",
                "presented_fps": "",
                "coalesced_in_shell": "",
                "dropped_in_shell": "",
                "dropped_vs_source": "",
                "stutter_count": "",
                "present_latency_ms": "",
                "frame_time_ms": "",
                "refresh_hz": "",
                "present_source": "",
            }
            prev_cpu = cpu
            writer.writerow(row)
            f.flush()
            rows.append(row)
            rcs_s = f"{row['gpu_rcs_pct']:5.1f}%" if row["gpu_rcs_pct"] != "" else "  N/A"
            vcs_s = f"{row['gpu_vcs_pct']:5.1f}%" if row["gpu_vcs_pct"] != "" else "  N/A"
            vecs_s = f"{row['gpu_vecs_pct']:5.1f}%" if row["gpu_vecs_pct"] != "" else "  N/A"
            print(
                f"\r[{phase}] {i}/{seconds}s {video:8s} RCS {rcs_s} VCS {vcs_s} VECS {vecs_s} "
                f"RAM {row['ram_used_mb']}MB   ",
                end="",
                flush=True,
            )
        print()
        return start

    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    flip_trace, flips, run_start = None, [], None
    try:
        gs("set", SCHEMA, "current-wallpaper", videos[0].name)
        gs("set", SCHEMA, "autostart", "true")
        gs("set", SCHEMA, "pause-on-fullscreen", "false")
        gs("set", SCHEMA, "pause-on-battery", "false")
        if args.mode == "native":
            gs("set", SCHEMA, "auto-switch-enabled", "false")
            gs("set", SCHEMA, "shuffle-playlist", "false")
            gs("set", SCHEMA, "switch-interval-seconds", str(args.switch))

        print(f"\nStarting in 10s (baseline {args.baseline}s, warmup {args.warmup}s, run {args.duration}s)...")
        time.sleep(10)
        with open(raw, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=RAW_FIELDS)
            w.writeheader()
            record(w, f, "baseline", args.baseline)

            if probe_csv.exists():
                probe_csv.unlink()
            flip_trace = gwe_frames.FlipTrace()
            as_user("gnome-extensions", "enable", PROBE_UUID)
            as_user("gnome-extensions", "enable", uuid)
            if args.native_timer:
                gs("set", SCHEMA, "auto-switch-enabled", "true")

            want = "daemon" if args.mode == "native" else "mpv"
            for _ in range(100):
                if find_procs(uid)[want]:
                    break
                time.sleep(0.1)
            procs = find_procs(uid)
            if not procs[want] or (args.mode == "native" and procs["mpv"]):
                sys.exit(f"Unexpected renderer processes ({procs}). Check: journalctl --user -b | grep -i wallpaper")

            if args.warmup > 0:
                record(w, f, "warmup", args.warmup, lambda i: (videos[0].name, i))

            state = {"name": videos[0].name, "since": 0}

            def tick(i):
                label = (state["name"], i - state["since"])
                if args.native_timer:
                    now = gs("get", SCHEMA, "current-wallpaper").strip("'")
                else:
                    now = state["name"]
                    if i % args.switch == 0 and i < args.duration:
                        now = videos[(i // args.switch) % len(videos)].name
                        gs("set", SCHEMA, "current-wallpaper", now)
                if now != state["name"]:
                    state.update(name=now, since=i)
                return label

            run_start = record(w, f, "run", args.duration, tick)
            flips = flip_trace.stop()
    finally:
        if flip_trace is not None:
            flip_trace.stop()
        disable_all()
        for k, v in saved.items():
            gs("set", SCHEMA, k, v)
        for p in (raw, frames_csv, summary):
            if p.exists():
                os.chown(p, uid, user.pw_gid)

    probe_text = read(probe_csv)
    if probe_csv.exists():
        try:
            probe_csv.unlink()
        except OSError:
            pass
    arrivals, paints = gwe_frames.parse_probe(probe_text)
    if not arrivals and not paints:
        print("WARNING: probe recorded 0 frame events (check: journalctl --user -b | grep -i gwe-bench-probe).")
    frames = gwe_frames.analyze(rows, arrivals, paints, flips, mode=args.mode, run_start=run_start)

    with open(raw, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=RAW_FIELDS)
        w.writeheader()
        w.writerows(rows)
    os.chown(raw, uid, user.pw_gid)

    with open(frames_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=gwe_frames.FRAME_FIELDS)
        w.writeheader()
        w.writerows(frames)
    os.chown(frames_csv, uid, user.pw_gid)

    resolutions = {name: m.get("resolution", "") for name, m in meta.items()}
    summary_rows = gwe_frames.generate_summary_rows(
        args.mode, rows, frames, ROW_SUMMARY_METRICS, FRAME_SUMMARY_METRICS, resolutions=resolutions
    )
    with open(summary, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=gwe_frames.SUMMARY_FIELDS)
        w.writeheader()
        w.writerows(summary_rows)
    os.chown(summary, uid, user.pw_gid)

    run_rows = [r for r in rows if r["phase"] == "run"]
    if run_rows and frames:
        deliv_st = gwe_frames.compute_stats([r["delivered_fps"] for r in run_rows])
        pres_st = gwe_frames.compute_stats([r["presented_fps"] for r in run_rows])
        lat_st = gwe_frames.compute_stats([fr["present_latency_ms"] for fr in frames], digits=3)
        ft_st = gwe_frames.compute_stats([fr["frame_time_ms"] for fr in frames], digits=3)
        print(f"\nFrame summary ({args.mode}, refresh={run_rows[0]['refresh_hz']}Hz, source={run_rows[0]['present_source']}):")
        if deliv_st and pres_st:
            print(f"  FPS: delivered={deliv_st['mean']} | presented={pres_st['mean']}")
        if lat_st:
            print(f"  Present latency (ms): mean={lat_st['mean']} median={lat_st['median']} p95={lat_st['p95']} max={lat_st['max']}")
        if ft_st:
            print(f"  Frame time (ms):      mean={ft_st['mean']} median={ft_st['median']} p95={ft_st['p95']} max={ft_st['max']}")
    print(f"\nDone:\n  {raw}\n  {frames_csv}\n  {summary}")


if __name__ == "__main__":
    main()
