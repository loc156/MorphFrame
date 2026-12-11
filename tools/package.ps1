# ===========================================================================
# package.ps1 - build/test/package MorphFrame for Windows x64.
# ===========================================================================
# Usage (from anywhere):
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1 -NoBuild -SkipTests
# ===========================================================================
[CmdletBinding()]
param(
    [string]$Version = "",
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release",
    [string]$OutDir = "release",
    [switch]$NoBuild,
    [switch]$SkipTests
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if ([string]::IsNullOrWhiteSpace($Version)) {
    $Version = (Get-Content -Raw VERSION).Trim()
}
if ([string]::IsNullOrWhiteSpace($Version)) {
    throw "VERSION is empty"
}

$exe = Join-Path $root "MorphFrame\out\x64\$Config\MorphFrame.exe"
$solution = Join-Path $root "MorphFrame\MorphFrame.slnx"

if (-not $NoBuild) {
    Write-Host "== Build $Config =="
    $vcvars = "D:\VS\produce\VC\Auxiliary\Build\vcvars64.bat"
    $msbuild = Get-Command msbuild -ErrorAction SilentlyContinue
    if (-not $msbuild -and (Test-Path $vcvars)) {
        $line = "call `"$vcvars`" >nul && msbuild `"$solution`" /p:Configuration=$Config /p:Platform=x64 /m /v:minimal"
        & cmd.exe /d /c $line
        if ($LASTEXITCODE -ne 0) { throw "msbuild failed ($LASTEXITCODE)" }
    } elseif ($msbuild) {
        & $msbuild.Source $solution "/p:Configuration=$Config" "/p:Platform=x64" /m /v:minimal
        if ($LASTEXITCODE -ne 0) { throw "msbuild failed ($LASTEXITCODE)" }
    } else {
        throw "msbuild not found. Run from a VS developer prompt, or pass -NoBuild after building manually."
    }
}

if (-not (Test-Path $exe)) { throw "missing $exe" }

$reported = (& $exe --version | Select-Object -First 1).Trim()
if ($reported -notmatch [regex]::Escape($Version)) {
    throw "version mismatch: VERSION=$Version, exe says '$reported'"
}
Write-Host "== $reported =="

function Invoke-Check([string]$name, [string[]]$arguments) {
    Write-Host "-- $name"
    & $exe @arguments | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "$name failed ($LASTEXITCODE)" }
}

if (-not $SkipTests) {
    Write-Host "== Release checks =="
    Invoke-Check "selftest-v1" @("--selftest-v1")
    Invoke-Check "check-fixtures" @("--check-fixtures")
    Invoke-Check "check-fixtures-x" @("--check-fixtures-x")
    Invoke-Check "selftest-x" @("--selftest-x")
    Invoke-Check "editor-selftest-m" @("scenes\hello.mfscene", "--editor-selftest")
    Invoke-Check "editor-selftest-x" @("design\x-layer\template-card.xmfscene", "--editor-selftest")
    Invoke-Check "slice-math-check" @("scenes\slice-math.mfscene", "--check")
    Invoke-Check "selftest-cli" @("--selftest-cli")
    # Video / PNG sequence / filmstrip used to be smoke-tested by hand only. These three
    # actually write a file (small --size keeps the release check short) and would catch
    # a missing encoder, a size mismatch, or a path that cannot be written.
    # Keep this file ASCII-only: PowerShell 5.1 reads .ps1 as ANSI without a BOM.
    Invoke-Check "video-smoke" @("scenes\hello.mfscene", "--frames", "2", "--size", "640x360",
                                 "-o", "out\release-smoke.mp4")
    Invoke-Check "png-seq-smoke" @("scenes\slice-rect.mfscene", "--frames", "1", "--size",
                                   "640x360", "--png-seq", "out\release-seq")
    Invoke-Check "filmstrip-smoke" @("scenes\slice-rect.mfscene", "--filmstrip", "2", "--size",
                                     "640x360", "-o", "out\release-filmstrip.png")
    # Hidden easter egg: keep the thank-you card exercised on every release,
    # but do not mention it in user-facing docs.
    Invoke-Check "frame-pacing-easter" @("--frame-pacing", "--still", "5", "-o", "out\pacing-selftest.png")
}

Write-Host "== Stage package =="
$stageRoot = Join-Path $OutDir "MorphFrame-$Version-win64"
if (Test-Path $stageRoot) { Remove-Item -Recurse -Force $stageRoot }
New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null

