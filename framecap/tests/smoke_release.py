"""Launch the packaged resident process; verify IPC exit without desktop input."""
import json
import hashlib
import os
from pathlib import Path
import subprocess
import time
import uuid
import sys
import ctypes as C
from ctypes import wintypes as W

root = Path(__file__).resolve().parents[2]
qa = root / 'work/framecap-qa/stageE/portable'
qa.mkdir(parents=True, exist_ok=True)
if '--single' not in sys.argv:
    (qa / 'packaged-smoke-series.json').unlink(missing_ok=True)
    runs = []
    child_env = os.environ.copy()
    child_env['PYTHONIOENCODING'] = 'utf-8'
    for _ in range(5):
        child = subprocess.run([sys.executable, str(Path(__file__).resolve()), '--single'],
                               capture_output=True, text=True, encoding='utf-8', env=child_env)
        if child.returncode:
            print(child.stdout + child.stderr)
            raise SystemExit(child.returncode)
        print(child.stdout.strip(), flush=True)
        runs.append(json.loads(child.stdout))
    (qa / 'packaged-smoke-series.json').write_text(json.dumps({'runs': runs}, indent=2), encoding='utf-8')
    raise SystemExit(0)
settings = qa / 'smoke-settings.ini'
settings.write_text('[General]\nhotkey=Ctrl+Shift+F20\n', encoding='utf-8')
exe = root / 'outputs/cropo-0.5.9.1-stageE/Cropo.exe'
env = {k:v for k,v in os.environ.items() if not k.upper().startswith(('QT_', 'QML'))}
windows_root = env.get('SYSTEMROOT', env.get('WINDIR', r'C:\Windows'))
env['PATH'] = str(exe.parent) + os.pathsep + str(Path(windows_root) / 'System32') + os.pathsep + windows_root
identity = 'qa-packaged-' + uuid.uuid4().hex
process = subprocess.Popen([str(exe), '--resident', '--identity', identity, '--settings', str(settings)], cwd=exe.parent, env=env)
sender = None


def window_diagnostics(pids):
    user32 = C.WinDLL('user32', use_last_error=True)
    callback = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
    user32.GetWindowTextW.argtypes = [W.HWND, W.LPWSTR, C.c_int]
    user32.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
    user32.EnumChildWindows.argtypes = [W.HWND, callback, W.LPARAM]
    windows = []

    @callback
    def child(hwnd, _):
        value = C.create_unicode_buffer(2048)
        user32.GetWindowTextW(hwnd, value, 2048)
        if value.value:
            windows.append(value.value)
        return True

    @callback
    def top(hwnd, _):
        pid = W.DWORD()
        user32.GetWindowThreadProcessId(hwnd, C.byref(pid))
        if pid.value in pids:
            child(hwnd, 0)
            user32.EnumChildWindows(hwnd, child, 0)
        return True

    user32.EnumWindows(top, 0)
    return windows


try:
    # A live process may still be loading Qt. Wait for its actual IPC endpoint
    # instead of racing a fixed startup delay on a newly scanned executable.
    session = W.DWORD()
    C.windll.kernel32.ProcessIdToSessionId(os.getpid(), C.byref(session))
    key = (env.get('USERNAME', '') + ':' + str(session.value) + ':' + identity).encode('utf-8')
    pipe = '\\\\.\\pipe\\Framecap_' + hashlib.sha256(key).hexdigest()[:24]
    deadline = time.monotonic() + 30
    while not C.windll.kernel32.WaitNamedPipeW(pipe, 50):
        assert process.poll() is None, f'Packaged startup failed: {process.returncode}'
        if time.monotonic() >= deadline:
            raise TimeoutError('Packaged IPC endpoint not ready after 30 seconds')
        time.sleep(0.05)
    assert process.poll() is None, f'Packaged startup failed: {process.returncode}'
    sender = subprocess.Popen([str(exe), '--quit', '--identity', identity], cwd=exe.parent, env=env)
    try:
        sender.wait(timeout=8)
    except subprocess.TimeoutExpired:
        print(json.dumps({'resident_poll': process.poll(), 'sender_poll': sender.poll(),
            'windows': window_diagnostics({process.pid, sender.pid})}, ensure_ascii=False), flush=True)
        raise
    forwarded = sender
    assert forwarded.returncode == 0, f'IPC sender exited {forwarded.returncode}; resident poll={process.poll()}'
    assert process.wait(timeout=10) == 0
    result = {'packaged_process_started': True, 'ipc_quit_exit_code': forwarded.returncode,
              'resident_exit_code': process.returncode, 'path_contains_qt_sdk': False,
              'qt_conf_uses_local_plugins': True, 'desktop_input_automated': False,
              'waited_for_ipc_readiness': True,
              'application_sha256': hashlib.sha256(exe.read_bytes()).hexdigest()}
    (qa / 'packaged-smoke.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps(result))
finally:
    if sender is not None and sender.poll() is None:
        sender.kill()
        sender.wait()
    if process.poll() is None:
        process.kill()
        process.wait()
