# Links library\export_windows.cpp in Visual Studio with export.lib and geometry_library.lib made from library\export.pyr: .\tests\msvc.ps1 [-Exe Pyr3.exe]
# Short and long name of the library are written differently in the file. Without Visual Studio nothing is tested
param([string]$Exe)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not $Exe) { $Exe = "$root\Release\Pyr3.exe" }
$Exe = (Resolve-Path $Exe).Path
$finder = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$studio = if (Test-Path $finder) { & $finder -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
if (-not $studio) { Write-Host 'Visual Studio with C++ not found, skipped'; exit 0 }

$folder = Join-Path ([IO.Path]::GetTempPath()) "pyr3-msvc-$PID-$(Get-Random)"
$null = New-Item -ItemType Directory $folder
$failed = 0
try {
    Copy-Item "$PSScriptRoot\library\export_windows.cpp" $folder
    $expected = (Get-Content "$PSScriptRoot\library\export_windows.expected") -join "`n"
    foreach ($name in 'export', 'geometry_library') {
        $output = & $Exe "--build=$folder\$name.dll" "$PSScriptRoot\library\export.pyr"
        if ($LASTEXITCODE -ne 0) { Write-Host "FAIL $name.dll can't be built"; $output; $failed++; continue }
        $names = if ($name -ne 'export') { "/Dexport_free=${name}_free" } else { '' }
        if ($name -ne 'export') { Copy-Item "$folder\$name.h" "$folder\export.h" -Force }
        $script = "@echo off`r`ncall `"$studio\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>nul`r`ncd /d `"$folder`"`r`ncl /nologo /W4 /WX /EHsc $names /Fe$name-test.exe export_windows.cpp $name.lib >build.txt`r`nif errorlevel 1 (type build.txt & exit /b 1)`r`n.\$name-test.exe`r`n"
        [IO.File]::WriteAllText("$folder\test.bat", $script)
        $output = (& "$env:SystemRoot\System32\cmd.exe" /c "$folder\test.bat") -join "`n"
        if ($LASTEXITCODE -eq 0 -and $output -ceq $expected) { Write-Host "ok   $name.lib"; continue }
        Write-Host "FAIL $name.lib"; Write-Host $output
        $failed++
    }
    # Library of somebody else stays as it was
    [IO.File]::WriteAllText("$folder\other.lib", 'mine')
    $output = (& $Exe "--build=$folder\other.dll" "$PSScriptRoot\library\export.pyr") -join "`n"
    if ($LASTEXITCODE -ne 2 -or $output -notlike "*other.lib' isn't for 'other.dll'*" -or [IO.File]::ReadAllText("$folder\other.lib") -ne 'mine') { Write-Host "FAIL old library: $output"; $failed++ }
    else { Write-Host 'ok   old library' }
}
finally { Remove-Item -Recurse $folder }
if ($failed) { exit 1 }
