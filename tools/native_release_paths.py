"""Reject host build paths in PE/ELF release binaries, including UTF-16 text."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re

STRINGS = ((re.compile(rb'[\x20-\x7e]{6,}'), 'ascii'),
           (re.compile(rb'(?:[\x20-\x7e]\x00){6,}'), 'utf-16-le'))
PATH = re.compile(r'[A-Za-z]:[\\/](?![\\/])[^\r\n"<>|]{1,1024}|'
                  r'/(?:home|Users|tmp|private/tmp|var/tmp|builds|__w)/[^\r\n"<>|]{1,1024}')
HOST_PARTS = {'users', 'projects', 'temp', 'tmp', 'build', 'builds', 'source', 'sources',
              'src', '.cargo', '.rustup', 'cargo-home', 'msys64', 'msys32',
              '__w', '_work', 'workspace', 'workspaces', 'agent', '.cache'}
# Files a Linux program creates while it runs, by exact name: Linux perf's /tmp/perf-<pid>.map
# and the file picker's answers (tinyfiledialogs). Clang pools the latter's
# "cat -v /tmp/tinyfd.txt" in 16-byte pieces. Only these names are blanked; the rest is scanned.
RUNTIME_PATHS = re.compile(r'/tmp/perf-$|/tmp/tinyfd0?\.txt(?![\w./-])|(?<=cat -v )/tmp/tiny(?!fd)')
SOURCE_FILE = re.compile(r'\.(?:rs|c|h|cpp|hpp|cxx|cc|cmake|pdb|obj|o)(?:[^a-z0-9_]|$)')

REDISTRIBUTABLES = json.loads(Path(__file__).with_name('official_redistributable_paths.json').read_text(encoding='utf-8'))


def official_payload(name, digest):
    for provider in REDISTRIBUTABLES['redistributables']:
        for entry in provider['files']:
            if entry['name'] == name and entry['sha256'] == digest:
                return provider, set(entry['upstream_paths'])
    return None, set()


def native_binary(path):
    with Path(path).open('rb') as stream:
        magic = stream.read(4)
    return magic[:2] == b'MZ' or magic == b'\x7fELF'


def scan_binary(path, roots=()):
    path = Path(path)
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    provider, upstream_paths = official_payload(path.name, digest)
    producer_roots = [*roots, *[os.environ[name] for name in ('USERPROFILE', 'HOME', 'TEMP', 'TMP') if os.environ.get(name)]]
    prefixes = [str(Path(root).resolve()).replace('\\', '/').lower().rstrip('/') for root in producer_roots]
    findings = []
    upstream_references = []
    seen = set()
    for strings, encoding in STRINGS:
        for string in strings.finditer(data):
            text = string.group().decode(encoding)
            if data[:4] == b'\x7fELF':
                text = RUNTIME_PATHS.sub(lambda name: ' ' * len(name.group()), text)
            for candidate in PATH.finditer(text):
                value = candidate.group()
                normalized = value.replace('\\', '/').lower()
                # URLs are not filesystem paths. Xbox guest paths such as
                # d:\media remain valid unless they identify a host build tree.
                if '://' in text[:candidate.start()].rsplit(' ', 1)[-1]:
                    continue
                if not (normalized.startswith('/') or HOST_PARTS.intersection(normalized.split('/')) or
                        SOURCE_FILE.search(normalized) or
                        any(normalized.startswith(root + '/') for root in prefixes)):
                    continue
                offset = string.start() + candidate.start() * (2 if encoding == 'utf-16-le' else 1)
                if (offset, encoding) in seen:
                    continue
                seen.add((offset, encoding))
                finding = dict(offset=offset, encoding=encoding, path=value[:300])
                producer_path = any(normalized == root or normalized.startswith(root + '/') for root in prefixes)
                if provider and value[:300] in upstream_paths and not producer_path:
                    upstream_references.append(finding)
                else:
                    findings.append(finding)
    result = dict(file=path.name, sha256=digest, findings=findings, upstream_references=upstream_references)
    if provider:
        result['verified_redistributable'] = {key: provider[key] for key in ('name', 'source_url', 'archive_sha256', 'checksum_source_url')}
    return result


def scan_paths(paths, roots=()):
    binaries = set()
    for value in paths:
        value = Path(value).resolve(strict=True)
        for path in value.rglob('*') if value.is_dir() else [value]:
            if path.is_file() and native_binary(path):
                binaries.add(path)
    return [scan_binary(path, roots) for path in sorted(binaries)]


def require_no_build_paths(paths, roots=()):
    reports = scan_paths(paths, roots)
    for report in reports:
        if report['findings']:
            raise ValueError('Build-machine path in release binary ' + report['file'] + ': ' +
                             report['findings'][0]['path'])
    return reports


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('paths', nargs='+', type=Path)
    parser.add_argument('--root', action='append', default=[], type=Path, help='Additional known host work root')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    reports = scan_paths(args.paths, args.root)
    result = dict(binaries=reports, findings=sum(len(item['findings']) for item in reports))
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(binaries=len(reports), findings=result['findings'])))
    raise SystemExit(1 if result['findings'] else 0)
