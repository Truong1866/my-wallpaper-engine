#!/usr/bin/env python3
"""Automated unit & validation tests for the GWE benchmark harness (no GPU/root required)."""
import csv
import tempfile
import unittest
from pathlib import Path

import gwe_bench
import gwe_frames
import validate_benchmark


class FakeClock:
    def __init__(self, start_ns=1_000_000_000):
        self.now_ns = start_ns

    def ns(self):
        return self.now_ns

    def sec(self):
        return self.now_ns / 1e9

    def advance_s(self, seconds):
        self.now_ns += int(seconds * 1_000_000_000)


class TestGpuSampler(unittest.TestCase):
    def test_missing_vs_zero_gpu_engine(self):
        """Missing/unexposed engines return '', whereas observed 0-cycle engines return 0.0."""
        clock = FakeClock()
        snapshots = [
            {
                ("0000:00:02.0", "1"): ("100", {
                    "drm-cycles-rcs": "1000", "drm-total-cycles-rcs": "10000",
                    "drm-cycles-vcs": "500", "drm-total-cycles-vcs": "10000",
                    "drm-resident-system": "2048 KiB",
                }),
            },
            {
                ("0000:00:02.0", "1"): ("100", {
                    "drm-cycles-rcs": "1000", "drm-total-cycles-rcs": "20000",  # genuine 0.0%
                    "drm-cycles-vcs": "1500", "drm-total-cycles-vcs": "20000",  # 10.0%
                    "drm-resident-system": "2048 KiB",
                }),
            },
        ]
        idx = [0]

        def clients_fn():
            return snapshots[idx[0]]

        gpu = gwe_bench.Gpu(clients_fn=clients_fn, clock_ns_fn=clock.ns)
        # First sample establishes baseline -> all engines empty.
        busy0, per_pid0, mem0, per_mem0 = gpu.sample()
        self.assertEqual(busy0["rcs"], "")
        self.assertEqual(busy0["vcs"], "")
        self.assertEqual(busy0["vecs"], "")
        self.assertEqual(mem0, 2.0)
        self.assertEqual(per_mem0["100"], 2.0)

        idx[0] = 1
        clock.advance_s(1.0)
        busy1, per_pid1, mem1, _ = gpu.sample()
        self.assertEqual(busy1["rcs"], 0.0)
        self.assertEqual(busy1["vcs"], 10.0)
        self.assertEqual(busy1["vecs"], "")  # not exposed -> "", NOT 0.0!
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid1, ["100"], "rcs"), 0.0)
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid1, ["100"], "vcs"), 10.0)
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid1, ["100"], "vecs"), "")

    def test_pid_change_does_not_spike_to_100_percent(self):
        """A newly spawned renderer PID/client must not produce an artificial 100% spike."""
        clock = FakeClock()
        snapshots = [
            {
                ("0000:00:02.0", "10"): ("200", {
                    "drm-cycles-vcs": "5000", "drm-total-cycles-vcs": "100000",
                    "drm-cycles-vecs": "8000", "drm-total-cycles-vecs": "100000",
                }),
            },
            # PID 200 exits, PID 201 appears with pre-existing cumulative cycles.
            {
                ("0000:00:02.0", "11"): ("201", {
                    "drm-cycles-vcs": "50000", "drm-total-cycles-vcs": "200000",
                    "drm-cycles-vecs": "70000", "drm-total-cycles-vecs": "200000",
                }),
            },
            # Next sample on PID 201: genuine 15% VCS and 30% VECS.
            {
                ("0000:00:02.0", "11"): ("201", {
                    "drm-cycles-vcs": "65000", "drm-total-cycles-vcs": "300000",
                    "drm-cycles-vecs": "100000", "drm-total-cycles-vecs": "300000",
                }),
            },
        ]
        idx = [0]
        gpu = gwe_bench.Gpu(clients_fn=lambda: snapshots[idx[0]], clock_ns_fn=clock.ns)
        gpu.sample()

        idx[0] = 1
        clock.advance_s(1.0)
        busy1, per_pid1, _, _ = gpu.sample()
        # First sample of new client 11 must be skipped (""), NOT 100%!
        self.assertEqual(busy1["vcs"], "")
        self.assertEqual(busy1["vecs"], "")
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid1, ["201"], "vcs"), "")

        idx[0] = 2
        clock.advance_s(1.0)
        busy2, per_pid2, _, _ = gpu.sample()
        self.assertEqual(busy2["vcs"], 15.0)
        self.assertEqual(busy2["vecs"], 30.0)
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid2, ["201"], "vcs"), 15.0)
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid2, ["201"], "vecs"), 30.0)

    def test_process_termination_returns_empty_not_zero(self):
        """When renderer process terminates, per-process attribution becomes '' (not 0)."""
        per_pid = {"100": {"rcs": 10.0}}
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid, [], "rcs"), "")
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid, ["999"], "vecs"), "")
        self.assertEqual(gwe_bench.aggregate_proc_mem({"100": 50.0}, []), "")

    def test_duplicate_client_id_not_double_counted(self):
        """Deduplicated (pdev, client-id) map must attribute memory and engine usage once."""
        clock = FakeClock()
        # Same client key appears once after drm_clients deduplication.
        clients_t0 = {("0000:00:02.0", "42"): ("300", {"drm-cycles-rcs": "0", "drm-total-cycles-rcs": "1000", "drm-resident-system": "10 MiB"})}
        clients_t1 = {("0000:00:02.0", "42"): ("300", {"drm-cycles-rcs": "250", "drm-total-cycles-rcs": "2000", "drm-resident-system": "10 MiB"})}
        seq = [clients_t0, clients_t1]
        idx = [0]
        gpu = gwe_bench.Gpu(clients_fn=lambda: seq[idx[0]], clock_ns_fn=clock.ns)
        gpu.sample()
        idx[0] = 1
        clock.advance_s(1.0)
        busy, per_pid, mem, per_mem = gpu.sample()
        self.assertEqual(busy["rcs"], 25.0)
        self.assertEqual(per_pid["300"]["rcs"], 25.0)
        self.assertEqual(mem, 10.0)
        self.assertEqual(per_mem["300"], 10.0)

    def test_systemd_logind_does_not_steal_gnome_shell_drm_client(self):
        """gnome-shell must win ownership over lower-PID systemd-logind sharing the same DRM client ID."""
        shared_info = {
            "drm-pdev": "0000:00:02.0",
            "drm-client-id": "7",
            "drm-cycles-rcs": "500",
            "drm-total-cycles-rcs": "10000",
            "drm-resident-system": "256 MiB",
        }
        deduped = gwe_bench.deduplicate_drm_clients([
            ("450", "systemd-logind", shared_info),
            ("1500", "gnome-shell", shared_info),
        ])
        self.assertEqual(len(deduped), 1)
        owner_pid, _ = deduped[("0000:00:02.0", "7")]
        self.assertEqual(owner_pid, "1500")

    def test_new_client_marks_system_engine_incomplete_not_zero(self):
        """On a tick where a new renderer client appears, system-wide engine is '' rather than 0.0."""
        clock = FakeClock()
        snapshots = [
            {
                ("0000:00:02.0", "1"): ("100", {"drm-cycles-vecs": "0", "drm-total-cycles-vecs": "1000"}),
            },
            {
                ("0000:00:02.0", "1"): ("100", {"drm-cycles-vecs": "0", "drm-total-cycles-vecs": "2000"}),
                ("0000:00:02.0", "2"): ("200", {"drm-cycles-vecs": "500", "drm-total-cycles-vecs": "2000"}),
            },
        ]
        idx = [0]
        gpu = gwe_bench.Gpu(clients_fn=lambda: snapshots[idx[0]], clock_ns_fn=clock.ns)
        gpu.sample()
        idx[0] = 1
        clock.advance_s(1.0)
        busy, per_pid, _, _ = gpu.sample()
        self.assertEqual(busy["vecs"], "")
        self.assertEqual(gwe_bench.aggregate_proc_engine(per_pid, ["200"], "vecs"), "")

    def test_vcs_over_100_not_silently_clamped_and_multi_client_sum(self):
        """Delayed xe burst (>100%) and multi-client concurrent sum (>100%) are preserved unclamped."""
        clock = FakeClock()
        snapshots = [
            {
                ("0000:00:02.0", "1"): ("100", {
                    "drm-cycles-vcs": "1000", "drm-total-cycles-vcs": "10000", "drm-engine-capacity-vcs": "2",
                }),
                ("0000:00:02.0", "2"): ("200", {
                    "drm-cycles-vcs": "1000", "drm-total-cycles-vcs": "10000", "drm-engine-capacity-vcs": "2",
                }),
            },
            {
                # Client 1: normal 30% (6000 / 10000 / 2 * 100)
                ("0000:00:02.0", "1"): ("100", {
                    "drm-cycles-vcs": "7000", "drm-total-cycles-vcs": "20000", "drm-engine-capacity-vcs": "2",
                }),
                # Client 2: delayed xe burst 120% (24000 / 10000 / 2 * 100)
                ("0000:00:02.0", "2"): ("200", {
                    "drm-cycles-vcs": "25000", "drm-total-cycles-vcs": "20000", "drm-engine-capacity-vcs": "2",
                }),
            },
        ]
        idx = [0]
        gpu = gwe_bench.Gpu(clients_fn=lambda: snapshots[idx[0]], clock_ns_fn=clock.ns)
        gpu.sample()
        idx[0] = 1
        clock.advance_s(1.0)
        busy, per_pid, _, _ = gpu.sample()
        self.assertEqual(per_pid["100"]["vcs"], 30.0)
        self.assertEqual(per_pid["200"]["vcs"], 120.0)
        self.assertEqual(busy["vcs"], 150.0)
        self.assertEqual(gpu.last_over_100, [("200", "vcs", 120.0)])


