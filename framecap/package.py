"""Create formal Stage E archives only after every release gate passes."""
import hashlib
import json
from pathlib import Path
import shutil
import xml.etree.ElementTree as ET
import zipfile

source = Path(__file__).resolve().parent
workspace = source.parent
outputs = workspace / 'outputs'
release = outputs / 'cropo-0.5.9.1-stageE'
build = workspace / 'work/framecap-build'
qa = workspace / 'work/framecap-qa'
dqa = qa / 'stageE'

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def load(path):
    return json.loads(path.read_text(encoding='utf-8'))

def write(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False)+'\n', encoding='utf-8')

def check(ok, message):
    if not ok:
        raise RuntimeError(message)

def main():
    app_hash = sha(build / 'Cropo.exe')
    check(app_hash == sha(release / 'Cropo.exe'), 'Deployed executable differs from build')
    build_info = load(build / 'build-info.json')
    check(build_info.get('sha256') == app_hash, 'Build metadata does not match the executable')
    shutil.copy2(build / 'build-info.json', release / 'build-info.json')
    backend=load(source/'licenses/ffmpeg/origin.json')
    check(sha(release/'tools/ffmpeg.exe') == backend['executable_sha256'], 'Recording backend differs from reviewed build')
    suites = []
    for name in ('stagea', 'stageb', 'stagec', 'staged', 'stagee', 'surfaces', 'glass', 'refine'):
        path = build / (name+'-tests.xml')
        suite = ET.parse(path).getroot()
        check(path.stat().st_mtime >= max((build/'Cropo.exe').stat().st_mtime,
            (build/(name+'_tests.exe')).stat().st_mtime), name+' results predate current build')
        check(all(int(suite.get(k, '0')) == 0 for k in ('failures', 'errors', 'skipped')),
            name+' has failures, errors or skips')
        suites.append({'name': name, 'tests': int(suite.get('tests'))})
    # The original matrix includes Stage B real pointer/keyboard interactions.
    matrix = load(qa / 'dpi-matrix/summary.json')
    check(matrix.get('application_sha256') == app_hash
        and matrix.get('test_executable_sha256') == sha(build/'stageb_tests.exe')
        and matrix.get('editor_test_sha256') == sha(build/'stagec_tests.exe')
        and len(matrix.get('runs', [])) == 4, 'Desktop scale matrix does not match build')
    for run in matrix['runs']:
        check(all(run[k] == 0 and run['editor_suite'][k] == 0 for k in ('errors', 'failures', 'skipped')),
            'Desktop scale matrix failed')
    ui = load(dqa / 'ui-matrix/summary.json')
    check(ui.get('application_sha256') == app_hash and len(ui.get('runs', [])) == 4,
        'Stage E UI scale matrix does not match build')
    for name in ('stagec', 'staged', 'stagee', 'surfaces', 'refine', 'glass'):
        check(ui['test_sha256'][name] == sha(build/(name+'_tests.exe')), 'UI matrix test binary changed')
    for run in ui['runs']:
        for suite in run['suites'].values():
            check(all(suite[k] == 0 for k in ('failures', 'errors', 'skipped')), 'UI matrix failed')
    smoke = load(dqa / 'portable/packaged-smoke-series.json')['runs']
    check(len(smoke) == 5 and all(r.get('application_sha256') == app_hash
        and r.get('packaged_process_started') and r.get('ipc_quit_exit_code') == 0
        and r.get('resident_exit_code') == 0 for r in smoke), 'Five portable smoke checks required')
    restart = load(dqa / 'portable/history-restart.json')
    check(restart.get('application_sha256') == app_hash and len(restart.get('runs', [])) == 2
        and all(r.get('exit_code') == 0 and r.get('document_hashes_and_groups_preserved')
        and len(r.get('restored_windows', [])) == 2 for r in restart['runs']), 'Portable history restart checks required')
    hotkey = load(dqa / 'portable/packaged-hotkey.json')
    check(hotkey.get('passed') and hotkey.get('real_f2_enter_escape_cycles') == 3
        and hotkey.get('application_sha256') == app_hash, 'Current packaged real hotkey checks required')
    acceptance = load(dqa / 'stagee-acceptance.json')
    check(acceptance.get('version') == '0.5.9.1' and acceptance.get('application_sha256') == app_hash
        and not acceptance.get('pending'), 'Stage E acceptance has pending items or mismatched build')

    for name in ('README.md', 'THIRD_PARTY.md', '验收报告.md'):
        shutil.copy2(source/name, release/name)
    shutil.copytree(source/'licenses', release/'licenses', dirs_exist_ok=True)
    shutil.copy2(source/'resources/qt.conf', release/'qt.conf')
    records = release/'validation'
    records.mkdir(exist_ok=True)
    shutil.copytree(dqa, records/'stageE', dirs_exist_ok=True)
    shutil.copytree(qa/'dpi-matrix', records/'desktop-dpi-matrix', dirs_exist_ok=True)
    for name in ('stagea', 'stageb', 'stagec', 'staged', 'stagee', 'surfaces', 'glass', 'refine'):
        for ext in ('txt', 'xml'):
            shutil.copy2(build/(name+'-tests.'+ext), records/(name+'-tests.'+ext))
    write(records/'summary.json', {'application_sha256': app_hash, 'suites': suites,
        'qt_scale_overrides_not_mixed_dpi_hardware': True})
    allowed_names = {'Cropo.exe', 'build-info.json', 'qt.conf', 'README.md', 'THIRD_PARTY.md', '验收报告.md',
        'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Network.dll', 'Qt6Concurrent.dll',
        'libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll'}
    allowed_dirs = {'platforms', 'styles', 'imageformats', 'generic', 'networkinformation', 'tls', 'licenses', 'validation', 'tools', 'branding'}
    runtime = sorted(p for p in release.rglob('*') if p.is_file()
        and (p.relative_to(release).parts[0] in allowed_dirs or p.name in allowed_names)
        and not any(part in {'data', 'history', '__pycache__'} for part in p.relative_to(release).parts)
        and p.name not in {'settings.ini', 'smoke-settings.ini'})
    sources = sorted(p for p in source.rglob('*') if p.is_file()
        and not any(part in {'data', 'history', '__pycache__', '.git'} for part in p.relative_to(source).parts)
        and p.name != 'manifest.json' and p.suffix != '.pyc')
    archives = []
    for directory, files, suffix in ((release, runtime, ''), (source, sources, '-source')):
        write(directory/'manifest.json', {'product': 'Cropo', 'version': '0.5.9.1', 'stage': 'E',
            'gitCommit': build_info.get('gitCommit'),
            'files': [{'path': p.relative_to(directory).as_posix(), 'bytes': p.stat().st_size, 'sha256': sha(p)} for p in files]})
        files = files + [directory/'manifest.json']
        target = outputs/('cropo-0.5.9.1-stageE'+suffix+'.zip')
        with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED, compresslevel=7) as zf:
            for path in files:
                zf.write(path, (Path(directory.name)/path.relative_to(directory)).as_posix())
        with zipfile.ZipFile(target) as zf:
            check(zf.testzip() is None, 'ZIP CRC failure')
            for path in files:
                entry = (Path(directory.name)/path.relative_to(directory)).as_posix()
                check(hashlib.sha256(zf.read(entry)).hexdigest() == sha(path), 'ZIP file hash mismatch')
        archives.append({'path': target.name, 'bytes': target.stat().st_size, 'sha256': sha(target)})
    write(outputs/'cropo-0.5.9.1-stageE-delivery.json', {'archives': archives})
    (outputs/'cropo-0.5.9.1-stageE-SHA256.txt').write_text(
        ''.join(item['sha256']+'  '+item['path']+'\n' for item in archives), encoding='utf-8')
    print(json.dumps(archives, indent=2))

if __name__ == '__main__':
    main()
