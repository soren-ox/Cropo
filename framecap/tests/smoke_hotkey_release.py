"""Verify real F2 enter/cancel on the deployed EXE with no SDK on PATH."""
import ctypes as C
from ctypes import wintypes as W
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time
import uuid

root = Path(__file__).resolve().parents[2]
qa = root / 'work/framecap-qa/stageE/portable'
record = qa / 'packaged-hotkey.json'
record.unlink(missing_ok=True)
exe = root / 'outputs/cropo-0.5.9.1-stageE/Cropo.exe'
settings = qa / 'packaged-hotkey.ini'
settings.write_text('[General]\nhotkey=F2\n', encoding='utf-8')
env = {k: v for k, v in os.environ.items() if not k.upper().startswith(('QT_', 'QML'))}
windows = env.get('SYSTEMROOT', r'C:\Windows')
env['PATH'] = os.pathsep.join([str(exe.parent), str(Path(windows) / 'System32'), windows])
identity = 'qa-real-f2-' + uuid.uuid4().hex
user = C.WinDLL('user32', use_last_error=True)
class Keyboard(C.Structure):
    _fields_ = [('vk', W.WORD), ('scan', W.WORD), ('flags', W.DWORD), ('time', W.DWORD), ('extra', C.c_size_t)]
class Mouse(C.Structure):
    _fields_ = [('x', W.LONG), ('y', W.LONG), ('data', W.DWORD), ('flags', W.DWORD), ('time', W.DWORD), ('extra', C.c_size_t)]
class Payload(C.Union):
    _fields_ = [('keyboard', Keyboard), ('mouse', Mouse)]
class Input(C.Structure):
    _fields_ = [('type', W.DWORD), ('payload', Payload)]
user.SendInput.argtypes = [W.UINT, C.POINTER(Input), C.c_int]
user.GetWindowTextW.argtypes = [W.HWND, W.LPWSTR, C.c_int]
user.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
user.IsWindowVisible.argtypes = [W.HWND]
user.GetForegroundWindow.restype = W.HWND
callback = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
user.EnumWindows.argtypes = [callback, W.LPARAM]
def press(vk):
    events = (Input * 2)()
    for index in range(2):
        events[index].type = 1
        events[index].payload.keyboard.vk = vk
        events[index].payload.keyboard.flags = 2 if index else 0
    assert user.SendInput(2, events, C.sizeof(Input)) == 2
def overlays():
    found = []
    @callback
    def visit(hwnd, _):
        pid = W.DWORD(); user.GetWindowThreadProcessId(hwnd, C.byref(pid))
        if pid.value == process.pid and user.IsWindowVisible(hwnd):
            title = C.create_unicode_buffer(300); user.GetWindowTextW(hwnd, title, 300)
            if title.value.startswith('Cropo · 选区 · '):
                found.append(hwnd)
        return True
    user.EnumWindows(visit, 0)
    return found
def wait_overlay(visible):
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        assert process.poll() is None, f'Application exited: {process.returncode}'
        found = overlays()
        if bool(found) == visible:
            return found
        time.sleep(0.02)
    raise AssertionError(f'Overlay visibility did not become {visible}')
process = subprocess.Popen([str(exe), '--resident', '--identity', identity, '--settings', str(settings)], cwd=exe.parent, env=env)
try:
    session = W.DWORD(); C.windll.kernel32.ProcessIdToSessionId(os.getpid(), C.byref(session))
    key = f"{env.get('USERNAME', '')}:{session.value}:{identity}".encode()
    pipe = '\\\\.\\pipe\\Framecap_' + hashlib.sha256(key).hexdigest()[:24]
    deadline = time.monotonic() + 20
    while not C.windll.kernel32.WaitNamedPipeW(pipe, 50):
        assert process.poll() is None
        assert time.monotonic() < deadline, 'IPC endpoint not ready'
        time.sleep(0.02)
    # The named pipe is created before Controller registers its hotkey. An
    # acknowledged command proves the GUI event loop has finished startup.
    barrier = subprocess.run([str(exe), '--restore-pins', '--identity', identity], cwd=exe.parent, env=env, timeout=8)
    assert barrier.returncode == 0, 'Application startup barrier failed'
    for _ in range(3):
        press(0x71)  # F2
        found = wait_overlay(True)
        assert user.GetForegroundWindow() in found, 'Selection overlay did not receive focus'
        press(0x1b)  # Escape, through the real keyboard queue
        wait_overlay(False)
    sender = subprocess.run([str(exe), '--quit', '--identity', identity], cwd=exe.parent, env=env, timeout=8)
    assert sender.returncode == 0 and process.wait(timeout=8) == 0
    result = {'application_sha256': hashlib.sha256(exe.read_bytes()).hexdigest(),
              'real_f2_enter_escape_cycles': 3, 'passed': True, 'sdk_on_path': False,
              'acknowledged_startup_barrier': True,
              'screenshots_saved': False}
    record.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result))
finally:
    if process.poll() is None:
        process.kill(); process.wait()