class TestPowerSampler(unittest.TestCase):
    def test_power_wrap_and_missing_read(self):
        clock = FakeClock(0)
        store = {
            "/zone/pkg/energy_uj": "900",
            "/zone/pkg/max_energy_range_uj": "1000",
        }
        p = gwe_bench.Power(
            zones={"pkg_w": "/zone/pkg"},
            read_fn=lambda path: store.get(path, ""),
            clock_fn=clock.sec,
        )
        self.assertEqual(p.sample()["pkg_w"], "")  # first sample -> baseline only

        # Wrap around 1000 -> 100 means delta = 200 uJ over 1s = 0.0002 W -> 0.0
        store["/zone/pkg/energy_uj"] = "100"
        clock.advance_s(1.0)
        res = p.sample()
        self.assertEqual(res["pkg_w"], 0.0)

        # Missing/unreadable file returns "" rather than 0.0.
        store["/zone/pkg/energy_uj"] = ""
        clock.advance_s(1.0)
        self.assertEqual(p.sample()["pkg_w"], "")


class TestStatsAndFrames(unittest.TestCase):
    def test_compute_stats_exact_mean_median_p95_min_max(self):
        st = gwe_frames.compute_stats([10, "", None, 20, 30, 40, 50, float("nan")], digits=2)
        self.assertEqual(st, {
            "samples": 5,
            "mean": 30.0,
            "median": 30.0,
            "p95": 40.0,
            "min": 10.0,
            "max": 50.0,
        })

        # Even length median
        st_even = gwe_frames.compute_stats([1.0, 2.0, 3.0, 4.0], digits=2)
        self.assertEqual(st_even["median"], 2.5)
        self.assertEqual(st_even["min"], 1.0)
        self.assertEqual(st_even["max"], 4.0)

        # All missing -> None
        self.assertIsNone(gwe_frames.compute_stats(["", None]))

    def test_invalid_latency_and_fallback_source(self):
        """Negative paint latency (paint < arrived) is skipped; missing flips mark fallback."""
        rows = [
            {"phase": "run", "mono_s": 11.0, "video": "1.mp4", "fps": 60.0, "t_in_clip_s": 1},
        ]
        arrivals = [10.100, 10.200]
        paints = [
            (10.050, 1, 10.100),  # invalid: paint < arrived -> skipped
            (10.205, 2, 10.200),  # valid: 5ms paint latency, 2 arrivals coalesced -> 1 coalesced
        ]
        frames = gwe_frames.analyze(rows, arrivals, paints, flips=[], mode="native", run_start=10.0)
        self.assertEqual(len(frames), 1)
        self.assertEqual(frames[0]["present_source"], "after_paint_fallback")
        self.assertEqual(frames[0]["arrival_source"], "frame_received")
        self.assertEqual(frames[0]["paint_latency_ms"], 5.0)
        self.assertEqual(rows[0]["coalesced_in_shell"], 1)
        self.assertEqual(rows[0]["present_source"], "after_paint_fallback")

    def test_missing_frame_events_no_crash(self):
        rows = [
            {"phase": "run", "mono_s": 21.0, "video": "1.mp4", "fps": 30.0, "t_in_clip_s": 1},
        ]
        frames = gwe_frames.analyze(rows, [], [], [], mode="legacy", run_start=20.0)
        self.assertEqual(frames, [])
        self.assertEqual(rows[0]["delivered_fps"], 0.0)
        self.assertEqual(rows[0]["presented_fps"], 0.0)
        self.assertEqual(rows[0]["present_latency_ms"], "")

    def test_all_run_resolution_metadata_mixed_and_single(self):
        """ALL_RUN uses 'MIXED' for multi-resolution runs and exact resolution for single-resolution."""
        mixed_rows = [
            {"phase": "run", "video": "1.mp4", "resolution": "3840x2160", "pkg_w": 8.0},
            {"phase": "run", "video": "2.mp4", "resolution": "1920x1080", "pkg_w": 5.0},
        ]
        mixed_summary = gwe_frames.generate_summary_rows("native", mixed_rows, [], ["pkg_w"], [])
        by_group = {r["group"]: r for r in mixed_summary}
        self.assertEqual(by_group["ALL_RUN"]["resolution"], "MIXED")
        self.assertEqual(by_group["1.mp4"]["resolution"], "3840x2160")
        self.assertEqual(by_group["2.mp4"]["resolution"], "1920x1080")

        single_rows = [
            {"phase": "run", "video": "1.mp4", "resolution": "3840x2160", "pkg_w": 8.0},
            {"phase": "run", "video": "3.mp4", "resolution": "3840x2160", "pkg_w": 7.5},
        ]
        single_summary = gwe_frames.generate_summary_rows("native", single_rows, [], ["pkg_w"], [])
        by_group_single = {r["group"]: r for r in single_summary}
        self.assertEqual(by_group_single["ALL_RUN"]["resolution"], "3840x2160")


