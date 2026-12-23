import Gio from "gi://Gio";
import GLib from "gi://GLib";

import { getBackgroundsDir } from "./utils.js";

const VIDEO_EXTENSIONS = [".mp4", ".mkv", ".webm", ".mov", ".avi", ".gif"];

function isVideoFilename(name) {
    if (!name || name.endsWith("-thumb.jpg")) {
        return false;
    }
    const lower = name.toLowerCase();
    return VIDEO_EXTENSIONS.some((ext) => lower.endsWith(ext));
}

export class AutoSwitch {
    constructor(settings, wallpaper) {
        this._settings = settings;
        this._wallpaper = wallpaper;
        this._timeoutId = null;

        this._enabledSignalId = this._settings.connect(
            "changed::auto-switch-enabled",
            () => this._resetTimer()
        );
        this._intervalSignalId = this._settings.connect(
            "changed::switch-interval-seconds",
            () => this._resetTimer()
        );
        this._currentSignalId = this._settings.connect(
            "changed::current-wallpaper",
            () => this._resetTimer()
        );
    }

    start() {
        this._resetTimer();
    }

    stop() {
        if (this._timeoutId) {
            GLib.source_remove(this._timeoutId);
            this._timeoutId = null;
        }
    }

    listWallpapers() {
        const bgDir = getBackgroundsDir();
        const dir = Gio.File.new_for_path(bgDir);
        if (!dir.query_exists(null)) {
            return [];
        }

        const items = [];
        let enumerator = null;
        try {
            enumerator = dir.enumerate_children(
                "standard::name,standard::type",
                Gio.FileQueryInfoFlags.NONE,
                null
            );
            let info;
            while ((info = enumerator.next_file(null)) !== null) {
                if (info.get_file_type() !== Gio.FileType.REGULAR) {
                    continue;
                }
                const name = info.get_name();
                if (isVideoFilename(name)) {
                    items.push(name);
                }
            }
        } catch (e) {
            logError(e, "AutoSwitch: failed to enumerate backgrounds directory");
        } finally {
            if (enumerator) {
                try {
                    enumerator.close(null);
                } catch (_) {
                    // Ignore close error.
                }
            }
        }

        items.sort((a, b) => a.localeCompare(b));
        return items;
    }

    next() {
        const items = this.listWallpapers();
        if (items.length === 0) {
            return null;
        }

        const current = this._settings.get_string("current-wallpaper");
        if (items.length === 1) {
            if (current !== items[0]) {
                this._settings.set_string("current-wallpaper", items[0]);
            } else {
                this._wallpaper?.start();
            }
            return items[0];
        }

        const shuffle = this._settings.get_boolean("shuffle-playlist");
        let nextItem = items[0];
        if (shuffle) {
            const candidates = items.filter((name) => name !== current);
            const idx = Math.floor(Math.random() * candidates.length);
            nextItem = candidates[idx];
        } else {
            const currentIdx = items.indexOf(current);
            const nextIdx = currentIdx >= 0 ? (currentIdx + 1) % items.length : 0;
            nextItem = items[nextIdx];
        }

        this._settings.set_string("current-wallpaper", nextItem);
        return nextItem;
    }

    _resetTimer() {
        this.stop();

        if (!this._settings || !this._settings.get_boolean("auto-switch-enabled")) {
            return;
        }

        const rawInterval = this._settings.get_int("switch-interval-seconds");
        const intervalSeconds = Math.max(10, rawInterval);
        this._timeoutId = GLib.timeout_add_seconds(
            GLib.PRIORITY_DEFAULT,
            intervalSeconds,
            () => {
                this._timeoutId = null;
                this.next();
                return GLib.SOURCE_REMOVE;
            }
        );
    }

    destroy() {
        this.stop();
        if (this._settings) {
            if (this._enabledSignalId) {
                this._settings.disconnect(this._enabledSignalId);
                this._enabledSignalId = null;
            }
            if (this._intervalSignalId) {
                this._settings.disconnect(this._intervalSignalId);
                this._intervalSignalId = null;
            }
            if (this._currentSignalId) {
                this._settings.disconnect(this._currentSignalId);
                this._currentSignalId = null;
            }
            this._settings = null;
        }
        this._wallpaper = null;
    }
}
