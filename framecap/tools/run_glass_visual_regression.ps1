param(
    [Parameter(Mandatory)][string]$GlassMatrix,
    [Parameter(Mandatory)][string]$Photo,
    [Parameter(Mandatory)][string]$Reference,
    [Parameter(Mandatory)][string]$Output,
    [ValidateRange(0, 254)][int]$ChannelTolerance = 3,
    [ValidateRange(0, 1)][double]$MaxChangedFraction = 0.01
)
$ErrorActionPreference = 'Stop'
$executable = (Resolve-Path -LiteralPath $GlassMatrix).Path
$fixture = (Resolve-Path -LiteralPath $Photo).Path
$baseline = (Resolve-Path -LiteralPath $Reference).Path
$images = Join-Path $Output 'captures'
$diffs = Join-Path $Output 'differences'
& $executable $images $fixture
if ($LASTEXITCODE) { throw "Glass screenshot capture failed ($LASTEXITCODE)" }
py (Join-Path $PSScriptRoot 'visual_regression.py') $baseline $images $diffs `
    --channel-tolerance $ChannelTolerance `
    --max-fraction ($MaxChangedFraction.ToString([Globalization.CultureInfo]::InvariantCulture))
if ($LASTEXITCODE) { throw "Glass screenshot comparison failed. See $diffs." }
