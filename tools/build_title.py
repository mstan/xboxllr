#!/usr/bin/env python3
"""Build a native title from its original image and pinned public sources.

The same cache serves every title. Only original game content is private;
prepared libraries, symbols and generated code have tracked production steps.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import native_title

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'external/shared-cores/recomp-platform-core'))
from recomp_build import build_command, configure_command, job_count
from recomp_toolchain import cmake_compiler_args, executable, prepend_path

SOURCES = json.loads((ROOT / 'tools/native_sources.json').read_text(encoding='utf-8'))


def run(argv, **kwargs):
    print(' '.join(map(str, argv)), flush=True)
    subprocess.run(list(map(str, argv)), check=True, **kwargs)


def git(*args):
    executable = 'C:/Program Files/Git/cmd/git.exe' if os.name == 'nt' else 'git'
    return subprocess.check_output([executable, *map(str, args)], text=True).strip()


def source(name, cache):
    spec = SOURCES[name]
    target = cache / 'sources' / (name + '-' + spec['revision'][:12])
    if not (target / '.git').is_dir():
        target.parent.mkdir(parents=True, exist_ok=True)
        git('clone', '--filter=blob:none', '--no-checkout', spec['repository'], target)
        git('-C', target, 'checkout', '--detach', spec['revision'])
    if git('-C', target, 'rev-parse', 'HEAD') != spec['revision']:
        raise ValueError('Dependency source has a different revision: ' + str(target))
    if git('-C', target, 'status', '--porcelain', '--untracked-files=no'):
        raise ValueError('Dependency source is modified: ' + str(target))
    return target


def load_definition(path, adapter):
    path = path.resolve()
    if not adapter:
        return native_title.definition(path)
    filename, function = adapter.rsplit(':', 1)
    entry = (path.parent / filename).resolve()
    if not entry.is_relative_to(path.parent) or not entry.is_file():
        raise ValueError('Definition adapter must be tracked title source')
    spec = importlib.util.spec_from_file_location('_xbox_title_definition', entry)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    data = getattr(module, function)()
    data['_definition_adapter'] = {'path': str(entry), 'sha256': native_title.digest(entry)}
    return path, data


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')


def generation_python(cache):
    """Keep pinned generation packages out of the developer's Python install."""
    import venv
    environment = cache / 'python-env'
    python = environment / ('Scripts/python.exe' if os.name == 'nt' else 'bin/python')
    if not python.is_file():
        venv.EnvBuilder(with_pip=True).create(environment)
    installed = subprocess.run([str(python), '-c',
        'import importlib.metadata; assert importlib.metadata.version("capstone") == "5.0.9"'],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0
    if not installed:
        run([python, '-m', 'pip', 'install', '--disable-pip-version-check',
             '-r', ROOT / 'tools/native_requirements.txt'])
    return python


def storage_runtime(directory, compiler):
    """Make the developer-side image reader loadable outside the compiler PATH."""
    from native_storage import library_path
    library=library_path(directory)
    if os.name=='nt':
        from windows_dependencies import inventory
        closure=inventory([library],[Path(compiler).parent,Path(directory)])
        if not closure['complete']:raise ValueError('Missing storage reader dependencies: '+str(closure['missing']))
        for entry in closure['files']:
            source=Path(entry['source']).resolve();target=Path(directory)/entry['name']
            if source!=target.resolve():shutil.copy2(source,target)
    return library


def dependencies(cache, args, data=None):
    from native_phobos_d3d import prepare as renderer
    from native_adpcm_donor import prepare as adpcm
    from native_dsp_donor import prepare as dsp
    from native_dsp_donor import preparation_identity as dsp_recipe
    cpu = source('cpu', cache)
    graphics = source('renderer', cache)
    vsh = source('vsh', cache)
    prepared = cache / 'build/prepared'
    renderer(graphics, prepared / 'd3d', vsh)
    adpcm(graphics, prepared / 'adpcm')
    dsp_source = prepared / 'dsp'
    dsp_receipt = dsp_source / 'donor.json'
    if not dsp_receipt.exists() or json.loads(dsp_receipt.read_text())['preparation'] != dsp_recipe():
        dsp(source('dsp', cache), dsp_source, Path(args.cargo))
    target = 'x86_64-pc-windows-gnu' if os.name == 'nt' else 'x86_64-unknown-linux-gnu'
    rustc = os.environ.get('RUSTC', 'rustc')
    sysroot = Path(subprocess.check_output([rustc, '--print', 'sysroot'], text=True).strip())
    encoded = os.environ.get('CARGO_ENCODED_RUSTFLAGS')
    rustflags = encoded.split('\x1f') if encoded is not None else os.environ.get('RUSTFLAGS', '').split()
    for path, label in [(Path.home(), '/host-user'), (sysroot, '/rust'),
                        (args.work_root.resolve(), '/work'), (ROOT, '/xboxllr'),
                        (cache, '/dependencies'), (cache / 'cargo-home', '/cargo'),
                        (cache / 'build/dsp-target', '/cargo-target')]:
        # rustc remapping is textual; Windows source records use both separators.
        for prefix in sorted({str(path), path.as_posix(), str(path).replace('/', '\\')}):
            rustflags.append('--remap-path-prefix=' + prefix + '=' + label)
    os.environ['CARGO_ENCODED_RUSTFLAGS'] = '\x1f'.join(rustflags)
    optimized = args.profile == 'OPTIMIZED'
    os.environ.update(CARGO_TARGET_DIR=str(cache / 'build/dsp-target'))
    if optimized:
        os.environ.update(CARGO_PROFILE_RELEASE_OPT_LEVEL='3', CARGO_PROFILE_RELEASE_LTO='false')
    else:
        os.environ.update(CARGO_PROFILE_DEV_OPT_LEVEL='0', CARGO_PROFILE_DEV_LTO='false')
    run([args.cargo, 'build', *(['--release'] if optimized else []), '--locked', '--jobs', args.jobs, '--target', target, '-p', 'dsp56300-emu-ffi',
         '--manifest-path', dsp_source / 'Cargo.toml'])
    library = cache / 'build/dsp-target' / target / ('release' if optimized else 'debug') / 'libdsp56300_emu_ffi.a'
    if not library.is_file():
        raise ValueError('DSP source build did not produce ' + str(library))
    symbols = cache / 'build/symbols'
    run(configure_command(args.cmake, source('symbols', cache), symbols, [
         '-DCMAKE_BUILD_TYPE=Debug', '-DXBSDB_BUILD_UNITTEST=OFF',
         *cmake_compiler_args(cc=args.cc, cxx=args.cxx)]))
    run(build_command(args.cmake, symbols, 'XbSymbolDatabaseCLI', jobs=args.jobs))
    suffix = '.exe' if os.name == 'nt' else ''
    cli = next(iter(symbols.rglob('XbSymbolDatabaseCLI' + suffix)), None)
    if cli is None:
        raise ValueError('Symbol database source build produced no CLI')
    result = dict(cpu_donor=cpu, d3d_source=prepared / 'd3d', dsp_source=dsp_source,
                  dsp_library=library, adpcm_source=prepared / 'adpcm', xdk_symbols_cli=cli,
                  launcher_ui=source('launcher', cache))
    from native_hdd import policy
    if data is not None and policy(data) is not None:
        storage_build=cache/'build/storage'
        run(configure_command(args.cmake, ROOT/'src/storage', storage_build, [
             '-DCMAKE_BUILD_TYPE=Release',
             *cmake_compiler_args(cc=args.cc, cxx=args.cxx, launcher=args.ccache),
             '-DCMAKE_PROJECT_INCLUDE='+str(ROOT/'cmake/NativePathRemap.cmake')]))
        run(build_command(args.cmake, storage_build, 'xboxllr_storage', jobs=args.jobs))
        result['storage_library']=storage_runtime(storage_build,args.cc)
    if args.sdl2_dir:
        result['sdl2_dir'] = Path(args.sdl2_dir)
    else:
        sdl_source = source('sdl2', cache)
        sdl_build = cache / 'build/sdl2'
        sdl_install = cache / 'build/sdl2-install'
        flags = ('/O2 /DNDEBUG' if optimized else '/Od /DNDEBUG') if Path(args.cc).stem.lower() == 'cl' else ('-O2 -DNDEBUG' if optimized else '-O0 -DNDEBUG')
        run(configure_command(args.cmake, sdl_source, sdl_build, [
             '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_INSTALL_PREFIX=' + str(sdl_install),
             *cmake_compiler_args(cc=args.cc, cxx=args.cxx, launcher=args.ccache),
             '-DCMAKE_C_FLAGS_RELEASE=' + flags, '-DCMAKE_CXX_FLAGS_RELEASE=' + flags,
             '-DCMAKE_PROJECT_INCLUDE=' + str(ROOT / 'cmake/NativePathRemap.cmake'),
             '-DSDL_SHARED=ON', '-DSDL_STATIC=OFF', '-DSDL_TEST=OFF', '-DSDL_TESTS=OFF']))
        run(build_command(args.cmake, sdl_build, jobs=args.jobs))
        run([args.cmake, '--install', sdl_build])
        result['sdl2_dir'] = sdl_install / 'lib/cmake/SDL2'
        # Retain the notice at the location shared native stagers already use.
        shutil.copyfile(sdl_source / 'LICENSE.txt', result['sdl2_dir'].parent / 'LICENSE.txt')
    if os.name != 'nt':
        from native_phobos_linux import prepare as linux_renderer
        linux_renderer(prepared / 'd3d', prepared / 'd3d-linux')
        result['d3d_source'] = prepared / 'd3d-linux'
    return result


def title_compilers(cc, cxx, *, prefer_native_tls):
    """Use Windows native thread storage for generated registers when available."""
    if prefer_native_tls:
        driver = shutil.which('clang.exe')
        if driver:
            cpp = Path(driver).with_name('clang++.exe')
            if cpp.is_file():
                # An MSVC-target Clang on PATH cannot consume the MinGW SDK
                # and the Windows GNU Rust libraries used by this pipeline.
                target = subprocess.run([driver, '-dumpmachine'], capture_output=True, text=True)
                if target.returncode == 0 and target.stdout.strip() in (
                        'x86_64-w64-windows-gnu', 'x86_64-w64-mingw32'):
                    return driver, str(cpp)
    return cc, cxx


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--title', type=Path, required=True)
    parser.add_argument('--definition-adapter', help='Existing title data function: relative file.py:function')
    parser.add_argument('--function-extents', type=Path, help='Tracked title recovery data, relative to its definition')
    parser.add_argument('--image', type=Path, required=True)
    parser.add_argument('--paths', type=Path, help='Additional declared original inputs and Linux SDK paths')
    parser.add_argument('--work-root', type=Path, required=True)
    parser.add_argument('--cache', type=Path, help='One shared source, Cargo and compiler cache for every title')
    parser.add_argument('--temp-dir', type=Path, help='Disposable per-job compiler/linker temporary directory')
    parser.add_argument('--generated', type=Path, help='Reuse a retained original-image-derived preparation')
    parser.add_argument('--kind', choices=['PLAYER', 'DEVELOPMENT', 'QA_STOP_ON_MISS'], default='PLAYER')
    parser.add_argument('--profile', choices=['QUICK', 'OPTIMIZED'], default='QUICK',
                        help='Shared engine and DSP compiler profile (default: QUICK)')
    parser.add_argument('--jobs', type=int)
    parser.add_argument('--play', action='store_true', help='Open the built title through the shared launcher')
    parser.add_argument('--automated', action='store_true', help='Hidden, muted Play using the existing LNG_SCRIPT launcher interface')
    parser.add_argument('--debug-port', type=int, help='Existing native loopback input/screenshot interface for this run')
    parser.add_argument('--cmake', default='C:/Program Files/CMake/bin/cmake.exe' if os.name == 'nt' else 'cmake')
    parser.add_argument('--cc', default=None if os.name == 'nt' else 'gcc')
    parser.add_argument('--cxx', default=None if os.name == 'nt' else 'g++')
    parser.add_argument('--cargo', default=str(Path.home() / '.cargo/bin/cargo.exe') if os.name == 'nt' else 'cargo')
    parser.add_argument('--ccache', default='C:/msys64/mingw64/bin/ccache.exe' if os.name == 'nt' else 'ccache')
    parser.add_argument('--sdl2-dir', default='', help='Optional external SDL2 SDK; default builds pinned public source')
    args = parser.parse_args()
    args.jobs = job_count(args.jobs, default=2)
    if not 1 <= args.jobs <= 32:
        parser.error('--jobs must be in 1..32')
    if (args.automated or args.debug_port is not None) and not args.play:
        parser.error('--automated and --debug-port require --play')
    work = args.work_root.resolve()
    cache = args.cache.resolve() if args.cache else work / 'cache'
    for name in ['temp', 'cargo-home', 'ccache', 'appdata', 'local', 'python-cache', 'pip-cache']:
        (cache / name).mkdir(parents=True, exist_ok=True)
    temporary=args.temp_dir.resolve() if args.temp_dir else cache/'temp'
    temporary.mkdir(parents=True,exist_ok=True)
    os.environ.update(TEMP=str(temporary), TMP=str(temporary), TMPDIR=str(temporary),
                      APPDATA=str(cache / 'appdata'), LOCALAPPDATA=str(cache / 'local'),
                      CARGO_HOME=str(cache / 'cargo-home'), CCACHE_DIR=str(cache / 'ccache'),
                      XDG_CACHE_HOME=str(cache / 'python-cache'), PIP_CACHE_DIR=str(cache / 'pip-cache'),
                      PYTHONDONTWRITEBYTECODE='1')
    os.environ.update(CMAKE_C_COMPILER_LAUNCHER=args.ccache,
                      CMAKE_CXX_COMPILER_LAUNCHER=args.ccache)
    python = generation_python(cache)
    if Path(sys.prefix).resolve() != python.parent.parent.resolve():
        run([python, Path(__file__).resolve(), *sys.argv[1:]])
        return
    prefer_native_tls = (os.name == 'nt' and args.profile == 'OPTIMIZED'
                         and not args.cc and not args.cxx)
    if os.name == 'nt':
        # Cargo and the CMake subprocesses must see the same native tools.
        args.cc = str(executable(args.cc or 'C:/msys64/mingw64/bin/gcc.exe').absolute())
        os.environ['PATH'] = prepend_path(os.environ, Path(args.cc).parent)['PATH']
        if args.cxx:
            args.cxx = str(executable(args.cxx).absolute())
        else:
            cc = Path(args.cc)
            companion = {'cl': cc.name, 'clang-cl': cc.name, 'clang': 'clang++.exe'}.get(cc.stem.lower(), 'g++.exe')
            args.cxx = str(executable(companion, cc.parent))
        args.ccache = str(executable(args.ccache).absolute())
        os.environ['CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER'] = args.cc
    definition, data = load_definition(args.title, args.definition_adapter)
    data['_engine_build_kind'] = args.kind
    data['_engine_build_profile'] = args.profile
    root = work / 'build' / data['title']['id']
    root.mkdir(parents=True, exist_ok=True)
    paths = native_title.private_paths(args.paths) if args.paths else {}
    paths.update(dependencies(cache, args, data))
    original = args.image.resolve(strict=True)
    from native_disc import is_disc, prepare_game
    from native_disc_progress import Progress
    paths['original_image'] = original
    paths['xbe'] = prepare_game(root,data,original,progress=Progress(data['title']['name'],visible=False),
                                storage_library=paths.get('storage_library'))
    from native_hdd import is_hdd
    if is_disc(original) or is_hdd(data,original):paths['media_root']=paths['xbe'].parent
    paths.setdefault('media_root', paths['xbe'].parent)
    paths['state_dir'] = root / 'state'
    paths['state_dir'].mkdir(parents=True, exist_ok=True)
    # Console/settings inputs remain originals. Only these working copies may
    # be changed by a game or the launcher, and subsequent builds retain them.
    for key, filename in [('eeprom', 'eeprom.bin'), ('mod_selection', 'mod-selection.json')]:
        working = paths['state_dir'] / filename
        if key in paths and paths[key].is_file() and not working.exists():
            shutil.copyfile(paths[key], working)
        if key in paths or key == 'mod_selection':
            paths[key] = working
    if 'eeprom' in paths:
        settings = paths['state_dir'] / 'console-settings.bin'
        if not settings.exists():
            from native_console_settings import prepare as console_settings
            console_settings(paths['eeprom'].read_bytes(), settings)
        paths['console_settings'] = settings
        kernel = paths.get('signing_kernel') or paths.get('calendar_kernel')
        if kernel:
            keys = paths['state_dir'] / 'save-keys.bin'
            if not keys.exists():
                from native_save_keys import prepare as save_keys
                save_keys(paths['xbe'].read_bytes(), kernel.read_bytes(), paths['eeprom'].read_bytes(), keys)
            paths['save_keys'] = keys
    paths['xdk_symbols'] = root / 'build/xdk-symbols.json'
    paths['xdk_symbols'].parent.mkdir(parents=True, exist_ok=True)
    native_title.check_image(data['title'], paths)
    run([sys.executable, ROOT / 'tools/xdk_symbols/__main__.py', paths['xbe'],
         '--cli', paths['xdk_symbols_cli'], '--out', paths['xdk_symbols']])
    generated = args.generated.resolve() if args.generated else root / 'build/generated'
    build = root / ('host-' + args.kind.lower())
    preparation = generated / 'native-title-preparation.json'
    if args.function_extents:
        data.setdefault('generation', {})['function_extents'] = str(args.function_extents)
    changed = native_title.stage_recovery(definition, data, generated)
    refresh_helpers = False
    if not changed and preparation.exists():
        from native_cpu_helpers import HELPER_VERSION
        previous = json.loads((generated / 'generation.aot-private.json').read_text())
        refresh_helpers = previous.get('runtime_helpers', {}).get('version') != HELPER_VERSION
        prior=json.loads(preparation.read_text(encoding='utf-8'))
        if (not (generated/'gen/pilot_native_paths.h').exists() or
            prior.get('bindings')!=sorted(native_title.selected_bindings(data)) or
            prior.get('profile_sha256')!=native_title.profile_identity(definition,data.get('generation',{}).get('profile'))):
            native_title.bind_prepared(definition,data,paths,generated)
    needs_prepare = changed or not preparation.exists() or (
        json.loads(preparation.read_text(encoding='utf-8')) !=
        native_title.preparation_identity(definition, data, generated))
    if needs_prepare or refresh_helpers:
        command = native_title.prepare_command(definition, data, paths, generated)
        if refresh_helpers and not needs_prepare:
            command.append('--reuse-discovery')
        run(command)
        native_title.write_runtime_profile(generated, data)
        write_json(preparation, native_title._preparation_identity(
            definition, data, generated, completing_bind=True, completing_recovery=True))
    native_title.write_runtime_profile(generated, data)
    host_cc, host_cxx = title_compilers(args.cc, args.cxx, prefer_native_tls=prefer_native_tls)
    # CMake binds a build tree to its compiler. Keep QUICK/GCC artifacts
    # reusable when the optimized title selects LLVM-MinGW.
    if host_cc != args.cc:
        build = build.with_name(build.name + '-clang')
        os.environ['PATH'] = prepend_path(os.environ, Path(host_cc).parent)['PATH']
    command = native_title.configure_command(
        data, paths, generated, build, args.cmake, 'Ninja', args.jobs, definition,
        tool_args=cmake_compiler_args(cc=host_cc, cxx=host_cxx, launcher=args.ccache))
    run(command)
    identity = native_title.identity(definition, data, generated, paths)
    write_json(build / 'native-title-configure.json', identity)
    run(build_command(args.cmake, build, 'xlle_native_title', config='Release', jobs=args.jobs))
    binary = native_title.executable(build, data['title']['executable'])
    identity['executable_sha256'] = native_title.digest(binary)
    write_json(build / 'native-title-build.json', identity)
    from native_title_launcher import build_launcher
    launcher = build_launcher(definition, data, paths, build, args.cmake, 'Ninja', args.jobs)
    write_json(root / 'paths.json', {key: str(value) for key, value in paths.items()})
    print('Built ' + data['title']['name'] + ': ' + str(binary), flush=True)
    print('Launcher: ' + str(launcher), flush=True)
    if args.play:
        result = native_title.launch(data, paths, generated, build, automated=args.automated,
                                     source=definition, launcher=True, debug_port=args.debug_port)
        return (1 if args.automated else 0) if result is None else result['exit_code']


if __name__ == '__main__':
    sys.exit(main())
