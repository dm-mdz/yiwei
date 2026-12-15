#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""Unit tests for tools/stage_mac_app.py signing identity and HiDPI TIFF auditing."""
from __future__ import annotations
import io
import os
import plistlib
import struct
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

REPO_ROOT = os.path.normpath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
)
TOOLS_DIR = os.path.join(REPO_ROOT, "tools")
MAC_PKG_DIR = os.path.join(REPO_ROOT, "packaging", "mac")
for _d in (TOOLS_DIR, MAC_PKG_DIR):
    if _d not in sys.path:
        sys.path.insert(0, _d)

import stage_mac_app as stage_mod  # noqa: E402
import package_mac as pkg_mod  # noqa: E402


class TestDetectDefaultSigningIdentity(unittest.TestCase):
    def _cp(self, rc: int, stdout: str) -> subprocess.CompletedProcess[str]:
        return subprocess.CompletedProcess([], rc, stdout, "")

    def test_prefers_developer_id_over_apple_development(self) -> None:
        out = (
            f'  1) {"A" * 40} "Apple Development: Alice (TEAM1)"\n'
            f'  2) {"B" * 40} "Developer ID Application: Bob (TEAM2)"\n'
            "     2 valid identities found\n"
        )
        with mock.patch.object(subprocess, "run", return_value=self._cp(0, out)):
            self.assertEqual(
                stage_mod.detect_default_signing_identity(),
                "Developer ID Application: Bob (TEAM2)",
            )

    def test_falls_back_to_apple_development_and_ignores_expired_dev_id(self) -> None:
        out = (
            f'  1) {"A" * 40} "Apple Development: Alice (TEAM1)"\n'
            f'  2) {"B" * 40} "Developer ID Application: Expired (TEAM2)" (CSSMERR_TP_CERT_EXPIRED)\n'
        )
        with mock.patch.object(subprocess, "run", return_value=self._cp(0, out)):
            self.assertEqual(
                stage_mod.detect_default_signing_identity(),
                "Apple Development: Alice (TEAM1)",
            )

    def test_duplicate_cn_returns_sha1_fingerprint(self) -> None:
        sha_first = "1234567890abcdef1234567890abcdef12345678"
        sha_second = "fedcba0987654321fedcba0987654321fedcba09"
        out = (
            f'  1) {sha_first} "Developer ID Application: Dup Corp (TEAM9)"\n'
            f'  2) {sha_second} "Developer ID Application: Dup Corp (TEAM9)"\n'
            "     2 valid identities found\n"
        )
        with mock.patch.object(subprocess, "run", return_value=self._cp(0, out)):
            self.assertEqual(
                stage_mod.detect_default_signing_identity(),
                sha_first.upper(),
            )

    def test_empty_or_missing_security_returns_adhoc(self) -> None:
        with mock.patch.object(
            subprocess, "run", return_value=self._cp(0, "     0 valid identities found\n")
        ):
            self.assertEqual(stage_mod.detect_default_signing_identity(), "-")
        with mock.patch.object(subprocess, "run", side_effect=FileNotFoundError()):
            self.assertEqual(stage_mod.detect_default_signing_identity(), "-")


def _make_rgba_buffer(
    w: int,
    h: int,
    ink_box: tuple[int, int, int, int] | None,
    corner_alpha: int = 0,
    ink_rgb: tuple[int, int, int] = (0, 0, 0),
) -> bytes:
    buf = bytearray(w * h * 4)
    if ink_box is not None:
        x0, y0, x1, y1 = ink_box
        for y in range(y0, y1):
            for x in range(x0, x1):
                off = (y * w + x) * 4
                buf[off] = ink_rgb[0]
                buf[off + 1] = ink_rgb[1]
                buf[off + 2] = ink_rgb[2]
                buf[off + 3] = 255
    if corner_alpha:
        buf[3] = corner_alpha
    return bytes(buf)


