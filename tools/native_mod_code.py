"""Emit patched-function dispatch metadata from admitted original code extents.

Every ordinary translated entry already traces. Bound native wrappers need a
cheap entry check too because direct C calls can bypass the lookup table.
"""
import hashlib
import json
from pathlib import Path
import re

from native_forced_interpretation import _body_end

ENTRY_HEADER = '''/* Patched-code entry contract; no original guest bytes. */
#pragma once
#include <stdint.h>
extern volatile uint32_t g_pilot_mod_code_active;
int pilot_mod_function_entry(uint32_t address);
#define PILOT_MOD_BOUND_ENTRY(address) do { \\
    if (g_pilot_mod_code_active && pilot_mod_function_entry(address)) return; \\
} while (0)
'''


def guard_bound_entries(text):
    """Derive the exact guarded native-wrapper text, including on rebind."""
    insertions=[];bound=0
    pattern=re.compile(r'^void sub_([0-9A-Fa-f]{8})\(void\)\s*\{',re.M)
    for match in pattern.finditer(text):
        end=_body_end(text,match.end()-1)
        body=text[match.end():end]
        if 'RECOMP_TRACE_ENTER(' in body or 'RECOMP_UNIMPL_FUNCTION(' in body:continue
        bound+=1
        if 'PILOT_MOD_BOUND_ENTRY(' not in body:
            insertions.append((match.end(),f'\n    PILOT_MOD_BOUND_ENTRY(0x{int(match[1],16):08x}u);'))
    if insertions:
        for offset,code in reversed(insertions):text=text[:offset]+code+text[offset:]
        include='#include "pilot_mod_entry.h"\n'
        if not text.startswith(include):text=include+text
    return text,bound


def emit(directory, functions):
    directory = Path(directory)
    ranges = sorted({(int(f['start'], 16), int(f['end'], 16)) for f in functions
                     if int(f['end'], 16) > int(f['start'], 16)})
    if not ranges or any(not 0 <= start < end <= 0xffffffff for start, end in ranges):
        raise ValueError('Missing or invalid original function extents for mod dispatch')
    if len({start for start, end in ranges}) != len(ranges):
        raise ValueError('Ambiguous original function entry extent')
    lines = ['/* Original compiled function ranges; addresses only. */',
             f'#define PILOT_MOD_FUNCTION_COUNT {len(ranges)}u',
             'static const struct {uint32_t start,end;} pilot_mod_functions[] = {']
    lines += [f'    {{0x{start:08x}u,0x{end:08x}u}},' for start, end in ranges]
    lines += ['};']
    (directory / 'pilot_mod_code.h').write_text('\n'.join(lines)+'\n', encoding='ascii', newline='\n')
    (directory / 'pilot_mod_entry.h').write_text(ENTRY_HEADER, encoding='ascii', newline='\n')
    types = directory / 'recomp_types.h'
    header = types.read_text(encoding='utf-8')
    old = 'void recomp_trace_enter(const char *name, uint32_t va);\n#define RECOMP_TRACE_ENTER(name, va) recomp_trace_enter((name), (va))'
    new = 'int recomp_trace_enter(const char *name, uint32_t va);\n#define RECOMP_TRACE_ENTER(name, va) do { if (recomp_trace_enter((name), (va))) return; } while (0)'
    if old in header:
        header = header.replace(old, new)
    elif new not in header:
        raise ValueError('Unknown generated trace-entry contract')
    types.write_text(header, encoding='utf-8', newline='\n')
    bound = 0
    for path in sorted(directory.glob('*.c')):
        text = path.read_text(encoding='utf-8')
        guarded,count=guard_bound_entries(text);bound+=count
        if guarded!=text:path.write_text(guarded,encoding='utf-8',newline='\n')
    return dict(version=1, functions=len(ranges), bound_entries=bound,
                range_sha256=hashlib.sha256((directory/'pilot_mod_code.h').read_bytes()).hexdigest())


def refresh(output):
    """Keep patched-code extents accurate after the supported rebind pipeline."""
    output=Path(output);manifest_path=output/'generation.aot-private.json'
    manifest=json.loads(manifest_path.read_text())
    if not manifest.get('mod_code'):return
    manifest['mod_code']=emit(output/'gen',json.loads((output/'disasm/functions.json').read_text()))
    manifest['files']={p.name:hashlib.sha256(p.read_bytes()).hexdigest()
                       for p in sorted((output/'gen').iterdir()) if p.is_file()}
    manifest_path.write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8',newline='\n')


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--generated', type=Path, required=True)
    parser.add_argument('--functions', type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(emit(args.generated, json.loads(args.functions.read_text(encoding='utf-8')))))
