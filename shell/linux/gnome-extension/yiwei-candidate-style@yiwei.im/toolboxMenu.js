// SPDX-License-Identifier: Apache-2.0
//
// Yiwei Orb Toolbox PopupMenu — GNOME Shell 45-51 native grouped PopupMenu
// with nested PopupSubMenuMenuItem cascades for quick tools & voice settings.
// Zero main-thread blocking, zero focus steal, safe destroy cleanup.

import Clutter from 'gi://Clutter';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import * as PopupMenu from 'resource:///org/gnome/shell/ui/popupMenu.js';

const VOICE_LANG_LABELS = [
    '中英自动',
    '仅中文',
    '仅英文',
];

export function formatCapHotkeyDisplay(rawHotkey) {
    if (typeof rawHotkey !== 'string' || !rawHotkey.trim())
        return 'Ctrl+Shift+A';

    const parts = rawHotkey.split('+').map(p => p.trim()).filter(Boolean);
    if (parts.length === 0)
        return 'Ctrl+Shift+A';

    let hasCtrl = false;
    let hasShift = false;
    let hasAlt = false;
    let hasSuper = false;
    const keys = [];

    for (const tok of parts) {
        const low = tok.toLowerCase();
        if (low === 'ctrl' || low === 'control') {
            hasCtrl = true;
        } else if (low === 'shift') {
            hasShift = true;
        } else if (low === 'alt' || low === 'option') {
            hasAlt = true;
        } else if (low === 'super' || low === 'meta' || low === 'cmd' || low === 'win') {
            hasSuper = true;
        } else if (tok.length === 1) {
            keys.push(tok.toUpperCase());
        } else {
            keys.push(tok.charAt(0).toUpperCase() + tok.slice(1));
        }
    }

    const ordered = [];
    if (hasCtrl)
        ordered.push('Ctrl');
    if (hasShift)
        ordered.push('Shift');
    if (hasAlt)
        ordered.push('Alt');
    if (hasSuper)
        ordered.push('Super');
    for (const k of keys)
        ordered.push(k);
    return ordered.length > 0 ? ordered.join('+') : 'Ctrl+Shift+A';
}

export class YiweiOrbToolboxMenu {
    constructor(opts = {}) {
        this._ctl = opts.ctl ?? null;
        this._anchorActor = opts.anchorActor ?? null;
        this._onBeforeCapture = (typeof opts.onBeforeCapture === 'function')
            ? opts.onBeforeCapture
            : null;
        this._onOpenStateChanged = (typeof opts.onOpenStateChanged === 'function')
            ? opts.onOpenStateChanged
            : null;

        this._destroyed = false;
        this._menu = null;
        this._menuManager = null;
        this._openSigId = 0;

        this._initMenu();
    }

    get isOpen() {
        return Boolean(!this._destroyed && this._menu && this._menu.isOpen);
    }

    _initMenu() {
        if (!this._anchorActor)
            return;

        this._menu = new PopupMenu.PopupMenu(this._anchorActor, 0.5, St.Side.BOTTOM);
        this._menu.actor.hide();
        Main.uiGroup.add_child(this._menu.actor);

        this._menuManager = new PopupMenu.PopupMenuManager(this._anchorActor);
        this._menuManager.addMenu(this._menu);

        this._openSigId = this._menu.connect('open-state-changed', (_m, isOpen) => {
            if (!this._destroyed && this._onOpenStateChanged) {
                try {
                    this._onOpenStateChanged(Boolean(isOpen));
                } catch (_e) {
                    // Keep GNOME Shell compositor resilient
                }
            }
        });
    }

    close(animate = false) {
        if (this._menu && this._menu.isOpen) {
            try {
                this._menu.close(Boolean(animate));
            } catch (_e) {
                // Ignore close race during teardown
            }
        }
    }

    openWithState(rawState) {
        if (this._destroyed || !this._menu)
            return;

        const st = this._normalizeState(rawState);
        this._menu.removeAll();

        // Group 1: 快捷工具
        this._menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem('快捷工具'));
        this._buildCaptureItem(st);

