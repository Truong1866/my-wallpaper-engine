import Clutter from "gi://Clutter";
import * as Main from "resource:///org/gnome/shell/ui/main.js";

/**
 * Normalizes GNOME Shell monitors into an immutable topology snapshot.
 */
export function getMonitorTopology(monitors, primaryIndex) {
    return monitors.map((m, index) => ({
        index,
        x: m.x,
        y: m.y,
        width: m.width,
        height: m.height,
        scale: m.geometry_scale ?? 1,
        isPrimary: index === primaryIndex,
    }));
}

/**
 * Manages one Clutter.Actor per monitor inside Main.layoutManager._backgroundGroup,
 * all sharing a single GweRenderer.DmaBufContent (one decoder, one shared CoglTexture).
 */
export class MonitorManager {
    constructor(content) {
        this._content = content;
        this._actors = [];
        this._visible = false;

        this._monitorsChangedId = Main.layoutManager.connect(
            "monitors-changed",
            () => this.rebuild()
        );

        this.rebuild();
    }

    getTopology() {
        return getMonitorTopology(
            Main.layoutManager.monitors,
            Main.layoutManager.primaryIndex
        );
    }

    rebuild() {
        this._destroyActors();

        const backgroundGroup = Main.layoutManager._backgroundGroup;
        if (!backgroundGroup || !this._content) {
            return;
        }

        const topology = this.getTopology();
        for (const mon of topology) {
            const actor = new Clutter.Actor({
                name: `gwe-native-bg-monitor-${mon.index}`,
                x: mon.x,
                y: mon.y,
                width: mon.width,
                height: mon.height,
                reactive: false,
                clip_to_allocation: true,
                visible: this._visible,
                content: this._content,
            });
            backgroundGroup.add_child(actor);
            this._actors.push(actor);
        }
    }

    setVisible(visible) {
        this._visible = Boolean(visible);
        for (const actor of this._actors) {
            actor.visible = this._visible;
        }
    }

    _destroyActors() {
        for (const actor of this._actors) {
            actor.content = null;
            actor.destroy();
        }
        this._actors = [];
    }

    destroy() {
        if (this._monitorsChangedId) {
            Main.layoutManager.disconnect(this._monitorsChangedId);
            this._monitorsChangedId = null;
        }
        this._destroyActors();
        this._content = null;
    }
}
