# Runs all tests: .\tests\run.ps1 [-Exe path\to\Pyr3.exe] [-Build] [-Target linux-x64] [-Pyr] [-Debugger]
#   -Build         every program is built to exe first and then the exe is tested, programs from errors with --debug
#                  .addresses are lines which must be printed by --address for addresses from the exe without --debug
#   ok\*.pyr       output must be same as in .expected and exit code 0
#   .input         this is what the program reads from keyboard
#   first line "//run: --memory" are options for Pyr3
#   testing\*.pyr  programs with #test, output without times must be same as in .expected and exit code 1 when there is FAIL
#   errors\*.pyr   output must contain every line of .expected and exit code 1
#   -Target        the same for other platform, programs for Linux run in WSL and there are also tests in linux\
#   -Pyr           programs are run by the compiler in Pyr, it's built by the exe first
#   -Debugger      as -Build, but every exe is built for debugger with --debug --no-optimize
param([string]$Exe, [switch]$Build, [string]$Target, [switch]$Pyr, [switch]$Debugger)

$ErrorActionPreference = 'Stop'
if ($Debugger) { $Build = $true }
if ($Target) { $Build = $true } else { $Target = 'windows-x64' }
if ($Pyr) { $Build = $false }
$isLinux = $Target -like 'linux*'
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

$folder = Join-Path ([IO.Path]::GetTempPath()) "pyr3-tests-$PID"
New-Item -ItemType Directory $folder | Out-Null

#Tests are printed as they end, so their order is always different
function Sort-Tests($text) {
    $parts = $text -split "`n`n", 2
    $parts[0] = @($parts[0] -split '(?m)^(?=ok  |FAIL)' | ForEach-Object { $_.TrimEnd("`n") } | Where-Object { $_ } | Sort-Object) -join "`n"
    $parts -join "`n`n"
}

function Read-Text($path) { [IO.File]::ReadAllText($path, [Text.Encoding]::UTF8).Replace("`r", '').TrimEnd("`n") }

function Start-Program($file, $arguments, $keyboard) {
    $info = New-Object Diagnostics.ProcessStartInfo $file, $arguments
    $info.UseShellExecute = $false
    $info.WorkingDirectory = $folder #tests can create files there
    $info.RedirectStandardInput = $true
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.StandardOutputEncoding = [Text.Encoding]::UTF8
    $process = [Diagnostics.Process]::Start($info)
    if ($keyboard) {
        $bytes = [IO.File]::ReadAllBytes($keyboard)
        try { $process.StandardInput.BaseStream.Write($bytes, 0, $bytes.Length) } catch { } #program doesn't need to read it
    }
    try { $process.StandardInput.Close() } catch { }
    $reading = $process.StandardOutput.ReadToEndAsync()

    if (-not $process.WaitForExit(20000)) {
        $process.Kill()
        return @{ Code = $null }
    }
    return @{ Code = $process.ExitCode; Output = $reading.Result.Replace("`r", '').TrimEnd("`n") }
}

#With UTF-8 in the console .NET would write BOM before the input of program
$inputEncoding = [Console]::InputEncoding
try { [Console]::InputEncoding = New-Object Text.UTF8Encoding $false } catch { } #there doesn't have to be any console

