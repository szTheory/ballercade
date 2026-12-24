#!/usr/bin/env python3
"""Export and verify the qualified, relocatable Linux SDK using only stdlib."""
import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

FILES = '''LICENSE
include/libfuturo/libfuturo.h
include/nesturbator.h
lib/cmake/libfuturo/libfuturoConfig.cmake
lib/cmake/libfuturo/libfuturoConfigVersion.cmake
lib/cmake/libfuturo/libfuturoTargets-release.cmake
lib/cmake/libfuturo/libfuturoTargets.cmake
lib/cmake/nesturbator/nesturbatorConfig.cmake
lib/cmake/nesturbator/nesturbatorConfigVersion.cmake
lib/cmake/nesturbator/nesturbatorTargets-release.cmake
lib/cmake/nesturbator/nesturbatorTargets.cmake
lib/liblibfuturo.a
lib/libnesturbator.a
lib/pkgconfig/nesturbator.pc
share/libfuturo/ballercade-provider.marker
share/libfuturo/provider-manifest.txt
share/licenses/ballercade/LICENSE
share/licenses/ballercade/THIRD-PARTY-NOTICES.md
share/licenses/libfuturo/LICENSE
share/licenses/nesturbator/LICENSE
share/licenses/nesturbator/THIRD-PARTY-NOTICES.md'''.splitlines()
IDENTITY = {'revision', 'libfuturo_commit', 'nesturbator_commit', 'z80_commit',
            'z80_sha256', 'patch_sha256', 'provider', 'package_version', 'build_id',
            'target', 'compiler', 'cmake', 'generator', 'image', 'image_version',
            'configuration', 'sanitizers', 'inventory_sha256'}
MANIFEST_KEYS = {'archive_sha256', 'behavior_revision_v1', 'behavior_revision_v2',
                 'libfuturo_commit', 'nesturbator_commit', 'notices', 'package_version',
                 'patch_sha256', 'profile_ids', 'provider', 'z80_sha256'}
NAME = 'libfuturo-sdk.tar.gz'
def instructions(version):
    return f"""# Qualified Ballercade LibFuturo SDK

In CMakeLists.txt use

    find_package(libfuturo {version} EXACT CONFIG REQUIRED)
    target_link_libraries(your_target PRIVATE libfuturo::libfuturo)

Configure a fresh build with

    cmake -S . -B build -Dlibfuturo_DIR="/path/to/sdk/prefix/lib/cmake/libfuturo"
    cmake --build build
""".encode()
MAX_COMPRESSED = 64 * 1024 * 1024
MAX_TOTAL = 128 * 1024 * 1024
MAX_FILE = 64 * 1024 * 1024
MAX_MEMBERS = 128


def fail(message):
    raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_bounded(path, limit, label):
    with open(path, 'rb') as stream:
        data = stream.read(limit + 1)
    if len(data) > limit:
        fail(f'{label}: size limit')
    return data


def json_object(data, label):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                fail(f'{label}: duplicate key {key}')
            result[key] = value
        return result
    try:
        result = json.loads(data, object_pairs_hook=pairs)
    except (ValueError, UnicodeError) as exc:
        fail(f'{label}: invalid JSON: {exc}')
    if not isinstance(result, dict) or set(result) != IDENTITY or any(
        not isinstance(v, str) or not v.strip() or '\n' in v for v in result.values()
    ):
        fail(f'{label}: invalid identity fields')
    if result['target'] != 'Linux/x86_64' or result['configuration'] != 'Release' or result['sanitizers'] != 'OFF' or result['provider'] != 'ballercade':
        fail(f'{label}: unsupported target, configuration, sanitizers or provider')
    for key in ('revision', 'libfuturo_commit', 'nesturbator_commit', 'z80_commit'):
        if not re.fullmatch(r'[0-9a-f]{40}', result[key]):
            fail(f'{label}: invalid {key}')
    for key in ('z80_sha256', 'patch_sha256', 'inventory_sha256'):
        if not re.fullmatch(r'[0-9a-f]{64}', result[key]):
            fail(f'{label}: invalid {key}')
    if not re.fullmatch(r'sha256:[0-9a-f]{64}', result['build_id']):
        fail(f'{label}: invalid build_id')
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+', result['package_version']):
        fail(f'{label}: invalid package_version')
    return result


