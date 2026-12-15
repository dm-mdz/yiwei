// SPDX-License-Identifier: Apache-2.0
//
// Yiwei Candidate Style — GNOME Shell 45-51 companion extension.
// Coordinates IBus candidate popup light/dark brand styling, native top-bar
// tray indicator (left-click panel / right-click menu), active-monitor bottom-center
// voice capsule & click-to-copy card, and desktop floating voice orb.

import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';
import * as IBusManager from 'resource:///org/gnome/shell/misc/ibusManager.js';
import * as Keyboard from 'resource:///org/gnome/shell/ui/status/keyboard.js';
import {YiweiCtlClient} from './ctl.js';
import {YiweiFloatingOrb} from './orb.js';
import {YiweiTrayController} from './tray.js';
import {YiweiVoiceBar} from './voicebar.js';

const EXTENSION_UUID = 'yiwei-candidate-style@yiwei.im';
const ACTIVE_MARKER_NAME = 'yiwei-gnome-ext.active';
const INTERFACE_SCHEMA = 'org.gnome.desktop.interface';
const YIWEI_INPUT_TYPE = 'ibus';
const YIWEI_INPUT_ID = 'yiwei';

const CLASS_ROOT = 'yiwei-candidate-popup';
const CLASS_LIGHT = 'yiwei-candidate-light';
const CLASS_DARK = 'yiwei-candidate-dark';

const TEXT_ENCODER = new TextEncoder();

function resolveActiveMarkerPath() {
    const runDir = GLib.getenv('XDG_RUNTIME_DIR');
    if (runDir && runDir.startsWith('/'))
        return GLib.build_filenamev([runDir, ACTIVE_MARKER_NAME]);
    let uid = 0;
    try {
        uid = new Gio.Credentials().get_unix_user();
    } catch (_e) {
        return null;
    }
    return `/run/user/${uid}/${ACTIVE_MARKER_NAME}`;
}

export default class YiweiCandidateStyleExtension extends Extension {
    enable() {
        this._disabled = false;
        this._interfaceSchema = null;
        this._interfaceSettings = null;
        this._settingsSignalIds = [];
        this._inputSourceManager = null;
        this._inputSourceSignalId = 0;
        this._ibusManager = null;
        this._ibusReadySignalId = 0;

        this._ctl = null;
        this._tray = null;
        this._voiceBar = null;
        this._floatingOrb = null;
        this._activeMarkerPath = null;

        this._initThemeMonitor();

        this._inputSourceManager = Keyboard.getInputSourceManager();
        if (this._inputSourceManager) {
            this._inputSourceSignalId = this._inputSourceManager.connect(
                'current-source-changed',
                () => this._syncPopupStyle()
            );
        }

        this._ibusManager = IBusManager.getIBusManager();
        if (this._ibusManager) {
            this._ibusReadySignalId = this._ibusManager.connect(
                'ready',
                () => this._syncPopupStyle()
            );
        }

        // 1. Candidate popup brand styling
        this._syncPopupStyle();
        const isDark = this._isDarkTheme();

        // 2. Shared non-blocking 0600 UDS client
        this._ctl = new YiweiCtlClient({isDestroyed: () => this._disabled});

        // 3. Native top-bar reed-ear tray button (left-click panel / right-click menu)
        this._tray = new YiweiTrayController(this._ctl, this.path);
        this._tray.setDarkTheme(isDark);
        this._tray.enable();

        // 4. Bottom-center 1:1 black-gold voice capsule & click-to-copy card
        this._voiceBar = new YiweiVoiceBar(this._ctl);
        this._voiceBar.setDarkTheme(isDark);
        this._voiceBar.enable();

        // 5. Desktop floating voice orb + single FileMonitor dispatching state to orb/voicebar/tray
        this._floatingOrb = new YiweiFloatingOrb({
            ctl: this._ctl,
            onStateUpdated: state => this._onSharedStateUpdated(state),
        });
        this._floatingOrb.setDarkTheme(isDark);
        this._floatingOrb.enable();

        // 6. Atomically publish 0600 active marker so yiwei_tray suppresses SNI & GTK4 fallback
        this._writeActiveMarker();
    }

    disable() {
        this._disabled = true;

        // First unlink active marker so yiwei_tray restores SNI/GTK4 fallback immediately
        this._removeActiveMarker();

        if (this._floatingOrb) {
            this._floatingOrb.destroy();
            this._floatingOrb = null;
        }

        if (this._voiceBar) {
            this._voiceBar.destroy();
            this._voiceBar = null;
        }

        if (this._tray) {
            this._tray.destroy();
            this._tray = null;
        }

        if (this._ctl) {
            this._ctl.destroy();
            this._ctl = null;
        }

        if (this._interfaceSettings) {
            for (const signalId of this._settingsSignalIds)
                this._interfaceSettings.disconnect(signalId);
        }
        this._settingsSignalIds = [];
        this._interfaceSettings = null;
        this._interfaceSchema = null;

        if (this._inputSourceManager && this._inputSourceSignalId)
            this._inputSourceManager.disconnect(this._inputSourceSignalId);
        this._inputSourceSignalId = 0;
        this._inputSourceManager = null;

        const popup = this._getCandidatePopup();
        this._clearPopupStyle(popup);

        if (this._ibusManager && this._ibusReadySignalId)
            this._ibusManager.disconnect(this._ibusReadySignalId);
        this._ibusReadySignalId = 0;
        this._ibusManager = null;
    }

