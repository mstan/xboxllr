"""Portable-layout native preview startup; all writable state stays beside it.

Fresh local saves need no original console dumps. Original signing imports and
optional existing HDD images retain explicit admission and identity ownership.
ISO/XISO imports are private reusable game files, independent of console saves.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import secrets
from pathlib import Path
import subprocess
import sys
import tempfile
import uuid
from contextlib import contextmanager, ExitStack

from native_mod_launcher import Catalog, atomic_json, encoded, decoded
from native_visual_mods import catalog_options, manifests, resolve
from native_save_keys import prepare as prepare_keys
from native_save_keys import prepare_virtual
from native_console_settings import prepare as prepare_settings
from create_eeprom import generate_eeprom, read_eeprom_file, validate_eeprom
from native_revisions import hashes as revision_hashes, select as select_revision, profile_relative
from native_disc import prepare_game, image_digest, ImportCancelled


def sha(path):
    with Path(path).open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def inside(root, relative):
    relative = Path(relative)
    if relative.is_absolute() or '..' in relative.parts or ':' in str(relative):
        raise ValueError('Invalid package path')
    path = root / relative
    if (any(part.is_symlink() or getattr(part, 'is_junction', lambda: False)() for part in (path, *path.parents)
            if part.is_relative_to(root)) or not path.resolve().is_relative_to(root.resolve())):
        raise ValueError('Package path leaves its directory')
    return path


def writable_environment(root):
    data = inside(root, 'data')
    for key, name in [('TEMP', 'temp'), ('TMP', 'temp'),
                      ('LOCALAPPDATA', 'localappdata'), ('APPDATA', 'appdata')]:
        path = inside(root, 'data/' + name)
        path.mkdir(parents=True, exist_ok=True)
        os.environ[key] = str(path)
    os.environ['PYTHONDONTWRITEBYTECODE'] = '1'
    return data


def descriptor(root, *, verify=True):
    data = json.loads((root / 'release.json').read_text(encoding='utf-8'))
    if data.get('schema') != 'xboxllr.native-preview.v1':
        raise ValueError('Unsupported preview package')
    if verify:
        for name, expected in data['files'].items():
            if sha(inside(root, name)) != expected:
                raise ValueError('Package file changed: ' + name)
    return data


def storage_library(root, data=None):
    declared=(data or {}).get('storage_library')
    if declared:return inside(root,declared)
    from native_storage import library_path
    return library_path(inside(root,'native'))


def checked_image(data, image):
    image = Path(image).resolve(strict=True)
    if not image.is_file() or image.stat().st_size > 256 * 1024 * 1024:
        raise ValueError('Choose the supported extracted Xbox executable')
    select_revision(data.get('_catalog', data), sha(image), image=image)
    return image


def prepare_profile(root, data, image, kernel=None, imported_eeprom=None, *, virtual_root=None):
    """Publish only a complete new profile. Existing saves/identity are untouched."""
    image = checked_image(data, prepare_game(root, data, image))
    data = select_revision(data.get('_catalog', data), sha(image))
    destination = inside(root, profile_relative(data) + '/console')
    if destination.exists() or destination.is_symlink():
        raise ValueError('A console profile already exists; keep it and its saves')
    # Validate every supplied private input before creating output files.
    from native_save_keys import kernel_key
    kernel_bytes = None
    if kernel:
        kernel = Path(kernel).resolve(strict=True)
        if kernel.stat().st_size > 1024 * 1024:
            raise ValueError('Unreviewed original kernel')
        kernel_bytes = kernel.read_bytes()
        kernel_key(kernel_bytes)
    elif imported_eeprom and virtual_root is None:
        raise ValueError('Using an original console for existing saves also needs its signing source. Select a kernel dump in Settings, or use the default new local console.')
    eeprom = read_eeprom_file(Path(imported_eeprom)) if imported_eeprom else generate_eeprom('r2')
    checked = validate_eeprom(eeprom)
    if not checked.ok:
        raise ValueError('Imported EEPROM is invalid: ' + checked.reason)
    destination.parent.mkdir(parents=True, exist_ok=True)
    candidate = Path(tempfile.mkdtemp(prefix='.console-setup-', dir=destination.parent))
    with (candidate / 'eeprom.bin').open('xb') as output:
        output.write(eeprom)
    if kernel_bytes is not None:
        prepare_keys(image.read_bytes(), kernel_bytes, eeprom, candidate / 'save-keys.bin')
        signing = 'original-source-hmac'
    else:
        seed = virtual_root if virtual_root is not None else secrets.token_bytes(32)
        prepare_virtual(image.read_bytes(), eeprom, candidate / 'save-keys.bin', root=seed)
        (candidate / 'virtual-signing-root.bin').write_bytes(seed)
        signing = 'virtual-local-v1'
    prepare_settings(eeprom, candidate / 'console-settings.bin')
    atomic_json(candidate / 'profile.json', dict(schema='xboxllr.console-preview.v1',
        xbe_sha256=data['title']['xbe_sha256'], eeprom_sha256=hashlib.sha256(eeprom).hexdigest(),
        eeprom_source='imported' if imported_eeprom else 'generated-r2',
        signing=signing, save_keys_sha256=sha(candidate / 'save-keys.bin')))
    # No recursive replacement, migration, regeneration or save deletion.
    candidate.rename(destination)
    return destination


def shared_identity(storage, image, kernel=None, imported_eeprom=None):
    """Select/create a shared native HDD folder without replacing user data."""
    storage, image = Path(storage), Path(image).resolve(strict=True)
    if not storage.is_dir() or storage.is_symlink() or getattr(storage, 'is_junction', lambda: False)():
        raise ValueError('Choose an ordinary local folder for shared storage.')
    storage = storage.resolve(strict=True)
    if str(storage).startswith('\\\\') or image.is_relative_to(storage) or storage.is_relative_to(image.parent):
        raise ValueError('Choose a separate local storage folder, outside the game files.')
    console = storage / '.xboxllr-console'
    if console.exists():
        record = json.loads((console / 'identity.json').read_text(encoding='utf-8'))
        if record.get('schema') != 'xboxllr.shared-console.v1' or sha(console / 'eeprom.bin') != record['eeprom_sha256']:
            raise ValueError('Shared storage identity is invalid; no save data was changed.')
        if imported_eeprom and sha(Path(imported_eeprom)) != record['eeprom_sha256']:
            raise ValueError('This EEPROM does not match the shared storage. Its existing identity is preserved.')
        original = record['signing'] == 'original-source-hmac'
        if original:
            kernel = kernel or record.get('kernel_source')
            if not kernel:
                raise ValueError('This shared console needs its original signing source. Select it in Settings.')
        elif kernel:
            raise ValueError('This shared console uses local saves. Keep its identity or choose separate empty storage.')
        seed = (console / 'virtual-signing-root.bin').read_bytes() if not original else None
        if seed is not None and hashlib.sha256(seed).hexdigest() != record['root_sha256']:
            raise ValueError('Shared storage signing identity changed; existing saves are preserved.')
        return kernel, console / 'eeprom.bin', seed
    if any(p.name != 'session.lock' for p in storage.iterdir()):
        raise ValueError('This folder already contains files without a matching xboxllr console identity. Choose an empty folder; existing data will not be overwritten.')
    if imported_eeprom and not kernel:
        raise ValueError('Select the matching kernel backup when importing an original EEPROM.')
    if kernel:
        from native_save_keys import kernel_key
        kernel_key(Path(kernel).read_bytes())
    eeprom = read_eeprom_file(Path(imported_eeprom)) if imported_eeprom else generate_eeprom('r2')
    checked = validate_eeprom(eeprom)
    if not checked.ok:
        raise ValueError('The selected EEPROM is invalid: ' + checked.reason)
    candidate = Path(tempfile.mkdtemp(prefix='.console-setup-', dir=storage))
    (candidate / 'eeprom.bin').write_bytes(eeprom)
    seed = None if kernel else secrets.token_bytes(32)
    record = dict(schema='xboxllr.shared-console.v1', eeprom_sha256=hashlib.sha256(eeprom).hexdigest(),
                  signing='original-source-hmac' if kernel else 'virtual-local-v1')
    if seed is not None:
        (candidate / 'virtual-signing-root.bin').write_bytes(seed)
        record['root_sha256'] = hashlib.sha256(seed).hexdigest()
    else:
        record['kernel_source'] = str(Path(kernel).resolve())
    atomic_json(candidate / 'identity.json', record)
    candidate.rename(console)
    return kernel, console / 'eeprom.bin', seed


def read_console_choice(path):
    if not path.exists():
        return dict(acknowledged=False, kernel='', eeprom='', storage='')
    if path.stat().st_size > 32768:
        raise ValueError('Console setup settings are invalid.')
    lines = path.read_text(encoding='ascii').splitlines()
    version = 1 if lines and lines[0] == 'xboxllr-console-choice 1' else 2 if lines and lines[0] == 'xboxllr-console-choice 2' else 0
    if not version or len(lines) != (6 if version == 1 else 7) or lines[-1] != 'end':
        raise ValueError('Console setup settings are incomplete.')
    values = dict(line.split(' ', 1) for line in lines[1:-1])
    keys = {'acknowledged', 'kernel', 'eeprom', 'storage'} | ({'hdd'} if version == 2 else set())
    if set(values) != keys or values['acknowledged'] not in ('0', '1'):
        raise ValueError('Console setup settings are invalid.')
    return dict(acknowledged=values['acknowledged'] == '1', **{k: decoded(values[k]) for k in keys-{'acknowledged'}})


def disk_identity(root, disk, kernel=None, eeprom=None, *, prepared=None):
    """Admit actual image bytes and a retained original-compatible signer.

    Original save formats still verify their own signatures in the title. The
    disk does not reveal which EEPROM originally signed every proprietary save;
    do not claim that metadata inspection proves that relationship.
    """
    from native_storage import Storage
    from native_save_keys import kernel_key
    disk = Path(disk)
    if disk.is_symlink() or not disk.is_file() or str(disk.resolve()).startswith('\\\\'):
        raise ValueError('Choose an existing local raw or QCOW2 HDD image file.')
    disk = disk.resolve(strict=True)
    with Storage(storage_library(root), disk) as mounted:
        report, identity = mounted.inspect(), mounted.identity()
    # Only metadata/identity lives beside the selected image; game saves stay
    # inside its actual FATX partitions. Never manufacture an image here.
    owner = disk.with_name(disk.name + '.xboxllr')
    if owner.exists() and (not owner.is_dir() or owner.is_symlink() or
            getattr(owner, 'is_junction', lambda: False)()):
        raise ValueError('The HDD console profile must be an ordinary directory.')
    record_path = owner / 'identity.json'
    record = json.loads(record_path.read_text()) if record_path.exists() else None
    if record:
        if (record.get('schema') != 'xboxllr.image-console.v1' or
                record.get('disk_identity') != identity or record.get('signing') != 'original-source-hmac' or
                sha(owner / 'eeprom.bin') != record.get('eeprom_sha256')):
            raise ValueError('This disk or its console identity changed. Its existing saves were preserved.')
        if eeprom and sha(Path(eeprom)) != record['eeprom_sha256']:
            raise ValueError('The EEPROM does not match this disk profile. Existing saves were preserved.')
        eeprom = owner / 'eeprom.bin'
        kernel = kernel or record.get('kernel_source')
    if prepared:
        profile_record = json.loads((prepared / 'profile.json').read_text())
        if (not record or profile_record['signing'] != 'original-source-hmac' or
                sha(prepared / 'eeprom.bin') != record['eeprom_sha256']):
            raise ValueError('This prepared save identity does not match the selected HDD image.')
    else:
        if not kernel or not eeprom:
            raise ValueError('An existing HDD image needs your kernel dump and matching EEPROM. Select both in Settings, or leave the HDD image empty for new local saves.')
        kernel_key(Path(kernel).read_bytes())
        content = read_eeprom_file(Path(eeprom))
        checked = validate_eeprom(content)
        if not checked.ok:
            raise ValueError('EEPROM rejected: ' + checked.reason)
    if not record:
        owner.mkdir(exist_ok=True)
        if any(owner.iterdir()):
            raise ValueError('The HDD profile folder already contains unrecognized data. Nothing was replaced.')
        with (owner / 'eeprom.bin').open('xb') as output:
            output.write(content)
        record = dict(schema='xboxllr.image-console.v1', disk_identity=identity,
            eeprom_sha256=hashlib.sha256(content).hexdigest(), signing='original-source-hmac',
            kernel_source=str(Path(kernel).resolve()))
        atomic_json(record_path, record)
        eeprom = owner / 'eeprom.bin'
    return dict(path=str(disk), owner=owner, identity=identity, report=report,
                kernel=kernel, eeprom=eeprom)


def verify_profile(root, data):
    profile = inside(root, profile_relative(data) + '/console')
    record = json.loads((profile / 'profile.json').read_text(encoding='utf-8'))
    if (record.get('schema') != 'xboxllr.console-preview.v1' or
            record.get('xbe_sha256') != data['title']['xbe_sha256'] or
            sha(profile / 'eeprom.bin') != record['eeprom_sha256'] or
            sha(profile / 'save-keys.bin') != record['save_keys_sha256']):
        raise ValueError('Console identity changed; preserve this profile and select its matching files')
    blob = (profile / 'save-keys.bin').read_bytes()
    if (len(blob) != 360 or blob[:8] != b'XLLEKEY1' or
            blob[8:40].hex() != record['xbe_sha256'] or
            blob[40:72].hex() != record['eeprom_sha256']):
        raise ValueError('Signing inputs do not match this console/title')
    settings = (profile / 'console-settings.bin').read_bytes()
    if len(settings) != 44 or settings[:8] != b'XLLESET1' or settings[8:40].hex() != record['eeprom_sha256']:
        raise ValueError('Console settings do not match this identity')
    return profile


def message(title, text, flags=0):
    if os.environ.get('LNG_TEST_HIDDEN'):
        print(title + ': ' + text, file=sys.stderr, flush=True)
        return 1
    if os.name != 'nt':
        from native_linux_entry import message as native_message
        native_message(title, text, error=bool(flags & 0x10))
        return 1
    return ctypes.windll.user32.MessageBoxW(None, text, title, flags)


@contextmanager
def session_lock(data):
    """One setup/game writer per profile; never delete another process's lock."""
    with (data / 'session.lock').open('a+b') as lock:
        if lock.tell() == 0:
            lock.write(b'0')
            lock.flush()
        lock.seek(0)
        if os.name == 'nt':
            import msvcrt
            try:
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError as error:
                raise ValueError('This preview is already open; use its existing window') from error
        else:
            import fcntl
            try:
                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError as error:
                raise ValueError('This preview is already open') from error
        try:
            yield
        finally:
            lock.seek(0)
            if os.name == 'nt':
                msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(lock.fileno(), fcntl.LOCK_UN)