        // Group 2: 语音设置
        this._menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem('语音设置'));
        this._buildMicSubmenu(st);
        this._buildModelSubmenu(st);
        this._buildLangSubmenu(st);

        try {
            this._menu.open(true);
        } catch (_e) {
            // Keep compositor safe if anchor is hidden
        }
    }

    destroy() {
        if (this._destroyed)
            return;
        this._destroyed = true;

        if (this._menu && this._openSigId) {
            try {
                this._menu.disconnect(this._openSigId);
            } catch (_e) {
                // Ignore disconnect race
            }
            this._openSigId = 0;
        }

        this.close(false);

        if (this._menuManager && this._menu) {
            try {
                this._menuManager.removeMenu(this._menu);
            } catch (_e) {
                // Ignore if already removed
            }
        }
        this._menuManager = null;

        if (this._menu) {
            try {
                const actor = this._menu.actor;
                const parent = actor?.get_parent();
                if (parent)
                    parent.remove_child(actor);
            } catch (_e) {
                // Ignore parent detach failure
            }
            try {
                this._menu.destroy();
            } catch (_e) {
                // Ignore destroy race
            }
            this._menu = null;
        }

        this._anchorActor = null;
        this._ctl = null;
        this._onBeforeCapture = null;
        this._onOpenStateChanged = null;
    }

    _normalizeState(raw) {
        const src = (raw && typeof raw === 'object') ? raw : {};
        const voiceLang = (typeof src.voice_lang === 'number' && Number.isFinite(src.voice_lang))
            ? Math.trunc(src.voice_lang)
            : 0;
        const asrRaw = (typeof src.asr_model === 'string') ? src.asr_model.trim().toLowerCase() : 'auto';
        const asrModel = (asrRaw === 'qwen3' || asrRaw === 'sensevoice') ? asrRaw : 'auto';
        const remoteConfigured = Boolean(src.remote_configured);

        return {
            capEnabled: src.cap_enabled !== false,
            capHotkey: formatCapHotkeyDisplay(src.cap_hotkey),
            voiceLang: (voiceLang >= 0 && voiceLang <= 2) ? voiceLang : 0,
            micDev: (typeof src.mic_dev === 'string') ? src.mic_dev : '',
            mics: Array.isArray(src.mics) ? src.mics : [],
            asrModel,
            qwen3Ready: Boolean(src.qwen3_ready),
            sensevoiceReady: Boolean(src.sensevoice_ready),
            remoteConfigured,
            remoteEnabled: Boolean(remoteConfigured && src.remote_enabled),
            remoteLabel: (typeof src.remote_label === 'string' && src.remote_label.trim())
                ? src.remote_label.trim()
                : '远端语音服务',
        };
    }

    _buildCaptureItem(st) {
        const capItem = new PopupMenu.PopupMenuItem('截图');
        if (st.capHotkey) {
            const hkLabel = new St.Label({
                text: st.capHotkey,
                style_class: 'yiwei-toolbox-shortcut',
                x_expand: true,
                x_align: Clutter.ActorAlign.END,
                y_align: Clutter.ActorAlign.CENTER,
            });
            capItem.add_child(hkLabel);
        }
        capItem.connect('activate', () => {
            this.close(false);
            if (this._onBeforeCapture) {
                try {
                    this._onBeforeCapture();
                } catch (_e) {
                    // Ignore callback error
                }
            }
            this._sendCmd('capture');
        });
        this._menu.addMenuItem(capItem);
    }

    _buildMicSubmenu(st) {
        const micSub = new PopupMenu.PopupSubMenuMenuItem('输入麦克风');

        const autoItem = new PopupMenu.PopupMenuItem('自动（跟随系统）');
        autoItem.setOrnament(
            st.micDev === '' ? PopupMenu.Ornament.CHECK : PopupMenu.Ornament.NONE
        );
        autoItem.connect('activate', () => this._sendCmd('set-voice-mic'));
        micSub.menu.addMenuItem(autoItem);

        let foundCurrent = (st.micDev === '');
        for (const m of st.mics) {
            if (!m || typeof m.name !== 'string' || !m.name)
                continue;
            const micName = m.name;
            const label = m.default ? `${micName}（默认）` : micName;
            const item = new PopupMenu.PopupMenuItem(label);
            const selected = (st.micDev === micName);
            if (selected)
                foundCurrent = true;
            item.setOrnament(selected ? PopupMenu.Ornament.CHECK : PopupMenu.Ornament.NONE);
            item.connect('activate', () => this._sendCmd(`set-voice-mic ${micName}`));
            micSub.menu.addMenuItem(item);
        }

        if (st.micDev !== '' && !foundCurrent) {
            const offlineItem = new PopupMenu.PopupMenuItem(`${st.micDev}（未连接）`);
            offlineItem.setOrnament(PopupMenu.Ornament.CHECK);
            offlineItem.reactive = false;
            offlineItem.setSensitive(false);
            micSub.menu.addMenuItem(offlineItem);
        }

        this._menu.addMenuItem(micSub);
    }

    _buildModelSubmenu(st) {
        const modelSub = new PopupMenu.PopupSubMenuMenuItem('语音模型');

        modelSub.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem('本地离线模型'));

        const autoItem = new PopupMenu.PopupMenuItem('自动（默认偏好）');
        autoItem.setOrnament(
            (!st.remoteEnabled && st.asrModel === 'auto')
                ? PopupMenu.Ornament.CHECK
                : PopupMenu.Ornament.NONE
        );
        autoItem.connect('activate', () => this._sendCmd('set-asr-model auto'));
        modelSub.menu.addMenuItem(autoItem);

        const qwen3Label = st.qwen3Ready ? 'Qwen3-ASR（高精度）' : 'Qwen3-ASR（未下载）';
        const qwen3Item = new PopupMenu.PopupMenuItem(qwen3Label);
        qwen3Item.setOrnament(
            (!st.remoteEnabled && st.asrModel === 'qwen3')
                ? PopupMenu.Ornament.CHECK
                : PopupMenu.Ornament.NONE
        );
        if (!st.qwen3Ready) {
            qwen3Item.reactive = false;
            qwen3Item.setSensitive(false);
        } else {
            qwen3Item.connect('activate', () => this._sendCmd('set-asr-model qwen3'));
        }
        modelSub.menu.addMenuItem(qwen3Item);

        const svLabel = st.sensevoiceReady ? 'SenseVoice v2（快速轻量）' : 'SenseVoice v2（未下载）';
        const svItem = new PopupMenu.PopupMenuItem(svLabel);
        svItem.setOrnament(
            (!st.remoteEnabled && st.asrModel === 'sensevoice')
                ? PopupMenu.Ornament.CHECK
                : PopupMenu.Ornament.NONE
        );
        if (!st.sensevoiceReady) {
            svItem.reactive = false;
            svItem.setSensitive(false);
        } else {
            svItem.connect('activate', () => this._sendCmd('set-asr-model sensevoice'));
        }
        modelSub.menu.addMenuItem(svItem);

        modelSub.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem('远端 / 局域网语音服务'));

        if (st.remoteConfigured) {
            const remItem = new PopupMenu.PopupMenuItem(st.remoteLabel);
            remItem.setOrnament(
                st.remoteEnabled ? PopupMenu.Ornament.CHECK : PopupMenu.Ornament.NONE
            );
            remItem.connect('activate', () => this._sendCmd('set-asr-model remote'));
            modelSub.menu.addMenuItem(remItem);
        } else {
            const cfgRemItem = new PopupMenu.PopupMenuItem('配置远端语音服务…');
            cfgRemItem.connect('activate', () => this._sendCmd('panel-remote-asr'));
            modelSub.menu.addMenuItem(cfgRemItem);
        }

        modelSub.menu.addMenuItem(new PopupMenu.PopupSeparatorMenuItem());
        const manageItem = new PopupMenu.PopupMenuItem('管理模型与远端配置…');
        manageItem.connect('activate', () => this._sendCmd('panel-settings'));
        modelSub.menu.addMenuItem(manageItem);

        this._menu.addMenuItem(modelSub);
    }

    _buildLangSubmenu(st) {
        const langSub = new PopupMenu.PopupSubMenuMenuItem('识别语种');
        for (let idx = 0; idx < VOICE_LANG_LABELS.length; idx++) {
            const langIdx = idx;
            const item = new PopupMenu.PopupMenuItem(VOICE_LANG_LABELS[langIdx]);
            item.setOrnament(
                st.voiceLang === langIdx ? PopupMenu.Ornament.CHECK : PopupMenu.Ornament.NONE
            );
            item.connect('activate', () => this._sendCmd(`set-voice-lang ${langIdx}`));
            langSub.menu.addMenuItem(item);
        }
        this._menu.addMenuItem(langSub);
    }

    _sendCmd(cmd) {
        if (!this._destroyed && this._ctl)
            this._ctl.send(cmd);
    }
}
