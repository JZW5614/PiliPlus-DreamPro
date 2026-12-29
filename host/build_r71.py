"""Build the Dream Pro playback fixes over the verified r70 APK."""
import argparse
from pathlib import Path
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r56 import compile_java
from build_r57 import digest, pack_and_sign
import package_probe as port


R70 = '505916DD4BB316D73DAFD0F0C86529EB68D582C39BE36A6CE05281E99F1A48B9'


def build(args):
    pin(args.baseline, R70)
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'Android compile jar SHA-256 {digest(args.cache / "android.jar")}')
    print(f'AOT SHA-256 {digest(args.aot)}')
    with ZipFile(args.baseline) as original:
        payload = port.flutter_payload(
            original, args.aot,
            apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
        )
    port.require(set(payload) == {port.AOT}, 'Unexpected Flutter asset changes')
    with tempfile.TemporaryDirectory(prefix='r71-host-', dir=args.scratch) as directory:
        scratch = Path(directory)
        native = compile_native(args, scratch)
        dex = compile_java(args, scratch, extra_stubs=('stubs/io/flutter/embedding/engine/FlutterJNI.java',))
        print(f'Native SHA-256 {digest(native)}')
        print(f'DEX SHA-256 {digest(dex)}')
        payload[port.NATIVE] = native.read_bytes()
        payload[port.DEX2] = dex.read_bytes()
        pack_and_sign(args, payload, 'r71-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools',
                 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