def key_values(data, keys, label, sorted_keys=False):
    try:
        lines = data.decode('utf-8').splitlines()
    except UnicodeError:
        fail(f'{label}: invalid text')
    values = {}
    for line in lines:
        if not re.fullmatch(r'[a-z0-9_]+=[^\r\n]+', line):
            fail(f'{label}: malformed record')
        key, value = line.split('=', 1)
        if key in values:
            fail(f'{label}: duplicate {key}')
        values[key] = value
    if set(values) != keys or (sorted_keys and list(values) != sorted(values)):
        fail(f'{label}: key inventory or ordering')
    return values


def parse_sums(data):
    try:
        lines = data.decode('ascii').splitlines()
    except UnicodeError:
        fail('SHA256SUMS: invalid text')
    records = {}
    for line in lines:
        match = re.fullmatch(r'([0-9a-f]{64})  (.+)', line)
        if not match or match[2] in records:
            fail('SHA256SUMS: malformed or duplicate record')
        records[match[2]] = match[1]
    if list(records) != sorted(FILES):
        fail('SHA256SUMS: inventory or ordering mismatch')
    return records


def objects(data, label):
    if not data.startswith(b'!<arch>\n'):
        fail(f'{label}: not a regular ar archive (thin or malformed)')
    with tempfile.TemporaryDirectory(prefix='sdk-objects-') as tmp:
        path = Path(tmp) / 'library.a'
        path.write_bytes(data)
        env = dict(os.environ, LC_ALL='C')
        def run(*args):
            p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
            if p.returncode or p.stderr:
                fail(f'{label}: {args[0]} failed: {p.stderr.decode(errors="replace").strip()}')
            return p.stdout.decode('utf-8', errors='strict')
        names = run('ar', 't', str(path)).splitlines()
        output = run('readelf', '-h', str(path))
    blocks = output.split('ELF Header:')[1:]
    if not names or len(names) != len(blocks):
        fail(f'{label}: object count mismatch or empty archive')
    headers = re.findall(r'^File: .*\((.*)\)$', output, re.MULTILINE)
    if headers != names:
        fail(f'{label}: object names or order mismatch')
    for name, block in zip(names, blocks):
        for pattern in (r'^\s*Class:\s+ELF64\s*$',
                        r'^\s*Data:\s+2.s complement, little endian\s*$',
                        r'^\s*Type:\s+REL \(Relocatable file\)\s*$',
                        r'^\s*Machine:\s+Advanced Micro Devices X86-64\s*$'):
            if not re.search(pattern, block, re.MULTILINE):
                fail(f'{label}: invalid ELF header for {name}')
    return len(names)


