"""Qt scale coverage without SendInput or changing system DPI."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[2]
build = root / 'work/framecap-build'
qa = root / 'work/framecap-qa/stageE/ui-matrix'
qa.mkdir(parents=True, exist_ok=True)
(qa / 'summary.json').unlink(missing_ok=True)
env = os.environ.copy()
env['PATH'] = os.pathsep.join([str(root / 'work/qt-sdk/6.8.3/mingw_64/bin'),
    str(root / 'work/qt-sdk/Tools/mingw1310_64/bin'), env['PATH']])
runs = []
for scale in ('1', '1.25', '1.5', '2'):
    target = qa / scale
    target.mkdir(exist_ok=True)
    env['QT_SCALE_FACTOR'] = scale
    env['FRAMECAP_QA_ARTIFACTS'] = str(target)
    env['FRAMECAP_PERF_REPORT'] = str(target / 'stagec-performance.json')
    counts = {}
    for name, cases in (
        ('stagec', []), ('surfaces', []), ('refine', []), ('glass', []),
        ('stagee', ['automaticClickTabManualDragAndDisable', 'recordingSelectionKeepsOnlyStartCancelAndDimensions', 'magnifierHasNoGreenCrosshair', 'renderEnhancementUiEvidence']),
        ('staged', ['controllerRestartRestoresPinsAndClosedPinsStayClosed',
                    'topmostMenuHasCleanActionTextAndStillToggles', 'historyUiEvidence'])):
        result = subprocess.run([str(build / (name + '_tests.exe')), *cases,
            '-o', str(target / (name + '-tests.txt')) + ',txt',
            '-o', str(target / (name + '-tests.xml')) + ',junitxml'], env=env, timeout=90)
        suite = ET.parse(target / (name + '-tests.xml')).getroot()
        counts[name] = {k: int(suite.get(k, '0')) for k in ('tests', 'failures', 'errors', 'skipped')}
        if result.returncode or any(counts[name][k] for k in ('failures', 'errors', 'skipped')):
            print((target / (name + '-tests.txt')).read_text(encoding='utf-8', errors='replace'))
            raise RuntimeError(f'Scale {scale}, {name} failed')
    runs.append({'qt_scale_override': scale, 'suites': counts})
    print(json.dumps(runs[-1]), flush=True)
def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()
(qa / 'summary.json').write_text(json.dumps({'physical_input_automated': False,
    'qt_overrides_not_hardware_dpi_changes': True,
    'application_sha256': sha(build / 'Cropo.exe'),
    'test_sha256': {name: sha(build / (name + '_tests.exe')) for name in ('stagec', 'surfaces', 'staged', 'stagee', 'refine', 'glass')},
    'runs': runs}, indent=2), encoding='utf-8')
