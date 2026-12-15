// SPDX-License-Identifier: Apache-2.0
//
// Yiwei Native Top-Bar Tray Indicator — GNOME Shell 45-51 PanelMenu.Button.
// Single reed-ear symbolic icon with 18x18 Cairo status badge overlay.
// Left-click / touch opens 312px settings panel directly (never opens dropdown menu);
// Right-click opens native PopupMenu; Middle-click toggles voice input.

import Cairo from 'gi://cairo';
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as PanelMenu from 'resource:///org/gnome/shell/ui/panelMenu.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';
import {getYiweiDataDir} from './ctl.js';

const STATUS_AREA_ROLE = 'yiwei-tray';
const ICON_SYMBOLIC_NAME = 'yiwei-tray-symbolic';
const ICON_SYMBOLIC_FILE = 'yiwei-tray-symbolic.svg';
const BADGE_SIZE = 18;

const LANG_ZH = 1;
const LANG_EN = 2;

const VST_REC = 1;

const BADGE_NONE = 0;
const BADGE_RECORDING = 1;
const BADGE_UPDATE_BLUE = 2;
const BADGE_SECURITY_RED = 3;

// Brand colors strictly aligned with shell/common/yw_shell_brand.h
const COL_REED_GOLD = [0xF2 / 255, 0xB7 / 255, 0x05 / 255];         // #F2B705
const COL_ALERT_RED = [0xC2 / 255, 0x4A / 255, 0x32 / 255];         // #C24A32
const COL_ALERT_RED_DARK = [0xE0 / 255, 0x66 / 255, 0x52 / 255];    // #E06652
const COL_UPDATE_BLUE = [0x2B / 255, 0x6E / 255, 0xF2 / 255];       // #2B6EF2
const COL_UPDATE_BLUE_DARK = [0x4D / 255, 0x8B / 255, 0xFF / 255];  // #4D8BFF

function parseHexRgb(hexStr) {
    if (typeof hexStr !== 'string')
        return null;
    const m = /^#([0-9a-fA-F]{6})$/.exec(hexStr.trim());
    if (!m)
        return null;
    const val = parseInt(m[1], 16);
    return [
        ((val >> 16) & 0xFF) / 255,
        ((val >> 8) & 0xFF) / 255,
        (val & 0xFF) / 255,
    ];
}

function resolveSymbolicGIcon(extensionDir) {
    const candidates = [];
    if (extensionDir)
        candidates.push(GLib.build_filenamev([extensionDir, ICON_SYMBOLIC_FILE]));

    const xdgData = GLib.getenv('XDG_DATA_HOME');
    if (xdgData && xdgData.startsWith('/'))
        candidates.push(GLib.build_filenamev([xdgData, 'yiwei', 'icons', ICON_SYMBOLIC_FILE]));

    candidates.push(GLib.build_filenamev([getYiweiDataDir(), 'icons', ICON_SYMBOLIC_FILE]));
    candidates.push(GLib.build_filenamev([
        GLib.get_home_dir(), '.local', 'share', 'yiwei', 'icons', ICON_SYMBOLIC_FILE,
    ]));

    for (const path of candidates) {
        try {
            if (GLib.file_test(path, GLib.FileTest.IS_REGULAR))
                return Gio.FileIcon.new(Gio.File.new_for_path(path));
        } catch (_e) {
            // Try next candidate
        }
    }
    return null;
}

