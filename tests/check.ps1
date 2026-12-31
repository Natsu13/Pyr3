# Runs only tests for what changed since the last commit: .\tests\check.ps1 [-Since HEAD~1] [-Files "library/modules/json.pyr"] [-Full] [-Remote name@address]
#   module, test or example   tests which use it in Windows, Linux (WSL) and WebAssembly, mostly to 20 seconds
#   compiler or runtime       all tests in Windows with both compilers and shorter comparison of them, about a minute and a half
#   vscode\                   small programs of the plugin
#   -Full                     everything, about 10 minutes. With -Remote also tests on the other computer, for example Raspberry Pi
# Changed files from library\ are copied next to Pyr3.exe, as the build of the project does it
param([string]$Since = 'HEAD', [string]$Files, [switch]$Full, [string]$Remote, [string]$Exe)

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
$watch = [Diagnostics.Stopwatch]::StartNew()

$changed = @(& git -C $root -c core.quotepath=off -c core.safecrlf=false diff --name-only $Since) + @(& git -C $root -c core.quotepath=off ls-files --others --exclude-standard)
if ($LASTEXITCODE -ne 0) { exit 2 }
if ($Files) { $changed = $Files.Replace('\', '/').Split(',') }
$source = Get-ChildItem "$root\Pyr3" -File | Where-Object { $_.Extension -in '.cpp', '.h' } | Sort-Object LastWriteTime | Select-Object -Last 1
if ($source.LastWriteTime -gt (Get-Item $Exe).LastWriteTime) { Write-Host "$($source.Name) is newer than $Exe, build the project first."; exit 2 }
foreach ($file in Get-ChildItem "$root\library" -Recurse -File) {
    $copy = Join-Path (Split-Path $Exe) $file.FullName.Substring("$root\library\".Length)
    if (-not (Test-Path $copy) -or (Get-FileHash $copy).Hash -ne (Get-FileHash $file.FullName).Hash) { Copy-Item $file.FullName $copy }
}

$tasks = @()
function Add-Task($name, $file, $arguments) {
    if ($file -like '*.js') { $script:tasks += @{ Name = $name; File = 'node'; Arguments = "`"$root\$file`" $arguments" } }
    else { $script:tasks += @{ Name = $name; File = 'powershell.exe'; Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$PSScriptRoot\$file`" -Exe `"$Exe`" $arguments" } }
}

# Output is printed when the task ends, without tests which are right. Returns when all of them ended
function Wait-Tasks {
    $running = foreach ($task in $script:tasks) {
        $info = New-Object Diagnostics.ProcessStartInfo $task.File, $task.Arguments
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.RedirectStandardOutput = $true
        $info.RedirectStandardError = $true
        $process = [Diagnostics.Process]::Start($info)
        @{ Name = $task.Name; Process = $process; Output = $process.StandardOutput.ReadToEndAsync(); Errors = $process.StandardError.ReadToEndAsync() }
    }
    foreach ($it in $running) {
        $it.Process.WaitForExit()
        $lines = ($it.Output.Result + $it.Errors.Result).Replace("`r", '').Split("`n") | Where-Object { $_.Trim() -and $_ -notmatch '^(ok  |Testing |Compiler built by itself is the same)' }
        if ($it.Process.ExitCode -ne 0) { $script:failed += $it.Name; Write-Host "FAIL $($it.Name)" -ForegroundColor Red }
        foreach ($line in $lines) { Write-Host "$($it.Name): $line" }
    }
    $script:tasks = @()
}
$failed = @()
$cores = [Environment]::ProcessorCount

if ($Full) {
    $some = [Math]::Max([int]($cores / 3), 2)
    foreach ($kind in '', '-Pyr', '-Debugger') {
        Add-Task "Windows $kind" 'run.ps1' "$kind -Jobs $some"
        Add-Task "Linux $kind" 'run.ps1' "$kind -Target linux-x64 -Jobs $some"
        if ($Remote) { Add-Task "$Remote $kind" 'run.ps1' "$kind -Target linux-arm64 -Remote $Remote -Jobs $some" }
        Wait-Tasks
    }
    Add-Task 'Windows -Build' 'run.ps1' "-Build -Jobs $some"
    Add-Task 'WebAssembly' 'run.ps1' "-Target wasm -Jobs $some"
    Add-Task 'lexer' 'lexer.ps1' ''
    Add-Task 'Visual Studio' 'msvc.ps1' ''
    Add-Task 'gdb' 'gdb.ps1' ''
    Add-Task 'pdb' 'pdb.ps1' ''
    Add-Task 'debugger' 'debugger.ps1' $(if ($Remote) { "-Remote $Remote" })
    if ($Remote) { Add-Task "gdb $Remote" 'gdb.ps1' "-Remote $Remote" }
    Wait-Tasks
    foreach ($part in 0..3) { Add-Task "compilers $($part + 1)/4" 'compiler.ps1' "-Part $part -Parts 4" }
    Wait-Tasks
    Add-Task 'plugin' 'vscode\test\test.js' ''
    Wait-Tasks
}
else {
    $isPlugin = $changed -match '^vscode/(src|test|syntaxes)/'
    $isCompiler = $changed -match '^(Pyr3/.*\.(cpp|h)|compiler/.*\.pyr|library/[^/]*\.pyr)$'
    $isAll = $isCompiler -or $changed -contains 'tests/run.ps1'
    if ($isAll) { Add-Task 'Windows' 'run.ps1' ''; Wait-Tasks }
    if ($isCompiler) {
        Add-Task 'Windows -Pyr' 'run.ps1' "-Pyr -Jobs $([int]($cores / 2))"
        foreach ($part in 0..2) { Add-Task "compilers $($part + 1)/3" 'compiler.ps1' "-Quick -Part $part -Parts 3" }
        if ($changed -match '^(Pyr3/(Pyr3|PeWriter|Exports)|compiler/(pyr3|files|exports))\.') { Add-Task 'Visual Studio' 'msvc.ps1' '' }
        if ($changed -match '^(Pyr3|compiler)/.*(optimizer|native|generator|notes|places|dwarf|debug)') { Add-Task 'gdb' 'gdb.ps1' '' }
        if ($changed -match '^(Pyr3|compiler)/.*(optimizer|native|generator|notes|places|pdb|debug|PeWriter|files)') { Add-Task 'pdb' 'pdb.ps1' '' }
        if ($changed -match '^(Pyr3|compiler)/.*(lexer|token)') { Add-Task 'lexer' 'lexer.ps1' '' }
        Wait-Tasks
    }

    if ($changed -match '^((Pyr3|compiler)/.*(debug|PeWriter|ElfWriter|files|pdb_types|PdbTypes)|examples/lib/(debugger|watch)\.|library/modules/process\.|tests/debugger)') { Add-Task 'debugger' 'debugger.ps1' ''; Wait-Tasks }

    # Other targets only for their own files, or for tests of the changed modules
    $modules = @{}
    foreach ($it in $changed) { if ($it -match '^(?:library/modules|examples/lib)/(.*)\.pyr$') { $modules[$Matches[1]] = $true } }
    if ($changed -match '^library/web/') { foreach ($it in 'window', 'sound', 'clipboard', 'http', 'gamepad', 'storage') { $modules[$it] = $true } }
    $imports = @{}
    foreach ($file in Get-ChildItem "$root\library\modules", "$root\tests", "$root\examples" -Recurse -Filter *.pyr) {
        $imports[$file.FullName] = @([regex]::Matches([IO.File]::ReadAllText($file.FullName), '#import\s*"([^"\r\n\\<>|*?]+)"') | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_.Groups[1].Value) })
    }
    do { # module which uses changed module
        $count = $modules.Count
        foreach ($file in $imports.Keys) {
            if ($file -like '*\library\modules\*' -and ($imports[$file] | Where-Object { $modules[$_] })) { $modules[[IO.Path]::GetFileNameWithoutExtension($file)] = $true }
        }
    } while ($modules.Count -ne $count)

    $names = @{}
    $examples = @()
    foreach ($file in $imports.Keys) {
        $path = $file.Substring("$root\".Length).Replace('\', '/')
        $folder, $name = (Split-Path (Split-Path $file) -Leaf), [IO.Path]::GetFileNameWithoutExtension($file)
        if ($path -eq 'examples/notes.pyr' -or $path -like 'library/*' -or $path -like 'examples/lib/*' -or $path -like 'tests/gdb/*' -or $path -like 'tests/debugger/*' -or -not (($changed -contains $path) -or ($imports[$file] | Where-Object { $modules[$_] }))) { continue }
        if ($path -like 'examples/*') { $examples += $file } else { $names["$folder\$name"] = $true }
    }
    foreach ($it in $changed) { if ($it -match '^tests/(?!gdb/|debugger/)([^/]+)/([^/]+)\.(expected|input|mjs|c|addresses)$') { $names["$($Matches[1])\$($Matches[2])"] = $true } }

    $only = ($names.Keys | Sort-Object) -join ','
    if ($only) {
        if (-not $isAll) { Add-Task 'Windows' 'run.ps1' "-Only `"$only`" -Jobs 6" }
        Add-Task 'Linux' 'run.ps1' "-Target linux-x64 -Only `"$only`" -Jobs 6"
        Add-Task 'WebAssembly' 'run.ps1' "-Target wasm -Only `"$only`" -Jobs 6"
        Wait-Tasks
    }
    foreach ($kind in @{ Files = 'linux|elf|dwarf|arm64'; Name = 'Linux'; Target = 'linux-x64' }, @{ Files = 'wasm|web'; Name = 'WebAssembly'; Target = 'wasm' }) {
        if ($changed -match "^(Pyr3|compiler|library)/[^/]*($($kind.Files))[^/]*\.(cpp|h|pyr)$") { Add-Task "$($kind.Name), all" 'run.ps1' "-Target $($kind.Target)" ; Wait-Tasks }
    }
    if ($examples) { # it's enough that they can be built
        $built = Join-Path ([IO.Path]::GetTempPath()) "pyr3-check-$PID-$(Get-Random).exe"
        foreach ($file in $examples | Sort-Object) {
            $output = & $Exe "--build=$built" $file
            if ($LASTEXITCODE -eq 0) { continue }
            $failed += Split-Path $file -Leaf
            Write-Host "FAIL $(Split-Path $file -Leaf)" -ForegroundColor Red
            $output | Select-Object -First 8 | ForEach-Object { Write-Host "  $_" }
        }
        if (Test-Path $built) { Remove-Item $built -ErrorAction SilentlyContinue }
        Write-Host "examples: $($examples.Count) built"
    }
    if ($isPlugin) { Add-Task 'plugin' 'vscode\test\test.js' '--quick'; Wait-Tasks }
    if (-not ($isAll -or $only -or $examples -or $isPlugin)) { Write-Host 'Nothing what has tests was changed' }
}

Write-Host
if ($failed) { Write-Host "Failed: $($failed -join ', ')" -ForegroundColor Red } else { Write-Host 'Everything passed' }
Write-Host "$([Math]::Round($watch.Elapsed.TotalSeconds)) s"
if ($failed) { exit 1 }
