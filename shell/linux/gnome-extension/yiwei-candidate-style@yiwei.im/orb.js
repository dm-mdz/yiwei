// SPDX-License-Identifier: Apache-2.0
//
// Yiwei Desktop Floating Voice Orb — GNOME Shell 45-51 native Wayland overlay.
// 1:1 parity with shell/common/yw_shell_orb_fsm.h and shell/common/yw_shell_brand.h.
// Zero shadows, zero polling (Gio.FileMonitor event-driven), zero active timers when collapsed/idle.

import Cairo from 'gi://cairo';
import Clutter from 'gi://Clutter';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import St from 'gi://St';
import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {YiweiCtlClient, getYiweiDataDir} from './ctl.js';
import {YiweiOrbToolboxMenu} from './toolboxMenu.js';

// ==================== Geometry & Timing Constants (1:1 yw_shell_orb_fsm.h) ====================

const COLLAPSED_DIA = 40;
const EXPANDED_DIA = 46;
const REC_HALO_PAD = 4; // 4px flat reed-gold pulse halo margin during recording only
const SKILL_DIA = 32;
const SKILL_RADIUS = 52;
const SKILL_SPAN_DEG = 132;
const SKILL_COUNT = 4;

const LONG_PRESS_MS = 350;
const DEL_HOLD_MS = 320;
const RIGHT_DEL_HOLD_MS = 120;
const DEL_REPEAT_MS = 65;
const AUTO_COLLAPSE_MS = 60000;
const PULSE_INTERVAL_MS = 50;
const FILE_DEBOUNCE_MS = 16;

const DRAG_THRESH_PX = 8;
const CLAMP_PAD_PX = 26;
const EDGE_FLIP_PX = 95;
const SKILL_HIT_RADIUS = 18;

const VST_IDLE = 0;
const VST_REC = 1;
const VST_ASR = 2;

const TMR_NONE = 0;
const TMR_LONG_PRESS = 1;
const TMR_DEL_HOLD = 2;
const TMR_DEL_REPEAT = 3;
const TMR_AUTO_COLLAPSE = 4;

const HIT_NONE = -1;
const HIT_MAIN = 100;

// ==================== Brand Colors (1:1 shell/common/yw_shell_brand.h) ====================

const COL_INK = [0x1A / 255, 0x1A / 255, 0x1A / 255];             // #1A1A1A
const COL_CHAMPAGNE = [0xD6 / 255, 0xB2 / 255, 0x6E / 255];       // #D6B26E
const COL_REED_GOLD = [0xF2 / 255, 0xB7 / 255, 0x05 / 255];       // #F2B705
const COL_SKILL_HOVER = [0x2B / 255, 0x31 / 255, 0x40 / 255];     // #2B3140
const COL_SKILL_ICON = [0xF2 / 255, 0xF2 / 255, 0xF0 / 255];      // #F2F2F0

const SKILL_TIPS = [
    '退格删字（长按连删 · 右键删词）',
    '撤销上一句',
    '快捷小工具与语音设置',
    '回车发送 / 换行',
];

const TEXT_DECODER = new TextDecoder('utf-8');

function makeVerticalBoxOpts(styleClass) {
    const opts = {style_class: styleClass};
    if ('orientation' in St.BoxLayout.prototype && Clutter.Orientation)
        opts.orientation = Clutter.Orientation.VERTICAL;
    else
        opts.vertical = true;
    return opts;
}

function readJsonFileSafe(path) {
    try {
        const [ok, bytes] = GLib.file_get_contents(path);
        if (!ok || !bytes || bytes.length === 0)
            return null;
        const text = TEXT_DECODER.decode(bytes);
        const parsed = JSON.parse(text);
        return (parsed && typeof parsed === 'object') ? parsed : null;
    } catch (_e) {
        return null;
    }
}

function clampVal(v, lo, hi) {
    if (hi < lo)
        hi = lo;
    if (v < lo)
        return lo;
    return (v > hi) ? hi : v;
}

function computeFanAngle(centerX, centerY, work) {
    if (!work)
        return -Math.PI * 0.75;
    const nearLeft = (centerX - work.x) < EDGE_FLIP_PX;
    const nearTop = (centerY - work.y) < EDGE_FLIP_PX;
    if (nearLeft && nearTop)
        return Math.PI * 0.25;
    if (nearLeft)
        return -Math.PI * 0.25;
    if (nearTop)
        return Math.PI * 0.75;
    return -Math.PI * 0.75;
}

// ==================== Cairo Vector Icon Drawing (1:1 Win/Mac) ====================

function drawMicVector(cr, cx, cy, boxSize, strokeW, rgb) {
    const s = boxSize / 24.0;
    const ox = cx - boxSize * 0.5;
    const oy = cy - boxSize * 0.5;

    cr.save();
    cr.setSourceRGBA(rgb[0], rgb[1], rgb[2], 1.0);
    cr.setLineWidth(strokeW);
    cr.setLineCap(Cairo.LineCap.ROUND);
    cr.setLineJoin(Cairo.LineJoin.ROUND);

    // Capsule head (x: 9..15, y: 6..11 with rounded top/bottom radius 3)
    cr.newPath();
    cr.arc(ox + 12.0 * s, oy + 6.0 * s, 3.0 * s, Math.PI, 2.0 * Math.PI);
    cr.lineTo(ox + 15.0 * s, oy + 11.0 * s);
    cr.arc(ox + 12.0 * s, oy + 11.0 * s, 3.0 * s, 0, Math.PI);
    cr.closePath();
    cr.stroke();

    // Lower U cradle arc (center 12,10 radius 7, lower semicircle)
    cr.newPath();
    cr.arc(ox + 12.0 * s, oy + 10.0 * s, 7.0 * s, 0, Math.PI);
    cr.stroke();

    // Stem (12,17 -> 12,21)
    cr.newPath();
    cr.moveTo(ox + 12.0 * s, oy + 17.0 * s);
    cr.lineTo(ox + 12.0 * s, oy + 21.0 * s);
    cr.stroke();
    cr.restore();
}

function strokeRoundedRect(cr, x, y, w, h, r) {
    const rr = Math.min(r, w * 0.5, h * 0.5);
    cr.newPath();
    cr.arc(x + w - rr, y + rr, rr, -Math.PI * 0.5, 0);
    cr.arc(x + w - rr, y + h - rr, rr, 0, Math.PI * 0.5);
    cr.arc(x + rr, y + h - rr, rr, Math.PI * 0.5, Math.PI);
    cr.arc(x + rr, y + rr, rr, Math.PI, Math.PI * 1.5);
    cr.closePath();
    cr.stroke();
}

