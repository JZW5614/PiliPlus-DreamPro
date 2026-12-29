"""Apply the r69 button-edge UI to the verified Dream Pro r68 APK."""
import argparse
from pathlib import Path
from zipfile import ZipFile

from build_r46 import pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R68 = '4209BDB764090372ABD7FC8EA4285A35F841BBB0F68D014E63E476E5D8D537A9'


def build(args):
    pin(args.baseline, R68)
    print(f'AOT SHA-256 {digest(args.aot)}')
    with ZipFile(args.baseline) as original:
        payload = port.flutter_payload(
            original, args.aot,
            apk_only_assets=('dreampro/pinyin.tsv', 'dreampro/pinyin-NOTICE.txt'),
        )
    pack_and_sign(args, payload, 'r69-bundle-')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'build-tools', 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
