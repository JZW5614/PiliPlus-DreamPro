"""Build the Dream Pro r62 cinema and search input update over r61."""
import argparse
from pathlib import Path
import re
import tempfile
from zipfile import ZipFile

from build_r46 import LOADER, compile_native, pin
from build_r57 import digest, pack_and_sign
import package_probe as port


R61 = '85CD65005775A847BB2288A438284BDEA6534BBE24D794C0B4157E3627313F39'
PINYIN_SOURCE = '408700F28A56091FA07F3B849A0F134FBFC71E6B2AE9B3F52973A5B076F599FF'
HERE = Path(__file__).resolve().parent


def build_dictionary(source):
    pin(source, PINYIN_SOURCE)
    words_by_spelling = {}
    for line in source.read_text(encoding='utf-16').splitlines():
        if not line.strip():
            continue
        word, frequency, gbk, *syllables = line.split()
        spelling = ''.join(syllables)
        if not re.fullmatch('[a-z]+', spelling):
            continue
        # Prefer the standard entries used by the original decoder.
        terms = words_by_spelling.setdefault(spelling, {})
        rank = (gbk == '0', float(frequency))
        terms[word] = max(terms.get(word, rank), rank)
    lines = ['# Converted and ranked from Android Open Source Project PinyinIME.']
    for spelling, terms in sorted(words_by_spelling.items()):
        ranked = sorted(terms, key=terms.get, reverse=True)
        lines.append('\t'.join([spelling, *ranked]))
    print(f'Pinyin dictionary: {len(words_by_spelling)} spellings')
    return ('\n'.join(lines) + '\n').encode()


def build(args):
    pin(args.baseline, R61)
    print(f'AOT SHA-256 {digest(args.aot)}')
    pin(args.cache / 'libopenxr_loader.so', LOADER)
    print(f'Android compile jar SHA-256 {digest(args.cache / "android.jar")}')
    assets = {
        port.ASSET_PREFIX + 'dreampro/pinyin.tsv': build_dictionary(args.pinyin_source),
        port.ASSET_PREFIX + 'dreampro/pinyin-NOTICE.txt': (HERE / 'pinyin-NOTICE.txt').read_bytes(),
    }
    with tempfile.TemporaryDirectory(prefix='r62-host-', dir=args.scratch) as directory:
        scratch = Path(directory)
        native = compile_native(args, scratch)
        print(f'Native SHA-256 {digest(native)}')
        with ZipFile(args.baseline) as original:
            payload = port.flutter_payload(original, args.aot)
        port.require(set(payload) == {port.AOT}, 'Expected exactly one Flutter AOT update')
        payload[port.NATIVE] = native.read_bytes()
        pack_and_sign(args, payload, 'r62-bundle-', added_assets=assets)


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    for name in ('baseline', 'aot', 'cache', 'headers', 'ndk', 'build-tools', 'java',
                 'keystore', 'scratch', 'output', 'pinyin-source'):
        cli.add_argument('--' + name, type=lambda path: Path(path).resolve(), required=True)
    build(cli.parse_args())
