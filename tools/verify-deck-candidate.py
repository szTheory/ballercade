#!/usr/bin/env python3
"""Verify the exact file allowlist and checksums in a Deck candidate stage or ZIP."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import stat
import sys
import zlib
import zipfile
from pathlib import Path

BASE_FILES = frozenset({
    "core/ballercade_libretro.so",
    "smoke/system/ballercade-boot.bin",
    "smoke/ballercade-cart.bin",
    "THIRD-PARTY-NOTICES.md",
    "docs/stock-home.md",
    "docs/libretro-harness.md",
    "docs/steam-deck-candidate.md",
    "candidate-manifest.json",
    "SHA256SUMS",
})
GRAPHICS_CART = "smoke/ballercade-graphics-cart.bin"
INFO = "core/ballercade_libretro.info"
# Version 3 added the project licence; version 4 added the RetroArch core info
# descriptor; version 5 added the control profiles document. Older packages
# still verify.
VERSION_FILES = {
    1: BASE_FILES,
    2: BASE_FILES | {GRAPHICS_CART},
    3: BASE_FILES | {GRAPHICS_CART, "LICENSE"},
    4: BASE_FILES | {GRAPHICS_CART, "LICENSE", INFO},
    5: BASE_FILES | {GRAPHICS_CART, "LICENSE", INFO, "docs/control-profiles.md"},
}
ALLOWLIST = VERSION_FILES[5]
EXPECTED_DIRS = frozenset({"core", "smoke", "smoke/system", "docs"})
EXPECTED_BOOT_SHA256 = "2f17e00fc083be6ac9988ed8f574d6b10e88724475d619b36e9e7cd580a61c56"
EXPECTED_CART_SHA256 = "aae7b80e51a78cd887f9fc901d88516bcaa2459f8ebe9dcd8e7ffb2385725c79"
EXPECTED_GRAPHICS_SHA256 = "c67a2901f4bf1a7084f7138e0bf5bcd18acbb1e00473f1a3334919a295993bf9"
MAX_FILE_BYTES = 64 * 1024 * 1024
MAX_TOTAL_BYTES = 128 * 1024 * 1024
MAX_ARCHIVE_BYTES = 64 * 1024 * 1024
MAX_ZIP_ENTRIES = len(ALLOWLIST) + len(EXPECTED_DIRS)
HEX_256 = re.compile(r"^[0-9a-fA-F]{64}$")
SOURCE_SHA = re.compile(r"^[0-9a-fA-F]{40}$")
CHECKSUM_LINE = re.compile(r"^([0-9a-fA-F]{64})  ([^\r\n]+)$")
INFO_LINE = re.compile(r'^([A-Za-z0-9_]+) = "([^"]*)"$')


class CandidateError(ValueError):
    """Raised when a stage or archive does not match the candidate contract."""


def _digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _check_expected_digest(value: str | None, label: str) -> str | None:
    if value is None:
        return None
    if not HEX_256.fullmatch(value):
        raise CandidateError(f"{label} must be exactly 64 hexadecimal characters")
    return value.lower()


def _safe_relative_name(name: str, *, directory: bool = False) -> str:
    if not name or "\x00" in name or "\\" in name or ":" in name:
        raise CandidateError(f"unsafe package path: {name!r}")
    normalized = name[:-1] if directory and name.endswith("/") else name
    if not normalized or normalized.startswith("/") or normalized.endswith("/"):
        raise CandidateError(f"unsafe package path: {name!r}")
    if any(part in ("", ".", "..") for part in normalized.split("/")):
        raise CandidateError(f"unsafe package path: {name!r}")
    return normalized


def _check_limits(path: str, size: int, total: int) -> int:
    if size < 0 or size > MAX_FILE_BYTES:
        raise CandidateError(f"{path}: file size is outside the verifier limit")
    total += size
    if total > MAX_TOTAL_BYTES:
        raise CandidateError("package exceeds the verifier's total uncompressed size limit")
    return total


def _read_stage(root: Path) -> dict[str, bytes]:
    if root.is_symlink() or not root.is_dir():
        raise CandidateError("stage path must be a real directory")
    found: dict[str, bytes] = {}
    total = 0

    def walk(directory: Path, prefix: str = "") -> None:
        nonlocal total
        try:
            entries = sorted(directory.iterdir(), key=lambda item: item.name)
        except OSError as error:
            raise CandidateError(f"cannot read stage directory: {error}") from error
        for entry in entries:
            relative = f"{prefix}/{entry.name}" if prefix else entry.name
            relative = _safe_relative_name(relative)
            try:
                mode = entry.lstat().st_mode
            except OSError as error:
                raise CandidateError(f"{relative}: cannot inspect stage entry: {error}") from error
            if stat.S_ISLNK(mode):
                raise CandidateError(f"{relative}: symbolic links are not allowed")
            if stat.S_ISDIR(mode):
                if relative not in EXPECTED_DIRS:
                    raise CandidateError(f"unexpected directory: {relative}")
                walk(entry, relative)
                continue
            if not stat.S_ISREG(mode):
                raise CandidateError(f"{relative}: only regular files are allowed")
            if relative not in ALLOWLIST:
                raise CandidateError(f"unexpected file: {relative}")
            total = _check_limits(relative, entry.stat().st_size, total)
            try:
                found[relative] = entry.read_bytes()
            except OSError as error:
                raise CandidateError(f"{relative}: cannot read stage file: {error}") from error

    walk(root)
    missing = sorted(BASE_FILES - found.keys())
    if missing:
        raise CandidateError("missing file(s): " + ", ".join(missing))
    return found


def _zip_entry_kind(info: zipfile.ZipInfo) -> tuple[str, bool]:
    is_directory = info.is_dir()
    name = _safe_relative_name(info.filename, directory=is_directory)
    mode = stat.S_IFMT(info.external_attr >> 16)
    if info.flag_bits & 0x1:
        raise CandidateError(f"{name}: encrypted ZIP entries are not allowed")
    if is_directory:
        if mode not in (0, stat.S_IFDIR) or info.file_size != 0:
            raise CandidateError(f"{name}: invalid directory entry")
        return name, True
    if mode not in (0, stat.S_IFREG):
        raise CandidateError(f"{name}: only regular ZIP files are allowed")
    return name, False


def _hash_file(path: Path) -> str:
    digest = hashlib.sha256()
    try:
        with path.open("rb") as stream:
            while chunk := stream.read(1024 * 1024):
                digest.update(chunk)
    except OSError as error:
        raise CandidateError(f"cannot read archive: {error}") from error
    return digest.hexdigest()


def _read_zip(path: Path) -> dict[str, bytes]:
    infos: dict[str, zipfile.ZipInfo] = {}
    seen: set[str] = set()
    total = 0
    try:
        with zipfile.ZipFile(path) as archive:
            infos_in_archive = archive.infolist()
            if len(infos_in_archive) > MAX_ZIP_ENTRIES:
                raise CandidateError("ZIP contains more entries than the candidate layout permits")
            for info in infos_in_archive:
                name, is_directory = _zip_entry_kind(info)
                if name in seen:
                    raise CandidateError(f"duplicate ZIP entry: {name}")
                seen.add(name)
                if is_directory:
                    if name not in EXPECTED_DIRS:
                        raise CandidateError(f"unexpected ZIP directory: {name}")
                    continue
                if name not in ALLOWLIST:
                    raise CandidateError(f"unexpected ZIP file: {name}")
                total = _check_limits(name, info.file_size, total)
                infos[name] = info
            missing = sorted(BASE_FILES - infos.keys())
            if missing:
                raise CandidateError("missing ZIP file(s): " + ", ".join(missing))
            # No payload is read until every entry name, type, and size is accepted.
            files = {name: archive.read(info) for name, info in infos.items()}
    except CandidateError:
        raise
    except (OSError, zipfile.BadZipFile, RuntimeError, zlib.error) as error:
        raise CandidateError(f"cannot read ZIP safely: {error}") from error
    return files


def _verify_checksums(files: dict[str, bytes]) -> None:
    checksum_files = files.keys() - {"SHA256SUMS"}
    try:
        text = files["SHA256SUMS"].decode("ascii")
    except UnicodeDecodeError as error:
        raise CandidateError("SHA256SUMS must be ASCII") from error
    if not text.endswith("\n"):
        raise CandidateError("SHA256SUMS must end with a newline")
    rows: dict[str, str] = {}
    for line_number, line in enumerate(text.splitlines(), start=1):
        match = CHECKSUM_LINE.fullmatch(line)
        if not match:
            raise CandidateError(f"SHA256SUMS line {line_number} is malformed")
        digest, name = match.groups()
        name = _safe_relative_name(name)
        if name not in checksum_files:
            raise CandidateError(f"SHA256SUMS line {line_number} names a non-payload path: {name}")
        if name in rows:
            raise CandidateError(f"SHA256SUMS contains a duplicate path: {name}")
        rows[name] = digest.lower()
    if rows.keys() != checksum_files:
        missing = sorted(checksum_files - rows.keys())
        extra = sorted(rows.keys() - checksum_files)
        detail = []
        if missing:
            detail.append("missing " + ", ".join(missing))
        if extra:
            detail.append("extra " + ", ".join(extra))
        raise CandidateError("SHA256SUMS coverage is incomplete: " + "; ".join(detail))
    for name, expected in rows.items():
        actual = _digest(files[name])
        if actual != expected:
            raise CandidateError(f"{name}: SHA-256 mismatch (listed {expected}, actual {actual})")


def _verify_info(files: dict[str, bytes], version: int) -> None:
    """Refuse a schema-4+ descriptor that is malformed or allows save states."""
    if version < 4:
        return
    try:
        text = files[INFO].decode("utf-8")
    except UnicodeDecodeError as error:
        raise CandidateError(f"{INFO} must be UTF-8") from error
    if not text.endswith("\n"):
        raise CandidateError(f"{INFO} must end with a newline")
    values: dict[str, str] = {}
    for line_number, line in enumerate(text.splitlines(), start=1):
        match = INFO_LINE.fullmatch(line)
        if not match:
            raise CandidateError(f"{INFO} line {line_number} is malformed")
        key, value = match.groups()
        if key in values:
            raise CandidateError(f"{INFO} contains a duplicate key: {key}")
        values[key] = value
    if values.get("save_state") != "false":
        raise CandidateError(f'{INFO} must declare save_state = "false"')


def _verify_manifest(files: dict[str, bytes], core_sha: str) -> None:
    try:
        manifest = json.loads(files["candidate-manifest.json"].decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise CandidateError(f"candidate-manifest.json is not valid UTF-8 JSON: {error}") from error
    if not isinstance(manifest, dict):
        raise CandidateError("candidate-manifest.json must contain a JSON object")
    version = manifest.get("schema_version")
    if type(version) is not int or version not in VERSION_FILES:
        raise CandidateError("candidate-manifest.json has an unsupported schema_version")
    if manifest.get("core_sha256") != core_sha:
        raise CandidateError("manifest core_sha256 disagrees with the packaged core")
    if not isinstance(manifest.get("source_sha"), str) or not SOURCE_SHA.fullmatch(manifest["source_sha"]):
        raise CandidateError("manifest source_sha must be a full 40-character Git SHA")
    if manifest.get("target") != {"os": "linux", "architecture": "x86_64"}:
        raise CandidateError("manifest target must identify Linux x86_64")
    if files.keys() != VERSION_FILES[version] or manifest.get("files") != sorted(VERSION_FILES[version]):
        raise CandidateError("manifest files inventory does not match the package allowlist")
    _verify_info(files, version)
    fixture = manifest.get("fixture")
    expected_fixture = {
        "boot": {"path": "smoke/system/ballercade-boot.bin", "size": 8192, "sha256": EXPECTED_BOOT_SHA256},
        "cart": {"path": "smoke/ballercade-cart.bin", "size": 8192, "sha256": EXPECTED_CART_SHA256},
    }
    if version >= 2:
        expected_fixture["graphics"] = {
            "path": GRAPHICS_CART, "size": 8192, "sha256": EXPECTED_GRAPHICS_SHA256,
        }
    if fixture != expected_fixture:
        raise CandidateError("manifest fixture identity does not match the public generated fixtures")
    for expected in expected_fixture.values():
        data = files[expected["path"]]
        if len(data) != expected["size"] or _digest(data) != expected["sha256"]:
            raise CandidateError("packaged fixture bytes do not match the public generated fixtures")
    harness = manifest.get("harness")
    modes = ("normal", "boundaries", "graphics") if version >= 2 else ("normal", "boundaries")
    if not isinstance(harness, list) or len(harness) != len(modes):
        raise CandidateError(f"manifest must record {', '.join(modes)} harness results")
    for item, mode in zip(harness, modes, strict=True):
        if not isinstance(item, dict) or item.get("mode") != mode or item.get("status") != "passed":
            raise CandidateError(f"manifest must record passing {', '.join(modes)} harness results in order")
        if (
            item.get("module") != "core/ballercade_libretro.so"
            or item.get("boot") != "smoke/system/ballercade-boot.bin"
            or item.get("cart") != (GRAPHICS_CART if mode == "graphics" else "smoke/ballercade-cart.bin")
        ):
            raise CandidateError("manifest harness paths do not identify the staged package bytes")


def verify(
    path: Path,
    expected_archive_sha: str | None = None,
    expected_core_sha: str | None = None,
) -> tuple[str, str | None]:
    if path.is_dir() and not path.is_symlink():
        if expected_archive_sha is not None:
            raise CandidateError("--archive-sha can only be used with a ZIP archive")
        files = _read_stage(path)
        archive_sha = None
        kind = "stage"
    elif path.is_file() and not path.is_symlink():
        if path.stat().st_size > MAX_ARCHIVE_BYTES:
            raise CandidateError("archive exceeds the verifier's size limit")
        if not zipfile.is_zipfile(path):
            raise CandidateError("path must be a candidate stage directory or a ZIP archive")
        archive_sha = _hash_file(path)
        if expected_archive_sha is not None and archive_sha != expected_archive_sha:
            raise CandidateError(
                f"archive SHA-256 mismatch (expected {expected_archive_sha}, actual {archive_sha})"
            )
        files = _read_zip(path)
        kind = "ZIP"
    else:
        raise CandidateError("path must be a candidate stage directory or a ZIP archive")
    _verify_checksums(files)
    core_sha = _digest(files["core/ballercade_libretro.so"])
    _verify_manifest(files, core_sha)
    if expected_core_sha is not None and core_sha != expected_core_sha:
        raise CandidateError(
            f"core SHA-256 mismatch (expected {expected_core_sha}, actual {core_sha})"
        )
    print(f"Verified {kind}: {len(files)} allowlisted files")
    if archive_sha is not None:
        print(f"archive_sha256: {archive_sha}")
    print(f"core_sha256: {core_sha}")
    return core_sha, archive_sha


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path, help="candidate stage directory or downloaded ZIP")
    parser.add_argument("--archive-sha", help="independently recorded ZIP SHA-256")
    parser.add_argument("--core-sha", help="independently recorded core SHA-256")
    args = parser.parse_args(argv)
    try:
        archive_sha = _check_expected_digest(args.archive_sha, "--archive-sha")
        core_sha = _check_expected_digest(args.core_sha, "--core-sha")
        verify(args.path, archive_sha, core_sha)
    except CandidateError as error:
        print(f"candidate verification failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
