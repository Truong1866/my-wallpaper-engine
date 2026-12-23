import Clutter from "gi://Clutter";
import Gio from "gi://Gio";
import GIRepository from "gi://GIRepository";
import GLib from "gi://GLib";
import GObject from "gi://GObject";
import * as Main from "resource:///org/gnome/shell/ui/main.js";

import { StaticWallpaper } from "../staticWallpaper.js";
import { getBackgroundsDir } from "../utils.js";
import { MonitorManager } from "./monitorManager.js";

/**
 * Locates the built native assets (gwe-daemon + GweRenderer-0.1.typelib).
 */
export function findNativeBuildDir(extensionPath) {
    const candidates = [
        GLib.build_filenamev([extensionPath, "build", "release"]),
        GLib.build_filenamev([extensionPath, "build", "debug"]),
    ];
    for (const dir of candidates) {
        const daemonBin = GLib.build_filenamev([dir, "gwe-daemon"]);
        const typelib = GLib.build_filenamev([dir, "GweRenderer-0.1.typelib"]);
        if (
            GLib.file_test(daemonBin, GLib.FileTest.IS_EXECUTABLE) &&
            GLib.file_test(typelib, GLib.FileTest.EXISTS)
        ) {
            return dir;
        }
    }
    return null;
}

let _cachedGweRenderer = null;

async function loadGweRenderer(buildDir) {
    if (_cachedGweRenderer) {
        return _cachedGweRenderer;
    }
    const repo = GIRepository.Repository.dup_default
        ? GIRepository.Repository.dup_default()
        : GIRepository.Repository.get_default();
    repo.prepend_search_path(buildDir);
    repo.prepend_library_path(buildDir);

    const mod = await import("gi://GweRenderer?version=0.1");
    _cachedGweRenderer = mod.default;
    return _cachedGweRenderer;
}

export class NativeWallpaper {
    constructor(ext, buildDir) {
        this._ext = ext;
        this._buildDir = buildDir;
        this._daemonBin = GLib.build_filenamev([buildDir, "gwe-daemon"]);
        this._staticWallpaper = new StaticWallpaper();

        const runtimeDir = GLib.get_user_runtime_dir() || "/tmp";
        this._socketPath = GLib.build_filenamev([
            runtimeDir,
            `gwe-daemon-${ext.uuid}.sock`,
        ]);

        this._process = null;
        this._content = null;
        this._monitorManager = null;
        this._client = null;
        this._clientSignalIds = [];
        this._connectTimeoutId = null;
        this._currentVideoPath = null;
        this._playing = false;
        this._destroyed = false;
    }

    start() {
        if (this._destroyed) return;

        const filename = this._ext._settings.get_string("current-wallpaper");
        if (!filename) {
            this.stop();
            return;
        }

        const bgDir = getBackgroundsDir();
        const dotIdx = filename.lastIndexOf(".");
        const baseName = dotIdx > 0 ? filename.substring(0, dotIdx) : filename;
        const thumbPath = GLib.build_filenamev([bgDir, `${baseName}-thumb.jpg`]);
        if (GLib.file_test(thumbPath, GLib.FileTest.EXISTS)) {
            this._staticWallpaper.set(thumbPath);
        }

        const videoPath = GLib.build_filenamev([bgDir, filename]);
        if (!GLib.file_test(videoPath, GLib.FileTest.EXISTS)) {
            console.error(`[NativeWallpaper] Video file not found: ${videoPath}`);
            return;
        }

        this._currentVideoPath = videoPath;
        this._playing = true;

        this._startAsync(videoPath).catch((error) => {
            console.error("[NativeWallpaper] Failed to start:", error);
            Main.notify("Native Live Wallpaper", `Native renderer error: ${error.message}`);
        });
    }