function drawSkillVector(cr, idx, cx, cy, rgb) {
    const boxSize = (idx === 2) ? 15.0 : 14.0;
    const s = boxSize / 24.0;
    const ox = cx - boxSize * 0.5;
    const oy = cy - boxSize * 0.5;
    const w = 1.55;

    cr.save();
    cr.setSourceRGBA(rgb[0], rgb[1], rgb[2], 1.0);
    cr.setLineWidth(w);
    cr.setLineCap(Cairo.LineCap.ROUND);
    cr.setLineJoin(Cairo.LineJoin.ROUND);

    if (idx === 0) {
        // Delete ⌫
        cr.newPath();
        cr.moveTo(ox + 21.0 * s, oy + 5.0 * s);
        cr.lineTo(ox + 8.5 * s, oy + 5.0 * s);
        cr.lineTo(ox + 2.0 * s, oy + 12.0 * s);
        cr.lineTo(ox + 8.5 * s, oy + 19.0 * s);
        cr.lineTo(ox + 21.0 * s, oy + 19.0 * s);
        cr.closePath();
        cr.stroke();

        cr.newPath();
        cr.moveTo(ox + 12.5 * s, oy + 9.2 * s);
        cr.lineTo(ox + 17.8 * s, oy + 14.8 * s);
        cr.moveTo(ox + 17.8 * s, oy + 9.2 * s);
        cr.lineTo(ox + 12.5 * s, oy + 14.8 * s);
        cr.stroke();
    } else if (idx === 1) {
        // Undo ↩
        cr.newPath();
        cr.moveTo(ox + 9.0 * s, oy + 4.0 * s);
        cr.lineTo(ox + 4.0 * s, oy + 9.0 * s);
        cr.lineTo(ox + 9.0 * s, oy + 14.0 * s);
        cr.stroke();

        cr.newPath();
        cr.moveTo(ox + 4.0 * s, oy + 9.0 * s);
        cr.lineTo(ox + 17.5 * s, oy + 9.0 * s);
        cr.lineTo(ox + 20.0 * s, oy + 12.5 * s);
        cr.lineTo(ox + 20.0 * s, oy + 20.0 * s);
        cr.stroke();
    } else if (idx === 2) {
        // Toolbox 2x2 rounded grid (top-right tile tilted +14 deg clockwise)
        const gs = boxSize / 16.0;
        cr.setLineWidth(1.45);
        strokeRoundedRect(cr, ox + 2.2 * gs, oy + 2.2 * gs, 4.6 * gs, 4.6 * gs, 1.2 * gs);
        strokeRoundedRect(cr, ox + 2.2 * gs, oy + 9.2 * gs, 4.6 * gs, 4.6 * gs, 1.2 * gs);
        strokeRoundedRect(cr, ox + 9.2 * gs, oy + 9.2 * gs, 4.6 * gs, 4.6 * gs, 1.2 * gs);
        cr.save();
        cr.translate(ox + 11.8 * gs, oy + 4.2 * gs);
        cr.rotate(14.0 * Math.PI / 180.0);
        strokeRoundedRect(cr, -2.2 * gs, -2.2 * gs, 4.4 * gs, 4.4 * gs, 1.1 * gs);
        cr.restore();
    } else {
        // Enter ↵
        cr.newPath();
        cr.moveTo(ox + 9.0 * s, oy + 10.0 * s);
        cr.lineTo(ox + 4.0 * s, oy + 15.0 * s);
        cr.lineTo(ox + 9.0 * s, oy + 20.0 * s);
        cr.stroke();

        cr.newPath();
        cr.moveTo(ox + 4.0 * s, oy + 15.0 * s);
        cr.lineTo(ox + 17.5 * s, oy + 15.0 * s);
        cr.lineTo(ox + 20.0 * s, oy + 11.5 * s);
        cr.lineTo(ox + 20.0 * s, oy + 4.0 * s);
        cr.stroke();
    }
    cr.restore();
}

// ==================== Floating Voice Orb Controller ====================

export class YiweiFloatingOrb {
    constructor(opts = {}) {
        this._destroyed = false;
        this._dataDir = getYiweiDataDir();
        this._cfgPath = GLib.build_filenamev([this._dataDir, 'config.json']);
        this._statePath = GLib.build_filenamev([this._dataDir, 'orb_state.json']);
        this._posPath = GLib.build_filenamev([this._dataDir, 'orb_pos.json']);

        this._ownsCtl = !opts.ctl;
        this._ctl = opts.ctl ?? new YiweiCtlClient({isDestroyed: () => this._destroyed});
        this._onStateUpdated = (typeof opts.onStateUpdated === 'function')
            ? opts.onStateUpdated
            : null;

        // Default ON when config.json or voice_float_btn key is absent
        this._enabledByConfig = true;
        this._visible = false;
        this._darkTheme = false;

        // FSM state (mirrors yw_shell_orb_fsm_st)
        this._ringOpen = false;
        this._voiceState = VST_IDLE;
        this._audioLevel = 0;
        this._menuVisible = false;
        this._fsmTimerMode = TMR_NONE;
        this._fsmTimerId = 0;
        this._pulseTimerId = 0;
        this._pulsePhase = 0;
        this._fileDebounceId = 0;
        this._pendingCfgReload = false;
        this._pendingStateReload = false;

        // Geometry & pointer state
        this._centerX = 0;
        this._centerY = 0;
        this._fanAngleRad = -Math.PI * 0.75;
        this._hoverTarget = HIT_NONE;
        this._pressedTarget = HIT_NONE;
        this._dragging = false;
        this._didDrag = false;
        this._didLongCollapse = false;
        this._rightDelHold = false;
        this._rightDelRepeatFired = false;
        this._pointerOnDel = false;
        this._dragStartX = 0;
        this._dragStartY = 0;
        this._centerStartX = 0;
        this._centerStartY = 0;
        this._downMonoUs = 0;

        // Actors & chrome handles
        this._mainActor = null;
        this._skillActors = [];
        this._skillCenters = [];
        this._tooltipActor = null;
        this._menuBox = null;
        this._toolboxMenu = null;
        this._toolboxReqSeq = 0;

        // Signals & monitors
        this._monitorsChangedId = 0;
        this._stageCaptureId = 0;
        this._menuCaptureId = 0;
        this._dirMonitor = null;
        this._dirMonitorSigId = 0;
        this._parentMonitor = null;
        this._parentMonitorSigId = 0;
    }

    enable() {
        this._destroyed = false;
        this._initPosition();
        this._buildActors();
        this._monitorsChangedId = Main.layoutManager.connect(
            'monitors-changed',
            () => this._onMonitorsChanged()
        );
        this._setupFileMonitors();
        this._reloadConfigAndState(true);
    }

    setDarkTheme(isDark) {
        this._darkTheme = Boolean(isDark);
        if (this._menuBox) {
            if (this._darkTheme) {
                this._menuBox.remove_style_class_name('yiwei-orb-menu-light');
                this._menuBox.add_style_class_name('yiwei-orb-menu-dark');
            } else {
                this._menuBox.remove_style_class_name('yiwei-orb-menu-dark');
                this._menuBox.add_style_class_name('yiwei-orb-menu-light');
            }
        }
    }

    destroy() {
        if (this._destroyed)
            return;
        this._destroyed = true;

        this._clearFsmTimer();
        this._stopPulseTimer();
        if (this._fileDebounceId) {
            GLib.Source.remove(this._fileDebounceId);
            this._fileDebounceId = 0;
        }
        this._detachStageCapture();
        this._detachMenuCapture();
        this._teardownFileMonitors();

        if (this._toolboxMenu) {
            this._toolboxMenu.destroy();
            this._toolboxMenu = null;
        }

        if (this._ownsCtl && this._ctl)
            this._ctl.destroy();
        this._ctl = null;
        this._onStateUpdated = null;

        if (this._monitorsChangedId) {
            Main.layoutManager.disconnect(this._monitorsChangedId);
            this._monitorsChangedId = 0;
        }

        this._removeChromeActor(this._menuBox);
        this._menuBox = null;

        this._removeChromeActor(this._tooltipActor);
        this._tooltipActor = null;

        for (const sk of this._skillActors)
            this._removeChromeActor(sk);
        this._skillActors = [];
        this._skillCenters = [];

        this._removeChromeActor(this._mainActor);
        this._mainActor = null;
    }

