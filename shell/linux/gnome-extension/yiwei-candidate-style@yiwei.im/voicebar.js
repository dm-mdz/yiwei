// SPDX-License-Identifier: Apache-2.0
//
// Yiwei Native Bottom-Center Voice Capsule & Click-to-Copy Card — GNOME Shell 45-51.
// 1:1 visual & behavioral parity with macOS reference and shell/win/yw_win_voice_bar.c.
// Anchored to active monitor work-area bottom-center (bottom inset 12px), zero shadows,
// zero white "正在聆听..." box when idle/pure listening, zero active timers when hidden or ASR.

import Cairo from 'gi://cairo';
import Clutter from 'gi://Clutter';
import GLib from 'gi://GLib';
import Pango from 'gi://Pango';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';

// ==================== Geometry & Timing Constants (1:1 yw_shell_voice_fsm.h) ====================

const PILL_W = 108;
const PILL_H = 38;
const BUBBLE_GAP = 6;
const ARROW_W = 12;
const ARROW_H = 6;
const BOTTOM_INSET = 12;
const WAVE_INTERVAL_MS = 33; // ~30fps envelope waveform
const DEFAULT_COPY_HIDE_MS = 2500;

const VST_IDLE = 0;
const VST_REC = 1;
const VST_ASR = 2;

const VBAR_MODE_REC = 1;
const VBAR_MODE_ASR = 2;
const VBAR_MODE_REC_BUBBLE = 6;

// Symmetric 4-bar weights & idle breath amplitudes (1:1 yw_win_voice_bar.c)
const BAR_WEIGHTS = [1.00, 0.88, 0.72, 0.56];
const BAR_BREATH = [1.70, 1.45, 1.15, 0.85];

// Brand colors (1:1 shell/common/yw_shell_brand.h & yw_win_voice_bar.c)
const COL_PILL_LIGHT = [28 / 255, 31 / 255, 38 / 255];      // #1C1F26 @ 0.95
const COL_PILL_DARK = [38 / 255, 41 / 255, 48 / 255];       // #262930 @ 0.96
const COL_REED_GOLD = [0xF2 / 255, 0xB7 / 255, 0x05 / 255]; // #F2B705
const COL_WHITE = [1.0, 1.0, 1.0];
const COL_BUB_LIGHT_BG = [1.0, 1.0, 1.0];                   // #FFFFFF
const COL_BUB_LIGHT_BD = [0xE3 / 255, 0xE3 / 255, 0xDE / 255]; // #E3E3DE
const COL_BUB_DARK_BG = [0x26 / 255, 0x2C / 255, 0x2F / 255];  // #262C2F
const COL_BUB_DARK_BD = [0x40 / 255, 0x47 / 255, 0x4B / 255];  // #40474B

function clampVal(v, lo, hi) {
    if (hi < lo)
        hi = lo;
    if (v < lo)
        return lo;
    return (v > hi) ? hi : v;
}

function makeVerticalBoxOpts(styleClass) {
    const opts = {style_class: styleClass};
    if ('orientation' in St.BoxLayout.prototype && Clutter.Orientation)
        opts.orientation = Clutter.Orientation.VERTICAL;
    else
        opts.vertical = true;
    return opts;
}

function roundedRectPath(cr, x, y, w, h, r) {
    const rad = Math.min(r, w * 0.5, h * 0.5);
    cr.newPath();
    cr.arc(x + w - rad, y + rad, rad, -Math.PI * 0.5, 0);
    cr.arc(x + w - rad, y + h - rad, rad, 0, Math.PI * 0.5);
    cr.arc(x + rad, y + h - rad, rad, Math.PI * 0.5, Math.PI);
    cr.arc(x + rad, y + rad, rad, Math.PI, Math.PI * 1.5);
    cr.closePath();
}

