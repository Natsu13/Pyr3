# Runs all tests: .\tests\run.ps1 [-Exe path\to\Pyr3.exe] [-Build] [-Target linux-x64] [-Pyr] [-Debugger] [-Jobs 4]
#   library\*.c    programs for gcc which use library built from .pyr with the same name, only on Linux
#   -Build         every program is built to exe first and then the exe is tested, programs from errors with --debug
#                  .addresses are lines which must be printed by --address for addresses from the exe without --debug
#   ok\*.pyr       output must be same as in .expected and exit code 0
#   .input         this is what the program reads from keyboard
#   first line "//run: --memory" are options for Pyr3
#   testing\*.pyr  programs with #test, output without times must be same as in .expected and exit code 1 when there is FAIL
#   errors\*.pyr   output must contain every line of .expected and exit code 1
#   -Target        the same for other platform, programs for Linux run in WSL and there are also tests in linux\
#   -Target wasm   programs run in Node by library\web\web.js. When there is also .mjs, the program is built as library .js and Node runs the .mjs
#   -Target linux-arm64 -Remote name@address    programs for ARM64 run on other computer by ssh, there are also tests in arm64\.
#                  They are in a temporary folder there, two run at the same time and at the end is the folder deleted
#   -Pyr           programs are run by the compiler in Pyr, it's built by the exe first. With linux-arm64 it runs on the other computer
#   -Debugger      as -Build, but every exe is built for debugger with --debug --no-optimize
#   -Only          only these tests, for example -Only "ok\json*,errors\json*"
#   -Jobs          how many tests run at the same time, default is one for every core. They are printed as they end, failed ones once more at the end
param([string]$Exe, [switch]$Build, [string]$Target, [string]$Remote, [switch]$Pyr, [switch]$Debugger, [string]$Only, [int]$Jobs = [Environment]::ProcessorCount)

$ErrorActionPreference = 'Stop'
if ($Debugger) { $Build = $true }
if ($Target) { $Build = $true } else { $Target = 'windows-x64' }
if ($Pyr) { $Build = $false }
$isLinux = $Target -like 'linux*'
$isArm = $Target -like '*arm64'
$isWasm = $Target -eq 'wasm'
if ($isWasm -and $Pyr) { Write-Host 'Compiler in Pyr needs files, it can not run in WebAssembly'; exit 2 }
if ($isArm -and -not $Remote) { Write-Host 'Programs for ARM64 need a computer where they can run: -Remote name@address'; exit 2 }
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

$folder = Join-Path ([IO.Path]::GetTempPath()) "pyr3-tests-$PID-$(Get-Random)"
New-Item -ItemType Directory $folder | Out-Null

