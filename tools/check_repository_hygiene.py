#!/usr/bin/env python3
"""Reject private assets and obvious secrets without printing matched contents.

Default: scan the Git index (exact bytes the next commit would contain).
--history: also scan every blob and filename reachable from local refs/reflogs.
This is a publication guard, not a replacement for a full secret scanner/review.
"""
import argparse
import hashlib
import json
import pathlib
import re
import subprocess
import sys

PRIVATE_SUFFIXES = frozenset((
    '.bin .raw .rom .img .vhd .vhdx .vmdk .vdi .qcow .qcow2 .dmp .mem '
    '.pcap .pcapng .xbe .iso .xiso .zip .7z .rar .tar .gz .bz2 .xz .zst '
    '.pem .key .p12 .pfx .keystore .gpr .blockpack .jsonl .ppm .png .log'
).split())
PRIVATE_ROOTS = {'machine', 'private', 'secrets', 'dumps', 'captures', 'play'}
# Separately reviewed reusable source dependencies. Both the exact commit and
# staged/history URL must match; this never admits arbitrary nested content.
REVIEWED_SUBMODULES = {
    'external/shared-cores/recomp-image-core': (
        '43ffef557478a3acc402c2f8a9cc76dbda03dbcd',
        'https://github.com/mstan/recomp-image-core.git'),
    'external/shared-cores/recomp-diagnostics-core': (
        ('c5c40bad0a0fa37ad876c21f0324eafd8cc1dd5f',
         '7ffe0fb430004d3e25e84440cc2198543b3842cf'),
        'https://github.com/mstan/recomp-diagnostics-core.git'),
    'external/shared-cores/recomp-persistence-core': (
        ('4ae875db5d517d7d7bbdb9806679d98e3cdc44d9',
         '6d5d4a17284a1871087d6c06575c505b8de29ba2'),
        'https://github.com/mstan/recomp-persistence-core.git'),
    'external/shared-cores/recomp-mod-core': (
        '6e247421f162de392f76854d51193a08edf4fdd7',
        'https://github.com/mstan/recomp-mod-core.git'),
    'external/shared-cores/recomp-input-core': (
        'f9f02c2a61fe01907f106f2f9429aa02d9aaeacd',
        'https://github.com/RetroPortingToolKit/recomp-input-core.git'),
    'external/shared-cores/recomp-presentation-core': (
        'e9c85335718590903047776b510e4100fdbc140c',
        'https://github.com/RetroPortingToolKit/recomp-presentation-core.git'),
    'external/shared-cores/recomp-platform-core': (
        '9779810bb0067fed1e8f7740594d3849d4dd6397',
        'https://github.com/RetroPortingToolKit/recomp-platform-core.git'),
    'external/shared-cores/recomp-audio-core': (
        '3d8ede867da24be912cc88a94456a81127941993',
        'https://github.com/RetroPortingToolKit/recomp-audio-core.git'),
}
# Exact already-published source identities from the candidate-repository era.
# These are history-only: a newly staged dependency must use the current URL.
REVIEWED_HISTORY_SUBMODULES = {
    'external/shared-cores/recomp-platform-core': (
        ('10a584538fcab0ff7a15c141f5ca5f9532e096e7',
         'https://github.com/RetroPortingToolKit/recomp-platform-core.git'),
        ('ca97d500f2eae44c8d5f2ff13c0fbc7ceb7540dd',
         'https://github.com/RetroPortingToolKit/recomp-platform-core.git'),
        ('4aab3888eaf5996541fc6e1fa4db34ef99eabb15',
         'https://github.com/RetroPortingToolKit/recomp-platform-core.git'),
        ('a558b8dfef9ce1fe3556bcd517c0126ef88137d2',
         'https://github.com/RetroPortingToolKit/recomp-platform-core.git'),
        ('b16c088b35cf561f4797f0184a086b1727670c65',
         'https://github.com/RetroPortingToolKit/recomp-platform-core.git'),
        ('bedd8a1e0246febe9dc0ba9adff44cef2438389d',
         'https://github.com/RetroPortingToolKit/recomp-platform-core.git'),
    ),
    'external/shared-cores/recomp-image-core': (
        ('27c5834d67b333b65a4bed9d244fde22fa21add8',
         'https://github.com/mstan/recomp-image-core.git'),
        ('79a898a69e2346ba938e0772ff6deba99cefd8c8',
         'https://github.com/mstan/recomp-image-core.git')),
    'external/shared-cores/recomp-diagnostics-core': tuple(
        (pin, 'https://github.com/mstan/recomp-diagnostics-core-candidate-20261124.git')
        for pin in ('c5c40bad0a0fa37ad876c21f0324eafd8cc1dd5f',
                    '7ffe0fb430004d3e25e84440cc2198543b3842cf')),
    'external/shared-cores/recomp-persistence-core': tuple(
        (pin, 'https://github.com/mstan/recomp-persistence-core-candidate-20261124.git')
        for pin in ('4ae875db5d517d7d7bbdb9806679d98e3cdc44d9',
                    '6d5d4a17284a1871087d6c06575c505b8de29ba2')),
}
# Owner-requested README images, visually reviewed with source/rights notices.
# Exact paths AND SHA256 bytes are required; this is not an image-directory exemption.
DOCUMENTATION_IMAGES = {
    # Public-domain Evan-Amos controller photograph; the title retains its
    # exact source/rights notice in assets/XBOX-CONTROLLER-ARTWORK.md.
    'assets/pad_xbox.jpg': '0af066ce9d07e507be223a9bd9801146b2dc2ef625a7d8032f17b0634d51cb8b',
    'docs/screenshots/blinx-alpha-16x9.png': (
        '0826bced9675d5ea6b3c422f1859dbb9f8451004c4287e426baafedd35efb821',
        '98018d90292f7ec3b4d680a17c673279e5ba30656ab7f7ba13ae2d158f8b2d28'),
    'docs/screenshots/alpha-16x9.png': (
        '0826bced9675d5ea6b3c422f1859dbb9f8451004c4287e426baafedd35efb821',
        '98018d90292f7ec3b4d680a17c673279e5ba30656ab7f7ba13ae2d158f8b2d28'),
    'docs/screenshots/alpha-21x9.png': (
        '3fc79aaf211c51cb4f5e4c907ad12827ece22bb9f74489cc723735455852617e',
        '5286a6d9a54a6227222247819d528fdeefd4861ae5445369d728ca5119af1489'),
    'docs/screenshots/blinx-widescreen.jpg': '52c135a49255fc1271bc0142384fe602b3e1b946056e6fbc328cfb93920980e2',
    'docs/screenshots/adaptive-gameplay.jpg': '52c135a49255fc1271bc0142384fe602b3e1b946056e6fbc328cfb93920980e2',
    'assets/launcher/boxart.png': '53046772e18e124d79277535c5c9cdd63390f8907bffd4aa015221f6cfe4b836',
    'docs/screenshots/dashboard.png': (
        '9ad68fba44cf1deca41a95222c010f58eee339ac9ba416b53c598fcfd3587378',
        '0fc44ab0fddc63670ff7f52d6a24fbce3e9ec0d9317e593ee42966ed990ed569',
        '378e5cbf6e2c6e134cc9b1c040e3a6f7d95a43b8755afbfb1be328e9a9710dc7'),
    'docs/screenshots/dashboard-settings.png': (
        '7fc89fe459c12a074215362c527490a8cad921687116aad924911c62bd28d64d',
        '6eb24712e8bffd0b717de1c53499a0cb80da16cfcc0b32495738fa08ede3a5d4'),
    'docs/screenshots/jsrf-widescreen.png': 'f87db9810f706b99d88544368d56f8c4a68dd1b7c8f039d41d0ec018167397eb',
    'titles/dashboard/assets/launcher/boxart.png': (
        'efa469ca1b82307111e04831f38aff71fbda1faff7283a3b217eb4f55306fcd3',
        # The previous reviewed Dashboard capture remains in Git history.
        '9ad68fba44cf1deca41a95222c010f58eee339ac9ba416b53c598fcfd3587378'),
}
SECRET_PATTERNS = {
    'private key': re.compile(rb'-----BEGIN (?:RSA |EC |OPENSSH |DSA |ENCRYPTED )?PRIVATE KEY-----'),
    'provider token': re.compile(rb'(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,}|AKIA[A-Z0-9]{16}|xox[baprs]-[A-Za-z0-9-]{20,}|sk-(?:proj-)?[A-Za-z0-9_-]{30,})'),
    'literal credential': re.compile(rb'''(?im)(?:password|passwd|api[_-]?key|access[_-]?token|secret[_-]?key|hdd[_ -]?key|online[_ -]?key|eeprom[_ -]?key)["']?\s*[=:](?!=)\s*["']?[a-zA-Z0-9+/_-]{12,}={0,2}(?=[\x22\x27\s,;}#]|$)'''),
    'console identity': re.compile(rb'''(?im)(?:serial[_ -]?number|console[_ -]?id|mac[_ -]?address)["']?\s*[=:]\s*["']?[a-fA-F0-9:-]{10,}'''),
    'credential URL': re.compile(rb'''https?://[^\s/"']+:[^\s/@"']+@'''),
}


