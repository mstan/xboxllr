#!/usr/bin/env python3
"""Prepare the pinned MIT DSP core with fail-closed unsupported-feature guards.

The donor and Cargo outputs stay private. No title assets or GPL emulator code
are inputs. Cargo's locked dependency metadata accompanies the source hashes.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
from native_dsp_sen import FILES as SEN_FILES, patch as resident_sen_patch

PIN = 'c60aeedb6a6014850204c71e53bc0cf5b3104222'
GIT = 'C:/Program Files/Git/cmd/git.exe' if os.name == 'nt' else 'git'
GRAPH_FILES = frozenset({'crates/emu-ffi/src/lib.rs',
    'crates/emu-ffi/include/dsp56300.h', 'crates/emu/src/jit.rs'})


def graph_cache_patch(name, text):
    """Bound host per-PC metadata independently of guarded memory-map extent."""
    if name == 'crates/emu-ffi/src/lib.rs':
        anchor = '/// Destroy a DSP JIT instance.'
        addition = '''/// Create with a bounded host block-cache domain. Memory maps and
/// instruction semantics are unchanged; PCs outside this cache use the
/// existing native single-instruction path. Zero, over-24-bit and larger-than-
/// map cache extents return null. Buffer/callback lifetime rules match create.
///
/// # Safety
/// All buffer and callback pointers in info must be valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn dsp56300_create_cached(info: *const CCreateInfo, cache_words: u32) -> *mut DspJit {
    if cache_words == 0 || cache_words > 0x1000000 { return std::ptr::null_mut(); }
    let map = if info.is_null() { MemoryMap::default() }
        else { unsafe { convert_create_info(info) } };
    if cache_words > map.p_space_end() { return std::ptr::null_mut(); }
    let state = DspState::new(map);
    Box::into_raw(Box::new(DspJit { state, jit: JitEngine::new(cache_words as usize) }))
}

'''
    elif name == 'crates/emu-ffi/include/dsp56300.h':
        anchor = 'Dsp56300Jit *dsp56300_create(const Dsp56300CreateInfo *info);'
        addition = anchor + '''

/**
 * Create with a bounded host block-cache domain. Memory maps and
 * instruction semantics are unchanged; PCs outside this cache use the
 * existing native single-instruction path. Zero, over-24-bit and larger-than-
 * map cache extents return null. Buffer/callback lifetime rules match create.
 *
 * # Safety
 * All buffer and callback pointers in info must be valid.
 */
Dsp56300Jit *dsp56300_create_cached(const Dsp56300CreateInfo *info, uint32_t cache_words);'''
        if text.count(anchor) != 1:
            raise ValueError('DSP graph-cache header no longer matches')
        return text.replace(anchor, addition)
    elif name == 'crates/emu/src/jit.rs':
        anchor = '        let p_end = map.p_space_end();'
        addition = '        let p_end = map.p_space_end().min(self.pram_size as u32);'
        if text.count(anchor) != 1:
            raise ValueError('DSP graph-cache diagnostic extent no longer matches')
        return text.replace(anchor, addition)
    else:
        return text
    if text.count(anchor) != 1:
        raise ValueError('DSP graph-cache factory no longer matches')
    return text.replace(anchor, addition + anchor)


def preparation_identity():
    directory = Path(__file__).resolve().parent
    return dict(schema='xboxllr.dsp-prepared-source.v1', generators={
        name: hashlib.sha256((directory / name).read_bytes()).hexdigest()
        for name in ('native_dsp_donor.py', 'native_dsp_sen.py')})


def guarded(name, text):
    replacements = {
        'crates/emu/src/jit.rs': [(
            '            self.cycle_count += consumed as u32;',
            '            self.cycle_count = self.cycle_count.wrapping_add(consumed as u32);')],
        'crates/emu/src/core.rs': [(
            '        self.check_unimplemented_modes_slow();',
            '        panic!("Unqualified Xbox DSP mode: SR={:06x}, OMR={:06x}", sr, omr);')],
        'crates/emu/src/emit/mod.rs': [(
            'Instruction::Reset => self.emit_reset(),',
            'Instruction::Reset => panic!("Unqualified Xbox DSP RESET"),'), (
            'Instruction::Debug => self.emit_nop_like(1),',
            'Instruction::Debug => panic!("Unqualified Xbox DSP DEBUG"),'), (
            'Instruction::Debugcc { .. } => {\n                self.set_inst_len(1);\n                self.set_cycles(5);\n            }',
            'Instruction::Debugcc { .. } => panic!("Unqualified Xbox DSP DEBUGcc"),'), (
            'Instruction::Wait => self.emit_wait(),',
            'Instruction::Wait => panic!("Unqualified Xbox DSP WAIT/peripheral scheduling"),')],
    }
    for old, new in replacements.get(name, []):
        if text.count(old) != 1:
            raise ValueError('donor guard no longer matches: ' + name)
        text = text.replace(old, new)
    return graph_cache_patch(name, resident_sen_patch(name, text))


def prepare(donor, output, cargo):
    donor, output = donor.resolve(), output.resolve()
    if 'build' not in output.parts or donor == output or donor in output.parents:
        raise ValueError('prepared source must be a separate private build directory')
    def git(*args):
        return subprocess.check_output([GIT, '-C', str(donor), *args])
    if git('rev-parse', 'HEAD').decode().strip() != PIN:
        raise ValueError('unreviewed DSP revision')
    git('diff', '--exit-code', 'HEAD', '--')
    output.mkdir(parents=True, exist_ok=True)
    hashes, patched = {}, {}
    for name in git('ls-files', '-z').decode().split('\0'):
        if not name:
            continue
        # Copy tracked source only; .git and build products never cross over.
        blob = (donor / name).read_bytes()
        hashes[name] = hashlib.sha256(blob).hexdigest()
        if name in SEN_FILES | GRAPH_FILES:
            blob = guarded(name, blob.decode()).encode()
            patched[name] = hashlib.sha256(blob).hexdigest()
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists() or path.read_bytes() != blob:
            path.write_bytes(blob)
    metadata = json.loads(subprocess.check_output([
        str(cargo), 'metadata', '--locked', '--format-version', '1',
        '--manifest-path', str(output / 'Cargo.toml')], cwd=output))
    dependencies = [dict(name=p['name'], version=p['version'], license=p['license'],
                         license_file=p['license_file'], source=p['source'])
                    for p in metadata['packages']]
    record = dict(repository='https://github.com/mborgerson/dsp56300', revision=PIN,
                  license='MIT', sources=hashes, guarded=patched,
                  preparation=preparation_identity(),
                  dependencies=dependencies,
                  policy='Bounded hardware-resident SEN supports logical SP=SC depths0..14 without extension-memory access; spill/refill/underflow, direct task/configuration writes, explicit stack ports, early loop abort and interrupts stop. Other unsupported arithmetic/memory modes and RESET/DEBUG/WAIT stop; full stack extension and cache/bus timing remain unqualified.')
    (output / 'donor.json').write_text(json.dumps(record, indent=2)+'\n', newline='\n')
    from native_dsp_notices import prepare as prepare_notices
    prepare_notices(output, cargo)
    return dict(revision=PIN, copied=len(hashes), guarded=len(patched), dependencies=len(dependencies))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--donor', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cargo', type=Path, default=Path.home()/'.cargo/bin/cargo.exe')
    args = parser.parse_args()
    print(json.dumps(prepare(args.donor, args.output, args.cargo)))