    // ==================== Chrome & Actor Lifecycle ====================

    _addChromeActor(actor, reactive) {
        if (!reactive) {
            Main.uiGroup.add_child(actor);
            return;
        }
        Main.layoutManager.addChrome(actor, {
            affectsStruts: false,
            trackFullscreen: false,
        });
    }

    _removeChromeActor(actor) {
        if (!actor)
            return;
        try {
            Main.layoutManager.removeChrome(actor);
        } catch (_e) {
            // Ignore if added directly to uiGroup or already removed
        }
        try {
            const parent = actor.get_parent();
            if (parent)
                parent.remove_child(actor);
        } catch (_e) {
            // Ignore if already detached
        }
        try {
            actor.destroy();
        } catch (_e) {
            // Ignore if already destroyed
        }
    }

    _buildActors() {
        // 1. 4 Skill circular buttons (added before main orb so main orb stays visually on top)
        for (let i = 0; i < SKILL_COUNT; i++) {
            const idx = i;
            const sk = new St.DrawingArea({
                style_class: 'yiwei-orb-skill',
                reactive: true,
                track_hover: true,
                width: SKILL_DIA,
                height: SKILL_DIA,
            });
            sk.hide();
            sk.connect('repaint', area => this._paintSkill(area, idx));
            sk.connect('enter-event', () => {
                if (this._pressedTarget === HIT_NONE) {
                    this._hoverTarget = idx;
                    sk.queue_repaint();
                    this._showTooltip(idx);
                }
                return Clutter.EVENT_PROPAGATE;
            });
            sk.connect('leave-event', () => {
                if (this._pressedTarget === HIT_NONE && this._hoverTarget === idx) {
                    this._hoverTarget = HIT_NONE;
                    sk.queue_repaint();
                    this._hideTooltip();
                }
                return Clutter.EVENT_PROPAGATE;
            });
            sk.connect('button-press-event', (_a, ev) => this._onSkillButtonPress(idx, ev));
            sk.connect('touch-event', (_a, ev) => this._onSkillTouch(idx, ev));
            this._addChromeActor(sk, true);
            this._skillActors.push(sk);
            this._skillCenters.push({x: 0, y: 0});
        }

        // 2. Main orb (40x40 collapsed / 46x46 expanded; +8px halo margin only when recording)
        this._mainActor = new St.DrawingArea({
            style_class: 'yiwei-orb-main',
            reactive: true,
            track_hover: true,
            width: COLLAPSED_DIA,
            height: COLLAPSED_DIA,
        });
        this._mainActor.hide();
        this._mainActor.connect('repaint', area => this._paintMain(area));
        this._mainActor.connect('enter-event', () => {
            if (this._pressedTarget === HIT_NONE && !this._menuVisible) {
                this._hoverTarget = HIT_MAIN;
                this._mainActor.queue_repaint();
                this._showTooltip(HIT_MAIN);
            }
            return Clutter.EVENT_PROPAGATE;
        });
        this._mainActor.connect('leave-event', () => {
            if (this._pressedTarget === HIT_NONE && this._hoverTarget === HIT_MAIN) {
                this._hoverTarget = HIT_NONE;
                this._mainActor.queue_repaint();
                this._hideTooltip();
            }
            return Clutter.EVENT_PROPAGATE;
        });
        this._mainActor.connect('button-press-event', (_a, ev) => this._onMainButtonPress(ev));
        this._mainActor.connect('touch-event', (_a, ev) => this._onMainTouch(ev));
        this._addChromeActor(this._mainActor, true);

        // 3. Hover tooltip pill (non-reactive, 0 shadow)
        this._tooltipActor = new St.Label({
            style_class: 'yiwei-orb-tooltip',
            reactive: false,
            text: '',
        });
        this._tooltipActor.hide();
        this._addChromeActor(this._tooltipActor, false);

        // 4. Collapsed right-click concise menu (0 shadow)
        this._menuBox = new St.BoxLayout(
            makeVerticalBoxOpts(
                `yiwei-orb-menu ${this._darkTheme ? 'yiwei-orb-menu-dark' : 'yiwei-orb-menu-light'}`
            )
        );
        this._menuBox.reactive = true;
        this._menuBox.add_child(this._makeMenuItem('打开一苇设置面板', () => {
            this._hideMenu();
            this._sendCtlCommand('panel');
        }));
        this._menuBox.add_child(this._makeMenuItem('隐藏桌面悬浮钮', () => {
            this._hideMenu();
            this._sendCtlCommand('orb-hide');
            this._applyVisibility(false);
        }));
        this._menuBox.hide();
        this._addChromeActor(this._menuBox, true);

        // 5. Native grouped toolbox PopupMenu anchored to skill button 2
        this._toolboxMenu = new YiweiOrbToolboxMenu({
            ctl: this._ctl,
            anchorActor: this._skillActors[2],
            onBeforeCapture: () => {
                if (this._ringOpen)
                    this._collapse();
            },
            onOpenStateChanged: isOpen => {
                if (isOpen)
                    this._hideTooltip();
                this._refreshAutoCollapse();
            },
        });
    }

    _makeMenuItem(labelText, onActivate) {
        const btn = new St.Button({
            style_class: 'yiwei-orb-menu-item',
            label: labelText,
            x_expand: true,
            can_focus: true,
        });
        btn.connect('clicked', () => {
            try {
                onActivate();
            } catch (_e) {
                // Keep GNOME Shell compositor resilient
            }
        });
        return btn;
    }

    // ==================== Monitor Geometry & Position Persistence ====================

    _getWorkAreaForPoint(x, y) {
        const monitors = Main.layoutManager.monitors;
        if (!monitors || monitors.length === 0)
            return {x: 0, y: 0, width: 1920, height: 1080};

        let bestIdx = Main.layoutManager.primaryIndex ?? 0;
        if (bestIdx < 0 || bestIdx >= monitors.length)
            bestIdx = 0;

        let bestDist = Infinity;
        for (let i = 0; i < monitors.length; i++) {
            const m = monitors[i];
            if (x >= m.x && x < m.x + m.width && y >= m.y && y < m.y + m.height) {
                bestIdx = i;
                break;
            }
            const mcx = m.x + m.width * 0.5;
            const mcy = m.y + m.height * 0.5;
            const d = Math.hypot(x - mcx, y - mcy);
            if (d < bestDist) {
                bestDist = d;
                bestIdx = i;
            }
        }

        try {
            const work = Main.layoutManager.getWorkAreaForMonitor(bestIdx);
            if (work && work.width > 0 && work.height > 0)
                return work;
        } catch (_e) {
            // Fall through to monitor geometry
        }
        return monitors[bestIdx];
    }

    _getPrimaryWorkArea() {
        const idx = Main.layoutManager.primaryIndex ?? 0;
        try {
            const work = Main.layoutManager.getWorkAreaForMonitor(idx);
            if (work && work.width > 0 && work.height > 0)
                return work;
        } catch (_e) {
            // Fall through
        }
        const m = Main.layoutManager.primaryMonitor;
        return m ? {x: m.x, y: m.y, width: m.width, height: m.height} : {x: 0, y: 0, width: 1920, height: 1080};
    }