const YiweiTrayButton = GObject.registerClass(
class YiweiTrayButton extends PanelMenu.Button {
    _init(ctlClient, extensionDir) {
        super._init(0.5, '一苇', false);
        this.add_style_class_name('yiwei-tray-button');

        // GNOME Shell 49/50+ PanelMenu.Button installs a Clutter.ClickGesture that
        // intercepts primary clicks before vfunc_event and unconditionally opens this.menu.
        // Disable & remove it so left-click opens the 312px panel and only right-click opens menu.
        if (this._clickGesture) {
            this._clickGesture.set_enabled(false);
            try {
                this.remove_action(this._clickGesture);
            } catch (_e) {
                // Keep disabled if remove_action is unavailable
            }
        }

        this._ctl = ctlClient;
        this._extDir = extensionDir || '';
        this._destroyed = false;
        this._darkTheme = false;

        this._lang = LANG_ZH;
        this._voiceState = 0;
        this._recording = false;
        this._badgePrimary = BADGE_NONE;
        this._badgeDotHex = '';

        this._menuOpenSigId = 0;
        this._badgeRepaintSigId = 0;

        this._buildIconAndBadge();
        this._buildContextMenu();
    }

    _buildIconAndBadge() {
        this._iconContainer = new St.Widget({
            style_class: 'yiwei-tray-icon-box',
            layout_manager: new Clutter.BinLayout(),
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.CENTER,
            width: BADGE_SIZE,
            height: BADGE_SIZE,
        });

        const iconProps = {
            style_class: 'system-status-icon yiwei-tray-icon',
            icon_size: 16,
            width: 16,
            height: 16,
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.CENTER,
        };
        const gicon = resolveSymbolicGIcon(this._extDir);
        if (gicon)
            iconProps.gicon = gicon;
        else
            iconProps.icon_name = ICON_SYMBOLIC_NAME;

        this._icon = new St.Icon(iconProps);
        this._iconContainer.add_child(this._icon);

        this._badgeArea = new St.DrawingArea({
            style_class: 'yiwei-tray-badge',
            reactive: false,
            width: BADGE_SIZE,
            height: BADGE_SIZE,
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.CENTER,
        });
        this._badgeRepaintSigId = this._badgeArea.connect(
            'repaint',
            area => this._paintBadge(area)
        );
        this._iconContainer.add_child(this._badgeArea);

        this.add_child(this._iconContainer);
    }

    _buildContextMenu() {
        this._langItem = new PopupMenu.PopupMenuItem(this._langLabel());
        this._langItem.connect('activate', () => this._sendCmd('toggle-lang'));
        this.menu.addMenuItem(this._langItem);

        this._voiceItem = new PopupMenu.PopupMenuItem(this._voiceLabel());
        this._voiceItem.connect('activate', () => this._sendCmd('voice-toggle'));
        this.menu.addMenuItem(this._voiceItem);

        this.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());

        this._settingsItem = new PopupMenu.PopupMenuItem('打开一苇设置');
        this._settingsItem.connect('activate', () => this._sendCmd('panel-settings'));
        this.menu.addMenuItem(this._settingsItem);

        this._toolboxItem = new PopupMenu.PopupMenuItem('工具箱与互联');
        this._toolboxItem.connect('activate', () => this._sendCmd('panel-toolbox'));
        this.menu.addMenuItem(this._toolboxItem);

        this.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());

        this._restartItem = new PopupMenu.PopupMenuItem('重启一苇');
        this._restartItem.connect('activate', () => this._sendCmd('restart'));
        this.menu.addMenuItem(this._restartItem);

        this._quitItem = new PopupMenu.PopupMenuItem('退出一苇');
        this._quitItem.connect('activate', () => this._sendCmd('quit'));
        this.menu.addMenuItem(this._quitItem);

        this._menuOpenSigId = this.menu.connect('open-state-changed', (_menu, isOpen) => {
            if (isOpen && !this._destroyed)
                this._refreshMenuLabels();
        });
    }

    // Strictly split mouse & touch events:
    // Left-click / touch release -> direct panel toggle (never open dropdown menu)
    // Right-click -> native PopupMenu
    // Middle-click -> voice-toggle
    vfunc_event(event) {
        if (this._destroyed)
            return Clutter.EVENT_PROPAGATE;

        const etype = event.type();
        if (etype === Clutter.EventType.BUTTON_PRESS) {
            const btn = event.get_button();
            if (btn === Clutter.BUTTON_PRIMARY) {
                if (this.menu?.isOpen)
                    this.menu.close(false);
                this._sendCmd('panel');
                return Clutter.EVENT_STOP;
            }
            if (btn === Clutter.BUTTON_SECONDARY) {
                this._refreshMenuLabels();
                if (this.menu)
                    this.menu.toggle();
                return Clutter.EVENT_STOP;
            }
            if (btn === Clutter.BUTTON_MIDDLE) {
                if (this.menu?.isOpen)
                    this.menu.close(false);
                this._sendCmd('voice-toggle');
                return Clutter.EVENT_STOP;
            }
            return Clutter.EVENT_PROPAGATE;
        }

        if (etype === Clutter.EventType.TOUCH_BEGIN)
            return Clutter.EVENT_STOP;

        if (etype === Clutter.EventType.TOUCH_END) {
            if (this.menu?.isOpen)
                this.menu.close(false);
            this._sendCmd('panel');
            return Clutter.EVENT_STOP;
        }

        return Clutter.EVENT_PROPAGATE;
    }

    _sendCmd(cmd) {
        if (!this._destroyed && this._ctl)
            this._ctl.send(cmd);
    }

    _langLabel() {
        return (this._lang === LANG_EN)
            ? '当前：英文（点击切中文）'
            : '当前：中文（点击切英文）';
    }

    _voiceLabel() {
        return (this._recording || this._voiceState === VST_REC)
            ? '停止语音输入'
            : '开始语音输入';
    }

    _refreshMenuLabels() {
        if (this._langItem?.label)
            this._langItem.label.text = this._langLabel();
        if (this._voiceItem?.label)
            this._voiceItem.label.text = this._voiceLabel();
    }

    setDarkTheme(isDark) {
        this._darkTheme = Boolean(isDark);
        if (this._badgeArea && !this._destroyed)
            this._badgeArea.queue_repaint();
    }

    applyState(state) {
        if (this._destroyed)
            return;

        if (state && typeof state === 'object') {
            if (typeof state.lang === 'number' && Number.isFinite(state.lang))
                this._lang = (Math.trunc(state.lang) === LANG_EN) ? LANG_EN : LANG_ZH;

            if (typeof state.voice_state === 'number' && Number.isFinite(state.voice_state))
                this._voiceState = Math.trunc(state.voice_state);
            else if (state.recording === true)
                this._voiceState = VST_REC;
            else
                this._voiceState = 0;

            this._recording = Boolean(state.recording === true || this._voiceState === VST_REC);

            if (typeof state.badge_primary === 'number' && Number.isFinite(state.badge_primary)) {
                const raw = Math.trunc(state.badge_primary);
                this._badgePrimary = (raw >= BADGE_NONE && raw <= BADGE_SECURITY_RED)
                    ? raw
                    : BADGE_NONE;
            } else {
                this._badgePrimary = this._recording ? BADGE_RECORDING : BADGE_NONE;
            }

            this._badgeDotHex = (typeof state.badge_dot_hex === 'string')
                ? state.badge_dot_hex
                : '';
        }

        this._refreshMenuLabels();
        if (this._badgeArea)
            this._badgeArea.queue_repaint();
    }

    _paintBadge(area) {
        const cr = area.get_context();
        try {
            const [surfW, surfH] = area.get_surface_size();
            if (surfW <= 0 || surfH <= 0)
                return;

            cr.save();
            cr.scale(surfW / BADGE_SIZE, surfH / BADGE_SIZE);

            // Strict priority: Security Red Dot > Recording 2px Gold Bar > Update Blue Dot
            const isSecRed = (this._badgePrimary === BADGE_SECURITY_RED);
            const isRecBar = !isSecRed && (this._badgePrimary === BADGE_RECORDING || this._recording);
            const isUpdBlue = !isSecRed && !isRecBar && (this._badgePrimary === BADGE_UPDATE_BLUE);

            if (isSecRed) {
                const rgb = parseHexRgb(this._badgeDotHex) ??
                    (this._darkTheme ? COL_ALERT_RED_DARK : COL_ALERT_RED);
                cr.newPath();
                cr.arc(14.5, 3.5, 2.6, 0, 2.0 * Math.PI);
                cr.setSourceRGBA(rgb[0], rgb[1], rgb[2], 1.0);
                cr.fill();
            } else if (isRecBar) {
                const bx = 2.0;
                const by = 15.5;
                const bw = 14.0;
                const bh = 2.0;
                const r = 1.0;
                cr.newPath();
                cr.arc(bx + bw - r, by + r, r, -Math.PI * 0.5, Math.PI * 0.5);
                cr.arc(bx + r, by + r, r, Math.PI * 0.5, Math.PI * 1.5);
                cr.closePath();
                cr.setSourceRGBA(COL_REED_GOLD[0], COL_REED_GOLD[1], COL_REED_GOLD[2], 1.0);
                cr.fill();
            } else if (isUpdBlue) {
                const rgb = parseHexRgb(this._badgeDotHex) ??
                    (this._darkTheme ? COL_UPDATE_BLUE_DARK : COL_UPDATE_BLUE);
                cr.newPath();
                cr.arc(14.5, 3.5, 2.6, 0, 2.0 * Math.PI);
                cr.setSourceRGBA(rgb[0], rgb[1], rgb[2], 1.0);
                cr.fill();
            }

            cr.restore();
        } finally {
            if (typeof cr.$dispose === 'function')
                cr.$dispose();
        }
    }

    destroy() {
        if (this._destroyed)
            return;
        this._destroyed = true;

        if (this._menuOpenSigId && this.menu) {
            this.menu.disconnect(this._menuOpenSigId);
            this._menuOpenSigId = 0;
        }
        if (this._badgeRepaintSigId && this._badgeArea) {
            this._badgeArea.disconnect(this._badgeRepaintSigId);
            this._badgeRepaintSigId = 0;
        }
        this._ctl = null;
        this._badgeArea = null;
        this._icon = null;
        this._iconContainer = null;
        this._langItem = null;
        this._voiceItem = null;
        this._settingsItem = null;
        this._toolboxItem = null;
        this._restartItem = null;
        this._quitItem = null;

        super.destroy();
    }
});

