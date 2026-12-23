import { Extension } from "resource:///org/gnome/shell/extensions/extension.js";
import * as Main from "resource:///org/gnome/shell/ui/main.js";
import { PACKAGE_VERSION } from "resource:///org/gnome/shell/misc/config.js";
import GLib from "gi://GLib";

import { Indicator } from "./indicator.js";
import { Wallpaper as LegacyWallpaper } from "./modules/wallpaper.js";
import { Wallpaper as Gnome50Wallpaper } from "./modules/wallpaper50.js";
import {
    NativeWallpaper,
    findNativeBuildDir,
} from "./modules/renderer/nativeWallpaper.js";
import { AutoPause } from "./modules/autoPause.js";
import { AutoSwitch } from "./modules/autoSwitch.js";
import { WindowFilter } from "./modules/windowFilter.js";

import { debug } from "./modules/utils.js";

export default class WallpaperExtension extends Extension {
    enable() {
        globalThis.debug = debug;
        this._settings = this.getSettings("org.gnome.shell.extensions.gnome-wallpaper-engine");
        this._indicator = null;

        const shellMajorVersion = Number.parseInt(PACKAGE_VERSION, 10);
        const isWayland = Boolean(GLib.getenv("WAYLAND_DISPLAY"));
        const nativeBuildDir = shellMajorVersion >= 50 && isWayland
            ? findNativeBuildDir(this.path)
            : null;

        if (nativeBuildDir) {
            console.log(`[WallpaperExtension] Using native DMA-BUF renderer from ${nativeBuildDir}`);
            this._windowFilter = null;
            this._wallpaper = new NativeWallpaper(this, nativeBuildDir);
        } else {
            this._mpvExists = GLib.find_program_in_path("mpv");
            this._ffmpegExists = GLib.find_program_in_path("ffmpeg");

            const missing = [];
            if (!this._mpvExists) missing.push("'mpv'");
            if (!this._ffmpegExists) missing.push("'ffmpeg'");
            if (missing.length > 0) {
                const msg = "Error: Missing dependencies: " + missing.join(" and ");
                Main.notify("Gnome Live Wallpaper", msg);
                return;
            }

            console.log("[WallpaperExtension] Native build not found; falling back to mpv renderer");
            this._windowFilter = new WindowFilter();
            this._windowFilter.enable();
            const WallpaperRenderer = shellMajorVersion >= 50
                ? Gnome50Wallpaper
                : LegacyWallpaper;
            this._wallpaper = new WallpaperRenderer(this, this._windowFilter);
        }

        this._autoSwitch = new AutoSwitch(this._settings, this._wallpaper);
        this._autoSwitch.start();

        this._indicatorSignalId = this._settings.connect(
            "changed::show-indicator",
            () => this._updateIndicatorVisibility()
        );
        this._updateIndicatorVisibility();

        this._settingsSignalId = this._settings.connect(
            "changed::current-wallpaper",
            () => this._wallpaper.start()
        );

        this._autoStartTimeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 500, () => {
            if (
                this._settings.get_boolean("autostart") &&
                this._settings.get_string("current-wallpaper") !== ""
            ) {
                this._wallpaper.start();
            }
            return GLib.SOURCE_REMOVE;
        });

        this._autoPause = new AutoPause(this, this._wallpaper);
        this._autoPause.start();
    }

    _updateIndicatorVisibility() {
        const show = this._settings.get_boolean("show-indicator");

        if (show && !this._indicator) {
            this._indicator = new Indicator(this);
            Main.panel.addToStatusArea(this.uuid, this._indicator);
        } else if (!show && this._indicator) {
            this._indicator.destroy();
            this._indicator = null;
        }
    }

    disable() {
        if (this._autoStartTimeoutId) {
            GLib.source_remove(this._autoStartTimeoutId);
            this._autoStartTimeoutId = null;
        }

        if (this._settingsSignalId) {
            this._settings.disconnect(this._settingsSignalId);
            this._settingsSignalId = null;
        }

        if (this._indicatorSignalId) {
            this._settings.disconnect(this._indicatorSignalId);
            this._indicatorSignalId = null;
        }

        if (this._wallpaper) {
            this._wallpaper.destroy();
            this._wallpaper = null;
        }

        if (this._windowFilter) {
            this._windowFilter.disable();
            this._windowFilter = null;
        }

        if (this._indicator) {
            this._indicator.destroy();
            this._indicator = null;
        }

        if (this._autoPause) {
            this._autoPause.stop();
            this._autoPause = null;
        }

        if (this._autoSwitch) {
            this._autoSwitch.destroy();
            this._autoSwitch = null;
        }

        this._settings = null;
    }
}