def private_path(path):
    p = pathlib.PurePosixPath(path.lower())
    name = p.name
    return bool(
        (p.parts and (p.parts[0] in PRIVATE_ROOTS or p.parts[0].startswith('private-audit')))
        or p.suffix in PRIVATE_SUFFIXES
        or any(part in {'bios', 'disc'} or part.endswith('.rep') for part in p.parts)
        or name == '.env' or name.startswith('.env.')
        or name == 'hardware.json' or name.startswith(('id_rsa', 'id_ed25519', 'console-identity'))
        or name == 'credentials' or name.startswith('credentials.')
        or (name.startswith('eeprom') and p.suffix in {'.json', '.txt', '.cfg', '.ini'})
        or name.endswith(('.report.json', '.argv.json', '.quiescence.json'))
        or '.aot-private.' in name
    )


def content_findings(data, allow_binary=False):
    if data.startswith(b'/* XLLE_' + b'PRIVATE_GUEST_ARTIFACT */'):
        yield 'generated private guest code', 1
    if data.startswith(b'# schema=xboxlle.block-census.v1 '):
        yield 'private block census metadata', 1
    if data.lstrip().startswith(b'{'):
        try:
            document = json.loads(data)
            if isinstance(document, dict) and document.get('private_guest_input') is True:
                yield 'private guest input', 1
        except (ValueError, UnicodeError):
            pass
    # Only hash-reviewed documentation images may contain binary bytes.
    if b'\0' in data and not allow_binary:
        yield 'binary data', 1
    for category, pattern in SECRET_PATTERNS.items():
        for match in pattern.finditer(data):
            yield category, data.count(b'\n', 0, match.start()) + 1