def choose_eeprom():
    from ctypes import wintypes as w
    class OpenFile(ctypes.Structure):
        _fields_ = [('size', w.DWORD), ('owner', w.HWND), ('instance', w.HINSTANCE),
            ('filter', w.LPCWSTR), ('custom', w.LPWSTR), ('custom_max', w.DWORD),
            ('filter_index', w.DWORD), ('file', w.LPWSTR), ('file_max', w.DWORD),
            ('file_title', w.LPWSTR), ('file_title_max', w.DWORD), ('initial', w.LPCWSTR),
            ('title', w.LPCWSTR), ('flags', w.DWORD), ('offset', w.WORD), ('extension', w.WORD),
            ('default_extension', w.LPCWSTR), ('data', ctypes.c_ssize_t), ('hook', ctypes.c_void_p),
            ('template', w.LPCWSTR), ('reserved', ctypes.c_void_p), ('reserved_word', w.DWORD),
            ('flags_ex', w.DWORD)]
    selected = ctypes.create_unicode_buffer(32768)
    request = OpenFile()
    request.size = ctypes.sizeof(request)
    request.filter = 'Xbox EEPROM (*.bin)\0*.bin\0All files\0*.*\0\0'
    request.file = ctypes.cast(selected, w.LPWSTR)
    request.file_max = len(selected)
    request.title = 'Import your existing Xbox EEPROM (original file is preserved)'
    request.flags = 0x1000 | 0x800 | 0x8  # file/path must exist; do not change cwd
    return Path(selected.value) if ctypes.windll.comdlg32.GetOpenFileNameW(ctypes.byref(request)) else None


