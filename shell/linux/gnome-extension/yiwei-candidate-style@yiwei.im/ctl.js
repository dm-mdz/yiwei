// SPDX-License-Identifier: Apache-2.0
//
// Yiwei Shared Control Transport — GNOME Shell 45-51 non-blocking 0600 UDS client.
// Verifies socket ownership (same UID), 0600 mode, and NOFOLLOW_SYMLINKS before connect.
// Zero main-thread blocking, strict command whitelist, safe destroy cancellation.

import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

export const CTL_CMD_WHITELIST = new Set([
    // Original 12 control commands
    'voice-toggle',
    'panel',
    'status',
    'orb-del',
    'orb-del-word',
    'orb-undo',
    'orb-enter',
    'orb-toggle',
    'orb-hide',
    'orb-state',
    'capture',
    'capture-long',
    // YW-102 8 new native tray / voicebar control commands
    'toggle-lang',
    'panel-settings',
    'panel-toolbox',
    'voice-cancel',
    'voice-copy-done',
    'voice-dismiss',
    'restart',
    'quit',
    // YW-106 orb toolbox control commands
    'orb-toolbox-state',
    'panel-remote-asr',
]);

const MAX_CTL_CMD_BYTES = 510;
const MAX_CTL_MIC_BYTES = 127;
const DEFAULT_REQUEST_TIMEOUT_MS = 500;

// Commands safe to fall back to yiwei-ctl CLI when UDS socket is unavailable
// (excludes high-frequency key-repeat orb editing commands to avoid process storms).
const CLI_FALLBACK_CMDS = new Set([
    'voice-toggle',
    'panel',
    'panel-settings',
    'panel-toolbox',
    'panel-remote-asr',
    'toggle-lang',
    'capture',
    'voice-cancel',
    'voice-copy-done',
    'voice-dismiss',
    'orb-toggle',
    'orb-hide',
    'restart',
    'quit',
]);

const CLI_FALLBACK_PARAM_VERBS = new Set([
    'set-voice-lang',
    'set-voice-mic',
    'set-asr-model',
]);

const TEXT_ENCODER = new TextEncoder();

export function isValidCtlCommand(cmd) {
    if (typeof cmd !== 'string' || cmd.length === 0)
        return false;
    // Reject all C0 control chars (including \r, \n, \0, \t) and DEL
    for (let i = 0; i < cmd.length; i++) {
        const code = cmd.charCodeAt(i);
        if (code < 0x20 || code === 0x7F)
            return false;
    }
    if (TEXT_ENCODER.encode(cmd).length > MAX_CTL_CMD_BYTES)
        return false;
    if (CTL_CMD_WHITELIST.has(cmd))
        return true;
    if (/^set-voice-lang [012]$/.test(cmd))
        return true;
    if (cmd === 'set-voice-mic')
        return true;
    if (cmd.startsWith('set-voice-mic ')) {
        const argBytes = TEXT_ENCODER.encode(cmd.slice(14)).length;
        return argBytes <= MAX_CTL_MIC_BYTES;
    }
    if (/^set-asr-model (auto|qwen3|sensevoice|remote)$/.test(cmd))
        return true;
    return false;
}

export function getYiweiDataDir() {
    const xdgData = GLib.getenv('XDG_DATA_HOME');
    if (xdgData && xdgData.startsWith('/'))
        return GLib.build_filenamev([xdgData, 'yiwei']);
    return GLib.build_filenamev([GLib.get_home_dir(), '.local', 'share', 'yiwei']);
}

export function getCtlSocketPath() {
    const runDir = GLib.getenv('XDG_RUNTIME_DIR');
    if (runDir && runDir.startsWith('/'))
        return GLib.build_filenamev([runDir, 'yiwei-tray-ctl.sock']);
    let uid = 0;
    try {
        uid = new Gio.Credentials().get_unix_user();
    } catch (_e) {
        return null;
    }
    return `/tmp/yiwei-tray-ctl-${uid}.sock`;
}

