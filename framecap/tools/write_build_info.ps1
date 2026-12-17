param(
    [Parameter(Mandatory)][string]$Binary,
    [Parameter(Mandatory)][string]$Root,
    [Parameter(Mandatory)][string]$Output
)
$ErrorActionPreference = 'Stop'
$binaryFile = Get-Item -LiteralPath $Binary
$revision = $null
$dirty = $null
$git = Get-Command git -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if ($git -and (Test-Path (Join-Path $Root '.git'))) {
    $head = & $git.Source -C $Root rev-parse --verify HEAD
    if ($LASTEXITCODE -eq 0) {
        $revision = $head.Trim()
        $changes = & $git.Source -C $Root status --porcelain --untracked-files=no
        if ($LASTEXITCODE -eq 0) {
            $dirty = [bool]$changes
        }
    }
}
$metadata = [ordered]@{
    product = 'Cropo'
    version = $binaryFile.VersionInfo.ProductVersion
    gitCommit = $revision
    gitDirty = $dirty
    sha256 = (Get-FileHash -LiteralPath $binaryFile.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
} | ConvertTo-Json
$target = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
[System.IO.File]::WriteAllText($target, $metadata + [Environment]::NewLine, [System.Text.UTF8Encoding]::new($false))
