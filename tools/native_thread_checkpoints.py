#!/usr/bin/env python3
"""Insert host-lock-free suspension points into private generated guest loops.

Function entry is checked by recomp_trace_enter. Backward local branches need
their own points: a worker may otherwise spin indefinitely without a call.
No guest instruction, register, branch condition or title address is replaced.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re

BODY = re.compile(r'^void \w+\(void\)\n\{\n.*?^\}\n', re.M | re.S)
LABEL = re.compile(r'^(loc_[0-9A-Fa-f]+): ;$', re.M)
JUMP = re.compile(r'\bgoto (loc_[0-9A-Fa-f]+);')
CHECK = '    PILOT_THREAD_CHECKPOINT();\n'
HEADER = '''
/* Guest scheduler safe points: never suspend a host thread holding host locks. */
#ifndef PILOT_THREAD_CHECKPOINT
extern RECOMP_TLS volatile uint32_t *g_pilot_suspend_count;
void pilot_thread_checkpoint(void);
#ifdef PILOT_SESSION_RUNTIME
extern int g_pilot_session_enabled;
extern RECOMP_TLS uint64_t g_pilot_session_checkpoints,g_pilot_session_deadline;
#define PILOT_THREAD_CHECKPOINT() do { \\
    if (g_pilot_session_enabled) { \\
        ++g_pilot_session_checkpoints; \\
        if (g_pilot_session_checkpoints>=g_pilot_session_deadline || \\
            (g_pilot_suspend_count && *g_pilot_suspend_count)) pilot_thread_checkpoint(); \\
    } else if (g_pilot_suspend_count && *g_pilot_suspend_count) pilot_thread_checkpoint(); \\
} while (0)
#else
#define PILOT_THREAD_CHECKPOINT() do { \\
    if (g_pilot_suspend_count && *g_pilot_suspend_count) pilot_thread_checkpoint(); \\
} while (0)
#endif
#endif
'''

SECTION_NAMES = ('PSGSFD00', 'PSGSFD_I', 'PSGSFD_B', 'PSGSFD_P')
SECTION_SCOPE = '    PILOT_SECTION_COST_SCOPE();\n'
SECTION_RETURN = '{ PILOT_SECTION_COST_RETURN(); return; }'


def section_regions(image):
    """Declared program sections, not a whole-image runtime selector."""
    return [dict(name=s['name'], start=s['address'],
                 end=s['address'] + s['raw_size'])
            for s in image['sections'] if s['name'] in SECTION_NAMES and s['raw_size']]


def instrument_sections(code, regions):
    """Time original bodies, retaining cheap same-region nested calls."""
    functions = exits = 0

    def body(match):
        nonlocal functions, exits
        source = match.group()
        entry = re.search(r'RECOMP_TRACE_ENTER\("[^"\n]+", (0x[0-9A-Fa-f]+)\);\n', source)
        if not entry:
            return source
        address = int(entry[1], 16)
        selected = any(r['start'] <= address < r['end'] for r in regions)
        # A function crossing ownership would need block-level boundaries.
        # Refuse rather than silently charging its whole body to the entry.
        if any(any(r['start'] <= int(label[4:], 16) < r['end'] for r in regions) != selected
               for label in LABEL.findall(source)):
            raise ValueError('compiled function crosses section cost boundary: ' + entry[1])
        if not selected:
            return source
        functions += 1
        if SECTION_SCOPE in source:
            exits += source.count(SECTION_RETURN)
            return source
        # The entry's mod/checkpoint early-return precedes this scope. Every
        # original C return (including a conditional one) closes it. Braces
        # preserve the original conditional control flow.
        source = source[:entry.end()] + SECTION_SCOPE + source[entry.end():]
        source = re.sub(r'\b(sub_([0-9A-Fa-f]{8}))\(\);',
            lambda m: 'PILOT_SECTION_DIRECT_CALL(0x' + m[2] + 'u, ' + m[1] + ');', source)
        source = re.sub(r'\bRECOMP_(ABI_CALL(?:_POP)?|ICALL(?:_SAFE(?:_AT)?)?|ITAIL)\(',
                        r'PILOT_SECTION_\1(', source)
        source, count = re.subn(r'\breturn\s*;', SECTION_RETURN, source)
        exits += count
        source = source[:-2] + '    PILOT_SECTION_COST_RETURN();\n' + source[-2:]
        return source

    return BODY.sub(body, code), functions, exits


def instrument(code):
    """Return rewritten C and total loop targets, including existing points."""
    total = 0

    def body(match):
        nonlocal total
        source = match.group()
        labels = {m[1]: m for m in LABEL.finditer(source)}
        targets = set()
        for jump in JUMP.finditer(source):
            if jump[1] not in labels:
                raise ValueError('branch target missing within function: ' + jump[1])
            if labels[jump[1]].start() < jump.start():
                targets.add(jump[1])
        total += len(targets)
        for label in sorted((labels[t] for t in targets), key=lambda m: m.end(), reverse=True):
            after = label.end() + 1
            if not source[after:].startswith(CHECK):
                source = source[:after] + CHECK + source[after:]
        return source

    return BODY.sub(body, code), total


def apply(directory, regions=None):
    # Validate all functions before writing any artifacts.
    changes = []; total = 0; section_functions = section_exits = 0
    for path in sorted(directory.glob('recomp_*.c')):
        code, count = instrument(path.read_text(encoding='utf-8'))
        if regions is not None:
            code, functions, exits = instrument_sections(code, regions)
            section_functions += functions; section_exits += exits
        changes.append((path, code)); total += count
    header = directory / 'recomp_types.h'
    text = header.read_text(encoding='utf-8')
    if '#ifndef PILOT_THREAD_CHECKPOINT' in text:
        # The instrumentation footer is appended by this module. Upgrade its
        # entire versioned contract instead of retaining an older macro.
        start=text.index('/* Guest scheduler safe points:')
        directive=text.index('#ifndef PILOT_THREAD_CHECKPOINT',start)
        depth=0; end=None
        for match in re.finditer(r'^#(if(?:n?def)?|endif)\b[^\n]*\n?',text[directive:],re.M):
            depth += -1 if match[1]=='endif' else 1
            if depth==0:
                end=directive+match.end();break
        if end is None:raise ValueError('unterminated checkpoint header')
        text=text[:start].rstrip()+'\n'+HEADER+text[end:]
    else:
        text+=HEADER
    changes.append((header, text))
    if regions is not None:
        region_header = '/* Original program section data; generated privately. */\n'
        region_header += '#define PILOT_SECTION_COST_REGIONS ' + str(len(regions)) + 'u\n'
        region_header += 'static const uint32_t pilot_section_cost_ranges[][2] = {\n'
        region_header += ''.join('    {0x%08Xu,0x%08Xu},\n' % (r['start'], r['end']) for r in regions)
        region_header += ('};\n' if regions else '    {0u,0u}\n};\n')
        changes.append((directory / 'pilot_section_cost_regions.h', region_header))
    for path, code in changes:
        if not path.exists() or path.read_bytes()!=code.encode('utf-8'):
            path.write_text(code, encoding='utf-8', newline='\n')
    result = dict(version=2, loop_targets=total, function_entry='recomp_trace_enter', session_checkpoints=True)
    if regions is not None:
        result['section_costs'] = dict(version=1, regions=regions,
            functions=section_functions, returns=section_exits,
            clocks='region transitions and physical swaps; not every function/instruction')
    return result


def upgrade(output):
    output = output.resolve()
    if 'build' not in output.parts:
        raise ValueError('generated output must remain under private build/')
    path = output / 'generation.aot-private.json'
    manifest = json.loads(path.read_text())
    generated = output / 'gen'
    for name, digest in manifest['files'].items():
        if hashlib.sha256((generated / name).read_bytes()).hexdigest() != digest:
            raise ValueError('changed generated artifact: ' + name)
    manifest['thread_checkpoints'] = apply(generated)
    manifest['files'] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                         for p in sorted(generated.iterdir()) if p.is_file()}
    path.write_text(json.dumps(manifest, indent=2) + '\n', newline='\n')
    return manifest['thread_checkpoints']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    print(json.dumps(upgrade(parser.parse_args().output)))
