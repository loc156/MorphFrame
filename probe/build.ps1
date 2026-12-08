# ===========================================================================
# build.ps1 - build the D1 blur probe (standalone, does not touch the engine)
# ===========================================================================
#   .\build.ps1          build only
#   .\build.ps1 -Run     build then run
#
# Output: out\probe.exe , PNGs land in out\probe\ (when run)
# ===========================================================================

param([switch]$Run, [switch]$Clean)

$ErrorActionPreference = 'Stop'

Push-Location $PSScriptRoot
try {
    $vcvars = 'D:\VS\produce\VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path $vcvars)) {
        Write-Host "FAIL: vcvars64.bat not found: $vcvars"
        exit 1
    }

    New-Item -ItemType Directory -Force -Path 'out\obj' | Out-Null
    New-Item -ItemType Directory -Force -Path 'out\probe' | Out-Null
    if ($Clean) {
        Remove-Item -Force -ErrorAction SilentlyContinue 'out\probe.exe', 'out\obj\*'
    }

    $src = 'blur_probe.cpp ..\MorphFrame\src\render\image_io.cpp'
    $cmd = "call `"$vcvars`" >nul && cl /nologo /std:c++20 /utf-8 /O2 /EHsc /W3 " +
           "/I ..\MorphFrame\src $src /Fo:out\obj\ /Fd:out\probe.pdb /Fe:out\probe.exe " +
           "/link d2d1.lib dwrite.lib d3d11.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib"

    Write-Host "== compiling =="
    cmd /c $cmd
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAIL: compile/link exit $LASTEXITCODE"
        exit $LASTEXITCODE
    }
    Write-Host "== ok: out\probe.exe =="

    if ($Run) {
        Write-Host "== running =="
        & '.\out\probe.exe'
        exit $LASTEXITCODE
    }
}
finally {
    Pop-Location
}