export class YiweiTrayController {
    constructor(ctlClient, extensionDir) {
        this._ctl = ctlClient;
        this._extDir = extensionDir || '';
        this._darkTheme = false;
        this._button = null;
        this._destroyed = false;
    }

    enable() {
        this._destroyed = false;
        if (Main.panel.statusArea[STATUS_AREA_ROLE]) {
            try {
                Main.panel.statusArea[STATUS_AREA_ROLE].destroy();
            } catch (_e) {
                // Ignore stale slot cleanup
            }
            delete Main.panel.statusArea[STATUS_AREA_ROLE];
        }
        this._button = new YiweiTrayButton(this._ctl, this._extDir);
        this._button.setDarkTheme(this._darkTheme);
        Main.panel.addToStatusArea(STATUS_AREA_ROLE, this._button, 0, 'right');
    }

    setDarkTheme(isDark) {
        this._darkTheme = Boolean(isDark);
        if (this._button && !this._destroyed)
            this._button.setDarkTheme(this._darkTheme);
    }

    applyState(state) {
        if (this._button && !this._destroyed)
            this._button.applyState(state);
    }

    destroy() {
        if (this._destroyed)
            return;
        this._destroyed = true;

        if (this._button) {
            try {
                this._button.destroy();
            } catch (_e) {
                // Ignore if already destroyed
            }
            this._button = null;
        }
        if (Main.panel.statusArea[STATUS_AREA_ROLE])
            delete Main.panel.statusArea[STATUS_AREA_ROLE];
        this._ctl = null;
    }
}
