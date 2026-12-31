# Compares compiler in Pyr (compiler\pyr3.pyr) with the one in C++: .\tests\compiler.ps1 [-Exe path\to\Pyr3.exe]
# Both build every program from tests, examples and compiler for Windows, Linux (x64 and ARM64) and WebAssembly, also with --debug and for debugger (--debug --no-optimize). Files must have the same bytes
#   -Quick              only three of the targets
#   -Part 0 -Parts 4    every fourth build, so more of them can run at the same time
# and for wrong programs must be all errors the same. The tested compiler is built by itself, not by the one in C++
param([string]$Exe, [switch]$Quick, [int]$Part = 0, [int]$Parts = 1)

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

function Start-Build($file, $arguments) {
    $info = New-Object Diagnostics.ProcessStartInfo $file, $arguments
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.StandardOutputEncoding = [Text.Encoding]::UTF8
    $process = [Diagnostics.Process]::Start($info)
    return @{ Process = $process; Text = $process.StandardOutput.ReadToEndAsync() }
}

# Exit code, and for wrong program also all errors
function Get-Result($build) {
    $text = $build.Text.Result.Replace("`r", '')
    $build.Process.WaitForExit()
    $code = $build.Process.ExitCode
    if ($code -eq 0) { return 'exit code 0' }
    return "exit code $code`n" + $text.Trim()
}

# The file isn't needed any more
function Get-Content64($file) {
    try { [Convert]::ToBase64String([IO.File]::ReadAllBytes($file)) } catch { $script:blocked["$($job.File) $($job.Target)"] = $true; return 'blocked' } # by antivirus
    Remove-Item $file
}

# Prelude, runtime and modules are searched next to the exe
$folder = Join-Path ([IO.Path]::GetTempPath()) "pyr3-compiler-$PID-$(Get-Random)"
New-Item -ItemType Directory "$folder\a", "$folder\b" | Out-Null # the exe has name of its file for debugger inside, so names must be the same
$first = Join-Path (Split-Path $Exe) "pyr-$PID-1.exe"
$compiler = Join-Path (Split-Path $Exe) "pyr-$PID-2.exe"
$failed = 0
$blocked = @{}
$jobs = @()
try {
    $built = Start-Build $Exe "`"--build=$first`" `"$root\compiler\pyr3.pyr`""
    $built.Process.WaitForExit()
    if (-not (Test-Path $first)) { Write-Host $built.Text.Result; exit 1 }
    $built = Start-Build $first "`"--build=$compiler`" `"$root\compiler\pyr3.pyr`""
    $built.Process.WaitForExit()
    if (-not (Test-Path $compiler)) { Write-Host $built.Text.Result; exit 1 }
    if ((Get-FileHash $first).Hash -ne (Get-FileHash $compiler).Hash) { Write-Host 'Compiler built by itself is different'; exit 1 }
    Write-Host 'Compiler built by itself is the same'

    # The compiler in Pyr has bigger stack, so it can build also this one
    $files = Get-ChildItem "$root\compiler", "$root\examples", "$root\tests" -Recurse -Filter *.pyr |
        Where-Object { $_.Name -ne 'too_nested.pyr' -and $_.FullName -ne "$root\examples\notes.pyr" } # antivirus blocks the built notes
    $index = 0
    foreach ($file in $files) {
        foreach ($target in 'windows-x64', 'linux-x64', 'windows-x64 --debug', 'windows-x64 --debug --no-optimize', 'linux-x64 --debug', 'linux-x64 --debug --no-optimize', 'linux-arm64', 'linux-arm64 --debug', 'linux-arm64 --debug --no-optimize', 'wasm', 'wasm --no-optimize', 'windows-x64 dll', 'windows-x64 dll --debug', 'windows-x64 dll --debug --no-optimize', 'linux-x64 so', 'linux-x64 so --debug', 'linux-x64 so --debug --no-optimize', 'linux-arm64 so', 'linux-arm64 so --debug', 'linux-arm64 so --debug --no-optimize', 'wasm js', 'wasm js --debug', 'wasm js --debug --no-optimize') {
            if ($Quick -and $target -notin 'windows-x64 --debug', 'linux-arm64', 'wasm') { continue }
            $isLibrary = $target -match ' (dll|so)'
            if ($isLibrary -and $file.Directory.Name -ne 'library') { continue }
            $isScript = $target -like '*js*'
            if ($isScript -and $file.Directory.Name -notin 'library', 'wasm') { continue }
            $extension = if ($isLibrary) { if ($target -like '* so*') { '.so' } else { '.dll' } } elseif ($isScript) { '.js' } elseif ($target -eq 'wasm') { '.wasm' } elseif ($target -like 'wasm*') { '.html' } else { '.exe' }
            $index++
            $jobs += @{ File = $file.FullName; Target = $target.Replace(' dll', '').Replace(' js', '').Replace(' so', ''); Header = $isLibrary; First = "$folder\a\$index$extension"; Second = "$folder\b\$index$extension" }
        }
    }

    $n = 0
    $jobs = @($jobs | Where-Object { ($n++ % $Parts) -eq $Part })
    for ($start = 0; $start -lt $jobs.Count; $start += 8) {
        $group = $jobs[$start..([Math]::Min($start + 7, $jobs.Count - 1))]
        foreach ($job in $group) {
            $options = "--target=$($job.Target) `"$($job.File)`""
            $job.Expected = Start-Build $Exe "`"--build=$($job.First)`" $options"
            $job.Actual = Start-Build $compiler "`"--build=$($job.Second)`" $options"
        }
        foreach ($job in $group) {
            $expected = Get-Result $job.Expected
            $actual = Get-Result $job.Actual
            if ($expected -ceq $actual) {
                if ($expected -ne 'exit code 0') { continue }
                $a = Get-Content64 $job.First
                $b = Get-Content64 $job.Second
                if ($job.Target -like 'windows*--debug*' -and $a -ceq $b) { # file for debugger
                    $a = Get-Content64 ([IO.Path]::ChangeExtension($job.First, '.pdb'))
                    $b = Get-Content64 ([IO.Path]::ChangeExtension($job.Second, '.pdb'))
                }
                if ($job.Header -and $a -ceq $b) {
                    $a = Get-Content64 ([IO.Path]::ChangeExtension($job.First, '.h'))
                    $b = Get-Content64 ([IO.Path]::ChangeExtension($job.Second, '.h'))
                }
                if ($job.Header -and $a -ceq $b -and $job.Target -like 'windows*') { # for the linker of C++
                    $a = Get-Content64 ([IO.Path]::ChangeExtension($job.First, '.lib'))
                    $b = Get-Content64 ([IO.Path]::ChangeExtension($job.Second, '.lib'))
                }
                if ($a -ceq $b) { continue }
                $expected = "$($a.Length * 3 / 4) bytes"
                $actual = "$($b.Length * 3 / 4) bytes, content is different"
            }
            $failed++
            Write-Host "FAIL $($job.File) $($job.Target)"
            Write-Host "  C++: $expected"
            Write-Host "  Pyr: $actual"
        }
    }
}
finally {
    foreach ($file in $first, $compiler) { if (Test-Path $file) { Remove-Item $file } }
    Remove-Item -Recurse $folder -ErrorAction $(if ($blocked.Count) { 'SilentlyContinue' } else { 'Stop' })
}
foreach ($it in $blocked.Keys) { Write-Host "Not compared, antivirus blocks it: $it" }
Write-Host "$($jobs.Count - $failed - $blocked.Count) of $($jobs.Count) builds are the same"
if ($failed) { exit 1 }
