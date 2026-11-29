import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from native_mod_launcher import Catalog
from native_package_mods import resolve

binary, destination = sys.argv[1:]
root = Path(destination)
root.mkdir(parents=True, exist_ok=True)
sha = hashlib.sha256(b'original fixture').hexdigest()
manifest = root / 'manifest.toml'
manifest.write_text(f'''format_version = 1
id = "fixture.patch"
version = "1.0.0"
name = "Data patches"
description = "Synthetic fixture"
[[target]]
game_id = "12345678"
xbe_sha256 = "{sha}"
[[feature]]
id = "main"
name = "Change constants"
default_enabled = false
[[patch]]
feature = "main"
space = "ram"
address = 1
expected = "00"
replacement = "09"
[[patch]]
feature = "main"
space = "image"
address = 20
expected = "00"
replacement = "08"
''', encoding='utf-8')
state = root / 'selection.json'
state.write_text(json.dumps(dict(version=1,features={'fixture.patch/main':dict(enabled=True,options={})})))
catalog = Catalog([manifest], state)
data = dict(title=dict(game_id='12345678',xbe_sha256=sha))
resolve(catalog, data, root / 'valid.plan')
valid = (root / 'valid.plan').read_text()
variants = {
    'bad-guard': valid.replace('00000001 00 09','00000001 01 09'),
    'alias-overlap': valid.replace('00000014 00 08','00000001 00 08'),
    'wrong-target': valid.replace(sha,'f'*64),
    'trailing': valid+'patch ram 00000000 00 01\n',
    'malformed': valid.replace('00000014 00 08','00000014 00 0x'),
}
for name, text in variants.items():
    (root / (name+'.plan')).write_text(text,encoding='ascii',newline='\n')
subprocess.run([binary,str(root),sha],check=True)
catalog.features[0]['enabled'] = False
resolve(catalog,data,root/'disabled.plan')
assert 'patch ' not in (root/'disabled.plan').read_text()
manifest.write_text(manifest.read_text()+'\n# changed\n')
catalog.features[0]['enabled'] = True
try:
    resolve(catalog,data,root/'changed.plan')
except ValueError:
    pass
else:
    raise AssertionError('changed package was accepted')
print('ordinary catalog selection, disabling and manifest identity checks passed')
