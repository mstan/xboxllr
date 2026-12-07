"""Launcher-owned media preparation; shared UI owns progress and cancellation."""
from pathlib import Path
import time

from native_disc import ImportCancelled, original_source, prepare_game
from native_mod_launcher import decoded, encoded


def write_record(folder, name, lines):
    target = folder / name
    temporary = target.with_suffix('.tmp')
    temporary.write_text('\n'.join(lines) + '\n', encoding='ascii', newline='\n')
    temporary.replace(target)


class Progress:
    def __init__(self, folder, identity, alive):
        self.folder, self.identity, self.alive = folder, identity, alive
        self.last = 0

    def __enter__(self):
        self.check()
        return self

    def __exit__(self, *_):
        return False

    def check(self):
        if not self.alive() or (self.folder / 'cancel').exists():
            raise ImportCancelled()

    def update(self, current, total, name):
        self.check()
        now = time.monotonic()
        if now - self.last >= .1 or current == total:
            write_record(self.folder, 'progress', [
                'xboxllr-media-progress 1', 'id ' + self.identity,
                'progress ' + format(current / max(total, 1), '.6f'),
                'status ' + encoded(name), 'end'])
            self.last = now


def service(folder, handler, alive):
    """One existing launcher process owns this bounded, serial service channel."""
    request = folder / 'request'
    claimed = folder / 'request.processing'
    identity, source, error, status = '0', '', '', 'error'
    claimed_here = False
    request_seen = False
    try:
        if not request.exists(): return False
        request_seen = True
        request.rename(claimed)
        claimed_here = True
        if claimed.stat().st_size > 32768:
            raise ValueError('Oversized game preparation request')
        lines = claimed.read_text(encoding='ascii').splitlines()
        if len(lines) != 4 or lines[0] != 'xboxllr-media-prepare 1' or lines[-1] != 'end':
            raise ValueError('Invalid game preparation request')
        fields = dict(line.split(' ', 1) for line in lines[1:-1])
        if set(fields) != {'id', 'source'}:
            raise ValueError('Incomplete game preparation request')
        identity = fields['id']
        if not identity.isascii() or not identity.isdecimal() or len(identity) > 20:
            raise ValueError('Invalid game preparation identity')
        source = decoded(fields['source'])
        if not source or '\0' in source or len(source) > 4095:
            raise ValueError('Invalid game image path')
        progress = Progress(folder, identity, alive)
        progress.check()
        source = str(handler(source, progress))
        progress.check()
        status = 'ready'
    except ImportCancelled:
        status, error = 'cancelled', 'Game file preparation was cancelled.'
    except Exception as failure:
        error = str(failure)
    finally:
        if request_seen:
            try:
                write_record(folder, 'result', [
                    'xboxllr-media-result 1', 'id ' + identity, 'status ' + status,
                    'source ' + encoded(source), 'error ' + encoded(error[:4095]), 'end'])
            except Exception:
                pass  # Marker removal acknowledges cleanup even if result publication failed.
            finally:
                for marker in ([claimed] if claimed_here else [request]):
                    try: marker.unlink(missing_ok=True)
                    except OSError: pass
    return True


def handler(root, catalog):
    def prepare(source, progress):
        original = original_source(catalog, source)
        prepare_game(root, catalog, original, progress)
        return source
    return prepare
