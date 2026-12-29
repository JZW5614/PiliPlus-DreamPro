"""Build the picker controls update over the verified Dream Pro r55 APK."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import tempfile
from zipfile import ZipFile


R55 = '376B7ADD696A5E91A8DF39B8DCED5E1DEEE787695AAC440953A06E7543FDD65D'
CERT = 'e62f4f482a37e6b3f6b1a10566b2540edc8869ba766805ca077377b3813ad3b3'


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest().upper()


def compile_java(args, scratch, *, extra_stubs=()):
    import package_probe as port
    from build_r46 import PROBE

    source = port.HERE
    classes, dex = scratch / 'java', scratch / 'dex'
    classes.mkdir()
    dex.mkdir()
    android = args.cache / 'android.jar'
    port.run(args.java.with_name('javac.exe'), '--release', '8', '-encoding', 'UTF-8',
             '-classpath', android, '-d', classes,
             *(source / name for name in (
                 'BrowserProbe.java', 'BrowserRoute.java', 'BrowserHandoff.java', 'CinemaDepth.java',
                 'stubs/com/example/piliplus/vr/VrState.java', 'stubs/org/tensorflow/lite/Interpreter.java',
                 *extra_stubs)))
    port.run(args.java, '-cp', args.build_tools / 'lib/d8.jar', 'com.android.tools.r8.D8',
             '--release', '--min-api', '29', '--lib', android, '--classpath', classes,
             '--output', dex, *sorted((classes / PROBE).glob('BrowserProbe*.class')),
             classes / PROBE / 'BrowserHandoff.class', classes / PROBE / 'CinemaDepth.class')
    return dex / 'classes.dex'


def build(args):
    import package_probe as port
    from build_r46 import compile_native, pin, LOADER

    port.require(not args.output.exists(), 'Use a new output path')
    port.require(digest(args.baseline) == R55, 'r55 baseline hash mismatch')
    port.require(bool(os.environ.get('PILI_DREAMPRO_KS_PASS')), 'Load the existing local signing password')
    print(f'Baseline SHA-256 {R55}')
    print(f'AOT SHA-256 {digest(args.aot)}')
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    scratch = Path(tempfile.mkdtemp(prefix='r56-bundle-', dir=args.scratch))
    native = compile_native(args, scratch)
    secondary = compile_java(args, scratch)
    unsigned, aligned, signed = (scratch / name for name in ('unsigned.apk', 'aligned.apk', 'signed.apk'))
    with ZipFile(args.baseline) as original, ZipFile(unsigned, 'x') as output:
        payload = port.flutter_payload(original, args.aot)
        port.require(set(payload) == {port.AOT}, 'Unexpected Flutter asset updates')
        payload[port.NATIVE] = native.read_bytes()
        payload[port.DEX2] = secondary.read_bytes()
        keys = port.entries(original)
        for item in original.infolist():
            name = item.filename
            if name in keys:
                output.writestr(item, payload[name] if name in payload else original.read(item))

    zipalign = args.build_tools / 'zipalign.exe'
    signer = args.build_tools / 'lib/apksigner.jar'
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
    print(f'16 KiB ZIP alignment; single API 29 v3 certificate {CERT}.')
    with ZipFile(args.baseline) as original, ZipFile(signed) as candidate:
        port.require(candidate.testzip() is None and port.entries(candidate) == keys, 'Invalid APK entry set or CRC')
        changed = {name for name in keys if original.read(name) != candidate.read(name)}
        port.require(changed == payload.keys() and all(candidate.read(name) == payload[name] for name in changed),
                     f'Unexpected signed payload changes: {changed}')
    print(f'Signed payload changes across {len(keys)} entries:', *sorted(changed), sep='\n  ')
    with signed.open('rb') as source, args.output.open('xb') as target:
        shutil.copyfileobj(source, target)
    print(f'{digest(args.output)}  {args.output}')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools',
                 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
