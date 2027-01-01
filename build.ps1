param(
    [string]$Out = "",
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
if (-not $Out) { $Out = Join-Path $root "dist\PolyCraft3D.exe" }

$blood = (Get-Command blood -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source)
if (-not $blood) {
    $fallback = Join-Path $env:LOCALAPPDATA "Programs\Blood\bin\blood.exe"
    if (Test-Path $fallback) { $blood = $fallback }
}
if (-not $blood) {
    throw "Blood CLI tidak ditemukan. Install Blood terlebih dahulu (https://blood-lang.org) atau tambahkan blood.exe ke PATH."
}

$outDir = Split-Path -Parent $Out
if ($outDir -and -not (Test-Path $outDir)) {
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
}

Push-Location $root
try {
    Write-Host "[1/3] Type-checking PolyCraft 3D..."
    & $blood check
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    if ($RunTests) {
        Write-Host "[1.5/3] Running automated test suite..."
        & $blood test
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    Write-Host "[2/3] Building standalone native executable -> $Out"
    & $blood build polycraft_3d.main -o $Out
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    Write-Host "[3/3] Embedding multi-size Windows icon into PE resources..."
    powershell.exe -ExecutionPolicy Bypass -File (Join-Path $root "make_and_embed_icon.ps1") -EmbedIntoExe $Out
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $item = Get-Item $Out
    Write-Host ""
    Write-Host "Build sukses: $($item.FullName) ($([math]::Round($item.Length / 1MB, 2)) MB)"
} finally {
    Pop-Location
}
