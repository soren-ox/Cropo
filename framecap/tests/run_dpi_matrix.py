"""Exercise native pins with Qt scale overrides; does not change desktop DPI."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[2]
build = root / 'work/framecap-build'
sdk = root / 'work/qt-sdk'
records = root / 'work/framecap-qa/dpi-matrix'
records.mkdir(parents=True, exist_ok=True)
(records / 'summary.json').unlink(missing_ok=True)
env = os.environ.copy()
env['PATH'] = str(sdk / '6.8.3/mingw_64/bin') + os.pathsep + str(sdk / 'Tools/mingw1310_64/bin') + os.pathsep + env['PATH']
results = []
for scale in ('1', '1.25', '1.5', '2'):
    target = records / scale
    target.mkdir(exist_ok=True)
    env['QT_SCALE_FACTOR'] = scale
    env['FRAMECAP_QA_ARTIFACTS'] = str(target)
    completed = subprocess.run([str(build / 'stageb_tests.exe'), '-o', str(target / 'tests.txt') + ',txt',
                               '-o', str(target / 'tests.xml') + ',junitxml'], env=env, timeout=85)
    suite = ET.parse(target / 'tests.xml').getroot()
    counts = {key: int(suite.get(key, '0')) for key in ('tests', 'failures', 'errors', 'skipped')}
    if completed.returncode or any(counts[k] for k in ('failures', 'errors', 'skipped')):
        print((target / 'tests.txt').read_text(encoding='utf-8', errors='replace'))
        raise RuntimeError(f'Scale {scale} failed: {counts}')
    env['FRAMECAP_PERF_REPORT'] = str(target / 'stagec-performance.json')
    c_run = subprocess.run([str(build / 'stagec_tests.exe'), '-o', str(target / 'stagec-tests.txt')+',txt',
                           '-o',str(target / 'stagec-tests.xml')+',junitxml'], env=env, timeout=85)
    c_suite = ET.parse(target / 'stagec-tests.xml').getroot()
    c_counts = {key:int(c_suite.get(key,'0')) for key in ('tests','failures','errors','skipped')}
    if c_run.returncode or any(c_counts[k] for k in ('failures','errors','skipped')):
        print((target / 'stagec-tests.txt').read_text(encoding='utf-8',errors='replace'))
        raise RuntimeError(f'Editor scale {scale} failed: {c_counts}')
    result = {'qt_scale_override': scale, **counts, 'editor_suite':c_counts,
              'environment': json.loads((target / 'stageb-environment.json').read_text(encoding='utf-8'))}
    results.append(result)
    print(json.dumps(result), flush=True)
(records / 'summary.json').write_text(json.dumps({'qt_overrides_not_hardware_dpi_changes': True,
    'application_sha256': hashlib.sha256((build / 'Cropo.exe').read_bytes()).hexdigest(),
    'test_executable_sha256': hashlib.sha256((build / 'stageb_tests.exe').read_bytes()).hexdigest(),
    'editor_test_sha256': hashlib.sha256((build / 'stagec_tests.exe').read_bytes()).hexdigest(),
    'runs': results}, indent=2), encoding='utf-8')