function drawWhiteMic(cr, cx, cy) {
    cr.save();
    cr.setSourceRGBA(COL_WHITE[0], COL_WHITE[1], COL_WHITE[2], 0.96);

    // Solid rounded capsule head (6.4 x 10.0 px, radius 3.2)
    roundedRectPath(cr, cx - 3.2, cy - 8.0, 6.4, 10.0, 3.2);
    cr.fill();

    // Lower U cradle arc (radius 5.4 centered at cy - 1.2)
    const arcY = cy - 1.2;
    const arcR = 5.4;
    cr.setLineWidth(1.6);
    cr.setLineCap(Cairo.LineCap.ROUND);
    cr.setLineJoin(Cairo.LineJoin.ROUND);
    cr.newPath();
    cr.arc(cx, arcY, arcR, 0, Math.PI);
    cr.stroke();

    // Vertical stem & horizontal base
    cr.newPath();
    cr.moveTo(cx, arcY + arcR);
    cr.lineTo(cx, cy + 7.0);
    cr.moveTo(cx - 3.0, cy + 7.0);
    cr.lineTo(cx + 3.0, cy + 7.0);
    cr.stroke();

    cr.restore();
}

export class YiweiVoiceBar {
    constructor(ctlClient) {
        this._ctl = ctlClient;
        this._destroyed = false;
        this._darkTheme = false;
        this._visible = false;

        // Current resolved view-model state
        this._voiceState = VST_IDLE;
        this._showPill = false;
        this._showBubble = false;
        this._pillText = '';
        this._bubbleText = '';
        this._actionLabel = '';
        this._copyVerified = false;
        this._copyFullText = '';

        // Optimistic local click-to-copy state
        this._localCopied = false;
        this._localCopiedText = '';
        this._lastToastKey = '';
        this._lockedMonitorIdx = -1;

        // 30fps envelope wave state (1:1 yw_win_voice_bar.c)
        this._targetAudioLevel = 0;
        this._smoothedEnv = 0;
        this._bars = [0, 0, 0, 0];
        this._waveTick = 0;

        // Timers & signals
        this._waveTimerId = 0;
        this._autoHideTimerId = 0;
        this._monitorsChangedId = 0;

        // Actors
        this._root = null;
        this._bubbleWrap = null;
        this._bubbleBox = null;
        this._bubbleDot = null;
        this._bubbleLabel = null;
        this._copyBtnLabel = null;
        this._arrowArea = null;
        this._pillContainer = null;
        this._pillCanvas = null;
        this._asrBox = null;
        this._asrDot = null;
        this._asrLabel = null;
    }

    enable() {
        this._destroyed = false;
        this._buildActors();
        this._monitorsChangedId = Main.layoutManager.connect(
            'monitors-changed',
            () => this._onMonitorsChanged()
        );
    }

    setDarkTheme(isDark) {
        this._darkTheme = Boolean(isDark);
        this._syncThemeClasses();
        if (this._visible) {
            if (this._pillCanvas)
                this._pillCanvas.queue_repaint();
            if (this._arrowArea)
                this._arrowArea.queue_repaint();
        }
    }

    applyState(state) {
        if (this._destroyed)
            return;

        const vm = this._parseViewModel(state);
        const prevVisible = this._visible;
        const prevVoice = this._voiceState;

        // Reset local copied flag when entering active voice, hiding, or receiving new copy text
        if (vm.showPill || !vm.showBubble || vm.copyFullText !== this._localCopiedText) {
            this._localCopied = false;
            this._localCopiedText = '';
        }

        const effectiveCopied = Boolean(vm.copyVerified || this._localCopied);
        let effectiveAction = vm.actionLabel;
        if (!vm.showPill && vm.showBubble && vm.copyFullText.length > 0)
            effectiveAction = effectiveCopied ? '已复制' : (effectiveAction || '点按复制');

        this._voiceState = vm.voiceState;
        this._showPill = vm.showPill;
        this._showBubble = vm.showBubble;
        this._pillText = vm.pillText;
        this._bubbleText = vm.bubbleText;
        this._actionLabel = effectiveAction;
        this._copyVerified = effectiveCopied;
        this._copyFullText = vm.copyFullText;

        const shouldShow = Boolean(this._showPill || (this._showBubble && this._bubbleText.length > 0));
        if (!shouldShow) {
            this._hideImmediate();
            return;
        }

        if (this._voiceState === VST_REC) {
            if (prevVoice !== VST_REC || !prevVisible) {
                this._bars = [0, 0, 0, 0];
                this._smoothedEnv = 0;
                this._waveTick = 0;
            }
            this._targetAudioLevel = vm.audioLevel;
        } else {
            this._targetAudioLevel = 0;
            this._smoothedEnv = 0;
            this._bars = [0, 0, 0, 0];
            this._waveTick = 0;
        }

        if (!prevVisible || this._lockedMonitorIdx < 0)
            this._lockedMonitorIdx = this._pickActiveMonitorIndex();

        this._visible = true;
        this._updateActorContent();
        this._syncWaveTimer();

        // Manage auto-hide timer for idle toasts / verified copied cards
        if (!this._showPill && this._showBubble) {
            const hideMs = effectiveCopied
                ? (vm.autoHideMs > 0 ? vm.autoHideMs : DEFAULT_COPY_HIDE_MS)
                : vm.autoHideMs;
            if (hideMs > 0) {
                const toastKey = `${this._bubbleText}|${effectiveCopied ? 1 : 0}|${hideMs}`;
                if (toastKey !== this._lastToastKey || !this._autoHideTimerId) {
                    this._lastToastKey = toastKey;
                    this._armAutoHide(hideMs);
                }
            } else {
                this._lastToastKey = '';
                this._stopAutoHideTimer();
            }
        } else {
            this._lastToastKey = '';
            this._stopAutoHideTimer();
        }

        this._layoutRoot();
    }

