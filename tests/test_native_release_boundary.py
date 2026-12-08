"""Release packages admit only PLAYER programs without a review endpoint or ring."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from native_release_package import reject_developer_runtime

PLAYER = {'PILOT_BUILD_KIND': 'PLAYER', 'PILOT_COST_RING': 'OFF'}


class ReleaseBoundaryTests(unittest.TestCase):
    def test_player_program_is_admitted(self):
        with tempfile.TemporaryDirectory() as directory:
            program = Path(directory) / 'Title.exe'
            program.write_bytes(b'MZ authored player fixture [AUTOMATED STILL]')
            reject_developer_runtime([program], PLAYER)
            reject_developer_runtime([program])

    def test_development_kinds_and_rings_are_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            program = Path(directory) / 'Title.exe'
            program.write_bytes(b'MZ authored fixture')
            for options in ({'PILOT_BUILD_KIND': 'DEVELOPMENT'}, {'PILOT_BUILD_KIND': 'QA_STOP_ON_MISS'},
                            {}, dict(PLAYER, PILOT_COST_RING='ON')):
                with self.assertRaisesRegex(ValueError, 'PLAYER build'):
                    reject_developer_runtime([program], options)

    def test_endpoint_or_ring_code_is_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            program = Path(directory) / 'Title.exe'
            for marker in (b'[NATIVE TCP] listening', b'_ZN4xlle11DebugServer5startEt', b'pilot_cost_query'):
                program.write_bytes(b'MZ fixture ' + marker)
                with self.assertRaisesRegex(ValueError, 'development endpoint or ring'):
                    reject_developer_runtime([program], PLAYER)


if __name__ == '__main__':
    unittest.main()