#Also every worker needs them
$functions = {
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
        $info.WorkingDirectory = $folder #tests can create files there, every one has its own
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

    #wsl.exe can't pass all letters in arguments
    function Get-LinuxPath($path) { '/mnt/' + $path.Substring(0, 1).ToLower() + $path.Substring(2).Replace('\', '/') }
    function Start-Linux($command, $keyboard) {
        [IO.File]::WriteAllText("$folder\start.sh", "export DISPLAY=`${DISPLAY:-:0} LD_LIBRARY_PATH=.`n$(if (-not $isC) { 'exec ' })$command`n")
        return Start-Program 'wsl.exe' "-e sh `"$(Get-LinuxPath "$folder\start.sh")`"" $keyboard
    }

    #Library for the test is built next to it, then it's used by #foreign "name.dll" or "name.so"
    function Get-LibraryProblem {
        $file = "$root\tests\library\$library"
        $debug = if ($Debugger) { '--debug --no-optimize' } else { '' }
        $builder = if ($Pyr) { $compiler } else { $Exe }
        $built = "$folder\$([IO.Path]::ChangeExtension($library, $(if ($isLinux) { '.so' } else { '.dll' })))"
        if ($Pyr -and $isLinux) { $result = Start-Linux "'$(Get-LinuxPath $compiler)' '--build=$(Get-LinuxPath $built)' '$(Get-LinuxPath $file)'" }
        else { $result = Start-Program $builder "$debug --target=$Target `"--build=$built`" `"$file`"" }
        if ($result.Code -ne 0) { return "library can't be built:`n$($result.Output)" }
    }

    function Start-Build($built) {
        if ($isAddresses) { return Start-Program $Exe "--target=$Target `"--build=$built`" `"$($test.FullName)`"" }
        $debug = if ($Debugger) { '--debug --no-optimize' } elseif ($isError) { '--debug' } else { '' }
        return Start-Program $Exe "$options $debug --target=$Target `"--build=$built`" `"$($test.FullName)`""
    }

    #These two return the problem or nothing
    function Get-Problem($result) {
        if ($null -eq $result.Code) { return 'did not finish in 20 seconds' }
        if ($isAddresses) { return Get-AddressesProblem $result }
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
            $missing = $expected.Split("`n") | Where-Object { -not $output.Contains($_) -and -not ($Build -and $_ -match ' warning: ') } #built program doesn't print warnings of the compiler
            if ($missing) { $problem = "missing in output: $($missing -join ' | ')" }
        }
        elseif ($output -cne $expected) { $problem = "expected:`n$expected" }
        if ($problem) { return "$problem`noutput:`n$output" }
    }

    #Lines which --address of the compiler finds for addresses printed by exe without --debug
    function Get-AddressesProblem($result) {
        $addresses = [regex]::Matches($result.Output, '0x[0-9A-F]+') | ForEach-Object { "--address=$($_.Value)" } | Select-Object -Unique
        $output = (Start-Program $Exe "--target=$Target $addresses `"$($test.FullName)`"").Output
        $missing = (Read-Text ([IO.Path]::ChangeExtension($test.FullName, '.addresses'))).Split("`n") | Where-Object { -not $output.Contains($_) }
        if ($result.Code -ne 1 -or $result.Output -match 'called from [^0]' -or $missing) {
            return "missing $($missing -join ' | ')`noutput:`n$($result.Output)`n$output"
        }
    }
}
. $functions

#With UTF-8 in the console .NET would write BOM before the input of program
$inputEncoding = [Console]::InputEncoding
try { [Console]::InputEncoding = New-Object Text.UTF8Encoding $false } catch { } #there doesn't have to be any console

#Prelude, runtime and modules are searched next to the exe
if ($Pyr) {
    $compiler = if ($isArm) { "$folder\pyr" } else { Join-Path (Split-Path $Exe) "pyr-run-$PID.exe" }
    $result = Start-Program $Exe "--target=$Target `"--build=$compiler`" `"$root\compiler\pyr3.pyr`""
    if ($result.Code -ne 0) { Write-Host $result.Output; exit 1 }
}

$run_test = {
    if ($library) {
        $problem = Get-LibraryProblem
        if ($problem) { return $problem }
    }
    if ($isC) {
        Copy-Item $test.FullName $folder
        $result = Start-Linux $c_command
    }
    elseif ($Pyr -and $isLinux) {
        $options = $options.Replace("=$root/", "=$(Get-LinuxPath $root)/")
        $result = Start-Linux "'$(Get-LinuxPath $compiler)' $options '$(Get-LinuxPath $test.FullName)' $arguments" $keyboard
    }
    elseif ($Pyr) { $result = Start-Program $compiler "$options `"$($test.FullName)`" $arguments" $keyboard }
    elseif ($Build) {
        $script = [IO.Path]::ChangeExtension($test.FullName, '.mjs')
        $isScript = $isWasm -and (Test-Path $script)
        $built = Join-Path $folder "$($test.BaseName)$(if ($isScript) { '.js' } elseif ($isWasm) { '.wasm' } else { '.exe' })"
        $result = Start-Build $built
        if ($result.Code -eq 0) {
            if ($isLinux) { $result = Start-Linux "'$(Get-LinuxPath $built)' $arguments" $keyboard }
            elseif ($isScript) {
                Copy-Item $script $folder
                [IO.File]::WriteAllText("$folder\package.json", '{ "type": "module" }')
                $result = Start-Program 'node' "`"$folder\$($test.BaseName).mjs`""
            }
            elseif ($isWasm) { $result = Start-Program 'node' "`"$root\library\web\web.js`" `"$built`" $arguments" $keyboard }
            else { $result = Start-Program $built $arguments $keyboard }
        }
    }
    else { $result = Start-Program $Exe "$options `"$($test.FullName)`" $arguments" $keyboard }
    Get-Problem $result
}

#File start.sh is there only when something must run on the other computer. Without -Pyr are errors of the compiler checked here
$build_test = {
    $command = "../program $arguments"
    $library_command = ''
    if ($library -and $Pyr) { $library_command = "../../pyr --build=$([IO.Path]::ChangeExtension($library, '.so')) ../../tests/library/$library > built || exit`n" }
    elseif ($library) {
        $problem = Get-LibraryProblem
        if ($problem) { return $problem }
        $library_command = "cp ../*.so ../*.h .`n"
    }
    if ($isC) {
        Copy-Item $test.FullName $folder
        $command = "cp ../*.c .`n$c_command"
    }
    elseif ($Pyr) { $command = "../../pyr $($options.Replace("=$root/", '=../../')) '../../tests/$($test.Directory.Name)/$($test.Name)' $arguments" }
    else {
        $result = Start-Build "$folder\program"
        if ($result.Code -ne 0) { return Get-Problem $result }
    }
    [IO.File]::WriteAllText("$folder\start.sh", "export DISPLAY=`${DISPLAY:-:0} LD_LIBRARY_PATH=.`n$library_command$(if (-not $isC) { 'exec ' })$command`n")
    if ($keyboard) { Copy-Item $keyboard "$folder\input" } else { [IO.File]::WriteAllText("$folder\input", '') }
}

#Without arguments runs everything, otherwise one test. Every result is one line: number of test, exit code, time and output
$remote_script = @'
if [ -z "$1" ]; then
    if [ -f pyr ]; then chmod +x pyr; fi
    ls -d [0-9]* | sort -n | nice xargs -P 2 -n 1 sh run.sh
    exit
fi
mkdir "$1/run"
cd "$1/run"
if [ -f ../program ]; then chmod +x ../program; fi
start=$(date +%s%N)
ulimit -f 20480 #10 MB, program which prints all the time would fill the disk
timeout 20 sh ../start.sh < ../input > ../output 2> /dev/null
code=$?
time=$((($(date +%s%N) - start) / 1000000))
echo "$1 $code $time $(base64 -w 0 ../output)" > ../result
flock ../../run.sh cat ../result
rm -f ../program
'@

$folders = @("$PSScriptRoot\ok\*.pyr", "$PSScriptRoot\errors\*.pyr")
if (-not $Build -or ($Pyr -and $isLinux)) { $folders += "$PSScriptRoot\testing\*.pyr" } #tests always run where the compiler is
if ($isLinux) { $folders += "$PSScriptRoot\linux\*.pyr" }
if ($isArm) { $folders += "$PSScriptRoot\arm64\*.pyr" }
if ($isWasm) { $folders += "$PSScriptRoot\wasm\*.pyr" }
$only_x64 = 'ok\asm', 'ok\run_asm', 'errors\asm_errors', 'errors\asm_crash', 'errors\run_asm', 'linux\syscall' #others for ARM64 are in arm64
#Machine code, threads, files and other things of the system can't be in WebAssembly, prelude_own has only its own processors
$not_in_wasm = 'strict_freed', 'strict_written', 'strict_twice', 'strict_behind', 'asm', 'asm_crash', 'arguments_module', 'editor_names', 'editor_places', 'editor_uses', 'file_module', 'folder_module', 'garbage_collector', 'http_module', 'https_module', 'input_module', 'memory_places', 'net_module', 'prelude_own', 'process_module',
    'return_more_threads', 'static_if_module', 'system_module', 'thread_module', 'calls_thread', 'thread_index', 'thread_overflow', 'window_module', 'draw_module', 'clipboard_module', 'storage_module'
#Window needs running desktop, programs find it by DISPLAY
$hasScreen = $false
#Test of https needs openssl for its server, on Windows it's with Git
if (-not $isLinux -and -not (Get-Command openssl -ErrorAction SilentlyContinue)) { $env:PATH += ";$env:ProgramFiles\Git\mingw64\bin" }
if ($Remote) { ssh.exe -o BatchMode=yes $Remote 'command -v openssl > /dev/null' } elseif ($isLinux) { wsl.exe -e sh -c 'command -v openssl > /dev/null' } else { $null = Get-Command openssl -ErrorAction SilentlyContinue; $global:LASTEXITCODE = if ($?) { 0 } else { 1 } }
$hasOpenssl = $LASTEXITCODE -eq 0
if (-not $hasOpenssl) { Write-Host 'There is no openssl, test of https is skipped' }
if ($isLinux) {
    if ($Remote) { ssh.exe -o BatchMode=yes $Remote 'test -S /tmp/.X11-unix/X0' } else { wsl.exe -e test -S /tmp/.X11-unix/X0 }
    $hasScreen = $LASTEXITCODE -eq 0
    if (-not $hasScreen) { Write-Host 'There is no screen, tests with window are skipped' }
    if ($Remote) { ssh.exe -o BatchMode=yes $Remote 'command -v gcc > /dev/null' } else { wsl.exe -e sh -c 'command -v gcc > /dev/null' }
    $hasC = $LASTEXITCODE -eq 0
    if (-not $hasC) { Write-Host 'There is no gcc, programs in C are skipped' }
}
#Programs in C which use library made from .pyr with the same name
if ($hasC) { $folders += "$PSScriptRoot\library\*.c" }
$tests = @(foreach ($test in Get-ChildItem $folders) {
    $name = "$($test.Directory.Name)\$($test.BaseName)"
    if ($Only -and -not ($Only.Split(',') | Where-Object { $name -like $_ })) { continue }
    if ($isArm -and $name -in $only_x64) { continue }
    $isError = $test.Directory.Name -eq 'errors' -or $name -like 'arm64\*_errors' -or $name -like 'wasm\*_errors'
    $isTesting = $test.Directory.Name -eq 'testing'
    $isC = $test.Extension -eq '.c'
    $c_command = "gcc -Wall -Wextra -Werror $($test.Name) ./$($test.BaseName).so -o program && exec ./program"

    $options = if ((Get-Content $test.FullName -TotalCount 1) -match '^//run: (.+)$') { $Matches[1].Replace('=tests/', "=$root/tests/") } else { '' }
    $arguments = if ((Get-Content $test.FullName -TotalCount 1 -Encoding UTF8) -match '^//arguments: (.+)$') { $Matches[1] } else { '' }
    $library = if ((Get-Content $test.FullName -TotalCount 1) -match '^//library: (.+)$') { $Matches[1] } elseif ($isC) { "$($test.BaseName).pyr" } else { '' }
    $keyboard = [IO.Path]::ChangeExtension($test.FullName, '.input')
    if (-not (Test-Path $keyboard)) { $keyboard = $null }
    #--check makes no exe. Debuger with memory is only in the compiler in C++. Without the library Windows doesn't start the exe at all
    if (($Build -and $options -match '--(memory|bytecode|check)') -or ($Pyr -and $options -match '--memory')) { continue }
    if (($Pyr -or (Split-Path $Exe -Leaf) -eq 'pyr.exe') -and $test.BaseName -eq 'too_nested') { continue } #this compiler has bigger stack
    if (($Build -or $isLinux) -and $test.BaseName -in 'missing_library', 'missing_procedure') { continue }
    if ($isWasm -and $library) { continue }
    if (($isLinux -or $isWasm) -and (Select-String -Quiet '#foreign ".*\.dll"' $test.FullName) -and -not (Select-String -Quiet '#if OS == Linux' $test.FullName)) { continue }
    if ($isLinux -and -not $hasScreen -and $test.BaseName -in 'window_module', 'draw_module', 'window_focus', 'clipboard_module') { continue }
    if (($isLinux -or $isWasm) -and $test.BaseName -in 'gamepad_xinput', 'gamepad_sony') { continue }
    if (-not $hasOpenssl -and $test.BaseName -eq 'https_module') { continue }
    if ($isWasm -and ($test.BaseName -in $not_in_wasm -or $name -in $not_in_wasm)) { continue }

    $values = @{ test = $test; isError = $isError; isTesting = $isTesting; options = $options; arguments = $arguments; library = $library; isC = $isC; c_command = $c_command; keyboard = $keyboard; isAddresses = $false }
    @{ Name = $name; Values = $values }
    if ($Build -and (Test-Path ([IO.Path]::ChangeExtension($test.FullName, '.addresses')))) {
        $values = $values.Clone()
        $values.isAddresses = $true
        @{ Name = "$name addresses"; Values = $values }
    }
})
if (-not $tests) { Write-Host 'There are no such tests for this target'; Remove-Item -Recurse $folder; exit 0 }

$common = @{ Exe = $Exe; compiler = $compiler; Target = $Target; Build = $Build; Pyr = $Pyr; Debugger = $Debugger; isLinux = $isLinux; isWasm = $isWasm; root = $root }
$worker = {
    param($functions, $script, $common, $values, $folder)
    $ErrorActionPreference = 'Stop'
    foreach ($it in $common, $values) { foreach ($name in $it.Keys) { Set-Variable $name $it[$name] } }
    . ([scriptblock]::Create($functions))
    New-Item -ItemType Directory $folder | Out-Null
    $watch = [Diagnostics.Stopwatch]::StartNew()
    try { $problem = . ([scriptblock]::Create($script)) } catch { $problem = "$_ $($_.InvocationInfo.PositionMessage)" }
    @{ Problem = $problem; Time = $watch.ElapsedMilliseconds }
}

$failed = @()
function Write-Result($name, $time, $problem) {
    $time = '{0,6} ms' -f [int]$time
    if (-not $problem) { Write-Host "ok   $time  $name"; return }
    $script:failed += $name
    Write-Host "FAIL $time  ${name}: $problem`n" -ForegroundColor Red
}

#Sends all built programs in one file and reads results as the tests end
function Start-Remote($programs) {
    $count = $programs.Count
    #Compiler needs also its library, it's next to the exe, and sources of the tests
    $compiler_files = if ($Pyr) { @('pyr', '-C', (Split-Path $Exe), 'prelude.pyr', 'runtime.pyr', 'linux.pyr', 'windows.pyr', 'modules', '-C', $root, 'tests', 'examples/lib') } else { @() }
    [IO.File]::WriteAllText("$folder\run.sh", $remote_script.Replace("`r", '') + "`n")
    & "$env:SystemRoot\System32\tar.exe" -czf "$folder\programs.tar.gz" -C $folder run.sh $programs.Keys $compiler_files
    if ($LASTEXITCODE -ne 0) { throw "tar.exe can't pack the programs" }

    $info = New-Object Diagnostics.ProcessStartInfo 'ssh.exe', "-o BatchMode=yes $Remote `"D=`$(mktemp -d /tmp/pyr3-tests-XXXXXX) && cd `$D && tar xzf - && sh run.sh; cd /; rm -rf `$D`""
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $packed = [IO.File]::OpenRead("$folder\programs.tar.gz")
        try { $packed.CopyTo($process.StandardInput.BaseStream) } catch { } finally { $packed.Close() } #ssh writes why it doesn't work
        try { $process.StandardInput.Close() } catch { }
        while ($null -ne ($line = $process.StandardOutput.ReadLine())) {
            $index, $code, $time, $output = $line.Split(' ')
            $test = $programs[$index]
            if (-not $test) { continue }
            $programs.Remove($index)
            $output = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String("$output")).Replace("`r", '').TrimEnd("`n")
            $result = @{ Code = if ($code -eq '124') { $null } else { [int]$code }; Output = $output }
            Write-Result $test.Name $time (Get-RemoteProblem $test.Values "$folder\$index" $result)
        }
    }
    finally { if (-not $process.HasExited) { $null = $process.WaitForExit(5000) }; if (-not $process.HasExited) { $process.Kill() } }
    if ($programs.Count -eq $count) { throw "No program ran on $Remote" }
    foreach ($test in $programs.Values) { Write-Result $test.Name 0 "no result from $Remote" }
}
function Get-RemoteProblem($values, $folder, $result) {
    foreach ($name in $values.Keys) { Set-Variable $name $values[$name] }
    Get-Problem $result
}

