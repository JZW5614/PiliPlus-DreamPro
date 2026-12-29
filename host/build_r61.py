"""Build the Dream Pro r61 cinema visibility update over r60."""
from pathlib import Path
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r56 import compile_java
from build_r57 import digest, pack_and_sign
import package_probe as port


R60 = '07E4C381C704AB4A20D41CAA941CA37FDA923F69121F22C7881766EC5B369299'


def build(args):
    port.require(digest(args.baseline) == R60, 'r60 baseline hash mismatch')
    print(f'Baseline SHA-256 {R60}')
    print(f'AOT SHA-256 {digest(args.aot)}')
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'Android compile jar SHA-256 {digest(args.cache / "android.jar")}')
    with tempfile.TemporaryDirectory(prefix='r61-host-', dir=args.scratch) as directory:
        scratch = Path(directory)
        native = compile_native(args, scratch)
        dex = compile_java(args, scratch)
        print(f'Native SHA-256 {digest(native)}')
        print(f'DEX SHA-256 {digest(dex)}')
        with ZipFile(args.baseline) as original:
            payload = port.flutter_payload(original, args.aot)
        port.require(set(payload) == {port.AOT}, 'Expected exactly one Flutter AOT update')
        payload.update({port.NATIVE: native.read_bytes(), port.DEX2: dex.read_bytes()})
        pack_and_sign(args, payload, 'r61-bundle-')


if __name__ == '__main__':
    import argparse

    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools',
                 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
