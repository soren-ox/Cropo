$ErrorActionPreference = 'Stop'
$workspaceRoot = Split-Path -Parent $PSScriptRoot
$workRoot = Join-Path $workspaceRoot 'work'
New-Item -ItemType Directory -Path $workRoot -Force | Out-Null
$python = Join-Path $workRoot 'dev-env/Scripts/python.exe'
if (!(Test-Path -LiteralPath $python)) {
    & python -m venv (Join-Path $workRoot 'dev-env')
    if ($LASTEXITCODE -ne 0) { throw 'Python venv failed' }
}
& $python -m pip install --disable-pip-version-check --no-cache-dir 'aqtinstall==3.3.0' 'cmake==4.4.4' 'ninja==1.13.2'
if ($LASTEXITCODE -ne 0) { throw 'Build tool download failed' }
$taskOriginalAppData = $env:APPDATA
try {
    # Redirect aqt's own cache for this process; no machine environment is changed.
    $env:APPDATA = Join-Path $workRoot 'aqt-state'
    $sdk = Join-Path $workRoot 'qt-sdk'
    if (!(Test-Path (Join-Path $sdk '6.8.3/mingw_64/bin/qmake.exe'))) {
        & $python -m aqt install-qt windows desktop 6.8.3 win64_mingw --archives qtbase -O $sdk
        if ($LASTEXITCODE -ne 0) { throw 'Qt download failed' }
    }
    if (!(Test-Path (Join-Path $sdk 'Tools/mingw1310_64/bin/g++.exe')) -and
        !(Test-Path (Join-Path $sdk 'Tools/mingw1310_64/bin/c++.exe'))) {
        & $python -m aqt install-tool windows desktop tools_mingw1310 qt.tools.win64_mingw1310 -O $sdk
        if ($LASTEXITCODE -ne 0) { throw 'MinGW download failed' }
    }
} finally { $env:APPDATA = $taskOriginalAppData }
Write-Output 'Toolchain ready. Run ./framecap/build.ps1 -Deploy from the workspace root.'
