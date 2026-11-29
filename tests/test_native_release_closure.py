"""A shipped launcher must import without its source checkout or game inputs."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from native_release_package import MODULES, copy_image_provider


class InstalledClosureTests(unittest.TestCase):
    def test_installed_runtime_imports_with_shared_image_reader_and_notices(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            tools, notices = root / 'tools', root / 'notices'
            tools.mkdir(); notices.mkdir()
            for module in MODULES:
                shutil.copy2(ROOT / 'tools' / (module + '.py'), tools)
            copy_image_provider(tools, notices)
            script = '''import pathlib,sys
sys.dont_write_bytecode=True
sys.path.insert(0,sys.argv[1])
import native_release_runtime,native_disc,recomp_image.xdvdfs
assert pathlib.Path(recomp_image.xdvdfs.__file__).is_relative_to(pathlib.Path(sys.argv[1]))
'''
            subprocess.run([sys.executable, '-I', '-B', '-c', script, str(tools)],
                           cwd=root, check=True, capture_output=True, text=True)
            self.assertTrue((notices / 'recomp-image-core/PROVENANCE.md').is_file())
            self.assertTrue((notices / 'recomp-image-core/LICENSE-SCOPE.md').is_file())
            self.assertTrue((notices / 'recomp-image-core/LICENSES/MATTHEW-STANLEY-MIT.txt').is_file())


if __name__ == '__main__':
    unittest.main()