def validate_payload(payload, identity, forbidden):
    sums = parse_sums(payload['metadata/SHA256SUMS'])
    provenance = json_object(payload['metadata/provenance.json'], 'provenance')
    if provenance != identity:
        fail('provenance: trusted identity mismatch')
    if payload['metadata/README.md'] != instructions(identity['package_version']):
        fail('metadata/README.md: unexpected instructions')
    for name, expected in sums.items():
        if digest(payload['prefix/' + name]) != expected:
            fail(f'SHA256SUMS: digest mismatch: {name}')
    # The checkout and scratch paths are private. Check them at export, and
    # recognize the hosted layout on download without publishing local paths.
    paths = [b'/home/runner/work/', b'/ballercade-libfuturo.']
    paths.extend(os.fsencode(path) for path in forbidden if path)
    for name, data in payload.items():
        if any(path in data for path in paths):
            fail(f'forbidden producer path in {name}')
    marker = key_values(payload['prefix/share/libfuturo/ballercade-provider.marker'],
                        {'package_version', 'provider'}, 'marker')
    manifest = key_values(payload['prefix/share/libfuturo/provider-manifest.txt'],
                          MANIFEST_KEYS, 'provider manifest', True)
    for key in ('package_version', 'provider'):
        if marker[key] != identity[key]:
            fail(f'marker: {key} mismatch')
    for key in ('libfuturo_commit', 'nesturbator_commit', 'package_version',
                'patch_sha256', 'provider', 'z80_sha256'):
        if manifest[key] != identity[key]:
            fail(f'provider manifest: {key} mismatch')
    expected = {'behavior_revision_v1': '5', 'behavior_revision_v2': '6',
                'profile_ids': 'ballercade-astrocade-home-v1,ballercade-astrocade-home-v2',
                'archive_sha256': sums['lib/liblibfuturo.a']}
    for key, value in expected.items():
        if manifest[key] != value:
            fail(f'provider manifest: {key} mismatch')
    notices = manifest['notices'].split(',')
    installed = {p for p in FILES if re.search(r'LICENSE|NOTICE|COPYING|^THIRD[-_]PARTY', p.rsplit('/', 1)[-1], re.I)}
    if len(set(notices)) != len(notices) or set(notices) != installed:
        fail('provider manifest: notice inventory mismatch')
    version = payload['prefix/lib/cmake/libfuturo/libfuturoConfigVersion.cmake']
    lines = re.findall(rb'^\s*set\(PACKAGE_VERSION\s+"([^"\r\n]*)"\)\s*$', version, re.MULTILINE)
    # CMake's architecture guard appends the bit width only on mismatch.
    declaration = [identity['package_version'].encode()]
    if lines not in (declaration, declaration + [b'${PACKAGE_VERSION} (${installedBits}bit)']):
        fail('libfuturoConfigVersion.cmake: package_version mismatch')
    if digest(payload['metadata/SHA256SUMS']) != identity['inventory_sha256']:
        fail('SHA256SUMS: trusted inventory mismatch')
    return {p: objects(payload['prefix/' + p], p) for p in ('lib/liblibfuturo.a', 'lib/libnesturbator.a')}


def inspect(archive, identity, expected, forbidden):
    if len(archive) > MAX_COMPRESSED:
        fail('archive: compressed size limit')
    if expected and digest(archive) != expected:
        fail('archive: expected SHA-256 mismatch')
    try:
        with gzip.GzipFile(fileobj=io.BytesIO(archive)) as stream:
            raw = stream.read(MAX_TOTAL + 1)
        if len(raw) > MAX_TOTAL:
            fail('archive: decompressed size limit')
        payload = {}
        expected_files = {'sdk/prefix/' + p for p in FILES} | {'sdk/metadata/' + p for p in ('SHA256SUMS', 'provenance.json', 'README.md')}
        dirs = {str(Path(p).parent) for p in expected_files}
        dirs |= {str(parent) for p in expected_files for parent in Path(p).parents if str(parent) != '.'}
        seen = set()
        total = 0
        with tarfile.open(fileobj=io.BytesIO(raw), mode='r:') as tar:
            for i, member in enumerate(tar):
                name = member.name
                if i >= MAX_MEMBERS:
                    fail('archive: member count limit')
                if not name or name.startswith('/') or '\\' in name or any(x in ('', '.', '..') for x in name.split('/')):
                    fail(f'archive: unsafe path: {name}')
                if name in seen:
                    fail(f'archive: duplicate member: {name}')
                seen.add(name)
                if member.issparse() or member.pax_headers.get('GNU.sparse.name'):
                    fail(f'archive: sparse member: {name}')
                if member.isdir():
                    if name not in dirs:
                        fail(f'archive: unexpected directory: {name}')
                    continue
                if member.type not in (tarfile.REGTYPE, tarfile.AREGTYPE) or name not in expected_files:
                    fail(f'archive: unexpected member or type: {name}')
                total += member.size
                if member.size > MAX_FILE or total > MAX_TOTAL:
                    fail(f'archive: payload size limit: {name}')
                data = tar.extractfile(member).read()
                if len(data) != member.size:
                    fail(f'archive: truncated member: {name}')
                payload[name[4:]] = data
        if set('sdk/' + p for p in payload) != expected_files:
            fail('archive: file inventory mismatch')
        return payload, validate_payload(payload, identity, forbidden)
    except (tarfile.TarError, OSError, EOFError) as exc:
        fail(f'archive: invalid compressed tar: {exc}')