    _clampCenter(x, y) {
        const work = this._getWorkAreaForPoint(x, y);
        const cx = Math.round(clampVal(x, work.x + CLAMP_PAD_PX, work.x + work.width - CLAMP_PAD_PX));
        const cy = Math.round(clampVal(y, work.y + CLAMP_PAD_PX, work.y + work.height - CLAMP_PAD_PX));
        return [cx, cy, work];
    }

    _initPosition() {
        const saved = readJsonFileSafe(this._posPath);
        if (saved && Number.isFinite(saved.x) && Number.isFinite(saved.y)) {
            const [cx, cy, work] = this._clampCenter(saved.x, saved.y);
            this._centerX = cx;
            this._centerY = cy;
            this._fanAngleRad = computeFanAngle(cx, cy, work);
            return;
        }
        const work = this._getPrimaryWorkArea();
        const defX = work.x + work.width - 56;
        const defY = work.y + work.height - 84;
        const [cx, cy, clampedWork] = this._clampCenter(defX, defY);
        this._centerX = cx;
        this._centerY = cy;
        this._fanAngleRad = computeFanAngle(cx, cy, clampedWork);
    }

    _savePosition() {
        try {
            GLib.mkdir_with_parents(this._dataDir, 0o700);
            const payload = JSON.stringify({
                x: Math.round(this._centerX),
                y: Math.round(this._centerY),
            });
            GLib.file_set_contents(this._posPath, payload);
        } catch (_e) {
            // Non-fatal persistence failure
        }
    }

    _onMonitorsChanged() {
        if (this._destroyed)
            return;
        const [cx, cy, work] = this._clampCenter(this._centerX, this._centerY);
        this._centerX = cx;
        this._centerY = cy;
        this._fanAngleRad = computeFanAngle(cx, cy, work);
        this._layoutActors();
    }

    // ==================== Layout & Rendering ====================

    _mainActorSize() {
        const base = this._ringOpen ? EXPANDED_DIA : COLLAPSED_DIA;
        return (this._voiceState === VST_REC) ? (base + REC_HALO_PAD * 2) : base;
    }

    _layoutActors() {
        if (!this._mainActor)
            return;
        const mainSz = this._mainActorSize();
        this._mainActor.set_size(mainSz, mainSz);
        this._mainActor.set_position(
            Math.round(this._centerX - mainSz * 0.5),
            Math.round(this._centerY - mainSz * 0.5)
        );
        this._mainActor.queue_repaint();

        const spanRad = SKILL_SPAN_DEG * Math.PI / 180.0;
        for (let i = 0; i < SKILL_COUNT; i++) {
            const frac = (i / (SKILL_COUNT - 1)) - 0.5;
            const rad = this._fanAngleRad + frac * spanRad;
            const sx = Math.round(this._centerX + Math.cos(rad) * SKILL_RADIUS);
            const sy = Math.round(this._centerY + Math.sin(rad) * SKILL_RADIUS);
            this._skillCenters[i] = {x: sx, y: sy};
            const actor = this._skillActors[i];
            actor.set_position(Math.round(sx - SKILL_DIA * 0.5), Math.round(sy - SKILL_DIA * 0.5));
            if (this._visible && this._ringOpen) {
                actor.show();
                actor.queue_repaint();
            } else {
                actor.hide();
            }
        }
    }

    _paintMain(area) {
        const cr = area.get_context();
        try {
            const [surfW, surfH] = area.get_surface_size();
            const logicalSz = this._mainActorSize();
            if (surfW <= 0 || surfH <= 0 || logicalSz <= 0)
                return;

            cr.save();
            cr.scale(surfW / logicalSz, surfH / logicalSz);

            const cx = logicalSz * 0.5;
            const cy = logicalSz * 0.5;
            const dia = this._ringOpen ? EXPANDED_DIA : COLLAPSED_DIA;
            const rad = dia * 0.5;
            const isRec = (this._voiceState === VST_REC);
            const isHover = (this._hoverTarget === HIT_MAIN);

            // Soft reed-gold flat breathing ring ONLY when recording (zero drop shadow!)
            if (isRec) {
                const wave = 0.5 + 0.5 * Math.sin(this._pulsePhase);
                const haloAlpha = 0.14 + 0.22 * wave;
                const haloRad = rad + 1.4 + 2.2 * wave;
                cr.newPath();
                cr.arc(cx, cy, haloRad, 0, 2.0 * Math.PI);
                cr.setSourceRGBA(COL_REED_GOLD[0], COL_REED_GOLD[1], COL_REED_GOLD[2], haloAlpha);
                cr.fill();
            }

            // Solid ink-black circular body (#1A1A1A, zero shadow)
            cr.newPath();
            cr.arc(cx, cy, rad - 0.75, 0, 2.0 * Math.PI);
            cr.setSourceRGBA(COL_INK[0], COL_INK[1], COL_INK[2], 0.96);
            cr.fill();

            // 1.5px stroke ring: reed gold #F2B705 while recording, champagne gold #D6B26E otherwise
            const borderCol = isRec ? COL_REED_GOLD : COL_CHAMPAGNE;
            const borderAlpha = isRec ? 1.0 : (this._ringOpen || isHover ? 0.96 : 0.85);
            cr.newPath();
            cr.arc(cx, cy, rad - 0.75, 0, 2.0 * Math.PI);
            cr.setSourceRGBA(borderCol[0], borderCol[1], borderCol[2], borderAlpha);
            cr.setLineWidth(1.5);
            cr.stroke();

            // Crisp thin-line microphone vector icon
            const iconBox = this._ringOpen ? 19.0 : 17.0;
            const iconCol = isRec ? COL_REED_GOLD : COL_CHAMPAGNE;
            drawMicVector(cr, cx, cy, iconBox, 1.6, iconCol);

            cr.restore();
        } finally {
            if (typeof cr.$dispose === 'function')
                cr.$dispose();
        }
    }

    _paintSkill(area, idx) {
        const cr = area.get_context();
        try {
            const [surfW, surfH] = area.get_surface_size();
            if (surfW <= 0 || surfH <= 0)
                return;

            cr.save();
            cr.scale(surfW / SKILL_DIA, surfH / SKILL_DIA);

            const cx = SKILL_DIA * 0.5;
            const cy = SKILL_DIA * 0.5;
            const rad = SKILL_DIA * 0.5;
            const isHover = (this._hoverTarget === idx);
            const isPressed = (this._pressedTarget === idx);

            const fillCol = (isHover || isPressed) ? COL_SKILL_HOVER : COL_INK;
            cr.newPath();
            cr.arc(cx, cy, rad - 0.6, 0, 2.0 * Math.PI);
            cr.setSourceRGBA(fillCol[0], fillCol[1], fillCol[2], (isHover || isPressed) ? 0.98 : 0.95);
            cr.fill();

            cr.newPath();
            cr.arc(cx, cy, rad - 0.6, 0, 2.0 * Math.PI);
            if (isPressed) {
                cr.setSourceRGBA(COL_REED_GOLD[0], COL_REED_GOLD[1], COL_REED_GOLD[2], 1.0);
                cr.setLineWidth(1.25);
            } else if (isHover) {
                cr.setSourceRGBA(COL_CHAMPAGNE[0], COL_CHAMPAGNE[1], COL_CHAMPAGNE[2], 0.92);
                cr.setLineWidth(1.1);
            } else {
                cr.setSourceRGBA(1.0, 1.0, 1.0, 0.16);
                cr.setLineWidth(1.0);
            }
            cr.stroke();

            const iconCol = isPressed ? COL_REED_GOLD : (isHover ? COL_CHAMPAGNE : COL_SKILL_ICON);
            drawSkillVector(cr, idx, cx, cy, iconCol);

            cr.restore();
        } finally {
            if (typeof cr.$dispose === 'function')
                cr.$dispose();
        }
    }

