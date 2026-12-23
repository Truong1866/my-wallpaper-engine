#!/usr/bin/env python3
"""Lõi benchmark dùng chung cho 2 extension. Chạy qua bench_native.sh / bench_legacy.sh."""
import argparse, csv, glob, json, os, pwd, re, shutil, signal, subprocess, sys, time
from pathlib import Path

import gwe_frames

UUIDS = {"native": "native-wallpaper", "legacy": "gnome-wallpaper-engine@gjs.com"}
PROBE_UUID = "gwe-bench-probe@local"
SCHEMA = "org.gnome.shell.extensions.gnome-wallpaper-engine"
ENGINES = ["rcs", "ccs", "vcs", "vecs", "bcs"]  # render, compute, video, video-enhance, copy
I915 = {"render": "rcs", "compute": "ccs", "video": "vcs", "video-enhance": "vecs", "copy": "bcs"}

if os.geteuid() != 0 or not os.environ.get("SUDO_UID"):
    sys.exit("Hãy chạy bằng: sudo ./bench_native.sh (hoặc ./bench_legacy.sh)")
UID = int(os.environ["SUDO_UID"])
USER = pwd.getpwuid(UID)
ENV = {"HOME": USER.pw_dir, "USER": USER.pw_name, "PATH": "/usr/local/bin:/usr/bin:/bin",
       "XDG_RUNTIME_DIR": f"/run/user/{UID}",
       "DBUS_SESSION_BUS_ADDRESS": f"unix:path=/run/user/{UID}/bus"}


def as_user(*cmd, check=True):
    r = subprocess.run(cmd, user=UID, group=USER.pw_gid,
                       extra_groups=os.getgrouplist(USER.pw_name, USER.pw_gid),
                       env=ENV, capture_output=True, text=True)
    if check and r.returncode:
        sys.exit(f"Lỗi lệnh {' '.join(cmd)}:\n{r.stderr.strip()}")
    return r.stdout.strip()


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def pids():
    return [p for p in os.listdir("/proc") if p.isdigit()]


def find_procs():
    found = {"shell": [], "mpv": [], "daemon": []}
    for p in pids():
        comm = read(f"/proc/{p}/comm").strip()
        if comm == "gnome-shell":
            if os.path.exists(f"/proc/{p}") and os.stat(f"/proc/{p}").st_uid in (UID, 0):
                found["shell"].append(p)
        elif comm == "gwe-daemon":
            found["daemon"].append(p)
        elif comm == "mpv" and "gwe-wallpaper-" in read(f"/proc/{p}/cmdline"):
            found["mpv"].append(p)
    return found


def pss_mb(plist):
    total = 0
    for p in plist:
        m = re.search(r"^Pss:\s+(\d+)", read(f"/proc/{p}/smaps_rollup"), re.M)
        total += int(m.group(1)) if m else 0
    return round(total / 1024, 1)


def drm_clients():
    """Đọc fdinfo DRM của mọi tiến trình, khử trùng theo (card, client-id)."""
    clients = {}
    for p in pids():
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
            info = dict(l.split(":", 1) for l in read(f"/proc/{p}/fdinfo/{fd}").splitlines() if ":" in l)
            info = {k: v.strip() for k, v in info.items()}
            if "drm-client-id" in info:
                clients[(info.get("drm-pdev", ""), info["drm-client-id"])] = (p, info)
    return clients


class Gpu:
    def __init__(self):
        self.prev, self.last_total, self.t = {}, {}, None

    def sample(self):
        now, clients = time.monotonic_ns(), drm_clients()
        dt = now - self.t if self.t else 0
        busy, per_pid, mem, cur, totals = dict.fromkeys(ENGINES, 0.0), {}, 0, {}, {}
        for key, (pid, info) in clients.items():
            for k, v in info.items():
                if k.startswith("drm-resident-"):
                    n, *unit = v.split()
                    mem += int(n) * {"KiB": 1024, "MiB": 1024 ** 2}.get(unit[0] if unit else "", 1)
                if k.startswith("drm-cycles-"):      # driver xe
                    eng, kind = k[11:], "cycles"
                elif k.startswith("drm-engine-") and not k.startswith("drm-engine-capacity-"):
                    eng, kind = k[11:], "ns"         # driver i915 / amdgpu
                else:
                    continue
                value = int(v.split()[0])
                total = int(info.get(f"drm-total-cycles-{eng}", "0").split()[0])
                cap = int(info.get(f"drm-engine-capacity-{eng}", "1"))
                cur[(key, eng)] = (value, total)
                totals[(key[0], eng)] = total
                if not dt:
                    continue
                if (key, eng) in self.prev:
                    old, old_total = self.prev[(key, eng)]
                else:   # client mới (vd: mpv vừa được khởi động lại khi đổi video)
                    old, old_total = 0, self.last_total.get((key[0], eng), 0)
                    if kind == "cycles" and not old_total:
                        continue
                span = dt if kind == "ns" else total - old_total
                if span <= 0:
                    continue
                pct = min(max((value - old) / span / cap * 100, 0), 100)
                name = I915.get(eng, "rcs" if eng == "gfx" else eng)
                if name in busy:
                    busy[name] += pct
                    per_pid[pid] = per_pid.get(pid, {})
                    per_pid[pid][name] = per_pid[pid].get(name, 0) + pct
        self.prev, self.last_total, self.t = cur, totals, now
        return busy, per_pid, round(mem / 1024 ** 2, 1)