foreach ($f in @("MorphFrame.exe", "RELEASE-1.0.md", "QUICKSTART.md", "VERSION", "LICENSE")) {
    $src = if ($f -eq "MorphFrame.exe") { $exe } else { Join-Path $root $f }
    if (-not (Test-Path $src)) { throw "missing package input: $f" }
    Copy-Item $src (Join-Path $stageRoot $f)
}
$releaseReadme = Join-Path $root "packaging\README.md"
if (-not (Test-Path $releaseReadme)) { throw "missing package input: packaging\README.md" }
Copy-Item $releaseReadme (Join-Path $stageRoot "README.md")

$scenesOut = Join-Path $stageRoot "scenes"
New-Item -ItemType Directory -Force -Path $scenesOut | Out-Null
Get-ChildItem (Join-Path $root "scenes") -File -Filter *.mfscene |
    Copy-Item -Destination $scenesOut
foreach ($d in @("errors", "errors-x")) {
    Copy-Item (Join-Path $root "scenes\$d") (Join-Path $scenesOut $d) -Recurse
}

$examplesOut = Join-Path $stageRoot "examples"
New-Item -ItemType Directory -Force -Path $examplesOut | Out-Null
Get-ChildItem (Join-Path $root "design\x-layer") -File -Filter *.xmfscene |
    Copy-Item -Destination $examplesOut
Copy-Item (Join-Path $root "design\m-case\fourier-square.mfscene") $examplesOut

# Standard library: .mfdecl declaration files, plus a demo scene. Both live under
# library\ so the relative `use "code.mfdecl"` path holds in the package too.
$libSrc = Join-Path $root "library"
if (Test-Path $libSrc) {
    Copy-Item $libSrc (Join-Path $stageRoot "library") -Recurse
}

$docsOut = Join-Path $stageRoot "docs"
New-Item -ItemType Directory -Force -Path $docsOut | Out-Null
foreach ($d in @("scene-v1.md", "x-layer-v1.md", "math-v1.md", "editor.md")) {
    $src = Join-Path $root "packaging\docs\$d"
    if (-not (Test-Path $src)) { throw "missing package doc: $d" }
    Copy-Item $src $docsOut
}

# Guard: only x fixtures and x examples may contain `.xmfscene`; no legacy
# scene dialect may sneak into the binary package.
$badX = Get-ChildItem $stageRoot -Recurse -File -Filter *.xmfscene |
    Where-Object { $_.FullName -notmatch "\\errors-x\\" -and $_.FullName -notmatch "\\examples\\" -and
                   $_.FullName -notmatch "\\library\\" }
if ($badX) {
    throw ("historical .xmfscene leaked into package: " + (($badX | ForEach-Object FullName) -join ", "))
}

$zip = Join-Path $OutDir "MorphFrame-$Version-win64.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path $stageRoot -DestinationPath $zip -CompressionLevel Optimal

# Open-source distribution: the source archive must come from a clean commit,
# so the zip can be tied back to the tag instead of an uncommitted worktree.
$srcZip = Join-Path $OutDir "MorphFrame-$Version-src.zip"
$dirty = (& git status --porcelain)
if ($LASTEXITCODE -ne 0) { throw "git status failed" }
if ($dirty) {
    throw "worktree is dirty; commit before building the source archive"
}
if (Test-Path $srcZip) { Remove-Item -Force $srcZip }
& git archive --format=zip "--prefix=MorphFrame-$Version-src/" -o $srcZip HEAD
if ($LASTEXITCODE -ne 0) { throw "git archive failed ($LASTEXITCODE)" }

$hash = (Get-FileHash $zip -Algorithm SHA256).Hash
$srcHash = (Get-FileHash $srcZip -Algorithm SHA256).Hash
$size = (Get-Item $zip).Length
$srcSize = (Get-Item $srcZip).Length
$count = (Get-ChildItem $stageRoot -Recurse -File | Measure-Object).Count
$sumFile = Join-Path $OutDir "SHA256SUMS.txt"
@(
    ("{0}  {1}" -f $hash, (Split-Path -Leaf $zip)),
    ("{0}  {1}" -f $srcHash, (Split-Path -Leaf $srcZip))
) | Set-Content -Encoding ascii $sumFile
Write-Host ""
Write-Host "PASS: $zip"
Write-Host ("  files:  {0}" -f $count)
Write-Host ("  bytes:  {0}" -f $size)
Write-Host ("  sha256: {0}" -f $hash)
Write-Host "PASS: $srcZip"
Write-Host ("  bytes:  {0}" -f $srcSize)
Write-Host ("  sha256: {0}" -f $srcHash)
Write-Host ("  sums:   {0}" -f $sumFile)
