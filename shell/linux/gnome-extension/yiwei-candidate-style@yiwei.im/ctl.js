// SPDX-License-Identifier: Apache-2.0
//
// Yiwei Shared Control Transport — GNOME Shell 45-51 non-blocking 0600 UDS client.
// Verifies socket ownership (same UID), 0600 mode, and NOFOLLOW_SYMLINKS before connect.
// Zero main-thread blocking, strict 20-command whitelist, safe destroy cancellation.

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
]);

// Commands safe to fall back to yiwei-ctl CLI when UDS socket is unavailable
// (excludes high-frequency key-repeat orb editing commands to avoid process storms).
const CLI_FALLBACK_CMDS = new Set([
    'voice-toggle',
    'panel',
    'panel-settings',
    'panel-toolbox',
    'toggle-lang',
    'voice-cancel',
    'voice-copy-done',
    'voice-dismiss',
    'orb-toggle',
    'orb-hide',
    'restart',
    'quit',
]);

const TEXT_ENCODER = new TextEncoder();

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
        if (this.isDestroyed() || typeof cmd !== 'string')
            return false;
        if (!CTL_CMD_WHITELIST.has(cmd) || /[\r\n\0]/.test(cmd))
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
        if (this.isDestroyed() || !CLI_FALLBACK_CMDS.has(cmd))
            return;
        try {
            const localBin = GLib.build_filenamev([GLib.get_home_dir(), '.local', 'bin', 'yiwei-ctl']);
            const exe = GLib.file_test(localBin, GLib.FileTest.IS_EXECUTABLE) ? localBin : 'yiwei-ctl';
            Gio.Subprocess.new([exe, cmd], Gio.SubprocessFlags.NONE);
        } catch (_e) {
            // Silently ignore if yiwei-ctl is not installed
        }
    }
}
