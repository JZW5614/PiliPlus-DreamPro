"""Restore locked dependencies without Git smart HTTP."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import io
import json
from pathlib import Path
import tarfile
import time
from urllib.request import urlopen
import zipfile

import yaml


def fetch(url):
    for delay in (0, 1, 2, 4, 8):
        time.sleep(delay)
        try:
            with urlopen(url, timeout=15) as response:
                return response.read()
        except OSError as exc:
            error = exc
    raise RuntimeError(f'{url}: {error}')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('project', type=Path)
    parser.add_argument('cache', type=Path)
    args = parser.parse_args()
    cache = args.cache.resolve()
    dependencies = yaml.safe_load((args.project / 'pubspec.lock').read_text(encoding='utf-8'))['packages']
    git = {}
    overrides = {}
    for name, spec in dependencies.items():
        if spec['source'] == 'git':
            info = spec['description']
            repo = info['url'].removeprefix('https://github.com/').removesuffix('.git')
            ref = info['resolved-ref']
            target = cache / 'locked-git' / repo / ref
            git[repo, ref] = target
            overrides[name] = {'path': str(target / info['path'])}

    def restore_hosted(name, spec):
        info = spec['description']
        sha = info['sha256']
        assert info['url'] == 'https://pub.dev'
        archive = f'{name}-{spec["version"]}'
        path = cache / 'hosted/pub.dev' / archive
        sha_path = cache / 'hosted-hashes/pub.dev' / f'{archive}.sha256'
        if not ((path / 'pubspec.yaml').is_file() and sha_path.is_file() and sha_path.read_text() == sha):
            data = fetch(f'https://pub.dev/api/archives/{archive}.tar.gz')
            assert hashlib.sha256(data).hexdigest() == sha, archive
            path.mkdir(parents=True, exist_ok=True)
            with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as arc:
                arc.extractall(path, filter='data')
            sha_path.parent.mkdir(parents=True, exist_ok=True)
            sha_path.write_text(sha, encoding='ascii')
        print(f'hosted {archive}', flush=True)

    def restore_git(repo, ref, target):
        fingerprint = target / '.archive-sha256'
        if not fingerprint.is_file():
            data = fetch(f'https://codeload.github.com/{repo}/zip/{ref}')
            prefix = f'{repo.split("/")[1]}-{ref}/'
            with zipfile.ZipFile(io.BytesIO(data)) as arc:
                for item in arc.infolist():
                    assert item.filename.startswith(prefix), item.filename
                    path = (target / item.filename.removeprefix(prefix)).resolve()
                    assert path.is_relative_to(target), item.filename
                    if item.is_dir():
                        path.mkdir(parents=True, exist_ok=True)
                    else:
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_bytes(arc.read(item))
            fingerprint.write_text(hashlib.sha256(data).hexdigest(), encoding='ascii')
        print(f'git {repo}@{ref} {fingerprint.read_text()}', flush=True)

    with ThreadPoolExecutor(max_workers=16) as pool:
        tasks = [pool.submit(restore_git, repo, ref, target) for (repo, ref), target in git.items()]
        tasks += [pool.submit(restore_hosted, name, spec) for name, spec in dependencies.items() if spec['source'] == 'hosted']
        for task in tasks:
            task.result()

    for name, spec in overrides.items():
        path = Path(spec['path']) / 'pubspec.yaml'
        actual = yaml.safe_load(path.read_text(encoding='utf-8'))
        assert actual['name'] == name and str(actual['version']) == dependencies[name]['version'], path
    output = args.project / 'pubspec_overrides.yaml'
    assert not output.exists(), output
    output.write_text(json.dumps({'dependency_overrides': overrides}, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
