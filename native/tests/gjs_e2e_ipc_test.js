import Gio from "gi://Gio";
import GIRepository from "gi://GIRepository";
import GLib from "gi://GLib";

const [buildDir, daemonBin, videoPath] = ARGV;
if (!buildDir || !daemonBin || !videoPath) {
    printerr("Usage: gjs -m gjs_e2e_ipc_test.js <build-dir> <daemon-bin> <video-path>");
    imports.system.exit(2);
}

const repo = GIRepository.Repository.dup_default
    ? GIRepository.Repository.dup_default()
    : GIRepository.Repository.get_default();
repo.prepend_search_path(buildDir);
repo.prepend_library_path(buildDir);

const { default: GweRenderer } = await import("gi://GweRenderer?version=0.1");

const socketPath = `/tmp/gwe-gjs-e2e-${GLib.uuid_string_random().slice(0, 8)}.sock`;
const proc = Gio.Subprocess.new(
    [daemonBin, "--socket", socketPath],
    Gio.SubprocessFlags.NONE
);

const loop = new GLib.MainLoop(null, false);
const client = GweRenderer.FrameClient.new(null);

let framesReceived = 0;
let passed = false;
let failReason = null;

client.connect("frame-received", (_c, frameId) => {
    framesReceived += 1;
    if (framesReceived >= 3 && !passed) {
        passed = true;
        try {
            client.stop();
            client.shutdown_daemon();
        } catch (e) {
            failReason = `cleanup failed: ${e.message}`;
        }
        client.disconnect();
        loop.quit();
    }
});

client.connect("error", (_c, msg) => {
    failReason = `daemon error: ${msg}`;
    loop.quit();
});

let attempts = 0;
GLib.timeout_add(GLib.PRIORITY_DEFAULT, 50, () => {
    attempts += 1;
    try {
        if (client.connect_socket(socketPath)) {
            client.set_video(videoPath);
            client.start();
            return GLib.SOURCE_REMOVE;
        }
    } catch (_) {
        // Retry until daemon is listening.
    }
    if (attempts >= 40) {
        failReason = "timed out connecting to gwe-daemon";
        loop.quit();
        return GLib.SOURCE_REMOVE;
    }
    return GLib.SOURCE_CONTINUE;
});

GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 8, () => {
    if (!passed) {
        failReason = `timed out waiting for frames (received=${framesReceived})`;
        client.disconnect();
        loop.quit();
    }
    return GLib.SOURCE_REMOVE;
});

loop.run();

try {
    proc.wait(null);
} catch (_) {
    proc.force_exit();
}

if (failReason || !passed) {
    printerr(`gjs_e2e_ipc_test FAILED: ${failReason ?? "unknown"}`);
    imports.system.exit(1);
}

print(`gjs_e2e_ipc_test PASSED: received ${framesReceived} live DMA-BUF frames in GJS`);
