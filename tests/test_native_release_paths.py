import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from native_release_paths import require_no_build_paths


class ReleasePaths(unittest.TestCase):
    def check(self, magic, text):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'game'
            path.write_bytes(magic + b'\0' + text + b'\0')
            require_no_build_paths([path])

    def test_files_created_at_run_time_are_accepted(self):
        for text in (b'/tmp/perf-', b"echo 1$ANSWER >/tmp/tinyfd.txt';cat /tmp/tinyfd.txt;rm /tmp/tinyfd.txt",
                     b'(cat /tmp/tinyfd0.txt)', b'cat -v /tmp/tinyhidden answer'):
            with self.subTest(text):
                self.check(b'\x7fELF', text)

    def test_other_temporary_paths_are_rejected(self):
        for text in (b'/tmp/perf-work/src/main.c', b'/tmp/perf-1234.map', b'/tmp/perf', b'/tmp/build/x', b'/home/me/x',
                     b'/tmp/tinyfd.txt.c', b'/tmp/tinyfd/src/x.c', b'/tmp/tiny/x', b'cat /tmp/tinyfd.txt /home/me/x',
                     b'cat /tmp/tinyfd.txt;/tmp/build/x'):
            with self.subTest(text), self.assertRaisesRegex(ValueError, 'Build-machine path'):
                self.check(b'\x7fELF', text)

    def test_the_exception_is_for_linux_programs_only(self):
        with self.assertRaisesRegex(ValueError, 'Build-machine path'):
            self.check(b'MZ\0\0', b'/tmp/perf-')


if __name__ == '__main__':
    unittest.main()
