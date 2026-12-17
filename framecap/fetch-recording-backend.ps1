param([string]$Destination)
$ErrorActionPreference='Stop'
$workspaceRoot=Split-Path -Parent $PSScriptRoot
if (!$Destination) {$Destination=Join-Path $workspaceRoot 'work/framecap-build/tools'}
$origin=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'licenses/ffmpeg/origin.json') -Raw | ConvertFrom-Json
$target=Join-Path $Destination 'ffmpeg.exe'
if ((Test-Path -LiteralPath $target) -and (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLower() -eq $origin.executable_sha256) {return}
$cache=Join-Path $workspaceRoot 'work/recording-backend'
New-Item -ItemType Directory -Path $cache,$Destination -Force | Out-Null
$archive=Join-Path $cache 'ffmpeg-win64-lgpl.zip'
if (!(Test-Path -LiteralPath $archive)) {Invoke-WebRequest -Uri $origin.binary_source -OutFile $archive}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLower() -ne $origin.archive_sha256) {throw 'FFmpeg archive changed. Verify the upstream version and update licenses/ffmpeg/origin.json before using a new build.'}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=[IO.Compression.ZipFile]::OpenRead($archive)
try {
    $entry=$zip.Entries | Where-Object {$_.FullName.EndsWith('/bin/ffmpeg.exe')} | Select-Object -First 1
    if (!$entry) {throw 'FFmpeg archive has no expected executable'}
    [IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$target,$true)
} finally {$zip.Dispose()}
if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLower() -ne $origin.executable_sha256) {throw 'FFmpeg executable hash mismatch'}