export function verifySocket0600(sockPath) {
    if (!sockPath)
        return false;
    try {
        const file = Gio.File.new_for_path(sockPath);
        const info = file.query_info(
            'standard::type,unix::uid,unix::mode',
            Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS,
            null
        );
        const myUid = new Gio.Credentials().get_unix_user();
        const uid = info.get_attribute_uint32('unix::uid');
        const mode = info.get_attribute_uint32('unix::mode');
        const fileType = info.get_file_type();
        return fileType === Gio.FileType.SPECIAL && uid === myUid && (mode & 0o777) === 0o600;
    } catch (_e) {
        return false;
    }
}

export class YiweiCtlClient {
    constructor(opts = {}) {
        this._destroyed = false;
        this._isDestroyedCb = (typeof opts.isDestroyed === 'function') ? opts.isDestroyed : null;
        this._cancellable = new Gio.Cancellable();
    }

    isDestroyed() {
        if (this._destroyed)
            return true;
        return this._isDestroyedCb ? Boolean(this._isDestroyedCb()) : false;
    }

    send(cmd) {
        if (this.isDestroyed() || !isValidCtlCommand(cmd))
            return false;

        const sockPath = getCtlSocketPath();
        if (!sockPath || !verifySocket0600(sockPath)) {
            this._fallbackSpawnCtl(cmd);
            return true;
        }

        try {
            const addr = Gio.UnixSocketAddress.new(sockPath);
            const client = new Gio.SocketClient();
            client.set_timeout(1);
            client.connect_async(addr, this._cancellable, (cli, res) => {
                if (this.isDestroyed()) {
                    try {
                        const staleConn = cli.connect_finish(res);
                        if (staleConn)
                            staleConn.close_async(GLib.PRIORITY_DEFAULT, null, null);
                    } catch (_e) {
                        // Cancelled or failed during destroy
                    }
                    return;
                }

                let conn = null;
                try {
                    conn = cli.connect_finish(res);
                } catch (_e) {
                    if (!this.isDestroyed())
                        this._fallbackSpawnCtl(cmd);
                    return;
                }

                if (this.isDestroyed() || !conn) {
                    this._closeQuietly(conn);
                    return;
                }

                try {
                    const out = conn.get_output_stream();
                    const payload = new GLib.Bytes(TEXT_ENCODER.encode(`${cmd}\n`));
                    out.write_bytes_async(
                        payload,
                        GLib.PRIORITY_DEFAULT,
                        this._cancellable,
                        (stream, wRes) => {
                            try {
                                stream.write_bytes_finish(wRes);
                            } catch (_e) {
                                // Best-effort fire-and-forget
                            }
                            this._closeQuietly(conn);
                        }
                    );
                } catch (_e) {
                    this._closeQuietly(conn);
                }
            });
            return true;
        } catch (_e) {
            this._fallbackSpawnCtl(cmd);
            return true;
        }
    }