    async _startAsync(videoPath) {
        const GweRenderer = await loadGweRenderer(this._buildDir);
        if (this._destroyed || !this._playing) return;

        if (!this._content) {
            const clutterContext = global.stage?.get_context?.();
            const backend = clutterContext
                ? clutterContext.get_backend()
                : Clutter.get_default_backend?.();
            if (!backend) {
                throw new Error("Could not obtain ClutterBackend from global.stage.get_context()");
            }
            const coglContext = backend.get_cogl_context();
            this._content = GweRenderer.DmaBufContent.new(coglContext);
            this._monitorManager = new MonitorManager(this._content);
        }

        if (!this._client) {
            this._client = GweRenderer.FrameClient.new(this._content);
            this._clientSignalIds.push(
                this._client.connect("eos", () => this._onEos()),
                this._client.connect("error", (_c, msg) => this._onError(msg)),
                this._client.connect("disconnected", () => this._onDisconnected())
            );
        }

        this._ensureDaemonRunning();

        if (!this._client.is_connected()) {
            this._scheduleConnectAndPlay(videoPath, 0);
            return;
        }

        this._sendPlay(videoPath);
    }

    _ensureDaemonRunning() {
        if (this._process) return;

        const launcher = new Gio.SubprocessLauncher({
            flags: Gio.SubprocessFlags.NONE,
        });
        const proc = launcher.spawnv([
            this._daemonBin,
            "--socket",
            this._socketPath,
        ]);
        this._process = proc;

        proc.wait_async(null, (subprocess, result) => {
            try {
                subprocess.wait_finish(result);
            } catch (e) {
                logError(e);
            }
            if (this._process === proc) {
                this._process = null;
            }
        });
    }

    _scheduleConnectAndPlay(videoPath, attempt) {
        this._cancelConnectTimer();
        if (this._destroyed || !this._playing || !this._client) return;

        try {
            if (this._client.connect_socket(this._socketPath)) {
                this._sendPlay(videoPath);
                return;
            }
        } catch (_) {
            // Daemon socket not ready yet; retry below.
        }

        if (attempt >= 40) {
            console.error("[NativeWallpaper] Timed out connecting to gwe-daemon");
            Main.notify("Native Live Wallpaper", "Could not connect to gwe-daemon.");
            return;
        }

        this._connectTimeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 75, () => {
            this._connectTimeoutId = null;
            this._scheduleConnectAndPlay(videoPath, attempt + 1);
            return GLib.SOURCE_REMOVE;
        });
    }

    _sendPlay(videoPath) {
        if (!this._client || !this._client.is_connected() || !this._playing) return;
        try {
            this._client.set_video(videoPath);
            this._client.start();
            this._monitorManager?.setVisible(true);
        } catch (error) {
            console.error("[NativeWallpaper] Playback command failed:", error);
        }
    }

    _onEos() {
        if (this._destroyed || !this._playing || !this._currentVideoPath) return;
        // Loop current wallpaper seamlessly until AutoSwitch or user changes it.
        this._sendPlay(this._currentVideoPath);
    }

    _onError(message) {
        console.error(`[NativeWallpaper] Daemon error: ${message}`);
    }

    _onDisconnected() {
        console.warn("[NativeWallpaper] Disconnected from gwe-daemon");
        this._content?.clear();
        this._monitorManager?.setVisible(false);
    }

    _cancelConnectTimer() {
        if (this._connectTimeoutId) {
            GLib.source_remove(this._connectTimeoutId);
            this._connectTimeoutId = null;
        }
    }

    stop() {
        this._playing = false;
        this._cancelConnectTimer();
        if (this._client) {
            try {
                this._client.stop();
            } catch (_) {
                // Ignore if already disconnected.
            }
        }
        this._content?.clear();
        this._monitorManager?.setVisible(false);
    }

    destroy() {
        this._destroyed = true;
        this.stop();

        if (this._client) {
            for (const id of this._clientSignalIds) {
                GObject.signal_handler_disconnect(this._client, id);
            }
            this._clientSignalIds = [];
            try {
                this._client.shutdown_daemon();
            } catch (_) {
                // Ignore shutdown error if daemon already exited.
            }
            this._client.disconnect();
            this._client = null;
        }

        if (this._monitorManager) {
            this._monitorManager.destroy();
            this._monitorManager = null;
        }

        if (this._content) {
            this._content.clear();
            this._content = null;
        }

        if (this._process) {
            this._process.force_exit();
            this._process = null;
        }
    }
}
