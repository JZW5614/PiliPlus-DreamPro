"""Apply the r68 daylight glass UI to the verified Dream Pro r67 APK."""
import argparse
from pathlib import Path
from zipfile import ZipFile

from build_r46 import pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R67 = '0513CF42114D94B571966603EC13D4C88AF14951AB89027D5501767C8464F3D9'


def build(args):
    pin(args.baseline, R67)
    print(f'AOT SHA-256 {digest(args.aot)}')
    with ZipFile(args.baseline) as original:
        payload = port.flutter_payload(
            original, args.aot,
            apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
        )
    pack_and_sign(args, payload, 'r68-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'build-tools', 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
