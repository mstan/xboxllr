import hashlib
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from native_mod_launcher import Catalog
from native_package_mods import file_path, resolve

binary, destination = sys.argv[1:]
root = Path(destination)
root.mkdir(parents=True, exist_ok=True)
sha = hashlib.sha256(b'original fixture').hexdigest()
manifest = root / 'file-manifest.toml'
manifest.write_text(rf'''format_version = 1
id = "fixture.file"
version = "1.0.0"
name = "File patches"
description = "Synthetic guarded file patches"
[[target]]
game_id = "12345678"
xbe_sha256 = "{sha}"
[[feature]]
id = "main"
name = "Change stage data"
default_enabled = false
[[patch]]
feature = "main"
space = "file"
path = 'MEDIA\Stages\Data.bin'
offset = 4
expected = "04050607"
replacement = "a405a607"
[[patch]]
feature = "main"
space = "file"
path = "media/stages/data.bin"
offset = 12
expected = "0c0d"
replacement = "acad"
''', encoding='utf-8')
state = root / 'file-selection.json'
state.write_text(json.dumps(dict(version=1, features={'fixture.file/main': dict(enabled=True, options={})})))
catalog = Catalog([manifest], state)
data = dict(title=dict(game_id='12345678', xbe_sha256=sha))
resolve(catalog, data, root / 'file-valid.plan')
valid = (root / 'file-valid.plan').read_text()
encoded = 'media/stages/data.bin'.encode('ascii').hex()
variants = {
    'file-overlap': valid.replace('000000000000000c', '0000000000000005'),
    'file-traversal': valid.replace(encoded, b'../outside.bin'.hex()),
    'file-absolute': valid.replace(encoded, b'/outside.bin'.hex()),
    'file-overflow': valid.replace('0000000000000004', '7fffffffffffffff'),
    'file-large': '\n'.join(valid.splitlines()[:3]) + '\nfile ' + b'media/large.bin'.hex() + ' 0000000100000005 1234 5678\nend\n',
}
for name, text in variants.items():
    (root / (name + '.plan')).write_text(text, encoding='ascii', newline='\n')
catalog.features[0]['enabled'] = False
resolve(catalog, data, root / 'file-disabled.plan')
for path in ('../outside.bin', '/root.bin', 'c:/file.bin', 'a//b.bin', 'a/./b.bin', 'a/../b.bin', 'a/file. ', ''):
    try:
        file_path(path)
    except ValueError:
        pass
    else:
        raise AssertionError('unsafe file path accepted: ' + path)
original = root / 'original.bin'
original.write_bytes(bytes(range(16)))
before = hashlib.sha256(original.read_bytes()).hexdigest()
subprocess.run([binary, str(root), sha], check=True)
assert hashlib.sha256(original.read_bytes()).hexdigest() == before
print('ordinary file-package resolution, selection and immutable original fixture passed')