def launch_game(root, data, image, profile, catalog, *, automated=False, automated_seconds=None, storage=None, hdd=None, debug_port=None, stage_profile=None, still=None):
    if automated_seconds is not None:
        raise ValueError('Elapsed-time cutoffs are unsupported; use finite input or an explicit stop command')
    image = checked_image(data, image)
    data = select_revision(data.get('_catalog', data), sha(image))
    if profile != verify_profile(root, data):
        raise ValueError('Selected native revision does not match its console profile')
    state = Path(storage) if storage is not None else inside(root, profile_relative(data) + '/state')
    state.mkdir(parents=True, exist_ok=True)
    # Developer probe/replay/state overrides must not leak into an owner run.
    env = {key: value for key, value in os.environ.items() if not key.startswith('XLLE_PILOT_')}
    env.update(data['runtime'])
    try:replacement_index=prepare_image_textures(root,data,profile,state,hdd)
    except (OSError,ValueError) as error:
        print('[HD TEXTURES] Native artwork fallback: '+str(error),flush=True)
        replacement_index=None
    if replacement_index:env['XLLE_PILOT_TEXTURE_REPLACEMENTS']=str(replacement_index)
    env.update(XLLE_PILOT_SAVE_KEYS_FILE=str(profile / 'save-keys.bin'),
               XLLE_PILOT_CONSOLE_SETTINGS_FILE=str(profile / 'console-settings.bin'),
               XLLE_PILOT_VISIBLE='1', XLLE_PILOT_AUDIO_OUTPUT_MUTE='0', RECOMP_VOLUME=str(catalog.volume))
    if data['title'].get('name'):
        env['XLLE_PILOT_WINDOW_TITLE'] = data['title']['name']
    env['XLLE_PILOT_WINDOW_STATE'] = str(root / 'data' / 'window-state.txt')
    if hdd:
        env.update(XLLE_PILOT_HDD_IMAGE=hdd['path'], XLLE_PILOT_HDD_IDENTITY=hdd['identity'])
    for name in ('SDL_AUDIODRIVER', 'SDL_AUDIO_DRIVER'):
        env.pop(name, None)
    player = catalog.player
    if player['source'] in ('none', 'keyboard'):
        env['XLLE_PILOT_INPUT'] = player['source']
    elif player['source'] == 'gamepad':
        env.update(XLLE_PILOT_INPUT='sdl', XLLE_PILOT_INPUT_GUID=player['guid'])
    else:
        env['XLLE_PILOT_INPUT'] = 'auto'
    options = catalog_options(catalog, data)
    from native_input_mods import environment as input_mod_environment
    env.update(input_mod_environment(catalog))
    from native_mod_launcher import audio_environment
    env.update(audio_environment(catalog))
    from native_title_switches import environment as title_mod_environment
    env.update(title_mod_environment(catalog, data))
    from native_package_mods import resolve as resolve_packages
    env['XLLE_PILOT_PACKAGE_PLAN'] = str(resolve_packages(catalog, data, root / 'data' / 'packages.plan'))
    if data['capabilities']['visual_mods']:
        plan = root / 'data' / 'mods.plan'
        resolve(root / 'release.json', data, plan, **options, registry_available=True)
        env['XLLE_PILOT_MOD_PLAN'] = str(plan)
    if debug_port is not None:
        env['XLLE_PILOT_DEBUG_PORT'] = str(debug_port)
        if automated: env['XLLE_PILOT_INPUT'] = 'tcp'
    elif automated:
        # No endpoint: an unattended run takes no host controller input and
        # ends through the game's ordinary window close.
        env['XLLE_PILOT_INPUT'] = 'none'
    if still is not None:
        path, frame = still
        path.parent.mkdir(parents=True, exist_ok=True)
        env.update(XLLE_PILOT_AUTOMATED_STILL=str(path), XLLE_PILOT_AUTOMATED_STILL_FRAME=str(frame))
    if stage_profile is not None:
        env.update(XLLE_PILOT_STAGE_PROFILE='1', XLLE_PILOT_STAGE_FROM=str(stage_profile[0]),
                   XLLE_PILOT_STAGE_TO=str(stage_profile[1]))
    if automated:
        env.pop('XLLE_PILOT_WINDOW_STATE', None)
        env.update(XLLE_PILOT_VISIBLE='0', XLLE_PILOT_AUDIO_OUTPUT_MUTE='1', RECOMP_VOLUME='0', SDL_AUDIODRIVER='dummy')
    command = [str(inside(root, data['executable'])), str(image),
               str(profile / 'eeprom.bin'), str(image.parent), str(state)]
    from native_diagnostics import Session
    from native_session_mods import enabled as session_mod_enabled
    input_capture = session_mod_enabled(catalog) or os.environ.get('XBOXLLR_DIAGNOSTICS') == '1'
    full_capture = data.get('capabilities', {}).get('session_replay_version') == 2 and os.environ.get('XBOXLLR_FULL_REPLAY') == '1'
    if full_capture:
        from native_session_diagnostics import FullSession
        session = FullSession(root, data, command[0], image, profile, state, catalog.selection(), env, hdd=hdd)
    else:
        session = Session(root, data, command[0], image, profile, state, catalog.selection(), env,
            enabled=input_capture, hdd=hdd)
    log = session.log_path.open('w', encoding='utf-8')
    with log:
        # Only this launch's startup/native children participate. The original
        # final boot image survives until native first-present acknowledgement.
        from native_boot_launcher import Handoff, run as run_startup
        with Handoff(root, log) as startup:
            run_startup(root, data, catalog, env, log, automated=automated,
                        handoff=None if automated else startup, title_image=image)
            env.update(startup.environment)
            try:
                process_startup = None
                if os.name == 'nt':
                    process_startup = subprocess.STARTUPINFO()
                    process_startup.dwFlags |= 0x80  # STARTF_FORCEOFFFEEDBACK
                child = subprocess.Popen(command, cwd=state, env=env, stdout=log, stderr=log,
                    startupinfo=process_startup,
                    creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            except OSError:
                session.finish(None, reason='launch-failed')
                raise
            session.started(child)
            startup.title_started(child)
            code = child.wait()
            from native_boot_launcher import finish_in_title
            finish_in_title(root, log)
            session.finish(code)
    # Close the log and all startup windows before showing crash feedback.
    # Unattended runs must never block on a dialog or alter the clipboard.
    if code and not automated:
        from native_crash_report import show
        show(session)
    return code


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--start-minimized', action='store_true')
    parser.add_argument('--automated', action='store_true', help=argparse.SUPPRESS)
    parser.add_argument('--debug-port', type=int, help='Opt-in localhost review controls (development and QA builds)')
    parser.add_argument('--still-frame', type=int, help=argparse.SUPPRESS)
    parser.add_argument('--stage-profile', type=int, nargs=2, metavar=('FIRST_SWAP', 'END_SWAP'),
                        help='Aggregate DSP attribution over a source-swap interval')
    parser.add_argument('--prepare-only', action='store_true')
    parser.add_argument('--image', type=Path)
    parser.add_argument('--kernel', type=Path)
    parser.add_argument('--eeprom', type=Path)
    parser.add_argument('--verify-package', action='store_true')
    parser.add_argument('--export-diagnostics', action='store_true')
    parser.add_argument('--no-ui', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.automated and not (os.environ.get('LNG_SCRIPT') and os.environ.get('LNG_TEST_HIDDEN')):
        parser.error('Unattended runs require hidden launcher Play')
    if args.still_frame is not None and not (args.automated and args.debug_port is None and 1 <= args.still_frame <= 100000000):
        parser.error('--still-frame belongs to an unattended run without a review endpoint')
    if args.debug_port is not None and not 1 <= args.debug_port <= 65535:
        parser.error('--debug-port must be in 1..65535')
    if args.stage_profile is not None and not 0 <= args.stage_profile[0] < args.stage_profile[1] <= 0xffffffffffffffff:
        parser.error('--stage-profile requires increasing source-swap bounds')
    root = args.root.resolve()
    writable = writable_environment(root)
    if args.export_diagnostics:
        from native_diagnostic_export import main as export_diagnostics
        return export_diagnostics(['--root', str(root)] + (['--no-ui'] if args.no_ui else []))
    data = descriptor(root)
    if args.debug_port is not None and data.get('build_kind') not in ('DEVELOPMENT', 'QA_STOP_ON_MISS'):
        parser.error('This player package has no review endpoint')
    if args.verify_package:
        print('Preview package hashes verified.')
        return 0
    if args.prepare_only:
        if not args.image:
            parser.error('--prepare-only requires --image')
        with session_lock(writable):
            prepare_profile(root, data, args.image, args.kernel, args.eeprom)
            verify_profile(root, select_revision(data, image_digest(args.image)))
        return 0
    with session_lock(writable):
        still = (writable / 'automated' / 'still.png', args.still_frame) if args.still_frame is not None else None
        return interactive(root, data, writable, args.start_minimized, image=args.image,
            automated=args.automated, debug_port=args.debug_port, stage_profile=args.stage_profile, still=still)


def launcher_manifests(root, data):
    from native_boot_launcher import manifests as startup_manifests
    from native_input_mods import manifests as input_manifests
    from native_session_mods import manifests as session_manifests
    paths = (manifests(root / 'release.json', data) if data['capabilities']['visual_mods']
             else input_manifests(data))
    from native_package_mods import manifests as package_manifests
    return list(dict.fromkeys(paths + package_manifests(root / 'release.json') +
                              session_manifests(data) + startup_manifests(data)))


@contextmanager
def game_storage(root,data,image,choice_path):
    """One admission/writer lease path for gameplay and native content tools."""
    ready=inside(root,profile_relative(data)+'/console').exists()
    choice=read_console_choice(choice_path)
    binding=inside(root,profile_relative(data)+'/console/storage.json')
    selected=json.loads(binding.read_text()) if ready and binding.exists() else dict(path=choice['storage'],hdd=choice.get('hdd',''))
    storage,hdd_path=selected['path'],selected.get('hdd','')
    with ExitStack() as locks:
        hdd=None
        if hdd_path:
            hdd=disk_identity(root,hdd_path,choice['kernel'] or None,choice['eeprom'] or None,
                prepared=inside(root,profile_relative(data)+'/console') if ready else None)
            locks.enter_context(session_lock(hdd['owner']));storage=str(hdd['owner']/'state')
        elif storage:
            storage=str(Path(storage).resolve(strict=True));locks.enter_context(session_lock(Path(storage)))
        if not ready:
            kernel,eeprom,seed=choice['kernel'] or None,choice['eeprom'] or None,None
            if hdd:kernel,eeprom=hdd['kernel'],hdd['eeprom']
            elif storage:kernel,eeprom,seed=shared_identity(storage,image,kernel,eeprom)
            profile=prepare_profile(root,data,image,kernel,eeprom,virtual_root=seed)
            atomic_json(profile/'storage.json',dict(path=storage or '',hdd=hdd['path'] if hdd else ''))
        profile=verify_profile(root,data)
        if storage and not hdd and sha(Path(storage)/'.xboxllr-console/eeprom.bin')!=sha(profile/'eeprom.bin'):
            raise ValueError('Shared storage belongs to another console. Its existing saves were preserved.')
        yield profile,storage or None,hdd


def image_import_handler(root,catalog_data,choice_path):
    declaration=catalog_data.get('launcher',{}).get('image_import')
    if declaration is None:return None
    if declaration!={'codec':'tools/title_image_import.py'}:raise ValueError('Unsupported title image importer')
    def install(request,pixels):
        from native_content_import import FolderSaves,gallery,preview
        import importlib.util
        module_path=inside(root,declaration['codec'])
        if sha(module_path)!=catalog_data['files'].get(declaration['codec']):raise ValueError('Title importer changed; reinstall this build')
        spec=importlib.util.spec_from_file_location('xboxllr_title_image_import',module_path)
        codec=importlib.util.module_from_spec(spec);spec.loader.exec_module(codec)
        image=prepare_game(root,catalog_data,request['game'])
        data=select_revision(catalog_data,sha(Path(image)));checked_image(data,image)
        with game_storage(root,data,image,choice_path) as (profile,storage,hdd):
            if hdd:
                from native_storage import StorageSaves
                store=StorageSaves(storage_library(root,data),hdd['path'],data['title']['game_id'])
            else:store=FolderSaves(storage or inside(root,profile_relative(data)+'/state'),data['title']['game_id'])
            try:
                used=codec.occupied_slots(store)
                available=store.available_bytes()
                key=(profile/'save-keys.bin').read_bytes()[88:104]
                capacity=lambda count,space:f'{count} of 28 graffiti slots free. {space/(1024**2):,.1f} MiB free in '+('HDD save partition.' if hdd else 'save storage.')
                def result(status,**extra):
                    current=codec.occupied_slots(store)
                    if request.get('_bridge'):gallery(request['_bridge'],codec,store,key,current)
                    return dict(status=status,capacity=capacity(28-len(current),store.available_bytes()),slots=28-len(current),locked=True,gallery=bool(request.get('_bridge')),**extra)
                if request['action']=='inspect':
                    return result('Ready to manage saved designs or add a new one.')
                if request['action'] in ('load','delete'):
                    design=codec.saved_design(store,request['slot'],key,full=request['action']=='load')
                    if design is None or design['sha']!=request['sha']:raise ValueError('The saved design changed. Refresh the gallery and select it again.')
                    if request['action']=='load':
                        preview(request['_bridge'],design)
                        return dict(status=f'GRAFFITI{request["slot"]+1:03}',capacity=capacity(28-len(used),available),slots=28-len(used),locked=True,preview=request['slot'])
                    if not design['deletable']:raise ValueError('This folder could not be identified as the selected graffiti design. Nothing was deleted.')
                    store.delete(codec.directory(request['slot']),request['sha'])
                    return result(f'Deleted GRAFFITI{request["slot"]+1:03}.')
                slot=next((slot for slot in range(28) if slot not in used),None)
                if slot is None:raise ValueError('All 28 HDD graffiti slots are in use. Delete an unwanted design in Saved designs first.')
                rgba=codec.fit(pixels,request['width'],request['height'],request['size'],('contain','crop','stretch')[request['fit']])
                asset=Path(image).parent/codec.thumbnail_path(request['size'])
                if not asset.is_file() or asset.stat().st_size!=4096:raise ValueError('Original game graffiti thumbnails are missing')
                files=codec.files(rgba,request['size'],slot,key,asset.read_bytes())
                density=request.get('density',1)
                if density!=1:
                    files['xboxllr-hd.bin']=codec.high_resolution(pixels,request['width'],request['height'],request['size'],
                        ('contain','crop','stretch')[request['fit']],density,files['save.dat'])
                # Allow allocation slack for the three files and a directory.
                if available < sum(len(value) for value in files.values())+65536:
                    raise ValueError('Not enough free save space for this design. Nothing was replaced.')
                store.publish(files,codec.directory(slot))
                return result(f'Installed GRAFFITI{slot+1:03} ({codec.dimensions(request["size"])[0]}). Talk to Roboy, then choose Graffiti > Pick or Edit.')
            finally:
                if hdd:store.close()
    return install


def prepare_image_textures(root,data,profile,state,hdd):
    declaration=data.get('launcher',{}).get('image_import')
    if declaration is None:return None
    # Same reviewed, package-hashed codec used by the import tool.
    if declaration!={'codec':'tools/title_image_import.py'}:raise ValueError('Unsupported title image importer')
    import importlib.util
    path=inside(root,declaration['codec'])
    if sha(path)!=data['files'].get(declaration['codec']):raise ValueError('Title importer changed; reinstall this build')
    spec=importlib.util.spec_from_file_location('xboxllr_title_texture_import',path)
    codec=importlib.util.module_from_spec(spec);spec.loader.exec_module(codec)
    if not hasattr(codec,'texture_replacements'):return None
    from native_content_import import FolderSaves
    from native_texture_replacements import prepare
    if hdd:
        from native_storage import StorageSaves
        store=StorageSaves(storage_library(root,data),hdd['path'],data['title']['game_id'])
    else:store=FolderSaves(state,data['title']['game_id'])
    try:return prepare(profile.parent/'presentation-textures',codec.texture_replacements(store))
    finally:
        if hdd:store.close()


def interactive(root, data, writable, minimized, *, image=None, automated=False, debug_port=None, stage_profile=None, still=None):
    config_path = writable / 'setup.json'
    config = json.loads(config_path.read_text(encoding='utf-8')) if config_path.exists() else {}
    if image is not None:
        from native_disc import original_source
        config['image'] = str(original_source(data, image))
    os.environ['XLLE_LAUNCHER_LOW_POWER'] = '1'
    if minimized:
        os.environ['XLLE_LAUNCHER_START_MINIMIZED'] = '1'
    while True:
        catalog_data = data.get('_catalog', data)
        data = catalog_data
        if config.get('image'):
            try:
                data = select_revision(catalog_data,image_digest(config['image'],data=catalog_data,
                    storage_library=storage_library(root,catalog_data)))
            except (ValueError, OSError):
                pass  # Keep the launcher available to choose another supported XBE.
        ready = inside(root, profile_relative(data) + '/console').exists()
        if ready:
            verify_profile(root, data)
        choice_path = writable / 'console-choice.txt'
        choice = read_console_choice(choice_path)
        from native_boot_launcher import ui_state as startup_ui, manifests as startup_manifests
        from native_input_mods import manifests as input_manifests
        catalogs = launcher_manifests(root, data)
        catalog = Catalog(catalogs,
            writable / 'mod-selection.json', visibility=[root / 'mods/ui-visibility.json'],
            content=data.get('content',{}),
            frame_modes=data.get('launcher', {}).get('frame_modes', []),
            defaults=data.get('launcher', {}).get('defaults', {}),
            sharp_presentation=data.get('launcher', {}).get('sharp_presentation', False),
            boot=startup_ui(root, data, fallback_kernel=choice['kernel']),
            setup=dict(required=False, kernel=choice['kernel'], acknowledged=choice['acknowledged'],
                       eeprom=choice['eeprom'], storage=choice['storage'], hdd=choice.get('hdd',''), locked=ready, choice_path=str(choice_path)))
        run = writable / 'launcher' / uuid.uuid4().hex
        from native_media_prepare import handler as media_prepare_handler
        result, image = catalog.run(inside(root, data['launcher_executable']), run,
            title=data['title']['name'], region=data['title'].get('region', ''),
            sha=revision_hashes(catalog_data), image=config.get('image', ''), game_id=data['title'].get('game_id'),
            content_handler=image_import_handler(root,catalog_data,choice_path),
            prepare_handler=media_prepare_handler(root,catalog_data))
        # Closing/canceling the frontend can return no image. Retain the last
        # selected game so reopening does not require browsing for it again.
        image = image or config.get('image', '')
        config = dict(config, image=image)
        atomic_json(config_path, config)
        if catalog.boot is not None and result in (0, 1):
            from native_boot_launcher import write_choice as write_startup_choice
            try:
                write_startup_choice(root, {k: catalog.boot[k] for k in ('enabled', 'kernel')})
            except (ValueError, OSError):
                pass  # An optional intro setting cannot block the native title.
        os.environ.pop('XLLE_LAUNCHER_START_MINIMIZED', None)
        if result != 0:
            return 0
        try:
            try:
                image = prepare_game(root, catalog_data, image, cached_only=True)
            except (ValueError, OSError):
                continue  # Reopen shared preparation; Play never starts an external import.
            checked_image(data, image)
            data = select_revision(catalog_data, sha(Path(image)))
            with game_storage(root,data,image,choice_path) as (profile,storage,hdd):
                return launch_game(root, data, image, profile, catalog, storage=storage or None, hdd=hdd,
                    automated=automated, debug_port=debug_port, stage_profile=stage_profile, still=still)
        except ImportCancelled:
            continue
        except (ValueError, OSError, KeyError) as error:
            if automated: raise
            message(data['title']['name'] + ' setup', str(error), 0x10)


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, OSError, KeyError) as error:
        message('xboxllr setup', str(error), 0x10)
        raise SystemExit(2)
