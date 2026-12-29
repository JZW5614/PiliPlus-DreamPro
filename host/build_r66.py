"""Build the r66 cinema dock introduction over the verified r65 APK."""
import argparse
from pathlib import Path
import tempfile

from build_r46 import LOADER, compile_native, pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R65 = 'A17B1422B4A5358D68ECC40077447401FC4A2628A2C0C20013E8A825F543F1EB'


def build(args):
    pin(args.baseline, R65)
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    with tempfile.TemporaryDirectory(prefix='r66-host-', dir=args.scratch) as directory:
        native = compile_native(args, Path(directory))
        print(f'Native SHA-256 {digest(native)}')
        pack_and_sign(args, {port.NATIVE: native.read_bytes()}, 'r66-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'cache', 'headers', 'ndk', 'build-tools', 'java',
                 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
