"""Interrupted-session export keeps usable evidence without console secrets."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from native_crash_report import export_report
from native_diagnostic_export import latest_session
from native_diagnostics import INPUT_HEADER, INPUT_RECORD


class InterruptedExportTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.session = self.root / 'data/diagnostics/20261130-001-test'
        self.private = self.session / 'PRIVATE-DO-NOT-SHARE'
        self.private.mkdir(parents=True)
        self.report = dict(state='running', game_id='5345000A', title='Authored title',
                           selection=dict(features={}), input_delivery_complete=False)
        (self.session / 'report.json').write_text(json.dumps(self.report))
        self.inputs = INPUT_HEADER + INPUT_RECORD.pack(0, 12, 1, 0, 0, 0, bytes(22), bytes(10))
        (self.private / 'inputs.bin').write_bytes(self.inputs + b'partial')
        (self.private / 'game.log').write_text(
            '[FILE OPEN] name=C:/PrivateOwner/game\n'
            '[PILOT STOP] unmapped guest access or native lowering fault at 0000000c; entries=42 esp=601ffea4\n'
            '[RECENT] oldest to newest: 00025700 00034850 0006e130\n'
            '[JSRF LOAD] mission=000200fc actor=9 phase=14->14 steps=0 elapsed_ms=5.0\n')
        self.save = b'authored-native-progress'
        self.save_name = 'Partition1/UDATA/5345000a/slot/JSRFDATA.SAV'
        self.other_name = 'Partition1/UDATA/12345678/slot/unrelated.sav'
        self.secret_name = 'Partition1/UDATA/5345000a/save-keys.bin'
        manifest = {}
        for name, data in ((self.save_name, self.save), (self.other_name, b'unrelated-title'),
                           (self.secret_name, b'console-secret')):
            target = self.private / 'initial-state' / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            manifest[name] = dict(size=len(data), sha256=hashlib.sha256(data).hexdigest())
        self.replay = dict(state_files=manifest, environment=dict(PATH='C:/PrivateOwner'))
        (self.private / 'replay.json').write_text(json.dumps(self.replay))
        (self.private / 'eeprom.bin').write_bytes(b'console-secret')

    def test_forced_close_exports_valid_prefix_trace_and_selected_starting_save(self):
        with zipfile.ZipFile(export_report(self.session)) as archive:
            self.assertIsNone(archive.testzip())
            self.assertEqual(archive.read('inputs.bin'), self.inputs)
            self.assertEqual(archive.read('starting-saves/' + self.save_name), self.save)
            report = json.loads(archive.read('report.json'))
            self.assertFalse(report['session_finalized'])
            self.assertFalse(report['input_delivery_complete'])
            self.assertEqual(report['input_attachment'], 'partial')
            self.assertEqual(report['input_discarded_tail_bytes'], 7)
            self.assertEqual(report['inputs']['records'], 1)
            log = archive.read('diagnostics.log')
            self.assertIn(b'entries=42', log)
            self.assertIn(b'0006e130', log)
            self.assertIn(b'phase=14->14', log)
            all_bytes = b''.join(archive.read(name) for name in archive.namelist())
            for secret in (b'console-secret', b'unrelated-title', b'PrivateOwner'):
                self.assertNotIn(secret, all_bytes)
        self.assertEqual((self.private / 'inputs.bin').read_bytes(), self.inputs + b'partial')
        self.assertEqual(list((self.session.parent / 'crash-reports').glob('.collect-*')), [])

    def test_changed_starting_save_is_excluded_and_explained(self):
        (self.private / 'initial-state' / self.save_name).write_bytes(b'changed')
        with zipfile.ZipFile(export_report(self.session)) as archive:
            self.assertFalse(any(name.startswith('starting-saves/') for name in archive.namelist()))
            self.assertEqual(json.loads(archive.read('starting-saves.json'))['status'], 'unavailable')

    def test_path_traversal_in_selected_save_manifest_is_excluded(self):
        self.replay['state_files']['Partition1/UDATA/5345000a/../../../../eeprom.bin'] = dict(
            size=14, sha256=hashlib.sha256(b'console-secret').hexdigest())
        (self.private / 'replay.json').write_text(json.dumps(self.replay))
        with zipfile.ZipFile(export_report(self.session)) as archive:
            self.assertFalse(any(name.startswith('starting-saves/') for name in archive.namelist()))
            self.assertNotIn(b'console-secret', b''.join(archive.read(n) for n in archive.namelist()))

    def test_old_session_uses_matching_local_revision_identity(self):
        del self.report['game_id']
        self.report['xbe_sha256'] = 'authored-revision'
        (self.session / 'report.json').write_text(json.dumps(self.report))
        (self.root / 'release.json').write_text(json.dumps(dict(title={}, revisions=[dict(
            title=dict(xbe_sha256='authored-revision', game_id='5345000A'))])))
        with zipfile.ZipFile(export_report(self.session)) as archive:
            self.assertEqual(archive.read('starting-saves/' + self.save_name), self.save)

    def test_on_request_cli_exports_latest_session_without_game_or_console(self):
        self.assertEqual(latest_session(self.root), self.session)
        child = subprocess.run([sys.executable, str(Path(__file__).resolve().parents[1] /
            'tools/native_diagnostic_export.py'), '--root', str(self.root), '--no-ui'],
            text=True, capture_output=True)
        self.assertEqual(child.returncode, 0, child.stdout + child.stderr)
        output = Path(json.loads(child.stdout)['diagnostic_zip'])
        self.assertTrue(output.is_file())
        with zipfile.ZipFile(output) as archive:
            self.assertEqual(archive.read('inputs.bin'), self.inputs)

    def test_no_session_has_actionable_message(self):
        with self.assertRaisesRegex(ValueError, 'No recorded game session'):
            latest_session(self.root / 'empty')

    @unittest.skipIf(os.name == 'nt', 'Native Linux AppImage entry and lock')
    def test_linux_export_works_while_game_writer_lock_is_held(self):
        import fcntl
        data = self.root / 'xdg'
        retained = data / 'xboxllr/jsrf'
        shutil.copytree(self.root / 'data', retained / 'data')
        payload = self.root / 'payload'; payload.mkdir()
        (payload / 'release.json').write_text(json.dumps(dict(
            platform='linux-x86_64', application_id='jsrf', files={})))
        tools = payload / 'tools'; tools.mkdir()
        source = Path(__file__).resolve().parents[1] / 'tools'
        for name in ('native_diagnostic_export.py', 'native_crash_report.py', 'native_diagnostics.py'):
            shutil.copy2(source / name, tools)
        with (retained / 'appimage.lock').open('a+b') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            child = subprocess.run([sys.executable, str(source / 'native_linux_entry.py'),
                '--payload', str(payload), '--export-diagnostics', '--no-ui'],
                env=dict(os.environ, XDG_DATA_HOME=str(data)), text=True, capture_output=True)
        self.assertEqual(child.returncode, 0, child.stdout + child.stderr)
        with zipfile.ZipFile(json.loads(child.stdout)['diagnostic_zip']) as archive:
            self.assertEqual(archive.read('inputs.bin'), self.inputs)
            self.assertEqual(archive.read('starting-saves/' + self.save_name), self.save)
        self.assertFalse((retained / 'release.json').exists())


if __name__ == '__main__':
    unittest.main()
