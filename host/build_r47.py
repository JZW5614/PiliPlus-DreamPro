"""Replace only the Java host DEX in the verified r46 APK."""
import argparse
import os
from pathlib import Path
import re
import shutil
import tempfile
from zipfile import ZipFile

from build_r46 import APKTOOL, CERT, PROBE, commands, compile_java, digest, pin
import package_probe as port


R46 = '8BE998B9EDCB56F3D06CE01306A0753F0C2DA53C6D3DF0D6895C38065142357A'
CAMERA_METHOD = 'private prepareCinemaCamera()I'


def verify_host(args, scratch, signed):
    apktool = commands(args, scratch)
    old, new = scratch / 'before', scratch / 'after'
    for apk, target in ((args.baseline, old), (signed, new)):
        apktool('d', '-r', '-o', target, apk)
    old, new = old / 'smali_classes2', new / 'smali_classes2'
    paths = {file.relative_to(old) for file in old.rglob('*.smali')}
    port.require(paths == {file.relative_to(new) for file in new.rglob('*.smali')}, 'Secondary DEX class set changed')
    host = Path(PROBE) / 'BrowserProbe.smali'
    def instructions(path):
        return re.sub(r'(?m)^    \.line \d+\n', '', path.read_text(encoding='utf-8'))

    changed = {file for file in paths if instructions(old / file) != instructions(new / file)}
    port.require(changed == {host}, f'Unexpected secondary DEX class changes: {changed}')
    old_host, new_host = instructions(old / host), instructions(new / host)
    before = port.methods(old_host)
    after = port.methods(new_host)
    old_camera = before.pop(CAMERA_METHOD)
    camera = after.pop(CAMERA_METHOD)
    port.require(before == after and old_host.replace(old_camera, '', 1) == new_host.replace(camera, '', 1)
                 and 'installedBridgeLoader' in old_camera and 'installedBridgeLoader' not in camera,
                 'Unexpected Java host method changes')
    port.require(all(marker in camera for marker in ('android.permission.CAMERA', 'checkSelfPermission',
                 'getContextClassLoader', 'getApplicationInfo', 'sxrLoadHash', 'isNativeLoaded',
                 'nativeInstallCinemaCamera')), 'Camera authority, readiness or native bridge check missing')
    print('Secondary DEX: only BrowserProbe.prepareCinemaCamera changed.')


def build(args):
    port.require(not args.output.exists(), 'Use a new path for output')
    port.require(bool(os.environ.get('PILI_DREAMPRO_KS_PASS')), 'Load the existing local signing password')
    pin(args.baseline, R46)
    pin(args.cache / 'apktool.jar', APKTOOL)
    scratch = Path(tempfile.mkdtemp(prefix='r47-bundle-', dir=args.scratch))
    print(f'Scratch: {scratch}')
    dex = compile_java(args, scratch).read_bytes()
    unsigned, aligned, signed = (scratch / name for name in ('unsigned.apk', 'aligned.apk', 'signed.apk'))
    with ZipFile(args.baseline) as old, ZipFile(unsigned, 'x') as new:
        keys = port.entries(old)
        for item in old.infolist():
            if item.filename in keys:
                new.writestr(item, dex if item.filename == port.DEX2 else old.read(item))

    zipalign = args.build_tools / 'zipalign.exe'
    signer = args.build_tools / 'lib/apksigner.jar'
    port.run(zipalign, '-P', '16', '-f', '4', unsigned, aligned)
    port.run(args.java, '-jar', signer, 'sign', '--ks', args.keystore, '--ks-key-alias', 'pilidreampro',
             '--ks-pass', 'env:PILI_DREAMPRO_KS_PASS', '--key-pass', 'env:PILI_DREAMPRO_KS_PASS',
             '--min-sdk-version', '24', '--v4-signing-enabled', 'false', '--out', signed, aligned)
    for apk in (args.baseline, signed):
        signature = port.run(args.java, '-jar', signer, 'verify', '--min-sdk-version', '29',
                             '--max-sdk-version', '29', '--verbose', '--print-certs', apk)
        port.require({'Number of signers: 1', f'Signer #1 certificate SHA-256 digest: {CERT}',
                      'Verified using v3 scheme (APK Signature Scheme v3): true'} <= set(signature.splitlines()),
                     'API 29 certificate check failed')
    port.run(zipalign, '-c', '-P', '16', '4', signed)
    print(f'16 KiB ZIP alignment; r46 and r47 single API 29 v3 certificate {CERT}.')
    with ZipFile(args.baseline) as old, ZipFile(signed) as new:
        port.require(new.testzip() is None and port.entries(new) == keys, 'Changed APK entry set or bad CRC')
        changed = {name for name in keys if old.read(name) != new.read(name)}
        port.require(changed == {port.DEX2} and new.read(port.DEX2) == dex, f'Unexpected payload changes: {changed}')
    print(f'Signed payload: only {port.DEX2} changed across {len(keys)} entries.')
    verify_host(args, scratch, signed)
    with signed.open('rb') as source, args.output.open('xb') as target:
        shutil.copyfileobj(source, target)
    print(f'{digest(args.output)}  {args.output}')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'cache', 'build-tools', 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
