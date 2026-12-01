"""On-request diagnostic collection, including sessions that never finalized."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

from native_diagnostics import (INPUT_HEADER, INPUT_LIMIT, INPUT_RECORD, MAX_FILES,
                                SNAPSHOT_LIMIT, bounded_json, digest, inspect_inputs, safe_relative)


def latest_session(root):
    folder = safe_relative(Path(root).resolve(), 'data/diagnostics')
    if folder.is_dir():
        for entry in sorted(folder.iterdir(), key=lambda p: p.name, reverse=True):
            if (re.fullmatch(r'\d{8}-[A-Za-z0-9_-]{1,100}', entry.name) and
                    safe_relative(folder, entry.name).is_dir() and
                    safe_relative(entry, 'report.json').is_file()):
                return entry
    raise ValueError('No recorded game session was found. Keep Crash and input logs enabled in Mods, then run the game once.')


def input_snapshot(private, report, staging):
    """Copy a fixed complete-record prefix; never invent missing input records."""
    source = safe_relative(private, 'inputs.bin')
    target = staging / 'inputs.bin'
    if not source.is_file():
        return None, dict(status='unavailable', reason='No input recording was retained.')
    try:
        size = source.stat().st_size
        if not len(INPUT_HEADER) <= size <= INPUT_LIMIT:
            raise ValueError('Invalid input recording size')
        complete = len(INPUT_HEADER) + (size - len(INPUT_HEADER)) // INPUT_RECORD.size * INPUT_RECORD.size
        with source.open('rb') as incoming, target.open('xb') as outgoing:
            remaining = complete
            while remaining:
                block = incoming.read(min(65536, remaining))
                if not block:
                    raise ValueError('Input recording changed during collection')
                outgoing.write(block)
                remaining -= len(block)
        actual = inspect_inputs(target)
        trailing = size - complete
        expected = report.get('inputs')
        if expected and (expected != actual or trailing):
            raise ValueError('Finalized input recording changed')
        return target, dict(status='partial' if trailing else 'available',
                            discarded_tail_bytes=trailing, **actual)
    except (OSError, ValueError):
        target.unlink(missing_ok=True)
        return None, dict(status='unavailable', reason='Input recording is invalid or changed during collection.')


def selected_game_id(session, report):
    identity = report.get('game_id', '')
    if re.fullmatch(r'[0-9a-fA-F]{8}', str(identity)):
        return identity.lower()
    # Older sessions predate game_id in report.json. Read the local release's
    # revision metadata only; never import or execute a package-supplied module.
    package = session.parents[2]
    manifest = safe_relative(package, 'release.json')
    if manifest.is_file():
        data = bounded_json(manifest)
        for entry in [data, *data.get('revisions', [])]:
            title = entry.get('title', {})
            if title.get('xbe_sha256') == report.get('xbe_sha256'):
                identity = title.get('game_id', '')
                if re.fullmatch(r'[0-9a-fA-F]{8}', str(identity)):
                    return identity.lower()
    return None


def starting_saves(session, report, staging):
    """Export only the selected game's manifest-verified UDATA save snapshot."""
    unavailable = dict(status='unavailable', files=[], reason='No starting save snapshot was retained.')
    private = safe_relative(session, 'PRIVATE-DO-NOT-SHARE')
    replay = safe_relative(private, 'replay.json')
    if not replay.is_file():
        return [], unavailable
    try:
        identity = selected_game_id(session, report)
        if not identity:
            return [], dict(unavailable, reason='The recorded game identity could not be established.')
        manifest = bounded_json(replay).get('state_files', {})
        if not isinstance(manifest, dict) or len(manifest) > MAX_FILES:
            raise ValueError('Invalid initial save manifest')
        snapshot = safe_relative(private, 'initial-state')
        files, total, metadata = [], 0, []
        for name, expected in sorted(manifest.items()):
            relative = Path(name)
            parts = [part.lower() for part in relative.parts]
            if parts[:3] != ['partition1', 'udata', identity]:
                continue
            source = safe_relative(snapshot, name)
            if any(part in ('.xboxllr-console', 'eeprom.bin', 'save-keys.bin',
                            'console-settings.bin', 'replay.json') for part in parts):
                continue
            if (not isinstance(expected, dict) or type(expected.get('size')) is not int or
                    expected['size'] < 0 or not re.fullmatch(r'[0-9a-f]{64}', expected.get('sha256', ''))):
                raise ValueError('Invalid initial save identity')
            total += expected['size']
            if total > SNAPSHOT_LIMIT or not source.is_file() or source.stat().st_size != expected['size']:
                raise ValueError('Initial save snapshot changed')
            target = safe_relative(staging, 'starting-saves/' + relative.as_posix())
            target.parent.mkdir(parents=True, exist_ok=True)
            with source.open('rb') as incoming, target.open('xb') as outgoing:
                remaining = expected['size']
                while remaining:
                    block = incoming.read(min(65536, remaining))
                    if not block:
                        raise ValueError('Initial save snapshot changed')
                    outgoing.write(block)
                    remaining -= len(block)
                if incoming.read(1):
                    raise ValueError('Initial save snapshot changed')
            if target.stat().st_size != expected['size'] or digest(target) != expected['sha256']:
                raise ValueError('Initial save snapshot changed')
            archive_name = target.relative_to(staging).as_posix()
            files.append((target, archive_name))
            metadata.append(dict(path=archive_name, **expected))
        return files, dict(status='available' if files else 'no-saved-progress',
                           game_id=identity, bytes=total, files=metadata)
    except (OSError, ValueError, TypeError, KeyError):
        return [], dict(unavailable, reason='Starting save snapshot is invalid, incomplete or changed.')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--no-ui', action='store_true')
    parser.add_argument('--notes', default='')
    args = parser.parse_args(argv)
    from native_crash_report import export_report
    output = export_report(latest_session(args.root), args.notes)
    print(json.dumps(dict(diagnostic_zip=str(output))), flush=True)
    if not args.no_ui:
        if os.name == 'nt':
            subprocess.Popen(['explorer.exe', '/select,' + str(output)])
        else:
            subprocess.Popen(['xdg-open', str(output.parent)])
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError) as error:
        print(str(error), flush=True)
        if os.name == 'nt' and '--no-ui' not in sys.argv:
            import ctypes
            ctypes.windll.user32.MessageBoxW(None, str(error), 'Create diagnostic ZIP', 0x10)
        raise SystemExit(2)
