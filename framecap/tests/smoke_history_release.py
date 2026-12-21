"""Verify the deployed executable restores synthetic pins across real processes."""
import ctypes as C
from ctypes import wintypes as W
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import uuid

root = Path(__file__).resolve().parents[2]
exe = root / 'outputs/cropo-0.5.9.1-stageE/Cropo.exe'
qa = root / 'work/framecap-qa/stageE/portable'
qa.mkdir(parents=True, exist_ok=True)
env = {k: v for k, v in os.environ.items() if not k.upper().startswith(('QT_', 'QML'))}
windows = env.get('SYSTEMROOT', r'C:\Windows')
env['PATH'] = os.pathsep.join([str(exe.parent), str(Path(windows) / 'System32'), windows])
u = C.WinDLL('user32')
u.SetProcessDpiAwarenessContext.argtypes = [C.c_void_p]
assert u.SetProcessDpiAwarenessContext(C.c_void_p(-4)), 'Physical HWND measurement requires per-monitor DPI awareness'
callback = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
u.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
u.GetClassNameW.argtypes = [W.HWND, W.LPWSTR, C.c_int]
u.GetWindowRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
u.GetWindowLongPtrW.argtypes = [W.HWND, C.c_int]
u.GetWindowLongPtrW.restype = C.c_ssize_t
u.EnumWindows.argtypes = [callback, W.LPARAM]
def pins(pid):
    found = []
    @callback
    def visit(hwnd, _):
        owner = W.DWORD()
        u.GetWindowThreadProcessId(hwnd, C.byref(owner))
        if owner.value == pid:
            cls = C.create_unicode_buffer(256)
            u.GetClassNameW(hwnd, cls, 256)
            if cls.value.startswith('Framecap.PhysicalPin.'):
                rect = W.RECT()
                assert u.GetWindowRect(hwnd, C.byref(rect))
                flags = u.GetWindowLongPtrW(hwnd, -20)
                found.append({'position': [rect.left, rect.top],
                    'size': [rect.right-rect.left, rect.bottom-rect.top],
                    'topmost': bool(flags & 8), 'passthrough': bool(flags & 32)})
        return True
    u.EnumWindows(visit, 0)
    return sorted(found, key=lambda p: p['position'])

with tempfile.TemporaryDirectory(prefix='framecap-d-restart-') as directory:
    folder = Path(directory)
    config = folder / 'settings.ini'
    config.write_text('[General]\nhotkey=Ctrl+Shift+F20\n', encoding='utf-8')
    seed_env = env.copy()
    seed_env['PATH'] = os.pathsep.join([str(root / 'work/qt-sdk/6.8.3/mingw_64/bin'),
        str(root / 'work/qt-sdk/Tools/mingw1310_64/bin'), seed_env['PATH']])
    subprocess.run([str(root / 'work/framecap-build/staged_tests.exe'), '--seed-portable-history',
        str(folder / 'history')], env=seed_env, check=True, timeout=20)
    initial = json.loads((folder / 'history/state.json').read_text(encoding='utf-8'))
    for p,value in zip(initial['pins'],(0.35,0.8)):p['opacity']=value
    (folder/'history/state.json').write_text(json.dumps(initial),encoding='utf-8')
    documents = {e['id']: e['document'] for e in initial['entries']}
    expected = sorted([{'position': p['position'],
        'size': [round(next(e for e in initial['entries'] if e['id']==p['documentId'])[key]*p['zoom']) for key in ('width', 'height')],
        'topmost': p['topmost'], 'passthrough': False} for p in initial['pins']], key=lambda p: p['position'])
    runs = []
    for _ in range(2):
        identity = 'qa-history-' + uuid.uuid4().hex
        process = subprocess.Popen([str(exe), '--resident', '--settings', str(config), '--identity', identity], cwd=exe.parent, env=env)
        try:
            deadline = time.monotonic()+30
            while True:
                assert process.poll() is None, f'Resident exited {process.returncode}'
                actual = pins(process.pid)
                if actual == expected:
                    break
                if time.monotonic() >= deadline:
                    raise AssertionError(f'Restored HWND state mismatch: {actual} != {expected}')
                time.sleep(0.05)
            result = subprocess.run([str(exe), '--quit', '--identity', identity], cwd=exe.parent, env=env, timeout=10)
            assert result.returncode == 0 and process.wait(timeout=15) == 0
            state = json.loads((folder / 'history/state.json').read_text(encoding='utf-8'))
            assert len(state['pins']) == 2 and state['groups'] == initial['groups']
            assert [p['opacity'] for p in state['pins']]==[p['opacity'] for p in initial['pins']]
            assert {e['id']: e['document'] for e in state['entries']} == documents
            runs.append({'restored_windows': actual, 'exit_code': process.returncode,
                         'document_hashes_and_groups_preserved': True})
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
    report = {'application_sha256': hashlib.sha256(exe.read_bytes()).hexdigest(),
        'physical_input_automated': False, 'isolated_synthetic_data': True, 'runs': runs}
    (qa / 'history-restart.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report), flush=True)
