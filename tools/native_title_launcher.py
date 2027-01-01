"""Generic recomp-ui build and owner preference handoff for native titles."""
from pathlib import Path
import os
import subprocess
import sys

import native_launcher_ui
from native_mod_launcher import Catalog
from native_visual_mods import manifests, catalog_options

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "external/shared-cores/recomp-platform-core"))
import recomp_build


def profile_options(generator, profile='QUICK'):
    # The launcher and optional intro follow the selected engine policy.
    if profile not in ('QUICK', 'OPTIMIZED'):
        raise ValueError('unknown native build profile')
    optimized = profile == 'OPTIMIZED'
    flags = ('/O2 /DNDEBUG' if optimized else '/Od /DNDEBUG') if generator.startswith('Visual Studio') else ('-O2 -DNDEBUG' if optimized else '-O0 -DNDEBUG')
    return ['-DCMAKE_C_FLAGS_RELEASE=' + flags, '-DCMAKE_CXX_FLAGS_RELEASE=' + flags,
            '-DXBOXLLR_NATIVE_PROFILE=' + profile]


def binary(build):
    suffix = '.exe' if os.name == 'nt' else ''
    paths = [Path(build) / 'launcher/Release' / ('xlle_launcher' + suffix),
             Path(build) / 'launcher' / ('xlle_launcher' + suffix)]
    return next((p for p in paths if p.is_file()), paths[0])


def boot_binary(build):
    return Path(build) / 'boot/Release/xboxllr_boot_intro.exe'


def build_boot(build, cmake, generator, jobs, profile='QUICK'):
    """Shared Windows presentation helper; no proprietary input is needed."""
    if os.name != 'nt':
        return None
    directory = Path(build) / 'boot'
    command = []
    if generator.startswith('Visual Studio'):
        command.extend(['-A', 'x64'])
    else:
        command.append('-DCMAKE_BUILD_TYPE=Release')
    command += profile_options(generator, profile)
    subprocess.run(recomp_build.configure_command(cmake, ROOT / 'pilots/native-boot', directory,
                                                  command, generator=generator), check=True)
    subprocess.run(recomp_build.build_command(cmake, directory, ('xboxllr_boot_intro', 'xboxllr_boot_window'),
                                              config='Release', jobs=jobs), check=True)
    path = boot_binary(build) if generator.startswith('Visual Studio') else directory / 'xboxllr_boot_intro.exe'
    if not path.is_file() or not path.with_name('XboxStartup.dll').is_file():
        raise ValueError('Startup build must produce its helper and same-window module')
    return path


def build_launcher(source, data, paths, build, cmake, generator, jobs):
    config = dict(data.get('launcher', {}))
    for key, name in [('boxart', 'boxart.png'), ('artwork_notice', 'NOTICE.md')]:
        asset = Path('assets/launcher') / name
        if key not in config and (Path(source).parent / asset).is_file():
            config[key] = str(asset)
    if config.get('ui_revision') != native_launcher_ui.REVISION:
        raise ValueError('Declare the reviewed launcher UI revision')
    for key in ('launcher_ui', *(['sdl2_dir'] if os.name == 'nt' or 'sdl2_dir' in paths else [])):
        if key not in paths or not paths[key].is_dir():
            raise ValueError('Missing private launcher dependency: ' + key)
    git = 'C:/Program Files/Git/cmd/git.exe' if os.name == 'nt' else 'git'
    prepared = Path(build) / 'launcher-ui'
    native_launcher_ui.prepare(paths['launcher_ui'], prepared, git)
    directory = Path(build) / 'launcher'
    command = ['-DXLLE_UI_SOURCE=' + str(prepared),
               '-DPython3_EXECUTABLE=' + sys.executable,
               '-DXLLE_LAUNCHER_BOXART=', '-DXLLE_LAUNCHER_ARTWORK_NOTICE=']
    if 'sdl2_dir' in paths:
        command.append('-DSDL2_DIR=' + str(paths['sdl2_dir']))
    if generator.startswith('Visual Studio'):
        command += ['-A', 'x64']
    else:
        command.append('-DCMAKE_BUILD_TYPE=Release')
    profile = data.get('_engine_build_profile', 'QUICK')
    command += profile_options(generator, profile)
    for key, option in [('boxart', 'XLLE_LAUNCHER_BOXART'), ('artwork_notice', 'XLLE_LAUNCHER_ARTWORK_NOTICE')]:
        if key in config:
            command.append('-D' + option + '=' + str((Path(source).parent / config[key]).resolve()))
    subprocess.run(recomp_build.configure_command(cmake, ROOT / 'pilots/native-launcher', directory,
                                                  command, generator=generator), check=True)
    subprocess.run(recomp_build.build_command(cmake, directory, 'xlle_launcher',
                                              config='Release', jobs=jobs), check=True)
    build_boot(build, cmake, generator, jobs, profile)
    return binary(build)


def select(source, data, paths, build, run, *, force=False, automated=False):
    if not binary(build).is_file():
        raise ValueError('Build the native launcher before requesting it')
    root = Path(source).parent
    from native_session_mods import manifests as session_manifests
    catalog = Catalog([*manifests(source, data), *session_manifests(data)], paths.get('mod_selection', root / 'local/mod-selection.json'),
                      visibility=[ROOT / 'mods/ui-visibility.json', root / 'mods/ui-visibility.json'],
                      frame_modes=data.get('launcher', {}).get('frame_modes', []),
                      content=data.get('content', {}),
                      defaults=data.get('launcher', {}).get('defaults', {}))
    selected_image = paths.get('original_image', paths['xbe'])
    result, image = 0, str(selected_image)
    if force or not catalog.skip_launcher:
        result, image = catalog.run(binary(build), run, title=data['title']['name'],
                                    region=data['title'].get('region', ''), sha=data['title']['xbe_sha256'], image=selected_image,
                                    game_id=data['title'].get('game_id'),
                                    env=dict(os.environ, SDL_AUDIODRIVER='dummy', RECOMP_VOLUME='0') if automated else None)
    if result != 0:
        return None
    player = catalog.player
    environment = dict(RECOMP_VOLUME=str(catalog.volume))
    from native_session_mods import enabled as session_enabled
    if session_enabled(catalog):
        environment['XLLE_PILOT_DIAGNOSTIC_RECORD'] = str(Path(run) / 'inputs.bin')
    from native_input_mods import environment as input_mod_environment
    environment.update(input_mod_environment(catalog))
    from native_mod_launcher import audio_environment
    environment.update(audio_environment(catalog))
    from native_title_switches import environment as title_mod_environment
    environment.update(title_mod_environment(catalog, data))
    from native_package_mods import resolve as resolve_packages
    environment['XLLE_PILOT_PACKAGE_PLAN'] = str(resolve_packages(catalog, data, Path(run) / 'packages.plan'))
    if player['source'] in ('none', 'keyboard'):
        environment['XLLE_PILOT_INPUT'] = player['source']
    elif player['source'] == 'gamepad':
        environment.update(XLLE_PILOT_INPUT='sdl', XLLE_PILOT_INPUT_GUID=player['guid'])
    return dict(image=Path(image), environment=environment, options=catalog_options(catalog, data))
