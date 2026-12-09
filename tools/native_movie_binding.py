"""Bind a declared Sofdec picture job by its complete original code bodies.

The profile supplies code extents, not a title-name or whole-image HLE selector.
Shared runtime code owns the service; generated wrappers contain addresses only.
"""
import hashlib
import json
from pathlib import Path
from native_binding import Binding

ROLES = ('header', 'picture', 'start', 'stop', 'get_frame', 'release_frame')


def bind(xbe, output, symbols, profile=None):
    context = Binding(xbe, output, symbols)
    proof = context.require_profile('movie', profile, adapter='cri-mpeg1-picture-v1')
    if set(proof) != {'adapter', 'calls'} or set(proof['calls']) != set(ROLES):
        raise ValueError('incomplete original movie job family')
    functions = {int(f['start'], 16): f for f in context.functions}
    calls = []
    for role in ROLES:
        item = proof['calls'][role]
        if set(item) != {'address', 'bytes', 'sha256'} or type(item['address']) is not int:
            raise ValueError('invalid original movie body proof')
        function = functions.get(item['address'])
        if not function or not context.matches_body(function, item):
            raise ValueError('original movie code differs: ' + role)
        calls.append(dict(role=role, **item))
    if len({c['address'] for c in calls}) != len(calls):
        raise ValueError('overlapping original movie entries')
    header = '#pragma once\n#include <stdint.h>\nenum PilotMovieRole {\n'
    header += ''.join('    PILOT_MOVIE_' + role.upper() + ',\n' for role in ROLES)
    header += '    PILOT_MOVIE_COUNT\n};\n'
    header += 'static const uint32_t pilot_movie_entries[] = {'
    header += ','.join(f'0x{c["address"]:08x}u' for c in calls) + '};\n'
    wrapper = '#include "pilot_movie_bindings.h"\n#include "movie_service.h"\n'
    wrapper += '#include "pilot_mod_entry.h"\n'
    for c in calls:
        role, address = c['role'], c['address']
        wrapper += f'extern void original_movie_{role}(void);\n'
        wrapper += (f'void sub_{address:08X}(void) {{\n'
                    f'    PILOT_MOD_BOUND_ENTRY(0x{address:08x}u);\n'
                    f'    pilot_movie_call(PILOT_MOVIE_{role.upper()}, original_movie_{role});\n}}\n')
    generated = context.generated
    binding = dict(adapter=proof['adapter'], calls=calls)
    prior = context.manifest.get('movie_binding')
    artifacts = {'pilot_movie_bindings.h': header, 'pilot_movie_binding.c': wrapper}
    if prior:
        if prior != binding or any((generated/name).read_text() != text for name, text in artifacts.items()):
            raise ValueError('existing original movie binding differs')
        return binding
    # Validate every original declaration before the first mutation.
    changes = {}
    for c in calls:
        needle = f'void sub_{c["address"]:08X}(void)\n{{'
        owners = [(p, changes.get(p, p.read_text())) for p in generated.glob('recomp_*.c')]
        owners = [(p, text) for p, text in owners if needle in text]
        if len(owners) != 1 or owners[0][1].count(needle) != 1:
            raise ValueError('ambiguous original movie generated body')
        path, text = owners[0]
        changes[path] = text.replace(needle, f'void original_movie_{c["role"]}(void)\n{{', 1)
    for path, text in changes.items():
        path.write_text(text, encoding='utf-8', newline='\n')
    for name, text in artifacts.items():
        (generated/name).write_text(text, encoding='utf-8', newline='\n')
    context.manifest['movie_binding'] = binding
    context.manifest['files'] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                               for p in sorted(generated.iterdir()) if p.is_file()}
    context.manifest_path.write_text(json.dumps(context.manifest, indent=2)+'\n')
    return binding
