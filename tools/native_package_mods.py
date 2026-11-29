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


def file_path(value):
    if not isinstance(value, str) or not value or len(value) > 1023:
        raise ValueError('File patch needs a title-relative path')
    path = value.replace('\\', '/').lower()
    if any(ord(c) < 32 or ord(c) >= 127 or c in ':*?' for c in path):
        raise ValueError('Invalid file patch path')
    if any(not part or part in ('.', '..') or part.endswith(('.', ' '))
           for part in path.split('/')):
        raise ValueError('File patch path must stay inside title content')
    return path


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
            is_file = patch.get('space') == 'file'
            required = {'feature', 'space', 'expected', 'replacement'} | ({'path', 'offset'} if is_file else {'address'})
            if set(patch) != required:
                raise ValueError('Unsupported package patch fields')
            if patch['space'] not in ('image', 'ram', 'file'):
                raise ValueError('Patch space must be image, ram or file')
            address = patch['offset'] if is_file else patch['address']
            limit = 0x7fffffffffffffff if is_file else 0x100000000
            if type(address) is not int or not 0 <= address < limit:
                raise ValueError('Invalid package patch address')
            before, after = patch['expected'], patch['replacement']
            if (not isinstance(before, str) or not isinstance(after, str) or
                    not re.fullmatch(r'(?:[0-9a-fA-F]{2}){1,65536}', before) or
                    len(before) != len(after) or not re.fullmatch(r'[0-9a-fA-F]+', after) or
                    address + len(before) // 2 > limit):
                raise ValueError('Expected and replacement must be equal-length hex bytes')
            total += 1
            if total > 4096:
                raise ValueError('Too many package patches')
            if is_file:
                path_hex = file_path(patch['path']).encode('ascii').hex()
                lines.append(f"file {path_hex} {address:016x} {before.lower()} {after.lower()}")
            else:
                lines.append(f"patch {patch['space']} {address:08x} {before.lower()} {after.lower()}")
    lines.append('end')
    output = Path(output)
    output.write_text('\n'.join(lines) + '\n', encoding='ascii', newline='\n')
    return output.resolve()
