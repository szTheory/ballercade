#!/usr/bin/env python3
"""Subprocess tests for the standalone SDK archive boundary."""
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import platform
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / 'tools/verify-libfuturo-sdk.py'
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('sdk_verifier', SCRIPT)
sdk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sdk)


class SDKTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='sdk-test-')
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name)
        self.prefix = self.base / 'source prefix'
        self.prefix.mkdir()
        self.identity = dict.fromkeys(sdk.IDENTITY, 'test')
        self.identity.update(build_id='sha256:' + '1'*64, revision='a'*40, libfuturo_commit='b'*40,
            nesturbator_commit='c'*40, z80_commit='d'*40, z80_sha256='e'*64,
            patch_sha256='f'*64, provider='ballercade', package_version='0.4.1',
            target='Linux/x86_64', configuration='Release', sanitizers='OFF')
        self.identity_path = self.base / 'identity.json'
        self.env = os.environ.copy()
        library = self.base / 'lib.a'
        if platform.system() == 'Linux' and platform.machine() == 'x86_64':
            obj = self.base / 'object.o'
            subprocess.run(['cc', '-x', 'c', '-c', '-o', str(obj), '-'], input=b'int x;\n', check=True)
            subprocess.run(['ar', 'rcs', str(library), str(obj)], check=True)
        else:
            # These isolated doubles exercise only CLI plumbing on non-Linux hosts.
            # The Linux lane runs the same tests with real compiler and binutils.
            library.write_bytes(b'!<arch>\n\x7fELF\x02')
            bindir = self.base / 'bin'
            bindir.mkdir()
            ar = bindir / 'ar'
            ar.write_text('#!/bin/sh\nprintf "object.o\\n"\n')
            readelf = bindir / 'readelf'
            readelf.write_text('#!' + sys.executable + '\nimport pathlib,sys\n'
                'data=pathlib.Path(sys.argv[-1]).read_bytes()\n'
                'klass="ELF64" if data[data.index(b"\\x7fELF")+4] == 2 else "ELF32"\n'
                'print("File: " + sys.argv[-1] + "(object.o)\\nELF Header:\\n  Class: " + klass + "\\n  Data: 2\'s complement, little endian\\n  Type: REL (Relocatable file)\\n  Machine: Advanced Micro Devices X86-64")\n')
            ar.chmod(0o755)
            readelf.chmod(0o755)
            self.env['PATH'] = str(bindir) + os.pathsep + self.env['PATH']
        for name in sdk.FILES:
            path = self.prefix / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(library.read_bytes() if name.endswith('.a') else b'fixture\n')
        (self.prefix / 'lib/cmake/libfuturo/libfuturoConfigVersion.cmake').write_text(
            'set(PACKAGE_VERSION "0.4.1")\n'
            'if(NOT CMAKE_SIZEOF_VOID_P STREQUAL "8")\n'
            '  set(PACKAGE_VERSION "${PACKAGE_VERSION} (${installedBits}bit)")\n'
            '  set(PACKAGE_VERSION_UNSUITABLE TRUE)\n'
            'endif()\n')
        (self.prefix / 'share/libfuturo/ballercade-provider.marker').write_text('package_version=0.4.1\nprovider=ballercade\n')
        notices = [p for p in sdk.FILES if 'LICENSE' in p or 'NOTICE' in p]
        manifest = dict(archive_sha256=hashlib.sha256(library.read_bytes()).hexdigest(),
            behavior_revision_v1='5', behavior_revision_v2='6',
            libfuturo_commit=self.identity['libfuturo_commit'], nesturbator_commit=self.identity['nesturbator_commit'],
            notices=','.join(notices), package_version='0.4.1', patch_sha256=self.identity['patch_sha256'],
            profile_ids='ballercade-astrocade-home-v1,ballercade-astrocade-home-v2', provider='ballercade',
            z80_sha256=self.identity['z80_sha256'])
        (self.prefix / 'share/libfuturo/provider-manifest.txt').write_text(''.join(f'{k}={v}\n' for k,v in sorted(manifest.items())))
        self.manifest = self.base / 'moved.manifest'
        self.manifest.write_text(''.join(f'{hashlib.sha256((self.prefix / p).read_bytes()).hexdigest()}  {p}\n' for p in sdk.FILES))
        self.identity['inventory_sha256'] = sdk.digest(self.manifest.read_bytes())
        self.identity_path.write_text(json.dumps(self.identity))
        self.out = self.base / 'output'
        result = self.run_cli('export', '--prefix', str(self.prefix), '--manifest', str(self.manifest), '--identity', str(self.identity_path), '--output', str(self.out))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.archive = self.out / sdk.NAME

    def run_cli(self, *args):
        return subprocess.run([sys.executable, '-I', str(SCRIPT), *args], capture_output=True, text=True, env=self.env)

    def verify(self, reason=None, expected=None):
        dest = self.base / 'destination with spaces'
        args = ['verify', str(self.archive), '--identity', str(self.identity_path), '--destination', str(dest)]
        if expected:
            args += ['--expected-sha256', expected]
        result = self.run_cli(*args)
        if reason:
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(reason, result.stderr)
            self.assertFalse(dest.exists())
            self.assertFalse(list(self.base.glob('.sdk-stage-*')))
        else:
            self.assertEqual(result.returncode, 0, result.stderr)
        return dest

    def rewrite(self, change):
        with tarfile.open(self.archive, 'r:gz') as tar:
            entries = [(m, tar.extractfile(m).read() if m.isfile() else None) for m in tar]
        change(entries)
        with tarfile.open(self.archive, 'w:gz') as tar:
            for member, data in entries:
                tar.addfile(member, io.BytesIO(data) if data is not None else None)
        value = hashlib.sha256(self.archive.read_bytes()).hexdigest()
        Path(str(self.archive) + '.sha256').write_text(f'{value}  {sdk.NAME}\n')
        return value

    def test_round_trip(self):
        dest = self.verify(expected=hashlib.sha256(self.archive.read_bytes()).hexdigest())
        for name in sdk.FILES:
            self.assertEqual((self.prefix / name).read_bytes(), (dest / 'prefix' / name).read_bytes(), name)
        self.assertEqual(self.manifest.read_bytes(), (dest / 'metadata/SHA256SUMS').read_bytes())
        self.assertEqual(self.identity, json.loads((dest / 'metadata/provenance.json').read_text()))
        self.assertIn('find_package(libfuturo 0.4.1 EXACT', (dest / 'metadata/README.md').read_text())

    def test_digest_and_occupied_destination(self):
        self.verify('expected SHA-256 mismatch', '0'*64)
        dest = self.base / 'destination with spaces'
        dest.mkdir()
        (dest / 'sentinel').write_text('untouched')
        result = self.run_cli('verify', str(self.archive), '--identity', str(self.identity_path), '--destination', str(dest))
        self.assertIn('destination already exists', result.stderr)
        self.assertEqual((dest / 'sentinel').read_text(), 'untouched')

    def test_unsafe_and_duplicate_members(self):
        for name, kind, message in [('../escaped', tarfile.REGTYPE, 'unsafe path'),
                                    ('/absolute', tarfile.REGTYPE, 'unsafe path'),
                                    ('sdk/./bad', tarfile.REGTYPE, 'unsafe path'),
                                    ('sdk//bad', tarfile.REGTYPE, 'unsafe path'),
                                    ('sdk/../bad', tarfile.REGTYPE, 'unsafe path'),
                                    ('sdk\\bad', tarfile.REGTYPE, 'unsafe path'),
                                    ('sdk/prefix/LICENSE', tarfile.REGTYPE, 'duplicate member'),
                                    ('sdk/link', tarfile.SYMTYPE, 'unexpected member'),
                                    ('sdk/link', tarfile.LNKTYPE, 'unexpected member'),
                                    ('sdk/device', tarfile.CHRTYPE, 'unexpected member'),
                                    ('sdk/fifo', tarfile.FIFOTYPE, 'unexpected member'),
                                    ('other/file', tarfile.REGTYPE, 'unexpected member')]:
            with self.subTest(name=name):
                original = self.archive.read_bytes()
                def change(entries):
                    m = tarfile.TarInfo(name)
                    m.type = kind
                    entries.append((m, b'' if kind == tarfile.REGTYPE else None))
                sha = self.rewrite(change)
                self.verify(message, sha)
                self.archive.write_bytes(original)

    def test_manifest_syntax_and_identity(self):
        def alter_metadata(name, edit):
            def change(entries):
                for i, (m, data) in enumerate(entries):
                    if m.name == 'sdk/metadata/' + name:
                        data = edit(data)
                        m.size = len(data)
                        entries[i] = m, data
            return self.rewrite(change)
        cases = [
            ('SHA256SUMS', lambda b: b'bad\n' + b, 'malformed'),
            ('SHA256SUMS', lambda b: b + b.splitlines(keepends=True)[0], 'duplicate'),
            ('SHA256SUMS', lambda b: b'\n'.join(reversed(b.splitlines())) + b'\n', 'ordering'),
            ('SHA256SUMS', lambda b: b'\n'.join(b.splitlines()[1:]) + b'\n', 'inventory'),
            ('provenance.json', lambda b: b.replace(b'1'*64, b'2'*64), 'trusted identity mismatch'),
            ('provenance.json', lambda b: b.replace(b'"revision":', b'"revision": "x", "revision":'), 'duplicate key'),
            ('provenance.json', lambda b: b.replace(b'Linux/x86_64', b'Linux/arm64'), 'unsupported target'),
        ]
        for name, edit, reason in cases:
            with self.subTest(reason=reason):
                original = self.archive.read_bytes()
                sha = alter_metadata(name, edit)
                self.verify(reason, sha)
                self.archive.write_bytes(original)

    def test_sidecar_and_corruption(self):
        original = self.archive.read_bytes()
        self.archive.write_bytes(original[:-5] + b'xxxxx')
        self.verify('sidecar: archive SHA-256 mismatch')
        self.archive.write_bytes(original)
        Path(str(self.archive) + '.sha256').write_text('garbage\n')
        self.verify('sidecar: invalid')

    def test_manifest_and_identity_mutations(self):
        def change(entries):
            for i, (m, data) in enumerate(entries):
                if m.name == 'sdk/prefix/LICENSE':
                    data = b'altered'
                    m.size = len(data)
                    entries[i] = m, data
        sha = self.rewrite(change)
        self.verify('digest mismatch: LICENSE', sha)

    def test_producer_refuses_forbidden_paths(self):
        result = self.run_cli('export', '--prefix', str(self.prefix), '--manifest', str(self.manifest),
            '--identity', str(self.identity_path), '--output', str(self.base / 'other'), '--forbidden', 'fixture')
        self.assertIn('forbidden producer path', result.stderr)
        self.assertFalse((self.base / 'other').exists())

    def refresh_sums(self, entries):
        records = sorted((m.name[11:], data) for m, data in entries
                         if m.name.startswith('sdk/prefix/'))
        sums = ''.join(f'{sdk.digest(data)}  {name}\n' for name, data in records).encode()
        self.replace_file(entries, 'sdk/metadata/SHA256SUMS', sums)

    def replace_file(self, entries, name, data):
        index = next(i for i, (m, _) in enumerate(entries) if m.name == name)
        member = entries[index][0]
        member.size = len(data)
        entries[index] = member, data

    def mutate_file(self, name, mutate):
        def change(entries):
            path = 'sdk/prefix/' + name
            data = mutate(next(data for m, data in entries if m.name == path))
            self.replace_file(entries, path, data)
            if name == 'lib/liblibfuturo.a':
                path = 'sdk/prefix/share/libfuturo/provider-manifest.txt'
                manifest = next(data for m, data in entries if m.name == path)
                manifest = manifest.replace(manifest.splitlines()[0],
                                            b'archive_sha256=' + sdk.digest(data).encode())
                self.replace_file(entries, path, manifest)
            self.refresh_sums(entries)
            if name.endswith('.a'):
                sums = next(data for m, data in entries if m.name == 'sdk/metadata/SHA256SUMS')
                identity = dict(self.identity, inventory_sha256=sdk.digest(sums))
                self.identity_path.write_text(json.dumps(identity))
                self.replace_file(entries, 'sdk/metadata/provenance.json', json.dumps(identity).encode())
        return self.rewrite(change)

    def test_refreshed_identity_and_notice_mutations(self):
        cases = [
            ('share/libfuturo/ballercade-provider.marker', lambda b: b.replace(b'0.4.1', b'0.4.2'), 'marker: package_version mismatch'),
            ('lib/cmake/libfuturo/libfuturoConfigVersion.cmake', lambda b: b.replace(b'0.4.1', b'0.4.2'), 'package_version mismatch'),
            ('lib/cmake/libfuturo/libfuturoConfigVersion.cmake', lambda b: b + b'set(PACKAGE_VERSION "0.4.2")\n', 'package_version mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'provider=ballercade', b'provider=wrong'), 'provider manifest: provider mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'notices=LICENSE,', b'notices='), 'notice inventory mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'notices=LICENSE,', b'notices=LICENSE,LICENSE,'), 'notice inventory mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'notices=LICENSE,', b'notices=/LICENSE,'), 'notice inventory mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'0.4.1', b'0.4.2'), 'provider manifest: package_version mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'b'*40, b'9'*40), 'libfuturo_commit mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'f'*64, b'0'*64), 'patch_sha256 mismatch'),
            ('share/libfuturo/provider-manifest.txt', lambda b: b.replace(b'archive_sha256=', b'archive_sha256=0'), 'archive_sha256 mismatch'),
            ('share/libfuturo/ballercade-provider.marker', lambda b: b + b'provider=ballercade\n', 'duplicate provider'),
        ]
        for name, mutation, reason in cases:
            with self.subTest(reason=reason):
                original = self.archive.read_bytes()
                sha = self.mutate_file(name, mutation)
                self.verify(reason, sha)
                self.archive.write_bytes(original)

    def test_wrong_object_in_each_library(self):
        def wrong_class(data):
            pos = data.index(b'\x7fELF')
            return data[:pos+4] + b'\x01' + data[pos+5:]

        for name in ('lib/liblibfuturo.a', 'lib/libnesturbator.a'):
            with self.subTest(library=name):
                original = self.archive.read_bytes()
                sha = self.mutate_file(name, wrong_class)
                self.verify(name + ':', sha)
                self.archive.write_bytes(original)

    def test_limits(self):
        archive = self.archive.read_bytes()
        for limit, value, reason in (
                ('MAX_COMPRESSED', len(archive)-1, 'compressed size limit'),
                ('MAX_TOTAL', 100, 'decompressed size limit'),
                ('MAX_MEMBERS', 1, 'member count limit'),
                ('MAX_FILE', 1, 'payload size limit')):
            with self.subTest(limit=limit), patch.object(sdk, limit, value):
                with self.assertRaisesRegex(ValueError, reason):
                    sdk.inspect(archive, self.identity, sdk.digest(archive), [])

    def test_bad_library_formats(self):
        for data, reason in ((b'!<thin>\n', 'thin'), (b'bad', 'malformed')):
            with self.assertRaisesRegex(ValueError, reason):
                sdk.objects(data, 'library')
        if platform.system() == 'Linux' and platform.machine() == 'x86_64':
            with self.assertRaisesRegex(ValueError, 'empty archive'):
                sdk.objects(b'!<arch>\n', 'library')
            data = (self.prefix / 'lib/liblibfuturo.a').read_bytes()
            start = data.index(b'\x7fELF')
            for offset, value in ((5, 2), (16, 2), (18, 3), (0, 0)):
                pos = start + offset
                changed = data[:pos] + bytes([value]) + data[pos+1:]
                with self.subTest(offset=offset), self.assertRaisesRegex(ValueError, 'library:'):
                    sdk.objects(changed, 'library')

    def test_forbidden_paths_in_text_and_binary(self):
        archive = self.archive.read_bytes()
        for path in ('fixture', 'ELF'):
            with self.subTest(path=path), self.assertRaisesRegex(ValueError, 'forbidden producer path'):
                sdk.inspect(archive, self.identity, sdk.digest(archive), [path])

    def test_refreshed_checksums_cannot_hide_leaks_or_substitutions(self):
        original = self.archive.read_bytes()
        for data, reason in ((b'/home/runner/work/checkout', 'forbidden producer path'),
                             (b'/tmp/ballercade-libfuturo.abc/producer build', 'forbidden producer path'),
                             (b'replaced', 'trusted inventory mismatch')):
            with self.subTest(reason=reason):
                sha = self.mutate_file('include/nesturbator.h', lambda _: data)
                self.verify(reason, sha)
                self.archive.write_bytes(original)

    def test_invalid_export_host_and_dirty_checkout(self):
        env = dict(self.env, BALLERCADE_PROVIDER_SDK_DIR=str(self.base / 'sdk'),
                   BALLERCADE_PROVIDER_EVIDENCE_DIR=str(self.base / 'evidence'))
        bindir = self.base / 'commands'
        bindir.mkdir()
        env['PATH'] = str(bindir) + os.pathsep + env['PATH']
        git = bindir / 'git'
        git.write_text('#!/bin/sh\ncase "$1" in rev-parse) pwd;; status) echo " M tracked";; esac\n')
        git.chmod(0o755)
        uname = bindir / 'uname'
        script = ROOT / 'tools/test-libfuturo-provider.sh'
        for arch, reason in (('aarch64', 'requires Linux/x86_64'), ('x86_64', 'clean Git worktree')):
            uname.write_text('#!/bin/sh\ncase "$1" in -s) echo Linux;; -m) echo ' + arch + ';; esac\n')
            uname.chmod(0o755)
            result = subprocess.run(['sh', script], env=env, text=True,
                                    capture_output=True, cwd=self.base)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(reason, result.stderr)
            self.assertFalse((self.base / 'sdk').exists())
        git.write_text('#!/bin/sh\nif [ "$1" = rev-parse ]; then pwd; fi\n')
        evidence = self.base / 'evidence'
        evidence.mkdir()
        (evidence / 'sentinel').write_bytes(b'owned')
        result = subprocess.run(['sh', script], env=env, text=True,
                                capture_output=True, cwd=self.base)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('fresh output paths', result.stderr)
        self.assertFalse((self.base / 'sdk').exists())
        self.assertEqual((evidence / 'sentinel').read_bytes(), b'owned')

    def test_output_rollback(self):
        script = (ROOT / 'tools/test-libfuturo-provider.sh').read_text()
        cleanup = script[script.index('cleanup() {'):script.index('trap cleanup EXIT')]
        evidence = self.base / 'evidence'
        evidence.mkdir()
        (evidence / 'receipt.md').write_bytes(b'partial')
        scratch = self.base / 'scratch'
        scratch.mkdir()
        subprocess.run(['sh', '-eu', '-c', cleanup + '\ncleanup'], check=True,
                       env=dict(self.env, pending_sdk=str(self.out), pending_evidence=str(evidence),
                                tmp_root=str(scratch)))
        self.assertFalse(self.out.exists())
        self.assertFalse(evidence.exists())
        self.assertFalse(scratch.exists())

    def test_export_refusals(self):
        env = dict(self.env, BALLERCADE_PROVIDER_SDK_DIR=str(self.base / 'sdk'),
                   BALLERCADE_PROVIDER_EVIDENCE_DIR=str(self.base / 'evidence'))
        script = ROOT / 'tools/test-libfuturo-provider.sh'
        result = subprocess.run(['sh', script, '--sanitizers'], env=env, text=True,
                                capture_output=True, cwd=ROOT)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('unavailable with sanitizers', result.stderr)
        self.assertFalse((self.base / 'sdk').exists())

    def test_failed_staging_and_dangling_link(self):
        dest = self.base / 'destination'
        with patch.object(Path, 'write_bytes', side_effect=OSError('disk full')):
            with self.assertRaisesRegex(OSError, 'disk full'):
                sdk.publish({'prefix/test': b'abc'}, dest)
        self.assertFalse(dest.exists())
        self.assertFalse(list(self.base.glob('.sdk-stage-*')))
        dest.symlink_to('absent')
        with self.assertRaisesRegex(ValueError, 'already exists'):
            sdk.publish({}, dest)
        self.assertTrue(dest.is_symlink())

    def test_missing_and_extra_inventory(self):
        for extra in (False, True):
            with self.subTest(extra=extra):
                original = self.archive.read_bytes()
                def change(entries):
                    if extra:
                        m = tarfile.TarInfo('sdk/prefix/extra')
                        entries.append((m, b''))
                    else:
                        entries[:] = [x for x in entries if x[0].name != 'sdk/prefix/LICENSE']
                    self.refresh_sums(entries)
                sha = self.rewrite(change)
                self.verify('unexpected member' if extra else 'file inventory mismatch', sha)
                self.archive.write_bytes(original)

    @unittest.skipUnless(platform.system() == 'Linux' and platform.machine() == 'x86_64',
                         'GNU binutils proof runs on Linux x86_64')
    def test_real_gnu_duplicate_and_long_names(self):
        first = self.base / 'first'
        second = self.base / 'second'
        first.mkdir()
        second.mkdir()
        duplicate = 'a-very-long-duplicate-object-name.o'
        for directory in (first, second):
            subprocess.run(['cc', '-x', 'c', '-c', '-o', str(directory / duplicate), '-'],
                           input=b'int x;\n', check=True)
        archive = self.base / 'duplicates.a'
        subprocess.run(['ar', 'qc', str(archive), str(first / duplicate), str(second / duplicate)], check=True)
        self.assertEqual(sdk.objects(archive.read_bytes(), 'duplicates'), 2)
        data = archive.read_bytes()
        first_elf = data.index(b'\x7fELF')
        second_elf = data.index(b'\x7fELF', first_elf + 4)
        damaged = data[:second_elf + 4] + b'\x01' + data[second_elf + 5:]
        with self.assertRaisesRegex(ValueError, 'duplicates:'):
            sdk.objects(damaged, 'duplicates')


if __name__ == '__main__':
    unittest.main()