def _write_test_tiff(
    path: str,
    frames: list[tuple[int, int, int, bytes]],
    endian: str = "<",
    with_alpha_tag: bool = True,
) -> None:
    """Write a minimal multi-IFD Baseline TIFF 6.0 uncompressed RGBA file for tests."""
    out = bytearray()
    out += b"II" if endian == "<" else b"MM"
    out += struct.pack(endian + "HI", 42, 0)

    prev_next_ifd_pos = 4
    for w, h, dpi, pixels in frames:
        if len(out) % 2:
            out += b"\x00"
        pixel_off = len(out)
        out += pixels

        bps_off = len(out)
        out += struct.pack(endian + "4H", 8, 8, 8, 8)
        xres_off = len(out)
        out += struct.pack(endian + "II", dpi, 1)
        yres_off = len(out)
        out += struct.pack(endian + "II", dpi, 1)

        entries: list[tuple[int, int, int, bytes]] = [
            (256, 4, 1, struct.pack(endian + "I", w)),
            (257, 4, 1, struct.pack(endian + "I", h)),
            (258, 3, 4, struct.pack(endian + "I", bps_off)),
            (259, 3, 1, struct.pack(endian + "HH", 1, 0)),
            (273, 4, 1, struct.pack(endian + "I", pixel_off)),
            (277, 3, 1, struct.pack(endian + "HH", 4, 0)),
            (278, 4, 1, struct.pack(endian + "I", h)),
            (279, 4, 1, struct.pack(endian + "I", len(pixels))),
            (282, 5, 1, struct.pack(endian + "I", xres_off)),
            (283, 5, 1, struct.pack(endian + "I", yres_off)),
            (296, 3, 1, struct.pack(endian + "HH", 2, 0)),
        ]
        if with_alpha_tag:
            entries.append((338, 3, 1, struct.pack(endian + "HH", 1, 0)))

        ifd_off = len(out)
        struct.pack_into(endian + "I", out, prev_next_ifd_pos, ifd_off)
        out += struct.pack(endian + "H", len(entries))
        for tag, ftype, cnt, val in entries:
            out += struct.pack(endian + "HHI", tag, ftype, cnt) + val
        prev_next_ifd_pos = len(out)
        out += struct.pack(endian + "I", 0)

    with open(path, "wb") as fp:
        fp.write(out)


