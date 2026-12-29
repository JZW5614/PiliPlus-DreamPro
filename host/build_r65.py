"""Apply the r65 Flutter keyboard to the verified Dream Pro r64 APK."""
import argparse
from pathlib import Path
from zipfile import ZipFile

from build_r46 import pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R64 = 'A1129099F6882D054FB0142EE31CFA9D96AFF64DE197A1E20E38B914FFC0E6C2'


def build(args):
    pin(args.baseline, R64)
    print(f'AOT SHA-256 {digest(args.aot)}')
    with ZipFile(args.baseline) as original:
        payload = port.flutter_payload(
            original, args.aot,
            apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
        )
    port.require(set(payload) == {port.AOT}, 'Expected exactly one Flutter AOT update')
    pack_and_sign(args, payload, 'r65-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'build-tools', 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