def gpu_freq():
    paths = (glob.glob("/sys/class/drm/card*/device/tile*/gt0/freq0/act_freq")
             or glob.glob("/sys/class/drm/card*/gt_act_freq_mhz"))
    return int(read(paths[0]) or 0) if paths else ""


class Power:
    """Công suất từ Intel RAPL: package (cả chip) và uncore (xấp xỉ iGPU, nếu có)."""
    def __init__(self):
        self.zones, self.prev = {}, {}
        for d in glob.glob("/sys/class/powercap/intel-rapl:*"):
            name = read(f"{d}/name").strip()
            if name.startswith("package") or name == "uncore":
                self.zones["pkg_w" if name.startswith("package") else "uncore_w"] = d

    def sample(self):
        out = {"pkg_w": "", "uncore_w": ""}
        for col, d in self.zones.items():
            e, t = int(read(f"{d}/energy_uj") or 0), time.monotonic()
            if col in self.prev:
                pe, pt = self.prev[col]
                de = e - pe
                if de < 0:
                    de += int(read(f"{d}/max_energy_range_uj") or 0)
                out[col] = round(de / 1e6 / (t - pt), 2)
            self.prev[col] = (e, t)
        return out


def cpu_times():
    v = [int(x) for x in read("/proc/stat").split("\n")[0].split()[1:9]]
    return sum(v), v[3] + v[4]


def mem_used_mb():
    m = dict(re.findall(r"^(\w+):\s+(\d+)", read("/proc/meminfo"), re.M))
    return round((int(m["MemTotal"]) - int(m["MemAvailable"])) / 1024, 1)


