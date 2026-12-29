"""Build the Dream Pro scene update over the verified r45 APK."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import tempfile
from zipfile import ZipFile

import package_probe as port


R45 = 'DD3F80E78A8FBAC65B0F67C59A2C0F8A6C170154F8AD6ABE436ADF78BA065ABD'
APKTOOL = 'C0350ABBAB5314248DFE2EE0C907DEF4EDD14F6FAEF1F5D372D3D4ABD28F0431'
MANIFEST = '92E508D22EF71B6D756A9D3346207FDE86AAF6C27C9BFB92CCB481B8CD2B0AF4'
LOADER = '547BC81D961B6830C6E2E6D19FB417CF583EBCBA0819BB26F84D9FBABF8ACB97'
CERT = 'e62f4f482a37e6b3f6b1a10566b2540edc8869ba766805ca077377b3813ad3b3'
CAMERA = 'android.permission.CAMERA'
PROBE = 'com/example/piliplus/browserprobe/'


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest().upper()


def pin(path, sha):
    port.require(digest(path) == sha, f'Input hash mismatch: {path}')
    print(f'{sha}  {path}')


def commands(args, scratch):
    frames = scratch / 'framework'
    shutil.copytree(args.cache / 'framework', frames)

    def apktool(operation, *options):
        return port.run(args.java, f'-Djava.io.tmpdir={scratch}', '-jar', args.cache / 'apktool.jar',
                        operation, '-p', frames, *options)

    return apktool


def assemble(args, scratch, apktool):
    base = args.cache / 'project'
    stage = scratch / 'assembly'
    stage.mkdir()
    source_path = port.HERE
    for name in ('res', 'unknown'):
        shutil.copytree(base / name, stage / name)
    shutil.copyfile(base / 'apktool.yml', stage / 'apktool.yml')
    xml = (base / port.MANIFEST).read_text(encoding='utf-8')
    port.require(CAMERA not in xml, 'Camera permission already present in r45 manifest source')
    insertion = '    <uses-permission android:name="android.permission.INTERNET" />'
    if insertion not in xml:
        insertion = '    <uses-permission android:name="android.permission.INTERNET" />'.replace(' />', '/>')
    manifest = port.once(xml, insertion, f'{insertion}\n    <uses-permission android:name="{CAMERA}" />')
    (stage / port.MANIFEST).write_text(manifest, encoding='utf-8', newline='\n')
    baseline = scratch / 'r45-decoded'
    print(apktool('d', '-r', '-o', baseline, args.baseline))
    shutil.copytree(baseline / 'smali', stage / 'smali')
    shutil.copyfile(source_path / 'BrowserRoute.smali', stage / 'smali' / port.ROUTE)
    compiled = scratch / 'manifest-and-dex.apk'
    print(apktool('b', '-o', compiled, stage))
    return baseline, compiled


def compile_native(args, scratch):
    source = port.HERE
    tools = args.ndk / 'toolchains/llvm/prebuilt/windows-x86_64/bin'
    library = scratch / 'libdreampro-browser.so'
    port.run(tools / 'clang++.exe', '--target=aarch64-linux-android29', '-std=c++17', '-O2', '-DNDEBUG',
             '-Wall', '-Wextra', '-Wno-missing-field-initializers', '-Werror', '-fPIC', '-shared',
             '-fvisibility=hidden', '-static-libstdc++', '-Wl,--exclude-libs,ALL', '-Wl,--no-undefined',
             '-Wl,-soname,libdreampro-browser.so', '-I', args.headers, source / 'browser_xr.cpp',
             source / 'sxr/player_sxr.cpp', args.cache / 'libopenxr_loader.so',
             '-llog', '-lEGL', '-lGLESv3', '-lvulkan', '-ldl', '-o', library)
    port.run(tools / 'llvm-strip.exe', '--strip-unneeded', library)
    symbols = port.run(tools / 'llvm-nm.exe', '-D', '--defined-only', library)
    port.require(set(re.findall(r'\bJava_\w+', symbols)) == {
        'Java_com_example_piliplus_browserprobe_BrowserProbe_nativeRun',
        'Java_com_example_piliplus_browserprobe_BrowserProbe_nativeInstallCinemaSxr',
    }, 'Unexpected JNI exports')
    elf = port.run(tools / 'llvm-readelf.exe', '-h', '-d', library)
    port.require(re.search(r'Machine:\s+AArch64', elf) and '[libvulkan.so]' in elf, 'Expected AArch64 GLES/SXR JNI')
    return library


def compile_host(args, scratch):
    return compile_native(args, scratch), compile_java(args, scratch)


def compile_java(args, scratch):
    source = port.HERE
    classes, dex = scratch / 'java', scratch / 'dex'
    classes.mkdir()
    dex.mkdir()
    android_jar = args.cache / 'android.jar'
    port.run(args.java.with_name('javac.exe'), '-J-Duser.language=en', '--release', '8', '-encoding', 'UTF-8',
             '-classpath', android_jar, '-d', classes,
             *(source / name for name in ('BrowserProbe.java', 'BrowserRoute.java', 'BrowserHandoff.java',
                                           'stubs/com/example/piliplus/vr/VrState.java')))
    port.run(args.java, '-cp', args.build_tools / 'lib/d8.jar', 'com.android.tools.r8.D8',
             '--release', '--min-api', '29', '--lib', android_jar, '--output', dex,
             *(classes / PROBE / (name + '.class') for name in ('BrowserProbe', 'BrowserProbe$BrowserProbeMove',
                                                                'BrowserHandoff')))
    print('Java host compiled.')
    return dex / 'classes.dex'


def verify_manifest(args, candidate):
    aapt = args.build_tools / 'aapt.exe'
    before = re.sub(r' \(line=\d+\)', '', port.tree(aapt, args.baseline))
    after = re.sub(r' \(line=\d+\)', '', port.tree(aapt, candidate))
    after, count = re.subn(r'(?m)^    E: uses-permission\n      A: android:name\(0x01010003\)="android\.permission\.CAMERA"[^\n]*\n',
                          '', after)
    port.require(count == 1 and before == after, 'Manifest delta must only add CAMERA')
    print('Manifest: only Android CAMERA permission added.')


def verify_dex(args, scratch, apktool, before, candidate):
    after = scratch / 'r46-decoded'
    print(apktool('d', '-r', '-o', after, candidate))
    old_primary = before / 'smali'
    new_primary = after / 'smali'
    old_paths = {file.relative_to(old_primary) for file in old_primary.rglob('*.smali')}
    new_paths = {file.relative_to(new_primary) for file in new_primary.rglob('*.smali')}
    port.require(old_paths == new_paths, 'Primary DEX class set differs')
    modified = {rel for rel in old_paths if (old_primary / rel).read_bytes() != (new_primary / rel).read_bytes()}
    port.require(modified == {port.ROUTE}, f'Unexpected primary DEX changes: {modified}')
    old_bridge = port.methods((old_primary / port.ROUTE).read_text(encoding='utf-8'))
    new_bridge = port.methods((new_primary / port.ROUTE).read_text(encoding='utf-8'))
    status = 'public static sendCinemaSceneUnavailable(Ljava/lang/Object;)V'
    port.require('dreampro/cinema_scene/unavailable' in new_bridge.pop(status) and new_bridge == old_bridge,
                 'Primary DEX route changed outside the scene status callback')
    secondary = after / 'smali_classes2'
    probe = (secondary / PROBE / 'BrowserProbe.smali').read_text(encoding='utf-8')
    port.require(all(marker in probe for marker in ('"dreampro/cinema_scene/"', 'prepareCinemaCamera()I',
                  'nativeInstallCinemaCamera(Ljava/lang/Class;Ljava/lang/String;)Z', 'onCinemaCameraFailed()V')),
                 'Scene bridge missing in packaged Java')
    handoff = Path(PROBE) / 'BrowserHandoff.smali'
    port.require((secondary / handoff).read_bytes() == (before / 'smali_classes2' / handoff).read_bytes(),
                 'Existing XR ownership coordinator changed')
    print('DEX: only scene callback added to primary; r45 FlutterView and legacy player bytes preserved.')


def build(args):
    port.require(not args.output.exists() and str(args.output).isascii(), 'Use a new ASCII path for output')
    port.require(bool(os.environ.get('PILI_DREAMPRO_KS_PASS')), 'Load the existing local signing password')
    pin(args.baseline, R45)
    pin(args.cache / 'apktool.jar', APKTOOL)
    pin(args.cache / 'project/AndroidManifest.xml', MANIFEST)
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    scratch = Path(tempfile.mkdtemp(prefix='r46-bundle-', dir=args.scratch))
    print(f'Scratch: {scratch}')
    library, secondary = compile_host(args, scratch)
    apktool = commands(args, scratch)
    baseline, compiled = assemble(args, scratch, apktool)
    unsigned, aligned, signed = (scratch / name for name in ('unsigned.apk', 'aligned.apk', 'signed.apk'))
    with ZipFile(args.baseline) as old, ZipFile(compiled) as built, ZipFile(unsigned, 'x') as new:
        payload = port.flutter_payload(old, args.aot)
        payload.update({'classes.dex': built.read('classes.dex'), port.MANIFEST: built.read(port.MANIFEST),
                        port.NATIVE: library.read_bytes(), port.DEX2: secondary.read_bytes()})
        keys = port.entries(old)
        for item in old.infolist():
            if item.filename in keys:
                data = payload[item.filename] if item.filename in payload else old.read(item)
                new.writestr(item, data)
    zipalign = args.build_tools / 'zipalign.exe'
    apksigner = args.build_tools / 'lib/apksigner.jar'
    port.run(zipalign, '-P', '16', '-f', '4', unsigned, aligned)
    port.run(args.java, '-jar', apksigner, 'sign', '--ks', args.keystore, '--ks-key-alias', 'pilidreampro',
             '--ks-pass', 'env:PILI_DREAMPRO_KS_PASS', '--key-pass', 'env:PILI_DREAMPRO_KS_PASS',
             '--min-sdk-version', '24', '--v4-signing-enabled', 'false', '--out', signed, aligned)
    for apk in (args.baseline, signed):
        signature = port.run(args.java, '-jar', apksigner, 'verify', '--min-sdk-version', '29',
                             '--max-sdk-version', '29', '--verbose', '--print-certs', apk)
        port.require({'Number of signers: 1', f'Signer #1 certificate SHA-256 digest: {CERT}',
                      'Verified using v3 scheme (APK Signature Scheme v3): true'} <= set(signature.splitlines()),
                     'API 29 certificate check failed')
    port.run(zipalign, '-c', '-P', '16', '4', signed)
    print(f'16 KiB ZIP alignment; r45 and r46 single API 29 v3 certificate {CERT}.')
    with ZipFile(args.baseline) as old, ZipFile(signed) as new:
        port.require(new.testzip() is None and port.entries(new) == keys, 'Changed APK entry set or bad CRC')
        changed = {name for name in keys if old.read(name) != new.read(name)}
        port.require(changed == payload.keys() and all(new.read(name) == data for name, data in payload.items()),
                     f'Unexpected signed payload changes: {changed}')
        print('Signed payload changes:', *sorted(changed), sep='\n  ')
    verify_manifest(args, signed)
    verify_dex(args, scratch, apktool, baseline, signed)
    with signed.open('rb') as source, args.output.open('xb') as destination:
        shutil.copyfileobj(source, destination)
    print(f'{digest(args.output)}  {args.output}')


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'cache', 'aot', 'build-tools', 'ndk', 'headers', 'java', 'keystore', 'scratch', 'output'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
