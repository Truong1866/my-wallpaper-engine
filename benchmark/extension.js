import GLib from "gi://GLib";
import * as Main from "resource:///org/gnome/shell/ui/main.js";
import { Extension } from "resource:///org/gnome/shell/extensions/extension.js";

// A,<us>          : một khung mới của wallpaper đã tới gnome-shell
// P,<us>,<n>,<us> : stage vẽ xong, chứa n khung mới (cột cuối: giờ đến của khung mới nhất)
export default class Probe extends Extension {
    enable() {
        this._lines = [];
        this._pending = 0;
        this._last = 0;
        this._target = null;
        this._signal = 0;
        this._paintId = global.stage.connect("after-paint", () => {
            if (!this._pending) return;
            this._lines.push(`P,${GLib.get_monotonic_time()},${this._pending},${this._last}`);
            this._pending = 0;
        });
        this._attach();
        this._pollId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 20, () => {
            this._attach();
            return GLib.SOURCE_CONTINUE;
        });
    }

    _find() {
        const state = (uuid) => Main.extensionManager.lookup(uuid)?.stateObj?._wallpaper;
        const client = state("native-wallpaper")?._client;
        if (client) return [client, "frame-received", 0];
        const actor = state("gnome-wallpaper-engine@gjs.com")?._sourceActor;
        // 'damaged' có thể phát nhiều lần cho cùng một buffer -> gộp trong 1 ms
        if (actor) return [actor, "damaged", 1000];
        return [null, null, 0];
    }

    _attach() {
        const [target, signal, mergeUs] = this._find();
        if (target === this._target) return;
        this._detach();
        if (!target) return;
        this._target = target;
        this._signal = target.connect(signal, () => {
            const now = GLib.get_monotonic_time();
            if (now - this._last < mergeUs) return;
            this._last = now;
            this._pending++;
            this._lines.push(`A,${now}`);
        });
    }

    _detach() {
        try {
            if (this._target && this._signal) this._target.disconnect(this._signal);
        } catch (_) {
            // actor mpv cũ có thể đã bị hủy
        }
        this._target = null;
        this._signal = 0;
    }

    disable() {
        if (this._pollId) {
            GLib.source_remove(this._pollId);
            this._pollId = 0;
        }
        if (this._paintId) {
            global.stage.disconnect(this._paintId);
            this._paintId = 0;
        }
        this._detach();
        const path = GLib.build_filenamev([GLib.get_user_runtime_dir(), "gwe-bench-probe.csv"]);
        GLib.file_set_contents(path, this._lines.join("\n") + "\n");
        this._lines = [];
    }
}