#wsl.exe can't pass all letters in arguments
function Get-LinuxPath($path) { '/mnt/' + $path.Substring(0, 1).ToLower() + $path.Substring(2).Replace('\', '/') }
function Start-Linux($command, $keyboard) {
    [IO.File]::WriteAllText("$folder\start.sh", "exec $command`n")
    return Start-Program 'wsl.exe' "-e sh `"$(Get-LinuxPath "$folder\start.sh")`"" $keyboard
}

#Prelude, runtime and modules are searched next to the exe
if ($Pyr) {
    $compiler = Join-Path (Split-Path $Exe) "pyr-run-$PID.exe"
    $result = Start-Program $Exe "--target=$Target `"--build=$compiler`" `"$root\compiler\pyr3.pyr`""
    if ($result.Code -ne 0) { Write-Host $result.Output; exit 1 }
}

$failed = 0
$count = 0
$folders = @("$PSScriptRoot\ok\*.pyr", "$PSScriptRoot\errors\*.pyr")
if (-not $Build -or ($Pyr -and $isLinux)) { $folders += "$PSScriptRoot\testing\*.pyr" } #tests always run where the compiler is
if ($isLinux) { $folders += "$PSScriptRoot\linux\*.pyr" }
foreach ($test in Get-ChildItem $folders) {
    $isError = $test.Directory.Name -eq 'errors'
    $isTesting = $test.Directory.Name -eq 'testing'

    $options = if ((Get-Content $test.FullName -TotalCount 1) -match '^//run: (.+)$') { $Matches[1].Replace('=tests/', "=$root/tests/") } else { '' }
    $arguments = if ((Get-Content $test.FullName -TotalCount 1 -Encoding UTF8) -match '^//arguments: (.+)$') { $Matches[1] } else { '' }
    $keyboard = [IO.Path]::ChangeExtension($test.FullName, '.input')
    if (-not (Test-Path $keyboard)) { $keyboard = $null }
    #Debuger with memory is only in the compiler in C++. Without the library Windows doesn't start the exe at all
    if (($Build -and $options -match '--(memory|bytecode)') -or ($Pyr -and $options -match '--memory')) { continue }
    if ($Pyr -and $test.BaseName -eq 'too_nested') { continue } #this compiler has bigger stack
    if (($Build -or $isLinux) -and $test.BaseName -in 'missing_library', 'missing_procedure') { continue }
    if ($isLinux -and (Select-String -Quiet '#foreign ".*\.dll"' $test.FullName)) { continue }
    $count++

    if ($Pyr -and $isLinux) {
        $options = $options.Replace("=$root/", "=$(Get-LinuxPath $root)/")
        $result = Start-Linux "'$(Get-LinuxPath $compiler)' $options '$(Get-LinuxPath $test.FullName)' $arguments" $keyboard
    }
    elseif ($Pyr) { $result = Start-Program $compiler "$options `"$($test.FullName)`" $arguments" $keyboard }
    elseif ($Build) {
        $built = Join-Path $folder "$($test.BaseName).exe"
        $debug = if ($Debugger) { '--debug --no-optimize' } elseif ($isError) { '--debug' } else { '' }
        $result = Start-Program $Exe "$options $debug --target=$Target `"--build=$built`" `"$($test.FullName)`""
        if ($result.Code -eq 0) {
            if ($isLinux) { $result = Start-Linux "'$(Get-LinuxPath $built)' $arguments" $keyboard }
            else { $result = Start-Program $built $arguments $keyboard }
        }
    }
    else { $result = Start-Program $Exe "$options `"$($test.FullName)`" $arguments" $keyboard }

    if ($null -eq $result.Code) { $problem = 'did not finish in 20 seconds' }
    else {
        $output = $result.Output
        $expected = Read-Text ([IO.Path]::ChangeExtension($test.FullName, '.expected'))
        $code = if ($isError -or ($isTesting -and $expected -match '(?m)^FAIL')) { 1 } else { 0 }
        if ($isTesting) {
            $output = Sort-Tests ($output -replace '(?m)^(ok  |FAIL) +\d+\.\d\d ms', '$1' -replace 'passed in \d+ ms', 'passed')
            $expected = Sort-Tests $expected
        }

        $problem = $null
        if ($result.Code -ne $code) { $problem = "exit code $($result.Code), expected $code" }
        elseif ($isError) {
            $missing = $expected.Split("`n") | Where-Object { -not $output.Contains($_) }
            if ($missing) { $problem = "missing in output: $($missing -join ' | ')" }
        }
        elseif ($output -cne $expected) { $problem = "expected:`n$expected" }
        if ($problem) { $problem += "`noutput:`n$output" }
    }

    if ($problem) {
        $failed++
        Write-Host "FAIL $($test.Directory.Name)\$($test.BaseName): $problem`n" -ForegroundColor Red
    }

    $lines = [IO.Path]::ChangeExtension($test.FullName, '.addresses')
    if (-not $Build -or -not (Test-Path $lines)) { continue }
    $count++
    $built = Join-Path $folder "$($test.BaseName)-addresses.exe"
    $null = Start-Program $Exe "--target=$Target `"--build=$built`" `"$($test.FullName)`""
    $result = if ($isLinux) { Start-Linux "'$(Get-LinuxPath $built)'" } else { Start-Program $built '' }
    $error_output = $result.Output
    $addresses = [regex]::Matches($error_output, '0x[0-9A-F]+') | ForEach-Object { "--address=$($_.Value)" } | Select-Object -Unique
    $output = (Start-Program $Exe "--target=$Target $addresses `"$($test.FullName)`"").Output
    $missing = (Read-Text $lines).Split("`n") | Where-Object { -not $output.Contains($_) }
    if ($result.Code -ne 1 -or $error_output -match 'called from [^0]' -or $missing) {
        $failed++
        Write-Host "FAIL $($test.Directory.Name)\$($test.BaseName) addresses: missing $($missing -join ' | ')`noutput:`n$error_output`n$output" -ForegroundColor Red
    }
}

Remove-Item -Recurse $folder
if ($Pyr) { Remove-Item $compiler }
try { [Console]::InputEncoding = $inputEncoding } catch { }
Write-Host "$($count - $failed) of $count tests passed"
if ($failed) { exit 1 }
