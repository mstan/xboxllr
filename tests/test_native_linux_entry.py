"""Player-data and path containment checks for AppImage replacement."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('native_linux_entry', Path(__file__).resolve().parents[1] / 'tools/native_linux_entry.py')
entry = importlib.util.module_from_spec(spec)
spec.loader.exec_module(entry)


class UpdateTests(unittest.TestCase):
    def record(self, payload, files):
        for name, content in files.items():
            path = payload / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
        return dict(files={name: hashlib.sha256(content).hexdigest() for name, content in files.items()})

    def test_replace_preserves_saves_settings_imports_and_unknown_files(self):
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary)
            payload, root = base / 'payload', base / 'user'
            payload.mkdir(); root.mkdir()
            first = self.record(payload, {'native/game': b'old', 'tools/retired.py': b'retired'})
            entry.seed(payload, root, first)
            for name in ('data/console/eeprom.bin', 'data/state/save.dat', 'data/setup.json', 'data/discs/import/game.xbe', 'notes.txt'):
                path = root / name; path.parent.mkdir(parents=True, exist_ok=True); path.write_bytes(b'preserved')
            second = self.record(payload, {'native/game': b'new'})
            entry.seed(payload, root, second)
            self.assertEqual((root / 'native/game').read_bytes(), b'new')
            self.assertFalse((root / 'tools/retired.py').exists())
            for name in ('data/console/eeprom.bin', 'data/state/save.dat', 'data/setup.json', 'data/discs/import/game.xbe', 'notes.txt'):
                self.assertEqual((root / name).read_bytes(), b'preserved')
            self.assertEqual(json.loads((root / 'release.json').read_text()), second)

    def test_corrupt_payload_is_rejected_before_any_replacement(self):
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary); payload = base / 'payload'; root = base / 'user'
            payload.mkdir(); root.mkdir()
            record = self.record(payload, {'native/game': b'new', 'tools/runtime.py': b'expected'})
            (payload / 'tools/runtime.py').write_bytes(b'corrupt')
            with self.assertRaises(ValueError): entry.seed(payload, root, record)
            self.assertFalse((root / 'native/game').exists())

    def test_player_data_and_traversal_cannot_be_managed_payload_paths(self):
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary)
            with self.assertRaises(ValueError): entry.ordinary(base, '../outside')
            record = self.record(base, {'data/save': b'overwrite'})
            with self.assertRaises(ValueError): entry.seed(base, base, record)

    @unittest.skipIf(__import__('os').name == 'nt', 'Linux filesystem symlink semantics')
    def test_application_update_rejects_symlink_escape(self):
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary); root = base / 'user'; root.mkdir()
            outside = base / 'outside'; outside.mkdir()
            (root / 'native').symlink_to(outside, target_is_directory=True)
            with self.assertRaises(ValueError): entry.ordinary(root, 'native/game')

    @unittest.skipIf(os.name == 'nt' or not shutil.which('cc'), 'Linux dynamic loader with a C compiler')
    def test_game_finds_bundled_libraries_when_the_mount_path_has_a_colon(self):
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary); game = base / 'user/game'; game.parent.mkdir()
            build = base / 'build'; build.mkdir()
            (build / 'lib.c').write_text('int bundled(void){return 42;}')
            (build / 'game.c').write_text('int bundled(void);int main(void){return bundled();}')
            subprocess.run(['cc', '-shared', '-fPIC', '-o', build / 'libbundled.so', build / 'lib.c'], check=True)
            subprocess.run(['cc', '-o', game, build / 'game.c', '-L', build, '-lbundled'], check=True)
            for name in ('.mount_Blinx:AbCdEf', '.mount_plainAbCdEf'):
                appdir = base / name; library = appdir / 'usr/lib'; library.mkdir(parents=True)
                shutil.copy(build / 'libbundled.so', library)
                # Exactly what AppRun exports.
                exported = f'{library}:{appdir}/usr/lib/python/lib:/player/lib'
                with patch.dict(os.environ, LD_LIBRARY_PATH=exported):
                    raw = subprocess.run([game], stderr=subprocess.DEVNULL).returncode
                    self.assertEqual(raw == 42, ':' not in name)
                    with entry.library_path(appdir):
                        self.assertEqual(subprocess.run([game]).returncode, 42)
                        paths = os.environ['LD_LIBRARY_PATH'].split(':')
                        self.assertEqual(len(paths), 3); self.assertEqual(paths[-1], '/player/lib')
                        link = Path(paths[0]).parents[1]
                    self.assertEqual(os.environ['LD_LIBRARY_PATH'], exported)
                self.assertEqual(link.exists(), ':' not in name)
                self.assertTrue((library / 'libbundled.so').is_file())


if __name__ == '__main__': unittest.main()