def probe(path):
    out = as_user("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                  "stream=codec_name,width,height,avg_frame_rate", "-of", "json", str(path))
    s = json.loads(out)["streams"][0]
    a, b = s["avg_frame_rate"].split("/")
    return {"resolution": f"{s['width']}x{s['height']}", "codec": s["codec_name"],
            "fps": round(int(a) / int(b), 2) if int(b) else 0}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=UUIDS)
    ap.add_argument("--duration", type=int, default=300)
    ap.add_argument("--switch", type=int, default=30)
    ap.add_argument("--baseline", type=int, default=30)
    ap.add_argument("--native-timer", action="store_true",
                    help="dùng AutoSwitch của extension native thay vì script chuyển")
    args = ap.parse_args()
    if args.native_timer and args.mode != "native":
        sys.exit("--native-timer chỉ dùng cho native")

    uuid = UUIDS[args.mode]
    here = Path(__file__).resolve().parent
    data = Path(USER.pw_dir, ".local/share")
    ext_root = data / "gnome-shell/extensions"
    ext = ext_root / uuid
    probe_ext = ext_root / PROBE_UUID
    bg = data / "gnome-wallpaper-engine/backgrounds"
    if not (ext / "schemas/gschemas.compiled").exists():
        sys.exit(f"Không thấy {ext}/schemas/gschemas.compiled (cài đúng UUID và chạy glib-compile-schemas)")
    if args.mode == "native":
        if not any((ext / "build" / b / "gwe-daemon").exists() for b in ("release", "debug")):
            sys.exit(f"Chưa build native trong {ext}/build/release -> extension sẽ tự rơi về mpv!")
        if not (ext / "build/release/gwe-daemon").exists():
            print("CẢNH BÁO: đang dùng bản debug, nên build release trước khi benchmark.")

    # Cài hoặc cập nhật probe extension để đo FPS / dropped frames / presentation time
    probe_ext.mkdir(parents=True, exist_ok=True)
    os.chown(probe_ext, UID, USER.pw_gid)
    for fname in ("extension.js", "metadata.json"):
        src_file, dst_file = here / fname, probe_ext / fname
        if not src_file.exists():
            sys.exit(f"Thiếu file probe {src_file}")
        if not dst_file.exists() or src_file.read_bytes() != dst_file.read_bytes():
            shutil.copy2(src_file, dst_file)
            os.chown(dst_file, UID, USER.pw_gid)

    installed = as_user("gnome-extensions", "list").split()
    if uuid not in installed:
        sys.exit(f"GNOME chưa nhận extension {uuid}. Hãy logout/login một lần.")
    if PROBE_UUID not in installed:
        sys.exit(f"Đã cài probe vào {probe_ext}. GNOME chưa nhận {PROBE_UUID} — hãy logout/login một lần rồi chạy lại.")

    videos = sorted((p for p in bg.glob("*.mp4") if p.stem.isdigit()), key=lambda p: int(p.stem))
    if not videos:
        sys.exit(f"Không có 1.mp4, 2.mp4... trong {bg}")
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
    left = find_procs()
    if left["mpv"] or left["daemon"]:
        sys.exit("Còn sót tiến trình mpv/gwe-daemon cũ, hãy tắt chúng (pkill) rồi chạy lại.")

    saved = {k: gs("get", SCHEMA, k) for k in keys}
    out = here / "results"
    out.mkdir(exist_ok=True)
    os.chown(out, UID, USER.pw_gid)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    raw = out / f"{args.mode}_{stamp}.csv"
    frames_csv = out / f"{args.mode}_{stamp}_frames.csv"
    summary = out / f"{args.mode}_{stamp}_summary.csv"
    probe_csv = Path(ENV["XDG_RUNTIME_DIR"]) / "gwe-bench-probe.csv"

    gpu, power, rows = Gpu(), Power(), []
    fields = ["mode", "phase", "elapsed_s", "mono_s", "video", "resolution", "codec", "fps", "t_in_clip_s",
              *[f"gpu_{e}_pct" for e in ENGINES], "gpu_shell_rcs_pct", "gpu_renderer_rcs_pct",
              "gpu_renderer_vcs_pct", "gpu_freq_mhz", "gpu_mem_mb", "ram_used_mb",
              "shell_pss_mb", "renderer_pss_mb", "cpu_pct", "pkg_w", "uncore_w", "renderer_alive",
              "delivered_fps", "presented_fps", "dropped_in_shell", "dropped_vs_source",
              "stutter_count", "present_latency_ms", "frame_time_ms", "refresh_hz"]

    def record(writer, f, phase, seconds, on_tick=None):
        gpu.sample(); power.sample()
        prev_cpu, start = cpu_times(), time.monotonic()
        for i in range(1, seconds + 1):
            time.sleep(max(0, start + i - time.monotonic()))
            mono_now = time.monotonic()
            busy, per_pid, gmem = gpu.sample()
            procs, cpu = find_procs(), cpu_times()
            rend = procs["mpv"] + procs["daemon"]
            dtot = cpu[0] - prev_cpu[0]
            video, t_clip = on_tick(i) if on_tick else ("", "")
            m = meta.get(video, {})
            row = {"mode": args.mode, "phase": phase, "elapsed_s": i, "mono_s": round(mono_now, 6),
                   "video": video, "resolution": m.get("resolution", ""), "codec": m.get("codec", ""),
                   "fps": m.get("fps", ""), "t_in_clip_s": t_clip,
                   **{f"gpu_{e}_pct": round(busy[e], 2) for e in ENGINES},
                   "gpu_shell_rcs_pct": round(sum(per_pid.get(p, {}).get("rcs", 0) for p in procs["shell"]), 2),
                   "gpu_renderer_rcs_pct": round(sum(per_pid.get(p, {}).get("rcs", 0) for p in rend), 2),
                   "gpu_renderer_vcs_pct": round(sum(per_pid.get(p, {}).get("vcs", 0) for p in rend), 2),
                   "gpu_freq_mhz": gpu_freq(), "gpu_mem_mb": gmem, "ram_used_mb": mem_used_mb(),
                   "shell_pss_mb": pss_mb(procs["shell"]), "renderer_pss_mb": pss_mb(rend),
                   "cpu_pct": round(100 * (1 - (cpu[1] - prev_cpu[1]) / dtot), 2) if dtot else 0,
                   **power.sample(), "renderer_alive": int(bool(rend)),
                   "delivered_fps": "", "presented_fps": "", "dropped_in_shell": "",
                   "dropped_vs_source": "", "stutter_count": "", "present_latency_ms": "",
                   "frame_time_ms": "", "refresh_hz": ""}
            prev_cpu = cpu
            writer.writerow(row); f.flush(); rows.append(row)
            print(f"\r[{phase}] {i}/{seconds}s {video:8s} RCS {row['gpu_rcs_pct']:5.1f}% "
                  f"VCS {row['gpu_vcs_pct']:5.1f}% RAM {row['ram_used_mb']:.0f}MB   ", end="", flush=True)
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

        print(f"\nMở sẵn các app cần thiết. Bắt đầu đo sau 10s (baseline {args.baseline}s)...")
        time.sleep(10)
        with open(raw, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=fields)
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
                if find_procs()[want]:
                    break
                time.sleep(0.1)
            procs = find_procs()
            if not procs[want] or (args.mode == "native" and procs["mpv"]):
                sys.exit(f"Renderer không đúng ({procs}). Xem: journalctl --user -b | grep -i wallpaper")

            state = {"name": videos[0].name, "since": 0}

            def tick(i):
                # mẫu thứ i mô tả giây vừa qua -> ghi nhãn trước, đổi video sau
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
                os.chown(p, UID, USER.pw_gid)

    probe_text = read(probe_csv)
    if probe_csv.exists():
        try:
            probe_csv.unlink()
        except OSError:
            pass
    arrivals, paints = gwe_frames.parse_probe(probe_text)
    if not arrivals and not paints:
        print("CẢNH BÁO: probe không ghi được khung hình nào (xem: journalctl --user -b | grep -i gwe-bench-probe).")
    frames = gwe_frames.analyze(rows, arrivals, paints, flips, mode=args.mode, run_start=run_start)

    with open(raw, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)
    os.chown(raw, UID, USER.pw_gid)

    with open(frames_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=gwe_frames.FRAME_FIELDS)
        w.writeheader()
        w.writerows(frames)
    os.chown(frames_csv, UID, USER.pw_gid)

    row_metrics = [c for c in fields[9:] if c not in ("renderer_alive", "present_latency_ms", "frame_time_ms", "refresh_hz")]
    frame_metrics = ["paint_latency_ms", "present_latency_ms", "frame_time_ms", "switch_gap_ms"]
    groups = [("baseline", [r for r in rows if r["phase"] == "baseline"], []),
              ("ALL_RUN", [r for r in rows if r["phase"] == "run"], frames)]
    groups += [(v.name, [r for r in rows if r["video"] == v.name],
                [fr for fr in frames if fr["video"] == v.name]) for v in videos]
    with open(summary, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["mode", "group", "resolution", "metric", "samples", "avg", "p95", "max"])
        for name, rs, frs in groups:
            res = meta.get(name, {}).get("resolution", "")
            for c in row_metrics:
                vals = sorted(r[c] for r in rs if r[c] != "")
                if vals:
                    w.writerow([args.mode, name, res, c, len(vals),
                                round(sum(vals) / len(vals), 2), gwe_frames.pct(vals, 0.95), vals[-1]])
            for c in frame_metrics:
                vals = sorted(fr[c] for fr in frs if fr[c] != "")
                if vals:
                    w.writerow([args.mode, name, res, c, len(vals),
                                round(sum(vals) / len(vals), 3), gwe_frames.pct(vals, 0.95), vals[-1]])
    os.chown(summary, UID, USER.pw_gid)

    run_rows = [r for r in rows if r["phase"] == "run"]
    if run_rows and frames:
        avg = lambda col: round(sum(r[col] for r in run_rows if r[col] != "") / len(run_rows), 2)
        tot = lambda col: round(sum(r[col] for r in run_rows if r[col] != ""), 1)
        lats = sorted(fr["present_latency_ms"] for fr in frames)
        fts = sorted(fr["frame_time_ms"] for fr in frames if fr["frame_time_ms"] != "")
        print(f"\nTóm tắt khung hình ({args.mode}, refresh {run_rows[0]['refresh_hz']}Hz):")
        print(f"  FPS: delivered={avg('delivered_fps')} | presented={avg('presented_fps')}")
        print(f"  Dropped: in_shell={int(tot('dropped_in_shell'))} | vs_source={tot('dropped_vs_source')} | stutter={int(tot('stutter_count'))}")
        print(f"  Present latency (ms): avg={round(sum(lats)/len(lats), 2)} p95={gwe_frames.pct(lats, 0.95)} max={lats[-1]}")
        if fts:
            print(f"  Frame time (ms):      avg={round(sum(fts)/len(fts), 2)} p95={gwe_frames.pct(fts, 0.95)} max={fts[-1]}")
    print(f"\nXong:\n  {raw}\n  {frames_csv}\n  {summary}")


if __name__ == "__main__":
    main()
