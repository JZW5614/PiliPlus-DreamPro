"""Update the Flutter, JNI and Java cinema viewport code over r59."""
from pathlib import Path
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r56 import compile_java
from build_r57 import digest, pack_and_sign
import package_probe as port


R59 = '07CD2E8D2A2466BB32069E89168BF18F733A74CC619F813E0E7FD21EA2A44F61'


def build(args):
    port.require(digest(args.baseline) == R59, 'r59 baseline hash mismatch')
    print(f'Baseline SHA-256 {R59}')
    print(f'AOT SHA-256 {digest(args.aot)}')
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'Android compile jar SHA-256 {digest(args.cache / "android.jar")}')
    with tempfile.TemporaryDirectory(prefix='r60-host-', dir=args.scratch) as directory:
        scratch = Path(directory)
        native = compile_native(args, scratch)
        dex = compile_java(args, scratch)
        print(f'Native SHA-256 {digest(native)}')
        print(f'DEX SHA-256 {digest(dex)}')
        with ZipFile(args.baseline) as original:
            payload = port.flutter_payload(original, args.aot)
        port.require(set(payload) == {port.AOT}, 'Expected exactly one Flutter AOT update')
        payload.update({port.NATIVE: native.read_bytes(), port.DEX2: dex.read_bytes()})
        pack_and_sign(args, payload, 'r60-bundle-')


if __name__ == '__main__':
    import argparse

    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools',
                 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