    destroy() {
        if (this._destroyed)
            return;
        this._destroyed = true;

        this._stopWaveTimer();
        this._stopAutoHideTimer();
        this._copyFullText = '';
        this._localCopiedText = '';

        if (this._monitorsChangedId) {
            Main.layoutManager.disconnect(this._monitorsChangedId);
            this._monitorsChangedId = 0;
        }

        if (this._root) {
            try {
                Main.layoutManager.removeChrome(this._root);
            } catch (_e) {
                // Ignore if already removed
            }
            try {
                const parent = this._root.get_parent();
                if (parent)
                    parent.remove_child(this._root);
            } catch (_e) {
                // Ignore
            }
            try {
                this._root.destroy();
            } catch (_e) {
                // Ignore
            }
            this._root = null;
        }

        this._bubbleWrap = null;
        this._bubbleBox = null;
        this._bubbleDot = null;
        this._bubbleLabel = null;
        this._copyBtnLabel = null;
        this._arrowArea = null;
        this._pillContainer = null;
        this._pillCanvas = null;
        this._asrBox = null;
        this._asrDot = null;
        this._asrLabel = null;
        this._ctl = null;
    }

    // ==================== ViewModel Parsing ====================

    _parseViewModel(state) {
        const out = {
            voiceState: VST_IDLE,
            audioLevel: 0,
            showPill: false,
            showBubble: false,
            pillText: '',
            bubbleText: '',
            actionLabel: '',
            copyVerified: false,
            autoHideMs: 0,
            copyFullText: '',
        };
        if (!state || typeof state !== 'object')
            return out;

        if (typeof state.voice_state === 'number' && Number.isFinite(state.voice_state)) {
            const raw = Math.trunc(state.voice_state);
            out.voiceState = (raw === VST_REC || raw === VST_ASR) ? raw : VST_IDLE;
        } else if (state.recording === true) {
            out.voiceState = VST_REC;
        } else if (state.asr === true) {
            out.voiceState = VST_ASR;
        }

        if (typeof state.audio_level === 'number' && Number.isFinite(state.audio_level))
            out.audioLevel = clampVal(state.audio_level, 0, 100);

        const vb = (state.vbar && typeof state.vbar === 'object') ? state.vbar : null;
        if (vb) {
            out.showPill = Boolean(vb.show_pill);
            out.showBubble = Boolean(vb.show_bubble);
            out.pillText = (typeof vb.pill_text === 'string') ? vb.pill_text : '';
            out.bubbleText = (typeof vb.bubble_text === 'string') ? vb.bubble_text : '';
            out.actionLabel = (typeof vb.action_label === 'string') ? vb.action_label : '';
            out.copyVerified = Boolean(vb.copy_verified);
            out.autoHideMs = (typeof vb.auto_hide_ms === 'number' && Number.isFinite(vb.auto_hide_ms))
                ? Math.max(0, Math.trunc(vb.auto_hide_ms))
                : 0;
            out.copyFullText = (typeof vb.copy_full_text === 'string') ? vb.copy_full_text : '';

            // Respect explicit vbar mode if voice_state wasn't populated
            if (typeof vb.mode === 'number' && Number.isFinite(vb.mode)) {
                const mode = Math.trunc(vb.mode);
                if (mode === VBAR_MODE_REC || mode === VBAR_MODE_REC_BUBBLE)
                    out.voiceState = VST_REC;
                else if (mode === VBAR_MODE_ASR)
                    out.voiceState = VST_ASR;
            }
            if (out.showPill && out.voiceState === VST_IDLE)
                out.voiceState = out.pillText ? VST_ASR : VST_REC;
        } else {
            // Graceful fallback when legacy orb_state.json has no vbar object:
            // strictly zero white "正在聆听..." box!
            if (out.voiceState === VST_REC) {
                out.showPill = true;
                out.showBubble = false;
            } else if (out.voiceState === VST_ASR) {
                out.showPill = true;
                out.showBubble = false;
                out.pillText = '转写中…';
            }
        }

        if (out.showPill && out.voiceState === VST_ASR && !out.pillText)
            out.pillText = '转写中…';

        return out;
    }

