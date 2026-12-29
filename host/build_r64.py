"""Build the Dream Pro r64 display and stick speed update over r63."""
import argparse
from pathlib import Path
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r56 import compile_java
from build_r57 import digest, pack_and_sign
import package_probe as port


R63 = 'CDE5315984E8343A0281EFCEFB50A624CC4F02B484041B07FEDDEB34499ABC63'


def build(args):
    pin(args.baseline, R63)
    print(f'AOT SHA-256 {digest(args.aot)}')
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'Android compile jar SHA-256 {digest(args.cache / "android.jar")}')
    with tempfile.TemporaryDirectory(prefix='r64-host-', dir=args.scratch) as directory:
        scratch = Path(directory)
        native = compile_native(args, scratch)
        dex = compile_java(
            args, scratch,
            extra_stubs=('stubs/io/flutter/embedding/engine/FlutterJNI.java',),
        )
        print(f'Native SHA-256 {digest(native)}')
        print(f'DEX SHA-256 {digest(dex)}')
        with ZipFile(args.baseline) as original:
            payload = port.flutter_payload(
                original, args.aot,
                apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
            )
        port.require(set(payload) == {port.AOT}, 'Expected exactly one Flutter AOT update')
        payload.update({port.NATIVE: native.read_bytes(), port.DEX2: dex.read_bytes()})
        pack_and_sign(args, payload, 'r64-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools', 'java',
                 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