class TestAuditImeIconTiff(unittest.TestCase):
    def test_valid_hidpi_multires_tiff_little_and_big_endian(self) -> None:
        px1x = _make_rgba_buffer(18, 18, (4, 4, 14, 14))
        px2x = _make_rgba_buffer(36, 36, (8, 8, 28, 28))
        with tempfile.TemporaryDirectory() as td:
            for endian, name in (("<", "ime_le.tiff"), (">", "ime_be.tiff")):
                p = os.path.join(td, name)
                _write_test_tiff(p, [(18, 18, 72, px1x), (36, 36, 144, px2x)], endian=endian)
                frames = stage_mod.audit_ime_icon_tiff(p)
                self.assertEqual(len(frames), 2)
                self.assertEqual(frames[0]["width"], 18)
                self.assertEqual(frames[1]["width"], 36)
                self.assertTrue(frames[1]["corners_transparent"])
                self.assertTrue(frames[1]["monochrome_black"])
                self.assertGreaterEqual(int(frames[1]["ink_pixels"]), 100)  # type: ignore[arg-type]

    def test_rejects_single_frame_1x_only(self) -> None:
        px1x = _make_rgba_buffer(18, 18, (4, 4, 14, 14))
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "only_1x.tiff")
            _write_test_tiff(p, [(18, 18, 72, px1x)])
            with self.assertRaisesRegex(RuntimeError, "multi-resolution"):
                stage_mod.audit_ime_icon_tiff(p)

    def test_rejects_missing_2x_resolution(self) -> None:
        px1x = _make_rgba_buffer(18, 18, (4, 4, 14, 14))
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "dup_1x.tiff")
            _write_test_tiff(p, [(18, 18, 72, px1x), (18, 18, 72, px1x)])
            with self.assertRaisesRegex(RuntimeError, "@2x"):
                stage_mod.audit_ime_icon_tiff(p)

    def test_rejects_wrong_dpi_logical_size(self) -> None:
        px1x = _make_rgba_buffer(18, 18, (4, 4, 14, 14))
        px2x = _make_rgba_buffer(36, 36, (8, 8, 28, 28))
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "wrong_dpi.tiff")
            _write_test_tiff(p, [(18, 18, 72, px1x), (36, 36, 72, px2x)])
            with self.assertRaisesRegex(RuntimeError, "logical size"):
                stage_mod.audit_ime_icon_tiff(p)

    def test_rejects_opaque_corner_or_colored_or_empty_ink(self) -> None:
        px1x = _make_rgba_buffer(18, 18, (4, 4, 14, 14))
        with tempfile.TemporaryDirectory() as td:
            p_corner = os.path.join(td, "opaque_corner.tiff")
            _write_test_tiff(
                p_corner,
                [(18, 18, 72, px1x), (36, 36, 144, _make_rgba_buffer(36, 36, (8, 8, 28, 28), corner_alpha=255))],
            )
            with self.assertRaisesRegex(RuntimeError, "corners"):
                stage_mod.audit_ime_icon_tiff(p_corner)

            p_color = os.path.join(td, "color_ink.tiff")
            _write_test_tiff(
                p_color,
                [(18, 18, 72, px1x), (36, 36, 144, _make_rgba_buffer(36, 36, (8, 8, 28, 28), ink_rgb=(200, 30, 30)))],
            )
            with self.assertRaisesRegex(RuntimeError, "monochrome"):
                stage_mod.audit_ime_icon_tiff(p_color)

            p_blank = os.path.join(td, "blank.tiff")
            _write_test_tiff(
                p_blank,
                [(18, 18, 72, px1x), (36, 36, 144, _make_rgba_buffer(36, 36, None))],
            )
            with self.assertRaisesRegex(RuntimeError, "ink pixels"):
                stage_mod.audit_ime_icon_tiff(p_blank)

    def test_rejects_bad_header(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            p = os.path.join(td, "bad.tiff")
            with open(p, "wb") as fp:
                fp.write(b"%PDF-1.4" + b"0" * 200)
            with self.assertRaisesRegex(RuntimeError, "byte-order"):
                stage_mod.audit_ime_icon_tiff(p)


class TestStageMacSigningAndRedaction(unittest.TestCase):
    def _cp(self, rc: int = 0, stdout: str = "", stderr: str = "") -> subprocess.CompletedProcess[str]:
        return subprocess.CompletedProcess([], rc, stdout, stderr)

    def test_redact_identity_hides_cn_and_team_id(self) -> None:
        fake_team = "Z9" * 5
        fake_dev_id = f"Developer ID Application: Example Person ({fake_team})"
        fake_sha1 = "a1b2c3d4" * 5
        self.assertEqual(stage_mod.redact_identity(None), "(none)")
        self.assertEqual(stage_mod.redact_identity("-"), "ad-hoc (-)")
        self.assertEqual(
            stage_mod.redact_identity(fake_dev_id),
            "Developer ID Application (redacted)",
        )
        self.assertNotIn("Example Person", stage_mod.redact_identity(fake_dev_id))
        self.assertNotIn(fake_team, stage_mod.redact_identity(fake_dev_id))
        self.assertEqual(
            stage_mod.redact_identity("Apple Development: Dev User (DEV01)"),
            "Apple Development (redacted)",
        )
        self.assertEqual(stage_mod.redact_identity(fake_sha1), "sha1 (redacted)")
        self.assertNotIn("a1b2c3d4", stage_mod.redact_identity(fake_sha1))

    def test_redact_cmd_and_run_cmd_failure_never_leak_identity(self) -> None:
        fake_team = "Q7" * 5
        fake_dev_id = f"Developer ID Application: Secret Holder ({fake_team})"
        cmd = ["codesign", "--force", "--sign", fake_dev_id, "/tmp/Yiwei.app"]
        redacted = stage_mod.redact_cmd_for_log(cmd)
        self.assertIn("Developer ID Application (redacted)", redacted)
        self.assertNotIn("Secret Holder", redacted)
        self.assertNotIn(fake_team, redacted)

        err_buf = io.StringIO()
        with mock.patch.object(
            subprocess,
            "run",
            return_value=self._cp(1, "", f"error: {fake_dev_id}: no identity found ({fake_team})"),
        ):
            with redirect_stderr(err_buf):
                with self.assertRaises(RuntimeError) as ctx:
                    stage_mod.codesign_item(fake_dev_id, "/tmp/Yiwei.app", use_timestamp=True)
        self.assertNotIn("Secret Holder", str(ctx.exception))
        self.assertNotIn(fake_team, str(ctx.exception))
        self.assertNotIn("Secret Holder", err_buf.getvalue())
        self.assertNotIn(fake_team, err_buf.getvalue())

    def test_should_enable_hardened_runtime(self) -> None:
        self.assertFalse(stage_mod.should_enable_hardened_runtime("-", use_timestamp=False))
        self.assertFalse(stage_mod.should_enable_hardened_runtime("-", use_timestamp=True))
        self.assertTrue(
            stage_mod.should_enable_hardened_runtime("-", use_timestamp=False, hardened_runtime=True)
        )
        self.assertTrue(
            stage_mod.should_enable_hardened_runtime(
                "Developer ID Application: Demo (DEV01)", use_timestamp=True
            )
        )
        self.assertFalse(
            stage_mod.should_enable_hardened_runtime(
                "Developer ID Application: Demo (DEV01)", use_timestamp=False
            )
        )

    def test_sign_bundle_inside_out_order_runtime_entitlements_and_redacted_log(self) -> None:
        fake_team = "M4" * 5
        fake_dev_id = f"Developer ID Application: Signer Name ({fake_team})"
        ent_ime = os.path.join(REPO_ROOT, "packaging", "mac", "entitlements-ime.plist")
        self.assertTrue(os.path.isfile(ent_ime))

        with tempfile.TemporaryDirectory() as td:
            app = os.path.join(td, "Yiwei.app")
            fw_dir = os.path.join(app, "Contents", "Frameworks")
            macos_dir = os.path.join(app, "Contents", "MacOS")
            os.makedirs(fw_dir)
            os.makedirs(macos_dir)
            for fname in ("libonnxruntime.dylib", "librime.1.dylib", "libsherpa-onnx-c-api.dylib"):
                with open(os.path.join(fw_dir, fname), "wb") as fp:
                    fp.write(b"stub")
            with open(os.path.join(macos_dir, "yiwei_d"), "wb") as fp:
                fp.write(b"stub")

            recorded_cmds: list[list[str]] = []

            def fake_run(cmd: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
                recorded_cmds.append(list(cmd))
                return self._cp(0)

            out_buf = io.StringIO()
            with mock.patch.object(subprocess, "run", side_effect=fake_run):
                with redirect_stdout(out_buf):
                    stage_mod.sign_bundle(
                        app,
                        fake_dev_id,
                        use_timestamp=True,
                        hardened_runtime=False,
                        entitlements=ent_ime,
                    )

            sign_cmds = [c for c in recorded_cmds if c[:2] == ["codesign", "--force"]]
            self.assertEqual(len(sign_cmds), 5)
            signed_targets = [os.path.basename(c[-1]) for c in sign_cmds]
            self.assertEqual(
                signed_targets,
                [
                    "libonnxruntime.dylib",
                    "librime.1.dylib",
                    "libsherpa-onnx-c-api.dylib",
                    "yiwei_d",
                    "Yiwei.app",
                ],
            )
            # All 5 must have --timestamp and --options runtime
            for cmd in sign_cmds:
                self.assertIn("--timestamp", cmd)
                self.assertIn("--options", cmd)
                self.assertEqual(cmd[cmd.index("--options") + 1], "runtime")
            # dylibs must NOT get --entitlements; yiwei_d and Yiwei.app MUST get ent_ime
            for cmd in sign_cmds[:3]:
                self.assertNotIn("--entitlements", cmd)
            for cmd in sign_cmds[3:]:
                self.assertIn("--entitlements", cmd)
                self.assertEqual(cmd[cmd.index("--entitlements") + 1], ent_ime)
            # Last command must be --verify --deep --strict
            self.assertEqual(recorded_cmds[-1][:4], ["codesign", "--verify", "--deep", "--strict"])
            # Stdout must be completely redacted
            stdout_text = out_buf.getvalue()
            self.assertIn("Developer ID Application (redacted)", stdout_text)
            self.assertIn("runtime=on", stdout_text)
            self.assertNotIn("Signer Name", stdout_text)
            self.assertNotIn(fake_team, stdout_text)

    def test_sign_tools_bundle_inside_out_with_tools_entitlements(self) -> None:
        fake_dev_id = "Developer ID Application: Tools Signer (DEV02)"
        ent_tools = os.path.join(REPO_ROOT, "packaging", "mac", "entitlements-tools.plist")
        self.assertTrue(os.path.isfile(ent_tools))

        with tempfile.TemporaryDirectory() as td:
            app = os.path.join(td, "YiweiTools.app")
            macos_dir = os.path.join(app, "Contents", "MacOS")
            os.makedirs(macos_dir)
            for bname in ("yiwei_share_d", "yiwei_capture"):
                with open(os.path.join(macos_dir, bname), "wb") as fp:
                    fp.write(b"stub")

            recorded_cmds: list[list[str]] = []

            def fake_run(cmd: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
                recorded_cmds.append(list(cmd))
                return self._cp(0)

            out_buf = io.StringIO()
            with mock.patch.object(subprocess, "run", side_effect=fake_run):
                with redirect_stdout(out_buf):
                    stage_mod.sign_tools_bundle(
                        app,
                        fake_dev_id,
                        use_timestamp=True,
                        hardened_runtime=True,
                        entitlements=ent_tools,
                    )

            sign_cmds = [c for c in recorded_cmds if c[:2] == ["codesign", "--force"]]
            self.assertEqual(
                [os.path.basename(c[-1]) for c in sign_cmds],
                ["yiwei_share_d", "yiwei_capture", "YiweiTools.app"],
            )
            for cmd in sign_cmds:
                self.assertIn("--options", cmd)
                self.assertIn("--entitlements", cmd)
                self.assertEqual(cmd[cmd.index("--entitlements") + 1], ent_tools)
            self.assertNotIn("Tools Signer", out_buf.getvalue())

    def test_entitlements_plists_and_forbidden_bundle_files(self) -> None:
        ent_ime = os.path.join(REPO_ROOT, "packaging", "mac", "entitlements-ime.plist")
        ent_tools = os.path.join(REPO_ROOT, "packaging", "mac", "entitlements-tools.plist")
        with open(ent_ime, "rb") as fp:
            ime_data = plistlib.load(fp)
        with open(ent_tools, "rb") as fp:
            tools_data = plistlib.load(fp)
        self.assertEqual(ime_data, {"com.apple.security.device.audio-input": True})
        self.assertEqual(tools_data, {})

        for bad_name in (
            "dev.cer",
            "cert.pfx",
            "local.env",
            "voice.onnx",
            "yiwei_ext.dict.yaml",
            "pinyin_simp.dict.yaml",
        ):
            with tempfile.TemporaryDirectory() as td:
                with open(os.path.join(td, bad_name), "wb") as fp:
                    fp.write(b"bad")
                with self.assertRaises(RuntimeError):
                    stage_mod.audit_bundle_forbidden_files(td)


class TestPackageMacTool(unittest.TestCase):
    def _cp(self, rc: int = 0, stdout: str = "", stderr: str = "") -> subprocess.CompletedProcess[str]:
        return subprocess.CompletedProcess([], rc, stdout, stderr)

    def test_load_env_file_pure_python_and_precedence(self) -> None:
        fake_team = "K8" * 5
        fake_id = f"Developer ID Application: Env Person ({fake_team})"
        fake_prof = "example-notary-prof"
        key_sign = "YIWEI_SIGN_ID"
        key_prof = "YIWEI_NOTARY_PROFILE"
        with tempfile.TemporaryDirectory() as td:
            env_file = os.path.join(td, "custom.env")
            with open(env_file, "w", encoding="utf-8") as fp:
                fp.write(
                    "# comment\n"
                    f'export {key_sign}="{fake_id}"\n'
                    f"{key_prof}={fake_prof} # inline comment\n"
                )
            parsed = pkg_mod.load_env_file(env_file)
            self.assertEqual(parsed[key_sign], fake_id)
            self.assertEqual(parsed[key_prof], fake_prof)

            with mock.patch.dict(os.environ, {}, clear=True):
                sign_id, profile, _src = pkg_mod.resolve_credentials(
                    repo_root=td,
                    cli_sign_id=None,
                    cli_notary_profile=None,
                    env_file_arg=env_file,
                    allow_adhoc=False,
                )
                self.assertEqual(sign_id, fake_id)
                self.assertEqual(profile, fake_prof)

    def test_missing_sign_id_fails_without_allow_adhoc_and_succeeds_with_flag(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            with mock.patch.dict(os.environ, {}, clear=True):
                with self.assertRaisesRegex(ValueError, "missing YIWEI_SIGN_ID"):
                    pkg_mod.resolve_credentials(
                        repo_root=td,
                        cli_sign_id=None,
                        cli_notary_profile=None,
                        env_file_arg=None,
                        allow_adhoc=False,
                    )
                sign_id, profile, _src = pkg_mod.resolve_credentials(
                    repo_root=td,
                    cli_sign_id=None,
                    cli_notary_profile=None,
                    env_file_arg=None,
                    allow_adhoc=True,
                )
                self.assertEqual(sign_id, "-")
                self.assertIsNone(profile)

    def test_notarize_and_updater_zip_redacts_profile(self) -> None:
        secret_prof = "my-ultra-secret-notary-prof"
        secrets = pkg_mod.build_secret_scrub_list(None, secret_prof)
        recorded: list[list[str]] = []

        def fake_run(cmd: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
            recorded.append(list(cmd))
            if cmd[:3] == ["xcrun", "notarytool", "submit"]:
                return self._cp(0, '{"id":"sub-12345","status":"Accepted"}', "")
            if cmd[0] == "ditto":
                with open(cmd[-1], "wb") as fp:
                    fp.write(b"PK-stub")
            return self._cp(0)

        with tempfile.TemporaryDirectory() as td:
            app_dir = os.path.join(td, "Yiwei.app")
            os.makedirs(app_dir)
            out_zip = os.path.join(td, "Yiwei-0.2.0-macOS-arm64.zip")
            out_buf = io.StringIO()
            with mock.patch.object(subprocess, "run", side_effect=fake_run):
                with redirect_stdout(out_buf):
                    notarized, stapled = pkg_mod.build_updater_zip(
                        staged_ime_app=app_dir,
                        out_zip=out_zip,
                        notary_profile=secret_prof,
                        formal=True,
                        secrets=secrets,
                    )
            self.assertTrue(notarized)
            self.assertTrue(stapled)
            self.assertNotIn(secret_prof, out_buf.getvalue())
            self.assertIn("keychain-profile (redacted)", out_buf.getvalue())
            # Verify sequence: ditto -> notarytool -> stapler staple -> stapler validate -> codesign verify -> re-ditto
            verbs = [c[0:3] if c[0] == "xcrun" else c[0:2] for c in recorded]
            self.assertEqual(
                verbs,
                [
                    ["ditto", "-c"],
                    ["xcrun", "notarytool", "submit"],
                    ["xcrun", "stapler", "staple"],
                    ["xcrun", "stapler", "validate"],
                    ["codesign", "--verify"],
                    ["ditto", "-c"],
                ],
            )


if __name__ == "__main__":
    unittest.main()
