"""Build the r67 cinema UI over the verified Dream Pro r66 APK."""
import argparse
from pathlib import Path
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R66 = 'ED559C8DFFBB27A309366B44059A27337616435978D906A060F07AB505A052BF'


def build(args):
    pin(args.baseline, R66)
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'AOT SHA-256 {digest(args.aot)}')
    with ZipFile(args.baseline) as original:
        payload = port.flutter_payload(
            original, args.aot,
            apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
        )
    with tempfile.TemporaryDirectory(prefix='r67-host-', dir=args.scratch) as directory:
        native = compile_native(args, Path(directory))
        print(f'Native SHA-256 {digest(native)}')
        payload[port.NATIVE] = native.read_bytes()
        pack_and_sign(args, payload, 'r67-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools',
                 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
