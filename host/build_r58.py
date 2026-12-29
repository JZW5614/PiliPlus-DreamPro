"""Compile the native Dream Pro update over the accepted r57 package."""
import argparse
from pathlib import Path
import tempfile

import package_probe as port
from build_r46 import LOADER, compile_native, pin
from build_r57 import digest, pack_and_sign


R57 = 'CC6BC6646AC5413972995221537B4FDEA3A2195231014034E784A6322C5696F0'


def build(args, baseline_sha=R57, revision='r58'):
    port.require(digest(args.baseline) == baseline_sha, f'{revision} baseline hash mismatch')
    print(f'Baseline SHA-256 {baseline_sha}')
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    with tempfile.TemporaryDirectory(prefix=f'{revision}-native-', dir=args.scratch) as directory:
        library = compile_native(args, Path(directory))
        print(f'ARM64 browser native SHA-256 {digest(library)}')
        pack_and_sign(args, {port.NATIVE: library.read_bytes()}, f'{revision}-bundle-')


def parse_args():
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'cache', 'headers', 'ndk', 'build-tools',
                 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    return cli.parse_args()


if __name__ == '__main__':
    build(parse_args())