    // ==================== Tooltip & Context Menu ====================

    _tooltipTextForHit(hit) {
        if (hit >= 0 && hit < SKILL_COUNT)
            return SKILL_TIPS[hit];
        if (hit === HIT_MAIN) {
            if (this._voiceState === VST_ASR)
                return '识别中 · 点击结束 · 拖动换位';
            if (this._voiceState === VST_REC)
                return '点击停止说话 · 拖动换位';
            if (this._ringOpen)
                return '点击开始说话 · 长按或右键收起';
            return '点击展开并说话 · 拖动换位 · 右键菜单';
        }
        return '';
    }

    _showTooltip(hit) {
        if (!this._tooltipActor || !this._visible || this._dragging ||
            this._menuVisible || this._toolboxMenu?.isOpen) {
            this._hideTooltip();
            return;
        }
        const text = this._tooltipTextForHit(hit);
        if (!text) {
            this._hideTooltip();
            return;
        }
        this._tooltipActor.text = text;
        this._tooltipActor.show();
        const [, natW] = this._tooltipActor.get_preferred_width(-1);
        const [, natH] = this._tooltipActor.get_preferred_height(-1);

        let anchorX = this._centerX;
        let anchorTopY = this._centerY - (this._ringOpen ? EXPANDED_DIA * 0.5 : COLLAPSED_DIA * 0.5);
        let anchorBotY = this._centerY + (this._ringOpen ? EXPANDED_DIA * 0.5 : COLLAPSED_DIA * 0.5);
        if (hit >= 0 && hit < SKILL_COUNT && this._skillCenters[hit]) {
            anchorX = this._skillCenters[hit].x;
            anchorTopY = this._skillCenters[hit].y - SKILL_DIA * 0.5;
            anchorBotY = this._skillCenters[hit].y + SKILL_DIA * 0.5;
        }

        const work = this._getWorkAreaForPoint(this._centerX, this._centerY);
        let tx = Math.round(anchorX - natW * 0.5);
        let ty = Math.round(anchorTopY - 8 - natH);
        if (ty < work.y + 4)
            ty = Math.round(anchorBotY + 8);
        tx = Math.round(clampVal(tx, work.x + 4, work.x + work.width - natW - 4));
        ty = Math.round(clampVal(ty, work.y + 4, work.y + work.height - natH - 4));
        this._tooltipActor.set_position(tx, ty);
    }

    _hideTooltip() {
        if (this._tooltipActor)
            this._tooltipActor.hide();
    }

    _showMenu() {
        if (!this._menuBox || !this._visible)
            return;
        this._hideTooltip();
        this._menuVisible = true;
        this._refreshAutoCollapse();
        this._menuBox.show();

        const [, natW] = this._menuBox.get_preferred_width(-1);
        const [, natH] = this._menuBox.get_preferred_height(-1);
        const work = this._getWorkAreaForPoint(this._centerX, this._centerY);
        let mx = Math.round(this._centerX - natW * 0.5);
        let my = Math.round(this._centerY - COLLAPSED_DIA * 0.5 - natH - 8);
        if (my < work.y + 4)
            my = Math.round(this._centerY + COLLAPSED_DIA * 0.5 + 8);
        mx = Math.round(clampVal(mx, work.x + 4, work.x + work.width - natW - 4));
        my = Math.round(clampVal(my, work.y + 4, work.y + work.height - natH - 4));
        this._menuBox.set_position(mx, my);

        this._detachMenuCapture();
        this._menuCaptureId = global.stage.connect('captured-event', (_stage, event) => {
            try {
                const etype = event.type();
                if (etype === Clutter.EventType.KEY_PRESS) {
                    if (event.get_key_symbol() === Clutter.KEY_Escape) {
                        this._hideMenu();
                        return Clutter.EVENT_STOP;
                    }
                    return Clutter.EVENT_PROPAGATE;
                }
                if (etype === Clutter.EventType.BUTTON_PRESS || etype === Clutter.EventType.TOUCH_BEGIN) {
                    const [sx, sy] = event.get_coords();
                    const [bx, by] = this._menuBox.get_transformed_position();
                    const [bw, bh] = this._menuBox.get_transformed_size();
                    const inside = sx >= bx && sx <= bx + bw && sy >= by && sy <= by + bh;
                    if (!inside)
                        this._hideMenu();
                }
            } catch (_e) {
                this._hideMenu();
            }
            return Clutter.EVENT_PROPAGATE;
        });
    }

    _hideMenu() {
        this._detachMenuCapture();
        if (!this._menuVisible)
            return;
        this._menuVisible = false;
        if (this._menuBox)
            this._menuBox.hide();
        this._refreshAutoCollapse();
    }

    _detachMenuCapture() {
        if (this._menuCaptureId) {
            global.stage.disconnect(this._menuCaptureId);
            this._menuCaptureId = 0;
        }
    }

    // ==================== Single-Slot FSM Timer (0 Timers When Collapsed) ====================

    _clearFsmTimer() {
        if (this._fsmTimerId) {
            GLib.Source.remove(this._fsmTimerId);
            this._fsmTimerId = 0;
        }
        this._fsmTimerMode = TMR_NONE;
    }

    _isHoldMode(mode) {
        return mode === TMR_LONG_PRESS || mode === TMR_DEL_HOLD || mode === TMR_DEL_REPEAT;
    }