def git(root, *args):
    return subprocess.check_output(['git', '-C', str(root), *args])


def reviewed_submodule(root, path, oid, ref=''):
    expected = REVIEWED_SUBMODULES.get(path)
    pins = (expected[0],) if expected and isinstance(expected[0], str) else expected[0] if expected else ()
    pairs = {(pin, expected[1]) for pin in pins}
    if ref:
        pairs.update(REVIEWED_HISTORY_SUBMODULES.get(path, ()))
    if not pairs or not any(pin == oid for pin, url in pairs):
        return False
    try:
        url = git(root, 'config', '--blob', ref + ':.gitmodules', '--get',
                  'submodule.' + path + '.url').decode().strip()
    except subprocess.CalledProcessError:
        return False
    return (oid, url) in pairs


def scan(root, history=False):
    objects = {}
    failures = set()
    for entry in git(root, 'ls-files', '--stage', '-z').split(b'\0'):
        if not entry:
            continue
        meta, path_bytes = entry.split(b'\t', 1)
        mode, oid, stage = meta.decode().split()
        path = path_bytes.decode('utf-8', 'replace')
        if private_path(path) and path not in DOCUMENTATION_IMAGES:
            failures.add((path, 'private asset path', 0))
        if stage == '0' and mode == '160000' and reviewed_submodule(root, path, oid):
            continue
        if stage != '0' or mode in {'160000', '120000'}:
            failures.add((path, 'unmerged entry, submodule or symlink requires review', 0))
            continue
        # Do not let a reviewed image also admit the same blob at another path.
        objects.setdefault((oid, path if path in DOCUMENTATION_IMAGES else None), (path, path))
    if history:
        # Check names in EVERY tree: rev-list --objects only names each blob once,
        # which otherwise misses an identical blob moved into a forbidden path.
        commits = git(root, 'rev-list', '--all', '--reflog').decode().splitlines()
        for commit in commits:
            for entry in git(root, 'ls-tree', '-rz', commit).split(b'\0'):
                if not entry:
                    continue
                meta, path_bytes = entry.split(b'\t', 1)
                mode, kind, oid = meta.decode().split()
                path = path_bytes.decode('utf-8', 'replace')
                label = f'{commit[:12]}:{path}'
                if private_path(path) and path not in DOCUMENTATION_IMAGES:
                    failures.add((label, 'private asset path', 0))
                if kind == 'blob':
                    objects.setdefault((oid, path if path in DOCUMENTATION_IMAGES else None), (path, label))
                elif kind == 'commit' and not reviewed_submodule(root, path, oid, commit):
                    failures.add((label, 'submodule requires separate audit', 0))
    reader = subprocess.Popen(['git', '-C', str(root), 'cat-file', '--batch'],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    try:
        for (oid, _), (path, label) in objects.items():
            reader.stdin.write((oid + '\n').encode('ascii'))
            reader.stdin.flush()
            header = reader.stdout.readline().split()
            if len(header) != 3 or header[1] != b'blob':
                raise RuntimeError('Unable to read Git blob ' + oid)
            data = reader.stdout.read(int(header[2]))
            if reader.stdout.read(1) != b'\n':
                raise RuntimeError('Truncated Git object stream')
            expected_image = DOCUMENTATION_IMAGES.get(path)
            expected_hashes = (expected_image,) if isinstance(expected_image, str) else (expected_image or ())
            approved_image = hashlib.sha256(data).hexdigest() in expected_hashes
            if expected_image is not None and not approved_image:
                failures.add((label, 'documentation image differs from reviewed SHA256', 1))
            for category, line in content_findings(data, allow_binary=approved_image):
                failures.add((label, category, line))
    finally:
        reader.stdin.close()
        reader.stdout.close()
        reader.wait()
    for path, category, line in sorted(failures):
        print(f'{path}:{line}: {category} (contents redacted)')
    print(f'Repository hygiene: {len(objects)} unique blobs; {len(failures)} findings.')
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--history', action='store_true')
    parser.add_argument('--repo', type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    return scan(args.repo, args.history)


if __name__ == '__main__':
    sys.exit(main())