    // ==================== Actors Construction ====================

    _buildActors() {
        this._root = new St.BoxLayout(makeVerticalBoxOpts('yiwei-vbar-root'));
        this._root.reactive = false;
        this._root.x_align = Clutter.ActorAlign.CENTER;

        // 1. Upper bubble + centered 10x5 downward triangle wrapper
        this._bubbleWrap = new St.BoxLayout(makeVerticalBoxOpts('yiwei-vbar-bubble-wrap'));
        this._bubbleWrap.reactive = false;
        this._bubbleWrap.x_align = Clutter.ActorAlign.CENTER;

        this._bubbleBox = new St.BoxLayout({
            style_class: 'yiwei-vbar-bubble yiwei-vbar-bubble-light',
            reactive: true,
            track_hover: true,
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.CENTER,
        });
        this._bubbleBox.connect('button-press-event', (_a, ev) => this._onBubbleButtonPress(ev));
        this._bubbleBox.connect('touch-event', (_a, ev) => this._onBubbleTouch(ev));

        this._bubbleDot = new St.Widget({
            style_class: 'yiwei-vbar-bubble-dot',
            reactive: false,
            y_align: Clutter.ActorAlign.CENTER,
        });

        this._bubbleLabel = new St.Label({
            style_class: 'yiwei-vbar-bubble-text',
            text: '',
            y_align: Clutter.ActorAlign.CENTER,
        });
        this._bubbleLabel.clutter_text.single_line_mode = true;
        this._bubbleLabel.clutter_text.ellipsize = Pango.EllipsizeMode.END;

        this._copyBtnLabel = new St.Label({
            style_class: 'yiwei-vbar-copy-btn yiwei-vbar-copy-btn-light',
            text: '',
            reactive: false,
            y_align: Clutter.ActorAlign.CENTER,
        });
        this._copyBtnLabel.hide();

        this._bubbleBox.add_child(this._bubbleDot);
        this._bubbleBox.add_child(this._bubbleLabel);
        this._bubbleBox.add_child(this._copyBtnLabel);

        this._arrowArea = new St.DrawingArea({
            style_class: 'yiwei-vbar-arrow',
            reactive: false,
            width: ARROW_W,
            height: ARROW_H,
            x_align: Clutter.ActorAlign.CENTER,
        });
        this._arrowArea.connect('repaint', area => this._paintArrow(area));

        this._bubbleWrap.add_child(this._bubbleBox);
        this._bubbleWrap.add_child(this._arrowArea);
        this._bubbleWrap.hide();

        // 2. Lower 108x38 black-gold waveform / ASR pill
        this._pillContainer = new St.Widget({
            style_class: 'yiwei-vbar-pill-box',
            layout_manager: new Clutter.BinLayout(),
            reactive: true,
            track_hover: true,
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.CENTER,
            width: PILL_W,
            height: PILL_H,
        });
        this._pillContainer.connect('button-press-event', (_a, ev) => this._onPillButtonPress(ev));
        this._pillContainer.connect('touch-event', (_a, ev) => this._onPillTouch(ev));

        this._pillCanvas = new St.DrawingArea({
            style_class: 'yiwei-vbar-pill-canvas',
            reactive: false,
            x_expand: true,
            y_expand: true,
            width: PILL_W,
            height: PILL_H,
        });
        this._pillCanvas.connect('repaint', area => this._paintPill(area));

        this._asrBox = new St.BoxLayout({
            style_class: 'yiwei-vbar-asr-box',
            reactive: false,
            x_align: Clutter.ActorAlign.CENTER,
            y_align: Clutter.ActorAlign.CENTER,
        });
        this._asrDot = new St.Widget({
            style_class: 'yiwei-vbar-asr-dot',
            reactive: false,
            y_align: Clutter.ActorAlign.CENTER,
        });
        this._asrLabel = new St.Label({
            style_class: 'yiwei-vbar-asr-label',
            text: '转写中…',
            y_align: Clutter.ActorAlign.CENTER,
        });
        this._asrLabel.clutter_text.single_line_mode = true;
        this._asrBox.add_child(this._asrDot);
        this._asrBox.add_child(this._asrLabel);
        this._asrBox.hide();

        this._pillContainer.add_child(this._pillCanvas);
        this._pillContainer.add_child(this._asrBox);
        this._pillContainer.hide();

        this._root.add_child(this._bubbleWrap);
        this._root.add_child(this._pillContainer);
        this._root.hide();

        Main.layoutManager.addChrome(this._root, {
            affectsStruts: false,
            trackFullscreen: false,
        });
        this._syncThemeClasses();
    }