    _onSharedStateUpdated(state) {
        if (this._disabled)
            return;
        if (this._tray)
            this._tray.applyState(state);
        if (this._voiceBar)
            this._voiceBar.applyState(state);
    }

    _writeActiveMarker() {
        const markerPath = resolveActiveMarkerPath();
        if (!markerPath)
            return;

        let pid = 0;
        try {
            pid = new Gio.Credentials().get_unix_pid();
        } catch (_e) {
            return;
        }
        if (!Number.isFinite(pid) || pid <= 0)
            return;

        const payload = `${JSON.stringify({
            pid: Math.trunc(pid),
            ts: Math.floor(Date.now() / 1000),
            uuid: this.uuid || EXTENSION_UUID,
        })}\n`;

        const tmpPath = `${markerPath}.tmp.${Math.trunc(pid)}.${GLib.get_monotonic_time()}`;
        const tmpFile = Gio.File.new_for_path(tmpPath);
        const dstFile = Gio.File.new_for_path(markerPath);

        try {
            const stream = tmpFile.replace(
                null,
                false,
                Gio.FileCreateFlags.PRIVATE | Gio.FileCreateFlags.REPLACE_DESTINATION,
                null
            );
            try {
                stream.write_all(TEXT_ENCODER.encode(payload), null);
                stream.flush(null);
            } finally {
                stream.close(null);
            }
            try {
                tmpFile.set_attribute_uint32(
                    'unix::mode',
                    0o600,
                    Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS,
                    null
                );
            } catch (_e) {
                // PRIVATE creation flag already applies 0600 on POSIX
            }
            tmpFile.move(
                dstFile,
                Gio.FileCopyFlags.OVERWRITE | Gio.FileCopyFlags.NOFOLLOW_SYMLINKS,
                null,
                null
            );
            this._activeMarkerPath = markerPath;
        } catch (_e) {
            try {
                GLib.unlink(tmpPath);
            } catch (_e2) {
                // Ignore cleanup failure
            }
        }
    }

    _removeActiveMarker() {
        const path = this._activeMarkerPath || resolveActiveMarkerPath();
        this._activeMarkerPath = null;
        if (!path)
            return;
        try {
            GLib.unlink(path);
        } catch (_e) {
            // Ignore if already removed
        }
    }

    _initThemeMonitor() {
        const schemaSource = Gio.SettingsSchemaSource.get_default();
        const schema = schemaSource
            ? schemaSource.lookup(INTERFACE_SCHEMA, true)
            : null;
        if (!schema)
            return;

        this._interfaceSchema = schema;
        this._interfaceSettings = new Gio.Settings({schema_id: INTERFACE_SCHEMA});
        if (schema.has_key('color-scheme')) {
            this._settingsSignalIds.push(
                this._interfaceSettings.connect(
                    'changed::color-scheme',
                    () => this._syncPopupStyle()
                )
            );
        }
        if (schema.has_key('gtk-theme')) {
            this._settingsSignalIds.push(
                this._interfaceSettings.connect(
                    'changed::gtk-theme',
                    () => this._syncPopupStyle()
                )
            );
        }
    }

    _isYiweiActive() {
        const src = this._inputSourceManager?.currentSource ?? null;
        return Boolean(
            src &&
            src.type === YIWEI_INPUT_TYPE &&
            src.id === YIWEI_INPUT_ID
        );
    }

    _isDarkTheme() {
        if (!this._interfaceSettings)
            return false;

        const schema = this._interfaceSchema;
        if (schema && schema.has_key('color-scheme')) {
            const scheme = this._interfaceSettings.get_string('color-scheme');
            if (scheme === 'prefer-dark')
                return true;
            if (scheme === 'prefer-light')
                return false;
        }

        if (schema && schema.has_key('gtk-theme')) {
            const gtkTheme = this._interfaceSettings.get_string('gtk-theme');
            if (gtkTheme && gtkTheme.toLowerCase().includes('-dark'))
                return true;
        }

        return false;
    }

    _getCandidatePopup() {
        return this._ibusManager?._candidatePopup ?? null;
    }

    _clearPopupStyle(popup) {
        if (!popup)
            return;
        popup.remove_style_class_name(CLASS_ROOT);
        popup.remove_style_class_name(CLASS_LIGHT);
        popup.remove_style_class_name(CLASS_DARK);
    }

    _syncPopupStyle() {
        const isDark = this._isDarkTheme();
        if (this._floatingOrb)
            this._floatingOrb.setDarkTheme(isDark);
        if (this._voiceBar)
            this._voiceBar.setDarkTheme(isDark);
        if (this._tray)
            this._tray.setDarkTheme(isDark);

        const popup = this._getCandidatePopup();
        if (!popup)
            return;

        if (!this._isYiweiActive()) {
            this._clearPopupStyle(popup);
            return;
        }

        popup.add_style_class_name(CLASS_ROOT);
        if (isDark) {
            popup.remove_style_class_name(CLASS_LIGHT);
            popup.add_style_class_name(CLASS_DARK);
        } else {
            popup.remove_style_class_name(CLASS_DARK);
            popup.add_style_class_name(CLASS_LIGHT);
        }
    }
}
