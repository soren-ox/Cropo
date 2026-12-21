param([string]$QtRoot, [string]$MingwRoot, [switch]$Deploy)
$ErrorActionPreference = 'Stop'
$projectRoot = $PSScriptRoot
$workspaceRoot = Split-Path -Parent $projectRoot
if (!$QtRoot) { $QtRoot = Join-Path $workspaceRoot 'work/qt-sdk/6.8.3/mingw_64' }
if (!$MingwRoot) { $MingwRoot = Join-Path $workspaceRoot 'work/qt-sdk/Tools/mingw1310_64' }
$QtRoot = $QtRoot.Replace('\', '/')
$MingwRoot = $MingwRoot.Replace('\', '/')
$cmake = Join-Path $workspaceRoot 'work/dev-env/Scripts/cmake.exe'
$ninja = Join-Path $workspaceRoot 'work/dev-env/Scripts/ninja.exe'
if (!(Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
if (!(Test-Path -LiteralPath $ninja)) { $ninja = (Get-Command ninja -ErrorAction Stop).Source }
$ninja = $ninja.Replace('\', '/')
$env:PATH = "$MingwRoot/bin;$QtRoot/bin;$env:PATH"
$buildRoot = Join-Path $workspaceRoot 'work/framecap-build'
$python = Join-Path $workspaceRoot 'work/dev-env/Scripts/python.exe'
if (!(Test-Path -LiteralPath $python)) { $python = (Get-Command python -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source }
function Install-CropoLanguageRuntime([string]$Root) {
    & $python (Join-Path $projectRoot 'tools/prepare_language.py') --dest (Join-Path $Root 'tools/translate')
    if ($LASTEXITCODE -ne 0) { throw 'Offline language runtime setup failed' }
}
$cxx = "$MingwRoot/bin/g++.exe"
if (!(Test-Path -LiteralPath $cxx)) { $cxx = "$MingwRoot/bin/c++.exe" }
& $cmake -S $projectRoot -B $buildRoot -G Ninja '-DCMAKE_BUILD_TYPE=Release' "-DCMAKE_PREFIX_PATH=$QtRoot" "-DCMAKE_MAKE_PROGRAM=$ninja" "-DCMAKE_CXX_COMPILER=$cxx" "-DCMAKE_RC_COMPILER=$MingwRoot/bin/windres.exe"
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed' }
& $cmake --build $buildRoot --parallel 4
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
& (Join-Path $projectRoot 'fetch-recording-backend.ps1') -Destination (Join-Path $buildRoot 'tools')
Install-CropoLanguageRuntime -Root $buildRoot
& (Join-Path (Split-Path $cmake) 'ctest.exe') --test-dir $buildRoot --output-on-failure
$testExit = $LASTEXITCODE
if (Test-Path (Join-Path $buildRoot 'stagea-tests.txt')) { Get-Content (Join-Path $buildRoot 'stagea-tests.txt') }
if (Test-Path (Join-Path $buildRoot 'stageb-tests.txt')) { Get-Content (Join-Path $buildRoot 'stageb-tests.txt') }
if ($testExit -ne 0) { throw 'Tests failed' }
foreach ($name in @('stagea-tests.xml','stageb-tests.xml','stagec-tests.xml','staged-tests.xml','stagee-tests.xml','surfaces-tests.xml','glass-tests.xml','refine-tests.xml')) {
    [xml]$report = Get-Content -LiteralPath (Join-Path $buildRoot $name) -Raw
    if ([int]$report.testsuite.skipped -gt 0) { throw 'Desktop tests were skipped. Rerun with no external keyboard/mouse input.' }
}
$binary = Get-Item -LiteralPath (Join-Path $buildRoot 'Cropo.exe')
$buildInfo = Join-Path $buildRoot 'build-info.json'
& (Join-Path $projectRoot 'tools/write_build_info.ps1') -Binary $binary.FullName -Root $workspaceRoot -Output $buildInfo

if ($Deploy) {
    $releaseRoot = Join-Path $workspaceRoot 'outputs/cropo-0.5.9.1-stageE'
    New-Item -ItemType Directory -Path $releaseRoot -Force | Out-Null
    Copy-Item -LiteralPath $binary.FullName, $buildInfo -Destination $releaseRoot
    New-Item -ItemType Directory -Path (Join-Path $releaseRoot 'tools') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $buildRoot 'tools/ffmpeg.exe') -Destination (Join-Path $releaseRoot 'tools/ffmpeg.exe')
    # Reuse the verified cache, excluding extra models or local files in the development copy.
    Install-CropoLanguageRuntime -Root $releaseRoot
    & "$QtRoot/bin/windeployqt.exe" --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-quick-import (Join-Path $releaseRoot 'Cropo.exe')
    if ($LASTEXITCODE -ne 0) { throw 'Qt deployment failed' }
    Copy-Item -LiteralPath (Join-Path $projectRoot 'resources/qt.conf') -Destination $releaseRoot
    Copy-Item -LiteralPath (Join-Path $projectRoot 'README.md'), (Join-Path $projectRoot 'THIRD_PARTY.md') -Destination $releaseRoot
    New-Item -ItemType Directory -Path (Join-Path $releaseRoot 'licenses') -Force | Out-Null
    Get-ChildItem -LiteralPath (Join-Path $projectRoot 'licenses') | Copy-Item -Recurse -Force -Destination (Join-Path $releaseRoot 'licenses')
}