    _syncThemeClasses() {
        if (this._bubbleBox) {
            if (this._darkTheme) {
                this._bubbleBox.remove_style_class_name('yiwei-vbar-bubble-light');
                this._bubbleBox.add_style_class_name('yiwei-vbar-bubble-dark');
            } else {
                this._bubbleBox.remove_style_class_name('yiwei-vbar-bubble-dark');
                this._bubbleBox.add_style_class_name('yiwei-vbar-bubble-light');
            }
        }
        if (this._copyBtnLabel) {
            if (this._darkTheme) {
                this._copyBtnLabel.remove_style_class_name('yiwei-vbar-copy-btn-light');
                this._copyBtnLabel.add_style_class_name('yiwei-vbar-copy-btn-dark');
            } else {
                this._copyBtnLabel.remove_style_class_name('yiwei-vbar-copy-btn-dark');
                this._copyBtnLabel.add_style_class_name('yiwei-vbar-copy-btn-light');
            }
        }
    }

    _updateActorContent() {
        if (!this._root)
            return;

        // Bubble visibility & shape (34px with pill + 10x5 arrow vs 38px solo capsule)
        const showBub = Boolean(this._showBubble && this._bubbleText.length > 0);
        if (showBub) {
            this._bubbleLabel.text = this._bubbleText;
            if (this._showPill) {
                this._bubbleBox.remove_style_class_name('yiwei-vbar-bubble-solo');
                this._bubbleBox.add_style_class_name('yiwei-vbar-bubble-with-pill');
                this._arrowArea.set_height(BUBBLE_GAP);
                this._arrowArea.show();
                this._arrowArea.queue_repaint();
            } else {
                this._bubbleBox.remove_style_class_name('yiwei-vbar-bubble-with-pill');
                this._bubbleBox.add_style_class_name('yiwei-vbar-bubble-solo');
                this._arrowArea.hide();
            }

            if (!this._showPill && this._actionLabel.length > 0) {
                this._copyBtnLabel.text = this._actionLabel;
                if (this._copyVerified)
                    this._copyBtnLabel.add_style_class_name('yiwei-vbar-copy-btn-done');
                else
                    this._copyBtnLabel.remove_style_class_name('yiwei-vbar-copy-btn-done');
                this._copyBtnLabel.show();
            } else {
                this._copyBtnLabel.hide();
            }

            this._bubbleWrap.show();
        } else {
            this._bubbleWrap.hide();
            this._arrowArea.hide();
            this._copyBtnLabel.hide();
        }

        // Pill visibility & REC vs ASR mode
        if (this._showPill) {
            let pillW = PILL_W;
            if (this._voiceState === VST_ASR) {
                this._asrLabel.text = this._pillText || '转写中…';
                this._asrBox.show();
                const [, asrNatW] = this._asrBox.get_preferred_width(-1);
                pillW = Math.max(PILL_W, Math.ceil(asrNatW + 8));
            } else {
                this._asrBox.hide();
            }
            this._pillContainer.set_size(pillW, PILL_H);
            this._pillCanvas.set_size(pillW, PILL_H);
            this._pillContainer.show();
            this._pillCanvas.queue_repaint();
        } else {
            this._asrBox.hide();
            this._pillContainer.hide();
        }

        this._root.show();
    }

