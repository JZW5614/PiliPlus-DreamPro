"""Apply the Flutter controls update to the verified Dream Pro r56 APK."""
import argparse
from pathlib import Path
import shutil
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile

import package_probe as port
from build_r56 import CERT, digest


R56 = 'D64A6DCAFED41EFDF1F63F7CC72B3E0ECCB8A4092C4F89535839013AC6A97CEE'


def build(args):
    port.require(digest(args.baseline) == R56, 'r56 baseline hash mismatch')
    print(f'Baseline SHA-256 {R56}')
    print(f'AOT SHA-256 {digest(args.aot)}')
    with ZipFile(args.baseline) as original:
        payload = port.flutter_payload(original, args.aot)
    port.require(set(payload) == {port.AOT}, 'Expected exactly one Flutter AOT update')
    pack_and_sign(args, payload, 'r57-bundle-')


def pack_and_sign(args, payload, scratch_prefix, added_assets=None):
    port.require(not args.output.exists(), 'Use a new output path')
    added_assets = added_assets or {}
    zipalign = args.build_tools / 'zipalign.exe'
    signer = args.build_tools / 'lib/apksigner.jar'

    with tempfile.TemporaryDirectory(prefix=scratch_prefix, dir=args.scratch) as directory:
        scratch = Path(directory)
        unsigned, aligned, signed = (scratch / name for name in ('unsigned.apk', 'aligned.apk', 'signed.apk'))
        with ZipFile(args.baseline) as original, ZipFile(unsigned, 'x') as output:
            keys = port.entries(original)
            port.require(payload.keys() <= keys, 'Patch contains unexpected APK entry names')
            port.require(not (keys & added_assets.keys()) and
                         all(name.startswith(port.ASSET_PREFIX) for name in added_assets),
                         'Unexpected added APK assets')
            for item in original.infolist():
                name = item.filename
                if name in keys:
                    output.writestr(item, payload[name] if name in payload else original.read(item))
            for name, data in added_assets.items():
                output.writestr(name, data, compress_type=ZIP_DEFLATED)

        port.run(zipalign, '-P', '16', '-f', '4', unsigned, aligned)
        port.run(args.java, '-jar', signer, 'sign', '--ks', args.keystore, '--ks-key-alias', 'pilidreampro',
                 '--ks-pass', 'env:PILI_DREAMPRO_KS_PASS', '--key-pass', 'env:PILI_DREAMPRO_KS_PASS',
                 '--min-sdk-version', '24', '--v4-signing-enabled', 'false', '--out', signed, aligned)
        for apk in (args.baseline, signed):
            verification = port.run(args.java, '-jar', signer, 'verify', '--min-sdk-version', '29',
                                    '--max-sdk-version', '29', '--verbose', '--print-certs', apk)
            port.require({'Number of signers: 1', f'Signer #1 certificate SHA-256 digest: {CERT}',
                          'Verified using v3 scheme (APK Signature Scheme v3): true'} <= set(verification.splitlines()),
                         'API 29 certificate check failed')
        port.run(zipalign, '-c', '-P', '16', '4', signed)
        with ZipFile(args.baseline) as original, ZipFile(signed) as candidate:
            port.require(candidate.testzip() is None and port.entries(candidate) == keys | added_assets.keys(),
                         'Invalid APK entry set or CRC')
            changed = {name for name in keys if original.read(name) != candidate.read(name)}
            port.require(changed == payload.keys() and all(candidate.read(name) == payload[name] for name in changed),
                         f'Unexpected APK payload changes: {changed}')
            port.require(all(candidate.read(name) == data for name, data in added_assets.items()),
                         'Added APK asset mismatch')
        print(f'16 KiB ZIP alignment; single API 29 v3 certificate {CERT}.')
        print(f'Changed payload entries ({len(keys)} total):', *sorted(changed), sep='\n  ')
        if added_assets:
            print('Added APK assets:', *sorted(added_assets), sep='\n  ')
        with signed.open('rb') as source, args.output.open('xb') as target:
            shutil.copyfileobj(source, target)
    print(f'{digest(args.output)}  {args.output}')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'build-tools', 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
