# Reads variables of optimized program in gdb: .\tests\gdb.ps1 [-Exe Pyr3.exe] [-Remote name@address]
# Programs from gdb\ are built with --debug, gdb does what is in the .gdb file and what it prints is compared with .expected
#   -Remote   on the other computer with ARM64. Otherwise in WSL, without gdb there is nothing tested
param([string]$Exe, [string]$Remote)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not $Exe) { $Exe = "$root\Release\Pyr3.exe" }
$Exe = (Resolve-Path $Exe).Path
$found = if ($Remote) { ssh -o BatchMode=yes $Remote 'which gdb' } elseif (Get-Command wsl.exe -ErrorAction SilentlyContinue) { wsl.exe -e sh -c 'which gdb' }
if (-not $found) { Write-Host 'gdb not found, skipped'; exit 0 }

$name = "pyr3-gdb-$PID-$(Get-Random)"
$folder = Join-Path ([IO.Path]::GetTempPath()) $name
$null = New-Item -ItemType Directory $folder
$failed = 0
$target = if ($Remote) { 'linux-arm64' } else { 'linux-x64' }
try {
    foreach ($test in Get-ChildItem "$PSScriptRoot\gdb" -Filter *.pyr) {
        $output = & $Exe "--build=$folder\$($test.BaseName)" --debug "--target=$target" $test.FullName
        if ($LASTEXITCODE -ne 0) { Write-Host "FAIL $($test.BaseName) can't be built"; $output; $failed++; continue }
        [IO.File]::WriteAllText("$folder\$($test.BaseName).gdb", [IO.File]::ReadAllText("$PSScriptRoot\gdb\$($test.BaseName).gdb").Replace("`r", ''))
        $command = "chmod +x $($test.BaseName); gdb -batch -nx -x $($test.BaseName).gdb ./$($test.BaseName) 2>/dev/null"
        if ($Remote) {
            scp -q -r $folder "${Remote}:/tmp/$name"
            $lines = ssh -o BatchMode=yes $Remote "cd /tmp/$name; $command; rm -r /tmp/$name"
        }
        else { $lines = wsl.exe --cd $folder -e sh -c $command }
        # Addresses, paths and lines of the source code depend on the computer
        $text = (@($lines) -match '^[a-z]\w* = ' -replace '0x[0-9a-f]+', 'address') -join "`n"
        $expected = [IO.File]::ReadAllText("$PSScriptRoot\gdb\$($test.BaseName).expected").Replace("`r", '').Trim()
        if ($text -ceq $expected) { Write-Host "ok   $($test.BaseName)"; continue }
        Write-Host "FAIL $($test.BaseName)`n$text"
        $failed++
    }
}
finally { Remove-Item -Recurse $folder }
if ($failed) { exit 1 }