    // ==================== Active Monitor & Bottom-Center Anchoring ====================

    _pickActiveMonitorIndex() {
        const monitors = Main.layoutManager.monitors;
        if (!monitors || monitors.length === 0)
            return 0;

        try {
            const [px, py] = global.get_pointer();
            for (let i = 0; i < monitors.length; i++) {
                const m = monitors[i];
                if (px >= m.x && px < m.x + m.width && py >= m.y && py < m.y + m.height)
                    return i;
            }
        } catch (_e) {
            // Fall through to focusIndex / primaryIndex
        }

        const focusIdx = Main.layoutManager.focusIndex;
        if (typeof focusIdx === 'number' && focusIdx >= 0 && focusIdx < monitors.length)
            return focusIdx;

        const primaryIdx = Main.layoutManager.primaryIndex;
        if (typeof primaryIdx === 'number' && primaryIdx >= 0 && primaryIdx < monitors.length)
            return primaryIdx;

        return 0;
    }

    _getWorkArea(monIdx) {
        const monitors = Main.layoutManager.monitors;
        if (!monitors || monitors.length === 0)
            return {x: 0, y: 0, width: 1920, height: 1080};

        let idx = monIdx;
        if (idx < 0 || idx >= monitors.length)
            idx = this._pickActiveMonitorIndex();

        try {
            const work = Main.layoutManager.getWorkAreaForMonitor(idx);
            if (work && work.width > 0 && work.height > 0)
                return work;
        } catch (_e) {
            // Fall back to monitor rect
        }
        return monitors[idx] ?? monitors[0];
    }

    _layoutRoot() {
        if (!this._root || !this._visible)
            return;

        const work = this._getWorkArea(this._lockedMonitorIdx);
        const [, natW] = this._root.get_preferred_width(-1);
        const [, natH] = this._root.get_preferred_height(-1);
        const w = Math.max(PILL_W, Math.ceil(natW));
        const h = Math.max(PILL_H, Math.ceil(natH));

        const anchorX = work.x + work.width * 0.5;
        const anchorBottomY = work.y + work.height - BOTTOM_INSET;

        const x = Math.round(clampVal(anchorX - w * 0.5, work.x + 8, work.x + work.width - w - 8));
        const y = Math.round(clampVal(anchorBottomY - h, work.y + 8, work.y + work.height - h - 8));
        this._root.set_position(x, y);
    }

    _onMonitorsChanged() {
        if (this._destroyed)
            return;
        this._lockedMonitorIdx = this._pickActiveMonitorIndex();
        if (this._visible)
            this._layoutRoot();
    }

    // ==================== Cairo Drawing (1:1 Reference Parity) ====================

