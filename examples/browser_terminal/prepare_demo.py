#!/usr/bin/env python3
"""Prepare the pinned browser-only demo runtime beside a completed Qt build."""

import argparse
import gzip
import hashlib
import io
from pathlib import Path, PurePosixPath
import shutil
import tarfile
import tempfile
from urllib.request import urlopen


SDK_URL = 'https://registry.npmjs.org/@wasmer/sdk/-/sdk-0.19.1.tgz'
SDK_SHA256 = '624318b597cc9539ab3615c4aba3bc2a428916ae5d04635736cfdd3ccfd93399'
COI_URL = 'https://registry.npmjs.org/coi-serviceworker/-/coi-serviceworker-0.1.7.tgz'
COI_SHA256 = '6a546d4748e215220de923cf5dbb887104cec1aa7bb9afc2e925ba376a229616'
BASH_SHA256 = '059606d132e2e6bc1afe3b432ee64dcb1b1b059815c8bb213cf3b24798ef21e1'
COREUTILS_SHA256 = '6b2fd4494bd198f60859987608a7633f807a05147e4d8398ec061639d047ce75'
BASH_ATOM_SHA256 = '5b37a9f95fca50f55024b7fc37b786fa80024e55320266cb19936729d24c70ce'
WEBC_URL = 'https://cdn.wasmer.io/webcimages/{}.webc'


def verified_bytes(cache, name, url, expected):
    path = cache / name
    if path.exists():
        data = path.read_bytes()
    else:
        with urlopen(url, timeout=60) as response:
            data = response.read()
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f'SHA-256 mismatch: {name}')
    path.write_bytes(data)
    return data


def write_gzip(path, data):
    with path.open('wb') as output:
        with gzip.GzipFile(filename='', fileobj=output, mode='wb', compresslevel=9, mtime=0) as compressed:
            compressed.write(data)


def prepare(build, cache):
    wasm = (build / 'browser_terminal.wasm').read_bytes()
    sdk = verified_bytes(cache, 'sdk-0.19.1.tgz', SDK_URL, SDK_SHA256)
    coi = verified_bytes(cache, 'coi-serviceworker-0.1.7.tgz', COI_URL, COI_SHA256)
    bash = verified_bytes(cache, 'bash-1.0.25.webc', WEBC_URL.format(BASH_SHA256), BASH_SHA256)
    coreutils = verified_bytes(cache, 'coreutils-1.0.19.webc',
                              WEBC_URL.format(COREUTILS_SHA256), COREUTILS_SHA256)
    # This range belongs only to the hash-verified 1.0.25 WEBC artifact. Its
    # module digest also matches that artifact's manifest atom signature.
    atom = bash[1204:1204 + 1869444]
    if hashlib.sha256(atom).hexdigest() != BASH_ATOM_SHA256:
        raise ValueError('Bash atom does not match the pinned package')

    runtime = build / 'runtime'
    if runtime.exists():
        shutil.rmtree(runtime)
    runtime.mkdir()
    with tarfile.open(fileobj=io.BytesIO(sdk), mode='r:gz') as archive:
        for member in archive.getmembers():
            path = PurePosixPath(member.name)
            if not member.isfile() or path.is_absolute() or '..' in path.parts:
                continue
            if not path.parts or path.parts[0] != 'package':
                continue
            relative = Path(*path.parts[1:])
            if relative.suffix not in ('.js', '.mjs', '.wasm') and not relative.name.endswith('LICENSE'):
                continue
            target = runtime / 'wasmer' / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            data = archive.extractfile(member).read()
            if target.suffix == '.wasm':
                write_gzip(target.with_suffix('.wasm.gz'), data)
            else:
                target.write_bytes(data)
    write_gzip(runtime / 'bash.wasm.gz', atom)
    write_gzip(runtime / 'coreutils.webc.gz', coreutils)
    with tarfile.open(fileobj=io.BytesIO(coi), mode='r:gz') as archive:
        for source, target in [('package/coi-serviceworker.js', 'coi-serviceworker.js'),
                               ('package/LICENSE', 'coi-serviceworker-LICENSE.txt')]:
            member = archive.getmember(source)
            if not member.isfile():
                raise ValueError(f'Unexpected package entry: {source}')
            (build / target).write_bytes(archive.extractfile(member).read())
    (runtime / 'Bash-COPYING.txt').write_bytes((Path(__file__).resolve().parents[2] / 'LICENSE').read_bytes())
    shutil.copyfile(Path(__file__).with_name('runtime_notices.txt'), runtime / 'NOTICE.txt')
    shutil.copyfile(Path(__file__).with_name('demo_licenses.html'), build / 'licenses.html')
    shutil.copyfile(Path(__file__).resolve().parents[2] / 'LICENSE', build / 'COPYING.txt')
    write_gzip(build / 'browser_terminal.wasm.gz', wasm)
    print(f'Prepared {runtime} and browser_terminal.wasm.gz')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_directory', type=Path)
    parser.add_argument('--cache', type=Path, help='optional directory for verified upstream downloads')
    args = parser.parse_args()
    build = args.build_directory.resolve()
    if args.cache:
        args.cache.mkdir(parents=True, exist_ok=True)
        prepare(build, args.cache)
    else:
        with tempfile.TemporaryDirectory(prefix='vnm-browser-demo-') as directory:
            prepare(build, Path(directory))


if __name__ == '__main__':
    main()
