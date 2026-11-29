"""Resolve installed data patches through the ordinary native mod catalog.

Packages are manifest data. No package module, script or DLL is imported.
"""
import hashlib
import json
from pathlib import Path
import re
import tomllib

from native_revisions import supports_target
from native_title_switches import title_target


def manifests(source):
    root = Path(source).resolve().parent
    result = []
    for relative in ('mods/preloaded/packages', 'mods/packages'):
        directory = root / relative
        if not directory.is_dir():
            continue
        for path in sorted(directory.glob('*/*/manifest.toml')):
            path = path.resolve(strict=True)
            if not path.is_relative_to(directory.resolve()):
                raise ValueError('Installed package leaves its catalog')
            result.append(path)
    return result


def resolve(catalog, data, output):
    target = title_target(data)
    selected = {(f['package'], f['id']) for f in catalog.features if f['enabled']}
    lines = ['xlle-package-plan 1', 'target ' + target['xbe_sha256']]
    identity = dict(selection=catalog.selection(), manifests=catalog.hashes)
    lines.append('selection ' + hashlib.sha256(json.dumps(identity, sort_keys=True,
        separators=(',', ':')).encode('utf-8')).hexdigest())
    total = 0
    for path in catalog.manifests:
        text = path.read_bytes()
        manifest = tomllib.loads(text.decode('utf-8'))
        if hashlib.sha256(text).hexdigest() != catalog.hashes[manifest['id']]:
            raise ValueError('Package changed after catalog selection')
        enabled = {feature for package, feature in selected if package == manifest['id']}
        if not enabled or not manifest.get('patch'):
            continue
        if not supports_target(manifest.get('target'), target):
            raise ValueError('Package target does not match the original game')
        for patch in manifest['patch']:
            if patch.get('feature') not in enabled:
                continue
            if set(patch) != {'feature', 'space', 'address', 'expected', 'replacement'}:
                raise ValueError('Unsupported package patch fields')
            if patch['space'] not in ('image', 'ram'):
                raise ValueError('Patch space must be image or ram')
            address = patch['address']
            if type(address) is not int or not 0 <= address <= 0xffffffff:
                raise ValueError('Invalid package patch address')
            before, after = patch['expected'], patch['replacement']
            if (not isinstance(before, str) or not isinstance(after, str) or
                    not re.fullmatch(r'(?:[0-9a-fA-F]{2}){1,65536}', before) or
                    len(before) != len(after) or not re.fullmatch(r'[0-9a-fA-F]+', after) or
                    address + len(before) // 2 > 0x100000000):
                raise ValueError('Expected and replacement must be equal-length hex bytes')
            total += 1
            if total > 4096:
                raise ValueError('Too many package patches')
            lines.append(f"patch {patch['space']} {address:08x} {before.lower()} {after.lower()}")
    lines.append('end')
    output = Path(output)
    output.write_text('\n'.join(lines) + '\n', encoding='ascii', newline='\n')
    return output.resolve()