    request(cmd, onReply, timeoutMs = DEFAULT_REQUEST_TIMEOUT_MS) {
        if (typeof onReply !== 'function')
            return false;

        let finished = false;
        let timeoutId = 0;
        let parentCancelId = 0;
        let activeConn = null;
        const parentCancel = this._cancellable;
        const reqCancel = new Gio.Cancellable();

        const cleanup = () => {
            if (timeoutId) {
                GLib.Source.remove(timeoutId);
                timeoutId = 0;
            }
            if (parentCancelId && parentCancel) {
                try {
                    parentCancel.disconnect(parentCancelId);
                } catch (_e) {
                    // Already disconnected or disposed
                }
                parentCancelId = 0;
            }
            if (activeConn) {
                this._closeQuietly(activeConn);
                activeConn = null;
            }
        };

        const finish = reply => {
            if (finished)
                return;
            finished = true;
            cleanup();
            if (this.isDestroyed())
                return;
            try {
                onReply(reply);
            } catch (_e) {
                // Keep GNOME Shell compositor resilient
            }
        };

        if (this.isDestroyed() || !isValidCtlCommand(cmd)) {
            finish(null);
            return false;
        }

        const sockPath = getCtlSocketPath();
        if (!sockPath || !verifySocket0600(sockPath)) {
            finish(null);
            return false;
        }

        if (parentCancel) {
            if (parentCancel.is_cancelled()) {
                finish(null);
                return false;
            }
            parentCancelId = parentCancel.connect(() => {
                reqCancel.cancel();
                finish(null);
            });
        }

        const ms = (typeof timeoutMs === 'number' && timeoutMs > 0)
            ? Math.trunc(timeoutMs)
            : DEFAULT_REQUEST_TIMEOUT_MS;
        timeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            timeoutId = 0;
            reqCancel.cancel();
            finish(null);
            return GLib.SOURCE_REMOVE;
        });

        try {
            const addr = Gio.UnixSocketAddress.new(sockPath);
            const client = new Gio.SocketClient();
            client.set_timeout(1);
            client.connect_async(addr, reqCancel, (cli, res) => {
                let conn = null;
                try {
                    conn = cli.connect_finish(res);
                } catch (_e) {
                    finish(null);
                    return;
                }

                if (finished || this.isDestroyed() || !conn) {
                    this._closeQuietly(conn);
                    finish(null);
                    return;
                }
                activeConn = conn;

                try {
                    const out = conn.get_output_stream();
                    const payload = new GLib.Bytes(TEXT_ENCODER.encode(`${cmd}\n`));
                    out.write_bytes_async(
                        payload,
                        GLib.PRIORITY_DEFAULT,
                        reqCancel,
                        (stream, wRes) => {
                            try {
                                stream.write_bytes_finish(wRes);
                            } catch (_e) {
                                finish(null);
                                return;
                            }
                            if (finished || this.isDestroyed()) {
                                finish(null);
                                return;
                            }
                            try {
                                const dataIn = new Gio.DataInputStream({
                                    base_stream: conn.get_input_stream(),
                                });
                                dataIn.read_line_utf8_async(
                                    GLib.PRIORITY_DEFAULT,
                                    reqCancel,
                                    (inStream, rRes) => {
                                        let line = null;
                                        try {
                                            const [raw] = inStream.read_line_utf8_finish(rRes);
                                            line = (typeof raw === 'string') ? raw : null;
                                        } catch (_e) {
                                            line = null;
                                        }
                                        finish(line);
                                    }
                                );
                            } catch (_e) {
                                finish(null);
                            }
                        }
                    );
                } catch (_e) {
                    finish(null);
                }
            });
            return true;
        } catch (_e) {
            reqCancel.cancel();
            finish(null);
            return false;
        }
    }

    destroy() {
        if (this._destroyed)
            return;
        this._destroyed = true;
        this._isDestroyedCb = null;
        if (this._cancellable) {
            this._cancellable.cancel();
            this._cancellable = null;
        }
    }

    _closeQuietly(conn) {
        if (!conn)
            return;
        try {
            conn.close_async(GLib.PRIORITY_DEFAULT, null, null);
        } catch (_e) {
            // Ignore close race on destroy
        }
    }

    _fallbackSpawnCtl(cmd) {
        if (this.isDestroyed() || !isValidCtlCommand(cmd))
            return;
        let argvTail = null;
        if (CLI_FALLBACK_CMDS.has(cmd)) {
            argvTail = [cmd];
        } else {
            const sp = cmd.indexOf(' ');
            const verb = (sp >= 0) ? cmd.slice(0, sp) : cmd;
            if (!CLI_FALLBACK_PARAM_VERBS.has(verb))
                return;
            argvTail = (sp >= 0 && sp + 1 < cmd.length) ? [verb, cmd.slice(sp + 1)] : [verb];
        }
        try {
            const localBin = GLib.build_filenamev([GLib.get_home_dir(), '.local', 'bin', 'yiwei-ctl']);
            const exe = GLib.file_test(localBin, GLib.FileTest.IS_EXECUTABLE) ? localBin : 'yiwei-ctl';
            Gio.Subprocess.new([exe, ...argvTail], Gio.SubprocessFlags.NONE);
        } catch (_e) {
            // Silently ignore if yiwei-ctl is not installed
        }
    }
}