def publish(payload, destination):
    dest = Path(destination)
    if os.path.lexists(dest):
        fail(f'destination already exists: {dest}')
    with tempfile.TemporaryDirectory(prefix='.sdk-stage-', dir=dest.parent) as tmp:
        stage = Path(tmp) / 'result'
        stage.mkdir(mode=0o700)
        for name, data in payload.items():
            path = stage / name
            path.parent.mkdir(parents=True, exist_ok=True, mode=0o755)
            path.write_bytes(data)
            path.chmod(0o644)
        # rename cannot replace a nonempty directory; check links and empty directories too.
        if os.path.lexists(dest):
            fail(f'destination already exists: {dest}')
        os.rename(stage, dest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    v = sub.add_parser('verify')
    v.add_argument('archive')
    v.add_argument('--identity', required=True)
    v.add_argument('--destination', required=True)
    v.add_argument('--expected-sha256')
    v.add_argument('--forbidden', action='append', default=[])
    e = sub.add_parser('export')
    for arg in ('prefix', 'manifest', 'identity', 'output'):
        e.add_argument('--' + arg, required=True)
    e.add_argument('--forbidden', action='append', default=[])
    args = parser.parse_args()
    identity = json_object(read_bounded(args.identity, 16384, 'identity'), 'identity')
    if args.command == 'verify':
        path = Path(args.archive)
        sidecar = read_bounded(str(path) + '.sha256', 256, 'sidecar').decode('ascii')
        match = re.fullmatch(r'([0-9a-f]{64})  libfuturo-sdk\.tar\.gz\n', sidecar)
        if not match or path.name != NAME:
            fail('sidecar: invalid digest or archive basename')
        if args.expected_sha256 and not re.fullmatch(r'[0-9a-f]{64}', args.expected_sha256):
            fail('expected SHA-256: invalid digest')
        archive = read_bounded(path, MAX_COMPRESSED, 'archive')
        if digest(archive) != match[1]:
            fail('sidecar: archive SHA-256 mismatch')
        payload, counts = inspect(archive, identity, args.expected_sha256, args.forbidden)
        publish(payload, args.destination)
    else:
        out = Path(args.output)
        if os.path.lexists(out):
            fail(f'output already exists: {out}')
        prefix = Path(args.prefix)
        if any(p.is_symlink() or not p.is_file() for p in (prefix / name for name in FILES)):
            fail('prefix: missing file or symbolic link')
        actual = {p.relative_to(prefix).as_posix() for p in prefix.rglob('*') if p.is_file() or p.is_symlink()}
        if actual != set(FILES):
            fail('prefix: file inventory mismatch')
        payload = {'prefix/' + name: read_bounded(prefix / name, MAX_FILE, name)
                   for name in FILES}
        payload.update({'metadata/SHA256SUMS': read_bounded(args.manifest, 16384, 'manifest'),
                        'metadata/provenance.json': (json.dumps(identity, sort_keys=True, indent=2) + '\n').encode(),
                        'metadata/README.md': instructions(identity['package_version'])})
        with tempfile.TemporaryDirectory(prefix='.sdk-export-', dir=out.parent) as tmp:
            buffer = io.BytesIO()
            with tarfile.open(fileobj=buffer, mode='w:gz') as tar:
                for name, data in sorted(payload.items()):
                    info = tarfile.TarInfo('sdk/' + name)
                    info.size, info.mode = len(data), 0o644
                    tar.addfile(info, io.BytesIO(data))
            archive = buffer.getvalue()
            checked, counts = inspect(archive, identity, digest(archive), args.forbidden)
            if checked != payload:
                fail('archive: producer byte comparison failed')
            stage = Path(tmp) / 'result'
            stage.mkdir(mode=0o700)
            (stage / NAME).write_bytes(archive)
            (stage / (NAME + '.sha256')).write_text(f'{digest(archive)}  {NAME}\n', encoding='ascii')
            if os.path.lexists(out):
                fail(f'output already exists: {out}')
            os.rename(stage, out)
    print(json.dumps({'sha256': digest(archive), 'object_counts': counts}, sort_keys=True))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError, UnicodeError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        sys.exit(1)
