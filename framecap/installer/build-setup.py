"""Compile the per-user installer from a clean, verified portable release."""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import subprocess
import tempfile
import urllib.request
import zipfile

CN_URL = ('https://raw.githubusercontent.com/jrsoftware/issrc/is-6_7_3/'
          'Files/Languages/Unofficial/ChineseSimplified.isl')
CN_SHA256 = '9f8848fdea958a40b27f0194bed6990d49fd5d5cbebec5f9d39c95ede5bfce51'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('--iscc', default='ISCC.exe')
    parser.add_argument('--chinese', type=Path, help='Local copy of the pinned translation')
    args = parser.parse_args()
    archive = args.archive.resolve()
    match = re.fullmatch(r'Cropo-(\d+\.\d+\.\d+\.\d+)-Windows-x64\.zip', archive.name)
    if not match:
        parser.error('Expected Cropo-X.Y.Z.W-Windows-x64.zip')
    version = match[1]
    root = 'Cropo-' + version
    with tempfile.TemporaryDirectory(prefix='cropo-setup-') as directory:
        folder = Path(directory)
        with zipfile.ZipFile(archive) as source:
            seen = set()
            for name in source.namelist():
                path = PurePosixPath(name)
                key = name.casefold()
                if (len(path.parts) < 2 or path.parts[0] != root or '..' in path.parts
                        or '\\' in name or ':' in name or key in seen
                        or path.parts[1].casefold() in {'data', 'history', '.git', 'work'}
                        or path.name.casefold() in {'settings.ini', 'history.lock', 'state.json', '.env'}):
                    raise ValueError(f'Unexpected archive path {name!r}')
                seen.add(key)
            source.extractall(folder)
        payload = folder / root
        info = json.loads((payload / 'build-info.json').read_text('utf-8-sig'))
        digest = hashlib.sha256((payload / 'Cropo.exe').read_bytes()).hexdigest()
        if info['product'] != 'Cropo' or info['version'] != version or info['sha256'] != digest:
            raise ValueError('The portable metadata and executable must agree')
        for file in ('Qt6Core.dll', 'platforms/qwindows.dll', 'tools/ffmpeg.exe',
                     'tools/translate/python.exe', 'branding/cropo.ico'):
            if not (payload / file).is_file():
                raise ValueError(f'Missing runtime file {file}')
        if args.chinese:
            raw = args.chinese.read_bytes()
        else:
            with urllib.request.urlopen(CN_URL, timeout=30) as response:
                raw = response.read()
        raw = (raw.decode('utf-8-sig').replace('\r', '').rstrip() + '\n').encode('utf-8-sig')
        if hashlib.sha256(raw).hexdigest() != CN_SHA256:
            raise ValueError('Unexpected Inno Setup translation')
        language = folder / 'ChineseSimplified.isl'
        language.write_bytes(raw)
        subprocess.run([args.iscc, '/Q', f'/O{archive.parent}', f'/DPayload={payload}',
                        f'/DChineseFile={language}', str(Path(__file__).with_name('Cropo.iss'))],
                       check=True)
        target = archive.with_name(f'Cropo-{version}-Setup-x64.exe')
        if not target.is_file():
            raise RuntimeError('Installer version does not match the package')
        print(target)


if __name__ == '__main__':
    main()
