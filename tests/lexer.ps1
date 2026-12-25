# Compares lexer in Pyr (compiler\lexer.pyr) with the one in C++: .\tests\lexer.ps1 [-Exe path\to\Pyr3.exe]
# Both print tokens of every .pyr file in the project, outputs and exit codes must be the same
param([string]$Exe)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not $Exe) {
    $newest = 'Release\Pyr3.exe', 'Debug\Pyr3.exe', 'x64\Release\Pyr3.exe', 'x64\Debug\Pyr3.exe' |
        ForEach-Object { Join-Path $root $_ } | Where-Object { Test-Path $_ } |
        Get-Item | Sort-Object LastWriteTime | Select-Object -Last 1
    if (-not $newest) { Write-Host 'Pyr3.exe not found, build the project first.'; exit 2 }
    $Exe = $newest.FullName
}
$Exe = (Resolve-Path $Exe).Path
Write-Host "Testing $Exe"

function Get-Output($file, $arguments) {
    $info = New-Object Diagnostics.ProcessStartInfo $file, $arguments
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.StandardOutputEncoding = [Text.Encoding]::UTF8
    $process = [Diagnostics.Process]::Start($info)
    $text = $process.StandardOutput.ReadToEnd().Replace("`r", '')
    $process.WaitForExit()
    return "$text`nexit code $($process.ExitCode)"
}

$tokens = Join-Path ([IO.Path]::GetTempPath()) "pyr3-tokens-$PID.exe"
$built = Get-Output $Exe "`"--build=$tokens`" `"$root\compiler\tokens.pyr`""
if (-not (Test-Path $tokens)) { Write-Host $built; exit 1 }

$failed = 0
$files = Get-ChildItem "$root\Pyr3", "$root\compiler", "$root\examples", "$root\tests" -Recurse -Filter *.pyr
foreach ($file in $files) {
    $expected = Get-Output $Exe "--tokens `"$($file.FullName)`""
    $actual = Get-Output $tokens "`"$($file.FullName)`""
    if ($expected -ceq $actual) { continue }

    $failed++
    Write-Host "FAIL $($file.FullName)"
    $a = $expected.Split("`n"); $b = $actual.Split("`n")
    for ($i = 0; $i -lt $a.Length -and $a[$i] -ceq $b[$i]; $i++) { }
    Write-Host "  C++: $($a[$i])"
    Write-Host "  Pyr: $($b[$i])"
}
Remove-Item $tokens
Write-Host "$($files.Count - $failed) of $($files.Count) files have the same tokens"
if ($failed) { exit 1 }
