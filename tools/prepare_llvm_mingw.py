"""Prepare private link inputs for the LLVM-MinGW 20260616 x64 UCRT release."""
import argparse
import hashlib
from pathlib import Path


ARCHIVES = {
    'libc++.a': 'a563f5a45aab4d3fd9f1a86f84e228f8c3463fe269fcd6bd9522a62b473c29dc',
    'libc++abi.a': '56dc404c1709cb944b3d17e62e8c375a1c775254fdb2a7c9455ebc43dfcefc09',
}
PREFIX = b'/home/runner/work/llvm-mingw/llvm-mingw/llvm-project/'


def prepare(source, output):
    libraries = {}
    for name, digest in ARCHIVES.items():
        data = (source / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != digest or data.count(PREFIX) != 6:
            raise ValueError('Unexpected LLVM-MinGW runtime archive: ' + name)
        # Preserve archive indices, relocations and suffix references. Only the
        # compiler build directory in six __FILE__ diagnostics changes.
        libraries[name] = data.replace(PREFIX, b'llvm-project/'.rjust(len(PREFIX)))
    output.mkdir(parents=True, exist_ok=False)
    for name, data in libraries.items():
        (output / name).write_bytes(data)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='x86_64-w64-mingw32/lib under LLVM-MinGW')
    parser.add_argument('output', type=Path, help='New private library directory')
    options = parser.parse_args()
    prepare(options.source, options.output)
