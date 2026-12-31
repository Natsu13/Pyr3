# Goes through program line by line by examples\lib\debugger.pyr: .\tests\debugger.ps1 [-Exe Pyr3.exe] [-Remote name@address]
#   -Remote   also on the other computer with ARM64
# In Windows and also in Linux when there is WSL. Text for it (--debug-text) must be the same from both compilers and for all platforms, the second one is pyr-ex.exe next to the first
param([string]$Exe, [string]$Remote)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (-not $Exe) { $Exe = "$root\Release\Pyr3.exe" }
$Exe = (Resolve-Path $Exe).Path
$other = Join-Path (Split-Path $Exe) 'pyr-ex.exe'

$name = "pyr3-debugger-$PID-$(Get-Random)"
$folder = Join-Path ([IO.Path]::GetTempPath()) $name
$null = New-Item -ItemType Directory $folder
$failed = 0
$source = "$PSScriptRoot\debugger\stepped.pyr"
$stopped = "$PSScriptRoot\debugger\stopped.pyr"
try {
    foreach ($target in 'linux-x64', 'linux-arm64', 'windows-x64') {
        $compilers = @($Exe) + @($other | Where-Object { Test-Path $_ })
        foreach ($i in 0..($compilers.Count - 1)) {
            $output = & $compilers[$i] "--build=$folder\optimized.exe" "--target=$target" --debug "--debug-text=$folder\optimized$i.txt" $stopped
            if ($LASTEXITCODE -ne 0) { Write-Host "FAIL stopped can't be built for $target"; $output; exit 1 }
            $output = & $compilers[$i] "--build=$folder\stepped.exe" "--target=$target" --debug --no-optimize "--debug-text=$folder\$i.txt" $source
            if ($LASTEXITCODE -ne 0) { Write-Host "FAIL stepped can't be built for $target"; $output; exit 1 }
        }
        if ($compilers.Count -eq 1) { continue }
        if ((Get-FileHash "$folder\0.txt").Hash -eq (Get-FileHash "$folder\1.txt").Hash -and (Get-FileHash "$folder\optimized0.txt").Hash -eq (Get-FileHash "$folder\optimized1.txt").Hash) { Write-Host "ok   $target" }
        else { Write-Host "FAIL $target, texts for debugger are different"; $failed++ }
    }
    $text = (& $Exe "$PSScriptRoot\debugger\stepping.pyr" "$folder\stepped.exe" "$folder\0.txt" $source) -join "`n"
    $expected = [IO.File]::ReadAllText("$PSScriptRoot\debugger\stepping.expected").Replace("`r", '').Trim()
    if ($text.Replace("`r", '').Trim() -ceq $expected) { Write-Host 'ok   stepping' }
    else { Write-Host "FAIL stepping`n$text"; $failed++ }

    # Conditions, running to line and pausing, the same also for optimized program
    $output = & $Exe "--build=$folder\usual.exe" --debug --no-optimize "--debug-text=$folder\usual.txt" $stopped
    $stopping = [IO.File]::ReadAllText("$PSScriptRoot\debugger\stopping.expected").Replace("`r", '').Trim()
    foreach ($kind in @{ Name = 'usual'; Text = 'usual' }, @{ Name = 'optimized'; Text = 'optimized0' }) {
        $text = (& $Exe "$PSScriptRoot\debugger\stopping.pyr" "$folder\$($kind.Name).exe" "$folder\$($kind.Text).txt" $stopped) -join "`n"
        if ($text.Replace("`r", '').Trim() -ceq $stopping) { Write-Host "ok   stopping, $($kind.Name)" }
        else { Write-Host "FAIL stopping, $($kind.Name)`n$text"; $failed++ }
    }

    $targets = @(if (Get-Command wsl.exe -ErrorAction SilentlyContinue) { 'linux-x64' }) + @(if ($Remote) { 'linux-arm64' })
    foreach ($target in $targets) {
        $output = & $Exe "--build=$folder\linux" "--target=$target" --debug --no-optimize "--debug-text=$folder\linux.txt" $source
        $output += & $Exe "--build=$folder\stepping" "--target=$target" "$PSScriptRoot\debugger\stepping.pyr"
        $path = $source.Replace('\', '/')
        if ($target -eq 'linux-arm64') {
            scp -q -r $folder "${Remote}:/tmp/$name"
            $text = (ssh -o BatchMode=yes $Remote "cd /tmp/$name; chmod +x linux stepping; ./stepping ./linux linux.txt '$path'; rm -r /tmp/$name") -join "`n"
        }
        else { $text = (wsl.exe --cd $folder -e ./stepping ./linux linux.txt $path) -join "`n" }
        if ($text.Replace("`r", '').Trim() -ceq $expected) { Write-Host "ok   stepping, $target" }
        else { Write-Host "FAIL stepping, $target`n$output`n$text"; $failed++ }
        if ($target -eq 'linux-arm64') { continue }
        $output = & $Exe "--build=$folder\stopping" "--target=$target" "$PSScriptRoot\debugger\stopping.pyr"
        foreach ($option in '--no-optimize', '--debug') {
            $output += & $Exe "--build=$folder\linux" "--target=$target" --debug $option "--debug-text=$folder\linux.txt" $stopped
            $text = (wsl.exe --cd $folder -e ./stopping ./linux linux.txt $stopped.Replace('\', '/')) -join "`n"
            if ($text.Replace("`r", '').Trim() -ceq $stopping) { Write-Host "ok   stopping, $target $option" }
            else { Write-Host "FAIL stopping, $target $option`n$output`n$text"; $failed++ }
        }
    }
}
finally { Remove-Item -Recurse $folder }
if ($failed) { exit 1 }
