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
import subprocess
import sys
import tempfile
import zipfile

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
