#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""Unit tests for tools/stage_mac_app.py signing identity and HiDPI TIFF auditing."""
from __future__ import annotations
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOOLS_DIR = os.path.normpath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools")
)
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import stage_mac_app as stage_mod  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