    _paintPill(area) {
        const cr = area.get_context();
        try {
            const [surfW, surfH] = area.get_surface_size();
            const logicalW = area.width > 0 ? area.width : PILL_W;
            const logicalH = area.height > 0 ? area.height : PILL_H;
            if (surfW <= 0 || surfH <= 0 || logicalW <= 0 || logicalH <= 0)
                return;

            cr.save();
            cr.scale(surfW / logicalW, surfH / logicalH);

            const isRec = (this._voiceState === VST_REC);
            const fillCol = this._darkTheme ? COL_PILL_DARK : COL_PILL_LIGHT;
            const fillAlpha = this._darkTheme ? 0.96 : 0.95;

            // Solid dark pill body (zero drop shadow)
            roundedRectPath(cr, 0, 0, logicalW, logicalH, logicalH * 0.5);
            cr.setSourceRGBA(fillCol[0], fillCol[1], fillCol[2], fillAlpha);
            cr.fill();

            // 1px crisp inset border: #F2B705@0.55 in REC, #FFFFFF@0.16 in ASR
            roundedRectPath(cr, 0.5, 0.5, logicalW - 1.0, logicalH - 1.0, (logicalH - 1.0) * 0.5);
            if (isRec)
                cr.setSourceRGBA(COL_REED_GOLD[0], COL_REED_GOLD[1], COL_REED_GOLD[2], 0.55);
            else
                cr.setSourceRGBA(COL_WHITE[0], COL_WHITE[1], COL_WHITE[2], 0.16);
            cr.setLineWidth(1.0);
            cr.stroke();

            if (isRec) {
                const cx = logicalW * 0.5;
                const cy = logicalH * 0.5;

                // Centered crisp white vector microphone
                drawWhiteMic(cr, cx, cy);

                // Symmetric left 4 + right 4 (8 total) reed-gold envelope waveform bars
                for (let k = 0; k < 4; k++) {
                    const lvl = this._bars[k];
                    const phase = this._waveTick * 0.20 - k * 0.85;
                    const breath = 3.6 + BAR_BREATH[k] * (1.0 + Math.sin(phase));
                    const norm = clampVal(lvl / 100.0, 0.0, 1.0);
                    const speech = 4.0 + 22.0 * norm * BAR_WEIGHTS[k];
                    const bh = Math.max(speech, breath);
                    const bw = 3.5;
                    const alpha = (lvl < 5.0) ? 0.60 : 1.0;

                    const rx = cx + (10.0 + k * 6.5);
                    const lx = cx - (10.0 + k * 6.5) - bw;
                    const by = cy - bh * 0.5;

                    cr.setSourceRGBA(COL_REED_GOLD[0], COL_REED_GOLD[1], COL_REED_GOLD[2], alpha);
                    roundedRectPath(cr, rx, by, bw, bh, 1.75);
                    cr.fill();
                    roundedRectPath(cr, lx, by, bw, bh, 1.75);
                    cr.fill();
                }
            }

            cr.restore();
        } finally {
            if (typeof cr.$dispose === 'function')
                cr.$dispose();
        }
    }

    _paintArrow(area) {
        const cr = area.get_context();
        try {
            const [surfW, surfH] = area.get_surface_size();
            if (surfW <= 0 || surfH <= 0)
                return;

            cr.save();
            cr.scale(surfW / ARROW_W, surfH / ARROW_H);

            const bg = this._darkTheme ? COL_BUB_DARK_BG : COL_BUB_LIGHT_BG;
            const bd = this._darkTheme ? COL_BUB_DARK_BD : COL_BUB_LIGHT_BD;

            // Centered 10x5 downward triangle
            cr.newPath();
            cr.moveTo(1.0, 0.0);
            cr.lineTo(11.0, 0.0);
            cr.lineTo(6.0, 5.0);
            cr.closePath();
            cr.setSourceRGBA(bg[0], bg[1], bg[2], 0.98);
            cr.fill();

            cr.newPath();
            cr.moveTo(1.0, 0.0);
            cr.lineTo(6.0, 5.0);
            cr.lineTo(11.0, 0.0);
            cr.setSourceRGBA(bd[0], bd[1], bd[2], 0.90);
            cr.setLineWidth(1.0);
            cr.stroke();

            cr.restore();
        } finally {
            if (typeof cr.$dispose === 'function')
                cr.$dispose();
        }
    }

    // ==================== 30fps Wave Timer & Auto-Hide Timer ====================

