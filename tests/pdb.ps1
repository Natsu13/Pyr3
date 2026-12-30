# Reads variables of optimized program from .pdb through the debugger which is in Windows: .\tests\pdb.ps1 [-Exe Pyr3.exe]
# Builds gdb\constants.pyr with --debug and stops on some of its lines. Without Visual Studio, which compiles the reader pdb.cpp, nothing is tested
param([string]$Exe)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not $Exe) { $Exe = "$root\Release\Pyr3.exe" }
$Exe = (Resolve-Path $Exe).Path
$finder = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$studio = if (Test-Path $finder) { & $finder -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
if (-not $studio) { Write-Host 'Visual Studio with C++ not found, skipped'; exit 0 }

$folder = Join-Path ([IO.Path]::GetTempPath()) "pyr3-pdb-$PID-$(Get-Random)"
$null = New-Item -ItemType Directory $folder
$failed = 0
try {
    $output = & $Exe "--build=$folder\constants.exe" --debug "$PSScriptRoot\gdb\constants.pyr"
    if ($LASTEXITCODE -ne 0) { Write-Host "FAIL constants can't be built"; $output; exit 1 }
    Copy-Item "$PSScriptRoot\pdb.cpp" $folder
    $commands = foreach ($line in 11, 14, 16, 19) { "`"bp ``constants.pyr:$line```" go `"dv`" `"?? pair.a`" `"?? pair.b`" `"bc *`"" }
    $commands = @($commands) + "`"dx &constants!bigger`"" + "`"dt constants!Holder`""
    $script = "@echo off`r`ncall `"$studio\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>nul`r`ncd /d `"$folder`"`r`ncl /nologo /W4 /WX /EHsc pdb.cpp dbgeng.lib >build.txt`r`nif errorlevel 1 (type build.txt & exit /b 1)`r`n.\pdb.exe constants.exe $commands`r`n"
    [IO.File]::WriteAllText("$folder\test.bat", $script)
    $output = & "$env:SystemRoot\System32\cmd.exe" /c "$folder\test.bat"
    $code = $LASTEXITCODE
    $text = (@($output) -match '^ *[a-z]\w* = |^(int|int64) |Type:.*cdecl\*|\+0x' -replace '0x[0-9a-f]{8,}', 'address' | ForEach-Object { $_.Trim() }) -join "`n"
    $expected = [IO.File]::ReadAllText("$PSScriptRoot\gdb\constants.pdb.expected").Replace("`r", '').Trim()
    if ($code -eq 0 -and $text -ceq $expected) { Write-Host 'ok   constants' }
    else { Write-Host "FAIL constants`n$text"; if ($code -ne 0) { $output }; $failed++ }
}
finally { Remove-Item -Recurse $folder }
if ($failed) { exit 1 }
