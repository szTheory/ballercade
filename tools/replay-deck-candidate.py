#!/usr/bin/env python3
"""Run a verified Linux Ballercade candidate using a private RetroArch profile."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

CORE = "core/ballercade_libretro.so"
FIRMWARE = "smoke/system/ballercade-boot.bin"
CART = "smoke/ballercade-cart.bin"
# RetroArch --verbose lines, observed with 1.14.0. A frontend that words these
# differently fails the replay instead of passing it unverified.
LOAD_FAILURES = ("Failed to load content", "Failed to open libretro core")
LOAD_MARKERS = (
    "[Core]: Loading dynamic libretro core from:",
    "[Content]: Loading content file:",
    "[Core]: Unloading game..",  # logged only when a game had loaded
)
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PNG_CHANNELS = {2: 3, 6: 4}  # 8-bit RGB and RGBA
MAX_PNG_PIXELS = 1 << 24


class PngError(ValueError):
    """The screenshot is not an 8-bit non-interlaced RGB or RGBA PNG."""


def _paeth(left: int, up: int, upper_left: int) -> int:
    estimate = left + up - upper_left
    to_left = abs(estimate - left)
    to_up = abs(estimate - up)
    to_upper_left = abs(estimate - upper_left)
    if to_left <= to_up and to_left <= to_upper_left:
        return left
    return up if to_up <= to_upper_left else upper_left


def decode_png(data: bytes) -> tuple[int, int, int, list[bytes]]:
    """Decode an 8-bit non-interlaced RGB or RGBA PNG into unfiltered rows."""
    if not data.startswith(PNG_SIGNATURE):
        raise PngError("not a PNG image")
    position = len(PNG_SIGNATURE)
    header: tuple[int, ...] | None = None
    compressed = bytearray()
    while position + 8 <= len(data):
        length = struct.unpack(">I", data[position:position + 4])[0]
        kind = data[position + 4:position + 8]
        start = position + 8
        end = start + length
        if end + 4 > len(data):
            raise PngError("truncated PNG chunk")
        payload = data[start:end]
        checksum = struct.unpack(">I", data[end:end + 4])[0]
        if zlib.crc32(kind + payload) & 0xFFFFFFFF != checksum:
            raise PngError("PNG chunk checksum mismatch")
        position = end + 4
        if kind == b"IHDR":
            if header is not None or length != 13:
                raise PngError("malformed PNG header")
            header = struct.unpack(">IIBBBBB", payload)
        elif kind == b"IDAT":
            if header is None:
                raise PngError("PNG data before header")
            compressed += payload
        elif kind == b"IEND":
            break
        elif kind == b"PLTE":
            raise PngError("unsupported PNG palette")
    if header is None or not compressed:
        raise PngError("incomplete PNG image")
    width, height, depth, color, compression, filter_method, interlace = header
    if (depth != 8 or color not in PNG_CHANNELS or compression != 0
            or filter_method != 0 or interlace != 0):
        raise PngError("unsupported PNG format (need 8-bit non-interlaced RGB or RGBA)")
    if width < 1 or height < 1 or width * height > MAX_PNG_PIXELS:
        raise PngError("unsupported PNG dimensions")
    channels = PNG_CHANNELS[color]
    stride = width * channels
    try:
        raw = zlib.decompress(bytes(compressed))
    except zlib.error as error:
        raise PngError(f"PNG data does not decompress: {error}") from error
    if len(raw) != height * (stride + 1):
        raise PngError("PNG data has the wrong size")
    rows: list[bytes] = []
    previous = bytes(stride)
    offset = 0
    for _ in range(height):
        filter_type = raw[offset]
        line = bytearray(raw[offset + 1:offset + 1 + stride])
        offset += stride + 1
        if filter_type > 4:
            raise PngError(f"unsupported PNG filter {filter_type}")
        for index in range(stride):
            if filter_type == 0:
                continue
            left = line[index - channels] if index >= channels else 0
            up = previous[index]
            upper_left = previous[index - channels] if index >= channels else 0
            if filter_type == 1:
                line[index] = (line[index] + left) & 0xFF
            elif filter_type == 2:
                line[index] = (line[index] + up) & 0xFF
            elif filter_type == 3:
                line[index] = (line[index] + (left + up) // 2) & 0xFF
            else:
                line[index] = (line[index] + _paeth(left, up, upper_left)) & 0xFF
        rows.append(bytes(line))
        previous = rows[-1]
    return width, height, channels, rows


def luminance(red: int, green: int, blue: int) -> int:
    """Integer Rec. 601 luma; pure grays keep their level."""
    return (299 * red + 587 * green + 114 * blue) // 1000


def scene_problem(png_bytes: bytes, expect_smoke_marker: bool) -> str | None:
    """Return why the screenshot is not intended evidence, or None."""
    try:
        _, _, channels, rows = decode_png(png_bytes)
    except PngError as error:
        return f"screenshot is unusable: {error}"
    first = (rows[0][0], rows[0][1], rows[0][2])
    uniform = True
    dark = mid = mid_high = bright = False
    for row in rows:
        for index in range(0, len(row), channels):
            red, green, blue = row[index], row[index + 1], row[index + 2]
            if (red, green, blue) != first:
                uniform = False
            level = luminance(red, green, blue)
            dark = dark or level <= 20
            mid = mid or 60 <= level <= 90
            mid_high = mid_high or 130 <= level <= 160
            bright = bright or level >= 240
    if uniform:
        return "uniform last frame"
    if expect_smoke_marker and not (dark and mid and mid_high and bright):
        return "bundled smoke screenshot lacks the fixture marker"
    return None


def smoke_marker_expected(args: argparse.Namespace) -> bool:
    """The bundled smoke pair carries the generated fixture marker; owner carts do not."""
    return getattr(args, "cart", None) is None



def write_config(profile: Path) -> Path:
    settings = {
        "system_directory": profile / "system",
        "savefile_directory": profile / "saves",
        "savestate_directory": profile / "states",
        "playlist_directory": profile / "playlists",
        "log_dir": profile / "logs",
        "rgui_config_directory": profile / "config",
        "input_remapping_directory": profile / "remaps",
        "core_options_path": profile / "config/core-options.cfg",
        "screenshot_directory": profile / "screenshots",
        "config_save_on_exit": "false",
        "history_list_enable": "false",
        "auto_overrides_enable": "false",
        "auto_remaps_enable": "false",
        "auto_shaders_enable": "false",
        "network_cmd_enable": "false",
        "video_font_enable": "false",
        "video_smooth": "false",
        "audio_enable": "false",
        "midi_driver": "null",
    }
    for value in settings.values():
        if re.search(r'["\r\n]', str(value)):
            raise ValueError("profile path contains characters invalid in a RetroArch config")
    config = profile / "retroarch.cfg"
    config.write_text("".join(f'{key} = "{value}"\n' for key, value in settings.items()))
    return config


def load_problem(log_text: str) -> str | None:
    """Return why the log does not show a loaded core and content, or None."""
    for line in LOAD_FAILURES:
        if line in log_text:
            return f"log reports '{line}'"
    for line in LOAD_MARKERS:
        if line not in log_text:
            return f"log lacks '{line}'"
    return None


def run_retroarch(
    args: argparse.Namespace, run_dir: Path, core: Path, content: Path, firmware: Path,
) -> list[str] | None:
    """Return one screenshot digest per verified attempt, or None on failure."""
    digests: list[str] = []
    for attempt in range(1, args.repeat + 1):
        profile = run_dir / f"attempt-{attempt}"
        for folder in ("system", "saves", "states", "logs", "playlists", "config",
                       "remaps", "screenshots", "xdg-config", "xdg-data", "xdg-cache",
                       "xdg-state"):
            (profile / folder).mkdir(parents=True)
        shutil.copyfile(firmware, profile / "system/ballercade-boot.bin")
        config = write_config(profile)
        screenshot = profile / "last-frame.png"
        log = profile / "logs/retroarch.log"
        xdg = {f"XDG_{key}_HOME": str(profile / f"xdg-{key.lower()}")
               for key in ("CONFIG", "DATA", "CACHE", "STATE")}
        env = {**os.environ, **xdg}
        if args.flatpak:
            # Flatpak replaces the XDG homes, including any passed with --env, so
            # set them by running env(1) inside the sandbox.
            command = ["flatpak", "run", "--die-with-parent", f"--filesystem={run_dir}",
                       "--command=env", "org.libretro.RetroArch",
                       *(f"{key}={value}" for key, value in xdg.items()), "retroarch"]
        else:
            command = [args.retroarch]
        command += ["--verbose", "--config", str(config), "-L", str(core),
                    "--max-frames", str(args.frames), "--max-frames-ss",
                    "--max-frames-ss-path", str(screenshot), str(content)]
        with log.open("wb") as stream:
            try:
                status = subprocess.run(
                    command, cwd=profile, env=env, stdin=subprocess.DEVNULL,
                    stdout=stream, stderr=subprocess.STDOUT, timeout=args.timeout,
                    check=False,
                ).returncode
            except subprocess.TimeoutExpired:
                print(f"attempt {attempt}: frontend timed out, see {log}", file=sys.stderr)
                return None
        if status or not screenshot.is_file() or not screenshot.stat().st_size:
            print(f"attempt {attempt}: no completed capture (exit {status}), see {log}",
                  file=sys.stderr)
            return None
        # A frontend can exit cleanly after a core/content refusal.
        problem = load_problem(log.read_text(errors="replace"))
        if problem:
            print(f"attempt {attempt}: load not verified, {problem}, see {log}", file=sys.stderr)
            return None
        problem = scene_problem(screenshot.read_bytes(), smoke_marker_expected(args))
        if problem:
            print(f"attempt {attempt}: scene not verified, {problem}, see {screenshot}",
                  file=sys.stderr)
            return None
        digests.append(hashlib.sha256(screenshot.read_bytes()).hexdigest())
        print(f"attempt {attempt}: loaded and ran {args.frames} frames, {screenshot}")
    if len(set(digests)) != 1:
        print("replay attempts produced different last frames: " +
              ", ".join(digest[:12] for digest in digests), file=sys.stderr)
        return None
    return digests


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("record", type=Path, help="candidate JSON with ZIP path and hosted digests")
    parser.add_argument("--archive", type=Path, help="override the ZIP location in the record")
    parser.add_argument("--firmware", type=Path, help="use local firmware instead of the bundled smoke pair")
    parser.add_argument("--cart", type=Path, help="use a local raw cart instead of the bundled smoke pair")
    frontend = parser.add_mutually_exclusive_group()
    frontend.add_argument("--retroarch", default="retroarch", help="existing native Linux executable")
    frontend.add_argument("--flatpak", action="store_true", help="use the installed RetroArch Flatpak")
    parser.add_argument("--frames", type=int, default=180)
    parser.add_argument("--repeat", type=int, default=2)
    parser.add_argument("--timeout", type=int, default=30, help="wall seconds allowed per attempt")
    args = parser.parse_args()
    if (args.firmware is None) != (args.cart is None):
        parser.error("--firmware and --cart must be supplied together")
    if not (1 <= args.frames <= 3600 and 1 <= args.repeat <= 5 and 1 <= args.timeout <= 120):
        parser.error("use 1–3600 frames, 1–5 attempts and a 1–120 second timeout")
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        parser.error("the exact core requires Linux x86_64, including a compatible local VM")

    project = Path(__file__).resolve().parent.parent
    verifier = runpy.run_path(str(project / "tools/verify-deck-candidate.py"))
    try:
        record = json.loads(args.record.read_text())
        archive_sha = record["archive_sha256"]
        core_sha = record["core_sha256"]
        if not all(isinstance(s, str) and re.fullmatch(r"[0-9a-f]{64}", s)
                   for s in (archive_sha, core_sha)):
            raise ValueError("candidate record requires separate lowercase archive and core digests")
        archive = args.archive or project / record["local_zip"]
        archive = archive.resolve(strict=True)
        if not archive.is_file() or archive.stat().st_size > verifier["MAX_ARCHIVE_BYTES"]:
            raise ValueError("candidate ZIP is unavailable or exceeds the size limit")
        if args.retroarch and os.sep in args.retroarch:
            args.retroarch = str(Path(args.retroarch).resolve(strict=True))

        local = project / ".local"
        output = local / "retroarch-replays"
        if local.is_symlink() or output.is_symlink():
            raise ValueError("replay output must stay in the checkout's private .local directory")
        output.mkdir(mode=0o700, parents=True, exist_ok=True)
        run_dir = Path(tempfile.mkdtemp(dir=output, prefix="replay-"))
        with tempfile.TemporaryDirectory(dir=run_dir) as scratch:
            pinned_zip = Path(scratch) / "candidate.zip"
            shutil.copyfile(archive, pinned_zip)
            verifier["verify"](pinned_zip, archive_sha, core_sha)
            with zipfile.ZipFile(pinned_zip) as package:
                core = run_dir / "ballercade_libretro.so"
                core.write_bytes(package.read(CORE))
                if args.cart:
                    firmware, content = args.firmware, args.cart
                else:
                    firmware, content = run_dir / "boot.bin", run_dir / "smoke.bin"
                    firmware.write_bytes(package.read(FIRMWARE))
                    content.write_bytes(package.read(CART))

        if hashlib.sha256(core.read_bytes()).hexdigest() != core_sha:
            raise ValueError("staged core checksum mismatch")
        if args.cart:
            for label, path, sizes in (
                ("firmware", firmware, (8192,)), ("cartridge", content, (4096, 8192)),
            ):
                if not path.is_file() or path.stat().st_size not in sizes:
                    raise ValueError(f"load refused: unsupported {label} extent")
            local_firmware, local_cart = run_dir / "boot.bin", run_dir / "content.bin"
            shutil.copyfile(firmware, local_firmware)
            shutil.copyfile(content, local_cart)
            firmware, content = local_firmware, local_cart
        print(f"Private replay directory: {run_dir}", flush=True)
        digests = run_retroarch(args, run_dir, core, content, firmware)
        if digests is None:
            return 1
        (run_dir / "replay.json").write_text(json.dumps({
            "archive_sha256": archive_sha, "core_sha256": core_sha,
            "frames": args.frames, "clean_attempts": args.repeat,
            "screenshot_sha256": digests,
        }, indent=2) + "\n")
        return 0
    except (OSError, ValueError, KeyError, TypeError, verifier["CandidateError"]) as error:
        print(f"replay failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
