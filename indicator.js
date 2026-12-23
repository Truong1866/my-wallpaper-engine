import GObject from "gi://GObject";
import St from "gi://St";
import * as PanelMenu from "resource:///org/gnome/shell/ui/panelMenu.js";
import * as PopupMenu from "resource:///org/gnome/shell/ui/popupMenu.js";

const INTERVAL_PRESETS = [
    { label: "30 seconds", seconds: 30 },
    { label: "1 minute", seconds: 60 },
    { label: "5 minutes", seconds: 300 },
    { label: "15 minutes", seconds: 900 },
    { label: "30 minutes", seconds: 1800 },
    { label: "1 hour", seconds: 3600 },
];

export const Indicator = GObject.registerClass(
    class Indicator extends PanelMenu.Button {
        _init(extension) {
            super._init(0.0, "Wallpaper Engine");
            this._extension = extension;
            this._settings = extension._settings;
            this._signalIds = [];

            this.add_child(
                new St.Icon({
                    icon_name: "video-display-symbolic",
                    style_class: "system-status-icon",
                })
            );

            this._buildMenu();

            if (this._settings) {
                this._signalIds.push(
                    this._settings.connect("changed::auto-switch-enabled", () => this._syncState()),
                    this._settings.connect("changed::switch-interval-seconds", () => this._syncState())
                );
            }
        }

        _buildMenu() {
            this.menu.removeAll();

            const playItem = new PopupMenu.PopupMenuItem("Start Wallpaper");
            playItem.connect("activate", () => {
                this._extension._wallpaper.start();
            });
            this.menu.addMenuItem(playItem);

            const nextItem = new PopupMenu.PopupMenuItem("Next Wallpaper");
            nextItem.connect("activate", () => {
                this._extension._autoSwitch?.next();
            });
            this.menu.addMenuItem(nextItem);

            const stopItem = new PopupMenu.PopupMenuItem("Stop Wallpaper");
            stopItem.connect("activate", () => {
                this._extension._wallpaper.stop();
            });
            this.menu.addMenuItem(stopItem);

            this.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());

            this._autoSwitchItem = new PopupMenu.PopupSwitchMenuItem(
                "Auto Switch",
                this._settings ? this._settings.get_boolean("auto-switch-enabled") : false
            );
            this._autoSwitchItem.connect("toggled", (_item, state) => {
                this._settings?.set_boolean("auto-switch-enabled", state);
            });
            this.menu.addMenuItem(this._autoSwitchItem);

            this._intervalSubmenu = new PopupMenu.PopupSubMenuMenuItem("Switch Interval");
            this._intervalItems = [];
            for (const preset of INTERVAL_PRESETS) {
                const item = new PopupMenu.PopupMenuItem(preset.label);
                item.connect("activate", () => {
                    this._settings?.set_int("switch-interval-seconds", preset.seconds);
                    this._settings?.set_boolean("auto-switch-enabled", true);
                });
                this._intervalSubmenu.menu.addMenuItem(item);
                this._intervalItems.push({ item, seconds: preset.seconds });
            }
            this.menu.addMenuItem(this._intervalSubmenu);

            this.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());

            const prefsItem = new PopupMenu.PopupMenuItem("Settings");
            prefsItem.connect("activate", () => {
                this._extension.openPreferences();
            });
            this.menu.addMenuItem(prefsItem);

            this._syncState();
        }

        _syncState() {
            if (!this._settings) {
                return;
            }
            const enabled = this._settings.get_boolean("auto-switch-enabled");
            const currentSec = this._settings.get_int("switch-interval-seconds");

            if (this._autoSwitchItem) {
                this._autoSwitchItem.setToggleState(enabled);
            }
            if (this._intervalSubmenu) {
                this._intervalSubmenu.label.text = `Switch Interval (${this._formatSeconds(currentSec)})`;
            }
            for (const entry of this._intervalItems) {
                entry.item.setOrnament(
                    entry.seconds === currentSec
                        ? PopupMenu.Ornament.DOT
                        : PopupMenu.Ornament.NONE
                );
            }
        }

        _formatSeconds(sec) {
            if (sec >= 3600 && sec % 3600 === 0) {
                return `${sec / 3600}h`;
            }
            if (sec >= 60 && sec % 60 === 0) {
                return `${sec / 60}m`;
            }
            return `${sec}s`;
        }

        destroy() {
            if (this._settings) {
                for (const id of this._signalIds) {
                    this._settings.disconnect(id);
                }
            }
            this._signalIds = [];
            this._settings = null;
            this._extension = null;
            super.destroy();
        }
    }
);