    _armFsmTimer(mode, delayMs, repeating) {
        this._clearFsmTimer();
        if (this._destroyed || !this._visible || delayMs <= 0)
            return;
        this._fsmTimerMode = mode;
        this._fsmTimerId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, delayMs, () => {
            if (this._destroyed) {
                this._fsmTimerId = 0;
                this._fsmTimerMode = TMR_NONE;
                return GLib.SOURCE_REMOVE;
            }
            if (!repeating)
                this._fsmTimerId = 0;
            return this._onFsmTimerTick(mode, repeating);
        });
    }

    _onFsmTimerTick(mode, repeating) {
        if (mode === TMR_LONG_PRESS) {
            this._fsmTimerMode = TMR_NONE;
            if (this._ringOpen && !this._didDrag) {
                this._didLongCollapse = true;
                this._collapse();
            }
            return GLib.SOURCE_REMOVE;
        }
        if (mode === TMR_AUTO_COLLAPSE) {
            this._fsmTimerMode = TMR_NONE;
            this._collapse();
            return GLib.SOURCE_REMOVE;
        }
        if (mode === TMR_DEL_HOLD) {
            if (this._pressedTarget !== 0) {
                this._endHold();
                return GLib.SOURCE_REMOVE;
            }
            if (this._rightDelHold)
                this._rightDelRepeatFired = true;
            if (this._pointerOnDel)
                this._sendCtlCommand('orb-del');
            this._armFsmTimer(TMR_DEL_REPEAT, DEL_REPEAT_MS, true);
            return GLib.SOURCE_REMOVE;
        }
        if (mode === TMR_DEL_REPEAT) {
            if (this._pressedTarget !== 0) {
                this._endHold();
                return GLib.SOURCE_REMOVE;
            }
            if (this._pointerOnDel)
                this._sendCtlCommand('orb-del');
            return repeating ? GLib.SOURCE_CONTINUE : GLib.SOURCE_REMOVE;
        }
        return GLib.SOURCE_REMOVE;
    }

    _refreshAutoCollapse() {
        // Hold timer in expanded state must not be overwritten by external state refreshes
        if (this._ringOpen && this._isHoldMode(this._fsmTimerMode))
            return;
        if (!this._visible || !this._ringOpen ||
            this._voiceState === VST_REC || this._voiceState === VST_ASR ||
            this._menuVisible || this._toolboxMenu?.isOpen) {
            if (!this._ringOpen || this._fsmTimerMode === TMR_AUTO_COLLAPSE || !this._visible)
                this._clearFsmTimer();
            return;
        }
        this._armFsmTimer(TMR_AUTO_COLLAPSE, AUTO_COLLAPSE_MS, false);
    }

    _touchActivity() {
        if (this._fsmTimerMode === TMR_NONE || this._fsmTimerMode === TMR_AUTO_COLLAPSE)
            this._refreshAutoCollapse();
    }

    _endHold() {
        this._rightDelHold = false;
        this._rightDelRepeatFired = false;
        if (this._isHoldMode(this._fsmTimerMode)) {
            this._clearFsmTimer();
            this._refreshAutoCollapse();
        }
    }

    _expand() {
        if (!this._visible)
            return;
        const work = this._getWorkAreaForPoint(this._centerX, this._centerY);
        this._fanAngleRad = computeFanAngle(this._centerX, this._centerY, work);
        this._ringOpen = true;
        this._hideMenu();
        this._layoutActors();
        this._refreshAutoCollapse();
    }

    _collapse() {
        this._toolboxReqSeq++;
        this._toolboxMenu?.close(false);
        this._ringOpen = false;
        this._hoverTarget = HIT_NONE;
        this._clearFsmTimer();
        this._hideTooltip();
        this._layoutActors();
    }

    // ==================== Recording Pulse Timer (ONLY Active During VST_REC) ====================

    _syncPulseTimer() {
        if (this._visible && this._voiceState === VST_REC) {
            if (!this._pulseTimerId) {
                this._pulsePhase = 0;
                this._pulseTimerId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, PULSE_INTERVAL_MS, () => {
                    if (this._destroyed || !this._visible || this._voiceState !== VST_REC) {
                        this._pulseTimerId = 0;
                        return GLib.SOURCE_REMOVE;
                    }
                    this._pulsePhase = (this._pulsePhase + 0.24) % (Math.PI * 2.0);
                    if (this._mainActor)
                        this._mainActor.queue_repaint();
                    return GLib.SOURCE_CONTINUE;
                });
            }
        } else {
            this._stopPulseTimer();
        }
    }

    _stopPulseTimer() {
        if (this._pulseTimerId) {
            GLib.Source.remove(this._pulseTimerId);
            this._pulseTimerId = 0;
        }
    }

    // ==================== Pointer & Touch Interaction ====================

    _attachStageCapture() {
        this._detachStageCapture();
        this._stageCaptureId = global.stage.connect('captured-event', (_stage, event) => {
            try {
                const etype = event.type();
                if (etype === Clutter.EventType.MOTION || etype === Clutter.EventType.TOUCH_UPDATE)
                    return this._onStageMove(event);
                if (etype === Clutter.EventType.BUTTON_RELEASE ||
                    etype === Clutter.EventType.TOUCH_END ||
                    etype === Clutter.EventType.TOUCH_CANCEL) {
                    const canceled = (etype === Clutter.EventType.TOUCH_CANCEL);
                    return this._onStageUp(event, canceled);
                }
            } catch (_e) {
                this._cancelPointerInteraction();
            }
            return Clutter.EVENT_PROPAGATE;
        });
    }

    _detachStageCapture() {
        if (this._stageCaptureId) {
            global.stage.disconnect(this._stageCaptureId);
            this._stageCaptureId = 0;
        }
    }

    _cancelPointerInteraction() {
        this._detachStageCapture();
        this._dragging = false;
        this._didDrag = false;
        this._didLongCollapse = false;
        this._pressedTarget = HIT_NONE;
        this._pointerOnDel = false;
        this._endHold();
        this._repaintAll();
    }

    _onMainButtonPress(event) {
        const btn = event.get_button();
        if (btn === Clutter.BUTTON_SECONDARY) {
            this._hideTooltip();
            if (this._ringOpen)
                this._collapse();
            else if (this._menuVisible)
                this._hideMenu();
            else
                this._showMenu();
            return Clutter.EVENT_STOP;
        }
        if (btn !== Clutter.BUTTON_PRIMARY)
            return Clutter.EVENT_PROPAGATE;

        const [sx, sy] = event.get_coords();
        this._beginMainPress(sx, sy);
        return Clutter.EVENT_STOP;
    }

    _onMainTouch(event) {
        if (event.type() !== Clutter.EventType.TOUCH_BEGIN)
            return Clutter.EVENT_PROPAGATE;
        const [sx, sy] = event.get_coords();
        this._beginMainPress(sx, sy);
        return Clutter.EVENT_STOP;
    }

    _beginMainPress(sx, sy) {
        this._hideMenu();
        this._toolboxReqSeq++;
        this._toolboxMenu?.close(false);
        this._pressedTarget = HIT_MAIN;
        this._dragging = true;
        this._didDrag = false;
        this._didLongCollapse = false;
        this._dragStartX = sx;
        this._dragStartY = sy;
        this._centerStartX = this._centerX;
        this._centerStartY = this._centerY;
        this._downMonoUs = GLib.get_monotonic_time();

        if (this._ringOpen)
            this._armFsmTimer(TMR_LONG_PRESS, LONG_PRESS_MS, false);
        this._attachStageCapture();
    }

    _onSkillButtonPress(idx, event) {
        const btn = event.get_button();
        if (idx === 0 && btn === Clutter.BUTTON_SECONDARY) {
            this._beginDelPress(true);
            return Clutter.EVENT_STOP;
        }
        if (btn !== Clutter.BUTTON_PRIMARY)
            return Clutter.EVENT_PROPAGATE;
        if (idx === 0)
            this._beginDelPress(false);
        else
            this._beginSkillPress(idx);
        return Clutter.EVENT_STOP;
    }

    _onSkillTouch(idx, event) {
        if (event.type() !== Clutter.EventType.TOUCH_BEGIN)
            return Clutter.EVENT_PROPAGATE;
        if (idx === 0)
            this._beginDelPress(false);
        else
            this._beginSkillPress(idx);
        return Clutter.EVENT_STOP;
    }

    _beginDelPress(isRight) {
        this._hideMenu();
        this._toolboxReqSeq++;
        this._toolboxMenu?.close(false);
        this._hideTooltip();
        this._pressedTarget = 0;
        this._hoverTarget = 0;
        this._rightDelHold = Boolean(isRight);
        this._rightDelRepeatFired = false;
        this._pointerOnDel = true;
        this._downMonoUs = GLib.get_monotonic_time();

        this._armFsmTimer(TMR_DEL_HOLD, isRight ? RIGHT_DEL_HOLD_MS : DEL_HOLD_MS, false);
        this._attachStageCapture();
        if (this._skillActors[0])
            this._skillActors[0].queue_repaint();
        if (!isRight)
            this._sendCtlCommand('orb-del');
    }

    _beginSkillPress(idx) {
        this._hideMenu();
        if (idx !== 2) {
            this._toolboxReqSeq++;
            this._toolboxMenu?.close(false);
        }
        this._hideTooltip();
        this._pressedTarget = idx;
        this._hoverTarget = idx;
        this._downMonoUs = GLib.get_monotonic_time();
        this._attachStageCapture();
        if (this._skillActors[idx])
            this._skillActors[idx].queue_repaint();
    }

    _isPointOnSkill(idx, sx, sy) {
        if (idx < 0 || idx >= SKILL_COUNT || !this._skillCenters[idx])
            return false;
        const c = this._skillCenters[idx];
        return Math.hypot(sx - c.x, sy - c.y) <= SKILL_HIT_RADIUS;
    }

    _onStageMove(event) {
        const [sx, sy] = event.get_coords();
        if (this._dragging) {
            const dx = sx - this._dragStartX;
            const dy = sy - this._dragStartY;
            if (!this._didDrag && (dx * dx + dy * dy) >= (DRAG_THRESH_PX * DRAG_THRESH_PX)) {
                this._didDrag = true;
                this._hideTooltip();
                this._endHold();
            }
            if (this._didDrag) {
                // Keep fanAngleRad locked during drag so skill buttons translate smoothly without whipping
                const [cx, cy] = this._clampCenter(this._centerStartX + dx, this._centerStartY + dy);
                this._centerX = cx;
                this._centerY = cy;
                this._layoutActors();
                return Clutter.EVENT_STOP;
            }
            return Clutter.EVENT_PROPAGATE;
        }

        if (this._pressedTarget === 0) {
            const onDel = this._isPointOnSkill(0, sx, sy);
            this._pointerOnDel = onDel;
            const nextHover = onDel ? 0 : HIT_NONE;
            if (nextHover !== this._hoverTarget) {
                this._hoverTarget = nextHover;
                if (this._skillActors[0])
                    this._skillActors[0].queue_repaint();
            }
            return Clutter.EVENT_PROPAGATE;
        }

        if (this._pressedTarget >= 1 && this._pressedTarget < SKILL_COUNT) {
            const onSk = this._isPointOnSkill(this._pressedTarget, sx, sy);
            const nextHover = onSk ? this._pressedTarget : HIT_NONE;
            if (nextHover !== this._hoverTarget) {
                this._hoverTarget = nextHover;
                if (this._skillActors[this._pressedTarget])
                    this._skillActors[this._pressedTarget].queue_repaint();
            }
        }
        return Clutter.EVENT_PROPAGATE;
    }

    _onStageUp(event, canceled) {
        const pressed = this._pressedTarget;
        const wasDrag = this._didDrag;
        const wasLongCollapse = this._didLongCollapse;
        const wasRightDel = this._rightDelHold;
        const rightRepeatFired = this._rightDelRepeatFired;
        const onDel = this._pointerOnDel;
        const heldMs = Math.floor((GLib.get_monotonic_time() - this._downMonoUs) / 1000);
        const [sx, sy] = event.get_coords();

        this._detachStageCapture();
        this._dragging = false;
        this._didDrag = false;
        this._didLongCollapse = false;
        this._pressedTarget = HIT_NONE;
        this._pointerOnDel = false;
        this._endHold();

        if (canceled) {
            this._hoverTarget = HIT_NONE;
            this._repaintAll();
            return Clutter.EVENT_STOP;
        }

        if (wasDrag) {
            const [cx, cy, work] = this._clampCenter(this._centerX, this._centerY);
            this._centerX = cx;
            this._centerY = cy;
            this._fanAngleRad = computeFanAngle(cx, cy, work);
            this._savePosition();
            this._layoutActors();
            this._touchActivity();
            return Clutter.EVENT_STOP;
        }

        if (wasLongCollapse) {
            this._repaintAll();
            return Clutter.EVENT_STOP;
        }

        if (pressed === HIT_MAIN) {
            if (this._ringOpen && heldMs >= LONG_PRESS_MS) {
                this._collapse();
            } else if (!this._ringOpen) {
                this._expand();
                if (this._voiceState === VST_IDLE)
                    this._sendCtlCommand('voice-toggle');
            } else {
                this._touchActivity();
                this._sendCtlCommand('voice-toggle');
            }
            return Clutter.EVENT_STOP;
        }

        if (pressed === 0) {
            if (wasRightDel && !rightRepeatFired && onDel)
                this._sendCtlCommand(heldMs < RIGHT_DEL_HOLD_MS ? 'orb-del-word' : 'orb-del');
            this._touchActivity();
            if (this._skillActors[0])
                this._skillActors[0].queue_repaint();
            return Clutter.EVENT_STOP;
        }

        if (pressed >= 1 && pressed < SKILL_COUNT) {
            const fire = this._isPointOnSkill(pressed, sx, sy);
            if (this._skillActors[pressed])
                this._skillActors[pressed].queue_repaint();
            if (fire) {
                if (pressed === 1)
                    this._sendCtlCommand('orb-undo');
                else if (pressed === 2)
                    this._openToolboxMenu();
                else if (pressed === 3)
                    this._sendCtlCommand('orb-enter');
            }
            this._touchActivity();
            return Clutter.EVENT_STOP;
        }

        return Clutter.EVENT_PROPAGATE;
    }

    _repaintAll() {
        if (this._mainActor)
            this._mainActor.queue_repaint();
        for (const sk of this._skillActors)
            sk.queue_repaint();
    }

    // ==================== Event-Driven File Monitors (Zero Polling) ====================

    _setupFileMonitors() {
        this._teardownFileMonitors();

        const dataFile = Gio.File.new_for_path(this._dataDir);
        if (dataFile.query_exists(null)) {
            this._watchDataDir(dataFile);
            return;
        }

        // Data dir does not exist yet: watch parent dir until yiwei/ is created
        const parentFile = dataFile.get_parent();
        if (parentFile && parentFile.query_exists(null)) {
            try {
                this._parentMonitor = parentFile.monitor_directory(Gio.FileMonitorFlags.NONE, null);
                this._parentMonitorSigId = this._parentMonitor.connect(
                    'changed',
                    (_mon, file, _other, eventType) => {
                        if (this._destroyed || !file)
                            return;
                        if (file.get_basename() === 'yiwei' &&
                            (eventType === Gio.FileMonitorEvent.CREATED ||
                             eventType === Gio.FileMonitorEvent.MOVED_IN)) {
                            this._setupFileMonitors();
                            this._scheduleReload(true, true);
                        }
                    }
                );
            } catch (_e) {
                this._parentMonitor = null;
            }
        }
    }

    _watchDataDir(dataFile) {
        try {
            this._dirMonitor = dataFile.monitor_directory(Gio.FileMonitorFlags.WATCH_MOVES, null);
            this._dirMonitorSigId = this._dirMonitor.connect(
                'changed',
                (_mon, file, otherFile) => {
                    if (this._destroyed)
                        return;
                    const nameA = file ? file.get_basename() : '';
                    const nameB = otherFile ? otherFile.get_basename() : '';
                    const hitCfg = (nameA === 'config.json' || nameB === 'config.json');
                    const hitState = (nameA === 'orb_state.json' || nameB === 'orb_state.json');
                    if (hitCfg || hitState)
                        this._scheduleReload(hitCfg, hitState);
                }
            );
        } catch (_e) {
            this._dirMonitor = null;
        }
    }

    _teardownFileMonitors() {
        if (this._dirMonitor) {
            if (this._dirMonitorSigId)
                this._dirMonitor.disconnect(this._dirMonitorSigId);
            this._dirMonitor.cancel();
            this._dirMonitor = null;
            this._dirMonitorSigId = 0;
        }
        if (this._parentMonitor) {
            if (this._parentMonitorSigId)
                this._parentMonitor.disconnect(this._parentMonitorSigId);
            this._parentMonitor.cancel();
            this._parentMonitor = null;
            this._parentMonitorSigId = 0;
        }
    }

    _scheduleReload(fromCfg, fromState) {
        if (this._destroyed)
            return;
        if (fromCfg)
            this._pendingCfgReload = true;
        if (fromState)
            this._pendingStateReload = true;
        if (this._fileDebounceId)
            GLib.Source.remove(this._fileDebounceId);
        this._fileDebounceId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, FILE_DEBOUNCE_MS, () => {
            this._fileDebounceId = 0;
            const doCfg = this._pendingCfgReload;
            const doState = this._pendingStateReload;
            this._pendingCfgReload = false;
            this._pendingStateReload = false;
            if (!this._destroyed)
                this._reloadConfigAndState(false, doCfg, doState);
            return GLib.SOURCE_REMOVE;
        });
    }

    _reloadConfigAndState(isInit, fromCfg = true, fromState = true) {
        let nextVisible = this._visible;
        let hasCfgVisible = false;

        if (isInit || fromCfg) {
            const cfg = readJsonFileSafe(this._cfgPath);
            if (cfg && typeof cfg.voice_float_btn === 'boolean') {
                this._enabledByConfig = cfg.voice_float_btn;
                nextVisible = cfg.voice_float_btn;
                hasCfgVisible = true;
            } else if (isInit) {
                // Default ON unless config.json explicitly sets voice_float_btn: false
                this._enabledByConfig = true;
                nextVisible = true;
            }
        }

        let nextVoice = this._voiceState;
        let nextLevel = this._audioLevel;
        let latestState = null;
        let shouldDispatchState = false;
        if (isInit || fromState) {
            latestState = readJsonFileSafe(this._statePath);
            shouldDispatchState = true;
            if (latestState) {
                if (typeof latestState.visible === 'boolean' && (!hasCfgVisible || !fromCfg))
                    nextVisible = latestState.visible;
                if (typeof latestState.voice_state === 'number' && Number.isFinite(latestState.voice_state)) {
                    const raw = Math.trunc(latestState.voice_state);
                    nextVoice = (raw === VST_REC || raw === VST_ASR) ? raw : VST_IDLE;
                } else if (latestState.recording === true) {
                    nextVoice = VST_REC;
                } else if (latestState.asr === true) {
                    nextVoice = VST_ASR;
                } else {
                    nextVoice = VST_IDLE;
                }
                if (typeof latestState.audio_level === 'number' && Number.isFinite(latestState.audio_level))
                    nextLevel = clampVal(latestState.audio_level, 0, 100);
                else
                    nextLevel = 0;
            } else if (isInit) {
                nextVoice = VST_IDLE;
                nextLevel = 0;
            }
        }

        this._audioLevel = nextLevel;
        const voiceChanged = (nextVoice !== this._voiceState);
        this._voiceState = nextVoice;

        // Dispatch shared orb_state.json snapshot to voicebar & tray regardless of orb visibility
        if (shouldDispatchState && this._onStateUpdated && !this._destroyed) {
            try {
                this._onStateUpdated(latestState);
            } catch (_e) {
                // Keep GNOME Shell compositor resilient
            }
        }

        this._applyVisibility(nextVisible);
        if (this._visible && voiceChanged) {
            this._refreshAutoCollapse();
            this._syncPulseTimer();
            this._layoutActors();
        }
    }

    _applyVisibility(shouldShow) {
        const next = Boolean(shouldShow);
        if (next === this._visible && this._mainActor) {
            if (next)
                this._mainActor.show();
            else
                this._mainActor.hide();
            return;
        }
        this._visible = next;
        if (!this._visible) {
            this._toolboxReqSeq++;
            this._toolboxMenu?.close(false);
            this._cancelPointerInteraction();
            this._hideMenu();
            this._hideTooltip();
            this._ringOpen = false;
            this._clearFsmTimer();
            this._stopPulseTimer();
            if (this._mainActor)
                this._mainActor.hide();
            for (const sk of this._skillActors)
                sk.hide();
            return;
        }
        const [cx, cy, work] = this._clampCenter(this._centerX, this._centerY);
        this._centerX = cx;
        this._centerY = cy;
        this._fanAngleRad = computeFanAngle(cx, cy, work);
        if (this._mainActor)
            this._mainActor.show();
        this._layoutActors();
        this._syncPulseTimer();
        this._refreshAutoCollapse();
    }

    // ==================== Orb Toolbox PopupMenu & Control Transport ====================

    _openToolboxMenu() {
        if (this._destroyed || !this._toolboxMenu || !this._visible || !this._ringOpen)
            return;
        this._hideMenu();
        this._hideTooltip();
        if (this._toolboxMenu.isOpen) {
            this._toolboxMenu.close(true);
            return;
        }

        const reqSeq = ++this._toolboxReqSeq;
        const fallbackState = {
            cap_enabled: true,
            cap_hotkey: 'ctrl+shift+a',
            voice_lang: 0,
            mic_dev: '',
            mics: [],
            asr_model: 'auto',
            qwen3_ready: false,
            sensevoice_ready: false,
            remote_configured: false,
            remote_enabled: false,
            remote_label: '',
        };
        const openWithParsed = parsed => {
            if (this._destroyed || reqSeq !== this._toolboxReqSeq ||
                !this._visible || !this._ringOpen || !this._toolboxMenu)
                return;
            this._toolboxMenu.openWithState(parsed || fallbackState);
        };

        if (!this._ctl || typeof this._ctl.request !== 'function') {
            openWithParsed(fallbackState);
            return;
        }

        this._ctl.request('orb-toolbox-state', reply => {
            let parsed = null;
            if (typeof reply === 'string' && reply.startsWith('{')) {
                try {
                    const obj = JSON.parse(reply);
                    if (obj && typeof obj === 'object')
                        parsed = obj;
                } catch (_e) {
                    parsed = null;
                }
            }
            openWithParsed(parsed);
        });
    }

    _sendCtlCommand(cmd) {
        if (!this._destroyed && this._ctl)
            this._ctl.send(cmd);
    }
}
