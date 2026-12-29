"""Build the Dream Pro danmaku and controls update over the verified r71 APK."""
import argparse
from pathlib import Path
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R71 = '1A28BCEBF32BB0B2B0690CEE5ECEAB4EB32BABAC004C5D67FD7FAC8497B1D69B'


def build(args):
    pin(args.baseline, R71)
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'AOT SHA-256 {digest(args.aot)}')
    with ZipFile(args.baseline) as original:
        payload = port.flutter_payload(
            original, args.aot,
            apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
        )
    port.require(set(payload) == {port.AOT}, 'Unexpected Flutter asset changes')
    with tempfile.TemporaryDirectory(prefix='r72-host-', dir=args.scratch) as directory:
        native = compile_native(args, Path(directory))
        print(f'Native SHA-256 {digest(native)}')
        payload[port.NATIVE] = native.read_bytes()
        pack_and_sign(args, payload, 'r72-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools',
                 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
