"""Build the Dream Pro r63 keyboard and play/pause update over r62."""
import argparse
from pathlib import Path
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R62 = '39E4C5B6CE32DAD0CD352F7771D3FA35B8A52E8B1EA65DEC6676C05E28E0BC8C'


def build(args):
    pin(args.baseline, R62)
    print(f'AOT SHA-256 {digest(args.aot)}')
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'Android compile jar SHA-256 {digest(args.cache / "android.jar")}')
    with tempfile.TemporaryDirectory(prefix='r63-host-', dir=args.scratch) as directory:
        native = compile_native(args, Path(directory))
        print(f'Native SHA-256 {digest(native)}')
        with ZipFile(args.baseline) as original:
            payload = port.flutter_payload(
                original, args.aot,
                apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
            )
        port.require(set(payload) == {port.AOT}, 'Expected exactly one Flutter AOT update')
        payload[port.NATIVE] = native.read_bytes()
        pack_and_sign(args, payload, 'r63-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools', 'java',
                 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