class TestValidatorAndSummaryReproducibility(unittest.TestCase):
    def test_empty_and_incomplete_csv(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            empty = p / "empty.csv"
            empty.write_text("mode,phase,elapsed_s,mono_s\n")
            errors, _ = validate_benchmark.validate_run(empty)
            self.assertTrue(any("Empty raw CSV" in e for e in errors))

            # Incomplete run (baseline only, 0 run rows)
            inc = p / "inc.csv"
            with open(inc, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=gwe_bench.RAW_FIELDS)
                w.writeheader()
                row = {k: "" for k in gwe_bench.RAW_FIELDS}
                row.update(mode="native", phase="baseline", elapsed_s=1, mono_s=100.0, renderer_alive=0)
                w.writerow(row)
            errors, _ = validate_benchmark.validate_run(inc)
            self.assertTrue(any("0 'run' rows" in e for e in errors))

    def test_non_monotonic_timestamps_detected(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "nonmono.csv"
            with open(p, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=gwe_bench.RAW_FIELDS)
                w.writeheader()
                for t in (100.0, 99.5):
                    row = {k: "" for k in gwe_bench.RAW_FIELDS}
                    row.update(mode="native", phase="run", elapsed_s=1, mono_s=t, renderer_alive=1)
                    w.writerow(row)
            errors, _ = validate_benchmark.validate_run(p)
            self.assertTrue(any("non-monotonic mono_s" in e for e in errors))

    def test_summary_reproducible_from_raw_and_frames_csv(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            raw_p = p / "native_test.csv"
            frames_p = p / "native_test_frames.csv"
            summary_p = p / "native_test_summary.csv"

            rows = []
            for i in range(1, 4):
                row = {k: "" for k in gwe_bench.RAW_FIELDS}
                row.update(
                    mode="native", phase="run", elapsed_s=i, mono_s=100.0 + i, sample_dt_s=1.0,
                    video="1.mp4", resolution="1920x1080", codec="h264", fps=60.0, t_in_clip_s=i,
                    gpu_rcs_pct=10.0 + i, gpu_vcs_pct=5.0, gpu_vecs_pct=20.0,
                    gpu_shell_rcs_pct=10.0 + i, gpu_renderer_vcs_pct=5.0, gpu_renderer_vecs_pct=20.0,
                    gpu_mem_mb=500.0, gpu_shell_mem_mb=200.0, gpu_renderer_mem_mb=300.0,
                    ram_used_mb=2000.0, shell_pss_mb=250.0, renderer_pss_mb=35.0,
                    cpu_pct=2.0, pkg_w=6.5, uncore_w=0.5, renderer_alive=1,
                    delivered_fps=60.0, presented_fps=60.0, coalesced_in_shell=0,
                    dropped_in_shell=0, dropped_vs_source=0.0, stutter_count=0,
                    refresh_hz=60.0, present_source="drm_vblank",
                )
                rows.append(row)

            frames = [
                {
                    "mode": "native", "video": "1.mp4", "t_in_clip": 1,
                    "arrival_source": "frame_received", "present_source": "drm_vblank",
                    "arrived_s": 100.500, "paint_s": 100.505, "shown_s": 100.515,
                    "new_frames": 1, "paint_latency_ms": 5.0, "present_latency_ms": 15.0,
                    "frame_time_ms": "", "switch_gap_ms": "",
                },
                {
                    "mode": "native", "video": "1.mp4", "t_in_clip": 2,
                    "arrival_source": "frame_received", "present_source": "drm_vblank",
                    "arrived_s": 100.517, "paint_s": 100.522, "shown_s": 100.532,
                    "new_frames": 1, "paint_latency_ms": 5.0, "present_latency_ms": 15.0,
                    "frame_time_ms": 17.0, "switch_gap_ms": "",
                },
            ]

            with open(raw_p, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=gwe_bench.RAW_FIELDS)
                w.writeheader()
                w.writerows(rows)
            with open(frames_p, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=gwe_frames.FRAME_FIELDS)
                w.writeheader()
                w.writerows(frames)

            summary_rows = gwe_frames.generate_summary_rows(
                "native", rows, frames, gwe_bench.ROW_SUMMARY_METRICS, gwe_bench.FRAME_SUMMARY_METRICS
            )
            with open(summary_p, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=gwe_frames.SUMMARY_FIELDS)
                w.writeheader()
                w.writerows(summary_rows)

            errors, warnings = validate_benchmark.validate_run(raw_p, frames_p, summary_p)
            self.assertEqual(errors, [])
            # Only expected warning is missing baseline rows in this minimal fixture.
            self.assertEqual(len(warnings), 1)


if __name__ == "__main__":
    unittest.main()
