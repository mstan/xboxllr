"""Bind a declared Sofdec picture job by its complete original code bodies.

The profile supplies code extents, not a title-name or whole-image HLE selector.
Shared runtime code owns the service; generated wrappers contain addresses only.
"""
import hashlib
import json
from pathlib import Path
from native_binding import Binding

ROLES = ('header', 'picture', 'start', 'stop', 'get_frame', 'release_frame', 'decode_picture')
STREAMS = ('get', 'unget', 'put')


def render(calls, streams=None, regions=None):
    header = '#pragma once\n#include <stdint.h>\nenum PilotMovieRole {\n'
    header += ''.join('    PILOT_MOVIE_' + c['role'].upper() + ',\n' for c in calls)
    header += '    PILOT_MOVIE_COUNT\n};\n'
    header += 'static const uint32_t pilot_movie_entries[] = {'
    header += ','.join(f'0x{c["address"]:08x}u' for c in calls) + '};\n'
    if streams is not None:
        header += 'enum PilotMovieStreamRole { PILOT_MOVIE_STREAM_GET, PILOT_MOVIE_STREAM_UNGET, PILOT_MOVIE_STREAM_PUT, PILOT_MOVIE_STREAM_COUNT };\n'
        header += 'static const uint32_t pilot_movie_stream_entries[] = {'
        header += ','.join(f'0x{c["address"]:08x}u' for c in streams) + '};\n'
        header += 'static const uint32_t pilot_movie_program_regions[][2] = {'
        header += ','.join(f'{{0x{a:08x}u,0x{b:08x}u}}' for a, b in regions) + '};\n'
    wrapper = '#include "pilot_movie_bindings.h"\n#include "movie_service.h"\n'
    wrapper += '#include "pilot_mod_entry.h"\n'
    for c in calls:
        role, address = c['role'], c['address']
        wrapper += f'extern void original_movie_{role}(void);\n'
        wrapper += (f'void sub_{address:08X}(void) {{\n'
                    f'    PILOT_MOD_BOUND_ENTRY(0x{address:08x}u);\n'
                    f'    pilot_movie_call(PILOT_MOVIE_{role.upper()}, original_movie_{role});\n}}\n')
    return {'pilot_movie_bindings.h': header, 'pilot_movie_binding.c': wrapper}


def bind(xbe, output, symbols, profile=None):
    context = Binding(xbe, output, symbols)
    proof = context.require_profile('movie', profile, adapter='cri-mpeg1-picture-v1')
    if set(proof) != {'adapter', 'calls', 'stream_calls'} or set(proof['calls']) != set(ROLES) or set(proof['stream_calls']) != set(STREAMS):
        raise ValueError('incomplete original movie job family')
    functions = {int(f['start'], 16): f for f in context.functions}
    calls, streams = [], []
    for family, roles, result in [('calls', ROLES, calls), ('stream_calls', STREAMS, streams)]:
        for role in roles:
            item = proof[family][role]
            if set(item) != {'address', 'bytes', 'sha256'} or type(item['address']) is not int:
                raise ValueError('invalid original movie body proof')
            function = functions.get(item['address'])
            if not function or not context.matches_body(function, item):
                raise ValueError('original movie code differs: ' + role)
            result.append(dict(role=role, **item))
    if len({c['address'] for c in calls}) != len(calls):
        raise ValueError('overlapping original movie entries')
    names={'PSGSFD00','PSGSFD_I','PSGSFD_B','PSGSFD_P'}
    regions=[[s['address'],s['address']+s['size']] for s in context.image['sections'] if s['name'] in names]
    if len(regions)!=4:raise ValueError('missing original MPEG program sections')
    generated = context.generated
    binding = dict(adapter=proof['adapter'], calls=calls, stream_calls=streams, program_regions=regions)
    prior = context.manifest.get('movie_binding')
    artifacts = render(calls,streams,regions)
    pending = calls
    if prior:
        if prior == binding:
            if any((generated/name).read_text() != text for name, text in artifacts.items()):
                raise ValueError('existing original movie binding differs')
            return binding
        # Upgrade only the exact, receipt-checked original observer family.
        # New semantic/queue entries still need their complete input proofs.
        if prior != dict(adapter=proof['adapter'],calls=calls[:6]) or any(
                (generated/name).read_text()!=text for name,text in render(calls[:6]).items()):
            raise ValueError('unrecognized original movie binding upgrade')
        pending = calls[6:]
    # Validate every original declaration before the first mutation.
    changes, owners = {}, {c['role']: 0 for c in pending}
    needles = [(c['role'], f'void sub_{c["address"]:08X}(void)\n{{') for c in pending]
    for path in sorted(generated.glob('recomp_*.c')):
        text = path.read_text()
        changed = False
        for role, needle in needles:
            count = text.count(needle)
            owners[role] += count
            if count:
                text = text.replace(needle, f'void original_movie_{role}(void)\n{{', 1)
                changed = True
        if changed:
            changes[path] = text
    if any(count != 1 for count in owners.values()):
        raise ValueError('ambiguous original movie generated body')
    for path, text in changes.items():
        path.write_text(text, encoding='utf-8', newline='\n')
    for name, text in artifacts.items():
        (generated/name).write_text(text, encoding='utf-8', newline='\n')
    context.manifest['movie_binding'] = binding
    context.manifest['files'] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                               for p in sorted(generated.iterdir()) if p.is_file()}
    context.manifest_path.write_text(json.dumps(context.manifest, indent=2)+'\n')
    return binding