    _syncWaveTimer() {
        const needWave = Boolean(this._visible && this._showPill && this._voiceState === VST_REC);
        if (!needWave) {
            this._stopWaveTimer();
            return;
        }
        if (this._waveTimerId)
            return;

        this._waveTimerId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, WAVE_INTERVAL_MS, () => {
            if (this._destroyed || !this._visible || !this._showPill || this._voiceState !== VST_REC) {
                this._waveTimerId = 0;
                return GLib.SOURCE_REMOVE;
            }
            this._stepWaveEnvelope();
            if (this._pillCanvas)
                this._pillCanvas.queue_repaint();
            return GLib.SOURCE_CONTINUE;
        });
    }

    _stepWaveEnvelope() {
        const target = this._targetAudioLevel;
        this._smoothedEnv = (target >= this._smoothedEnv)
            ? (this._smoothedEnv + (target - this._smoothedEnv) * 0.68)
            : (target + (this._smoothedEnv - target) * 0.72);
        if (this._smoothedEnv < 0.5 && target < 0.5)
            this._smoothedEnv = 0.0;

        this._bars[3] = this._bars[2] * 0.90;
        this._bars[2] = this._bars[1] * 0.92;
        this._bars[1] = this._bars[0] * 0.94;
        this._bars[0] = this._smoothedEnv;
        this._waveTick = (this._waveTick + 1) >>> 0;
    }

    _stopWaveTimer() {
        if (this._waveTimerId) {
            GLib.Source.remove(this._waveTimerId);
            this._waveTimerId = 0;
        }
    }

    _armAutoHide(delayMs) {
        this._stopAutoHideTimer();
        if (this._destroyed || delayMs <= 0)
            return;
        this._autoHideTimerId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, delayMs, () => {
            this._autoHideTimerId = 0;
            if (!this._destroyed && !this._showPill)
                this._hideImmediate();
            return GLib.SOURCE_REMOVE;
        });
    }

    _stopAutoHideTimer() {
        if (this._autoHideTimerId) {
            GLib.Source.remove(this._autoHideTimerId);
            this._autoHideTimerId = 0;
        }
    }

    _hideImmediate() {
        this._stopWaveTimer();
        this._stopAutoHideTimer();
        this._visible = false;
        this._showPill = false;
        this._showBubble = false;
        this._voiceState = VST_IDLE;
        this._targetAudioLevel = 0;
        this._smoothedEnv = 0;
        this._bars = [0, 0, 0, 0];
        this._waveTick = 0;
        this._copyFullText = '';
        this._localCopied = false;
        this._localCopiedText = '';
        this._lastToastKey = '';
        this._lockedMonitorIdx = -1;

        if (this._root)
            this._root.hide();
        if (this._bubbleWrap)
            this._bubbleWrap.hide();
        if (this._pillContainer)
            this._pillContainer.hide();
    }

    // ==================== Pointer & Touch Interaction ====================

    _onPillButtonPress(event) {
        const btn = event.get_button();
        if (btn === Clutter.BUTTON_PRIMARY) {
            if (this._voiceState === VST_REC && this._ctl)
                this._ctl.send('voice-toggle');
            return Clutter.EVENT_STOP;
        }
        if (btn === Clutter.BUTTON_SECONDARY) {
            if ((this._voiceState === VST_REC || this._voiceState === VST_ASR) && this._ctl)
                this._ctl.send('voice-cancel');
            return Clutter.EVENT_STOP;
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _onPillTouch(event) {
        const etype = event.type();
        if (etype === Clutter.EventType.TOUCH_BEGIN)
            return Clutter.EVENT_STOP;
        if (etype === Clutter.EventType.TOUCH_END) {
            if (this._voiceState === VST_REC && this._ctl)
                this._ctl.send('voice-toggle');
            return Clutter.EVENT_STOP;
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _onBubbleButtonPress(event) {
        const btn = event.get_button();
        if (btn === Clutter.BUTTON_SECONDARY) {
            if (this._showPill) {
                if (this._ctl)
                    this._ctl.send('voice-cancel');
            } else {
                this._hideImmediate();
                if (this._ctl)
                    this._ctl.send('voice-dismiss');
            }
            return Clutter.EVENT_STOP;
        }
        if (btn === Clutter.BUTTON_PRIMARY) {
            if (!this._showPill)
                this._handleSoloCardClick();
            return Clutter.EVENT_STOP;
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _onBubbleTouch(event) {
        const etype = event.type();
        if (etype === Clutter.EventType.TOUCH_BEGIN)
            return Clutter.EVENT_STOP;
        if (etype === Clutter.EventType.TOUCH_END) {
            if (!this._showPill)
                this._handleSoloCardClick();
            return Clutter.EVENT_STOP;
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _handleSoloCardClick() {
        if (this._destroyed || this._showPill || !this._copyFullText)
            return;

        try {
            St.Clipboard.get_default().set_text(
                St.ClipboardType.CLIPBOARD,
                this._copyFullText
            );
        } catch (_e) {
            return;
        }

        this._localCopied = true;
        this._localCopiedText = this._copyFullText;
        this._copyVerified = true;
        this._actionLabel = '已复制';

        if (this._copyBtnLabel) {
            this._copyBtnLabel.text = '已复制';
            this._copyBtnLabel.add_style_class_name('yiwei-vbar-copy-btn-done');
            this._copyBtnLabel.show();
        }

        this._lastToastKey = `${this._bubbleText}|1|${DEFAULT_COPY_HIDE_MS}`;
        this._armAutoHide(DEFAULT_COPY_HIDE_MS);
        this._layoutRoot();

        if (this._ctl)
            this._ctl.send('voice-copy-done');
    }
}