$watch = [Diagnostics.Stopwatch]::StartNew()
$pool = [RunspaceFactory]::CreateRunspacePool(1, [Math]::Max($Jobs, 1))
$pool.Open()
try {
    if ($isLinux -and -not $isArm) { & wsl.exe -e true } #the start of WSL can be longer than the limit of test
    $script = if ($isArm) { "$build_test" } else { "$run_test" }
    $programs = @{}
    $index = 0
    $running = foreach ($test in $tests) {
        $index++
        $shell = [PowerShell]::Create()
        $shell.RunspacePool = $pool
        $null = $shell.AddScript($worker).AddArgument("$functions").AddArgument($script).AddArgument($common).AddArgument($test.Values).AddArgument("$folder\$index")
        @{ Name = $test.Name; Index = "$index"; Values = $test.Values; Shell = $shell; Handle = $shell.BeginInvoke() }
    }
    while ($running) {
        $ended, $running = $running.Where({ $_.Handle.IsCompleted }, 'Split')
        foreach ($test in $ended) {
            $result = $test.Shell.EndInvoke($test.Handle)[0]
            $test.Shell.Dispose()
            if ($isArm -and -not $result.Problem -and (Test-Path "$folder\$($test.Index)\start.sh")) { $programs[$test.Index] = $test; continue }
            Write-Result $test.Name $result.Time $result.Problem
        }
        if (-not $ended) { Start-Sleep -Milliseconds 10 }
    }
    if ($programs.Count) { Start-Remote $programs }
}
finally {
    $pool.Close()
    Remove-Item -Recurse $folder
    if ($Pyr -and -not $isArm) { Remove-Item $compiler }
    try { [Console]::InputEncoding = $inputEncoding } catch { }
}
Write-Host
foreach ($name in $failed | Sort-Object) { Write-Host "failed: $name" -ForegroundColor Red }
Write-Host "$($tests.Count - $failed.Count) of $($tests.Count) tests passed in $([Math]::Round($watch.Elapsed.TotalSeconds)) s"
if ($failed) { exit 1 }
