# Pyr3
New programming language which makes real machine code for 64 bit Windows and Linux, on Linux for x64 and also ARM64 (Raspberry Pi).
Every program can be built for all of them from one computer, see [targets](#targets).

It has two compilers and both make exactly the same exe:
- `Pyr3` in `Pyr3/` is written in C++, it runs only on Windows
- `pyr` in `compiler/` is written in Pyr3 itself, it runs on Windows and also on Linux (x64 and ARM64)

## Download
Finished compiler `pyr` for Windows, Linux x64 and Linux ARM64 (`pyr-linux-arm64.tar.gz`) is in [releases](https://github.com/Natsu13/Pyr3/releases/latest), with everything what it needs and with examples:
```
tar xzf pyr-linux-x64.tar.gz
cd pyr-linux-x64
./pyr examples/01_variables.pyr
```
## Build
### Windows
Open `Pyr3.sln` in Visual Studio 2022 (C++17) and build it for x64. The result is `Release\Pyr3.exe` (or `Debug\Pyr3.exe`) and everything what it needs is copied next to it:
```
Release\Pyr3.exe examples\01_variables.pyr
```

### Compiler in Pyr
It's built by the first one and it needs nothing else, no Visual Studio and no C++. Run it in the main folder of the repository:
```
Release\Pyr3.exe --build=library\pyr.exe compiler\pyr3.pyr
library\pyr.exe examples\01_variables.pyr
```
It must be in the same folder as `prelude.pyr`, `runtime.pyr`, `windows.pyr`, `linux.pyr`, `web.pyr` and folders `modules` and `web`, that's why it is in `library`.

### Linux
Thanks to the compiler in Pyr the language works on Linux too. The first `pyr` for Linux can be downloaded from [releases](https://github.com/Natsu13/Pyr3/releases/latest)
or made on Windows, by any of the two compilers:
```
Release\Pyr3.exe --build=library\pyr --target=linux-x64 compiler\pyr3.pyr
```
For ARM64, for example Raspberry Pi with 64 bit system, only the target is different and everything else is the same there:
```
Release\Pyr3.exe --build=library\pyr --target=linux-arm64 compiler\pyr3.pyr
```
Copy `library/pyr` to the folder `library` of the repository on Linux (glibc 2.34 or newer). In WSL it's enough to go to the same folder:
```
chmod +x library/pyr
./library/pyr examples/01_variables.pyr            runs the program
./library/pyr --build examples/01_variables.pyr    creates file 01_variables for Linux
```
From now on Windows isn't needed, the compiler builds also itself. Running file can't be replaced, so the new one has other name first:
```
./library/pyr --build=library/pyr2 compiler/pyr3.pyr
mv library/pyr2 library/pyr
```
Programs for Windows and for the other processor can be made there too, with [`--target`](#targets). More about this compiler is in [Compiler in Pyr](#compiler-in-pyr-1).

## Run
```
Pyr3 [options] file.pyr [arguments of the program]
```
The file is searched in the current folder and then next to the exe. Options must be before it, everything behind it belongs to the program.

- `--build` creates `file.exe` in the current folder instead of run, `--build=name.exe` uses other name and `--build=name.dll`, `--build=name.so` or `--build=name.js` makes [library](#library) for other programs
- `--check` only prints errors, the program and `#run` don't run and `main` can be missing. `--check=other.txt` reads the code from this file instead, so editor can check text which isn't saved yet. The file itself and those from `--unsaved` don't have to exist.
  `--unsaved=lib.pyr=other.txt` does the same for imported file `lib.pyr` and can be there more times.
- `--target=name` is for `--build`, the exe is for other system or processor: `windows-x64`, `linux-x64`, `linux-arm64` or `wasm`, see [targets](#targets). `--build=name.html` and `--build=name.js` use `wasm` also without it, `--build=name.so` uses `linux-x64`
- `--debug` is for `--build`, errors in the exe show lines and names of procedures. Without it the exe is much smaller and there are only addresses. For Windows it also creates `file.pdb` for [Visual Studio](#debugging-in-visual-studio), for Linux is everything for [gdb](#debugging-in-gdb) in the file itself
- `--test` runs [tests](#tests-in-the-program) instead of the program, `--test=name` only one of them and it can be used more times
- `--test --build` creates the exe only when all tests passed and prints only the failed ones. `--test --run` runs the program then
- `--debug-text=file.txt` is for `--build --debug`, it writes lines, procedures, variables and types also as text, without `--no-optimize` also registers where the variables are, so you can write own debugger. The editor in examples uses it
- `--address=0x1A3F` prints the line for address from error of exe without `--debug`, it can be used more times. It needs the same source code, compiler and options as `--build` had
- `--no-console` is for `--build`, the exe opens no console window. On Linux it changes nothing
- `--prelude=file.pyr` starts with this file instead of `prelude.pyr` next to the exe
- `--no-prelude` runs `main` directly, only `print`, `assert`, `malloc` and `free` are defined
- `--no-checks` doesn't check indexes of arrays and strings, it's a bit faster but wrong index can read or damage other memory
- `--time` prints time of compilation and run, with `--build` time of the whole build. It's in `ms`, from one second `32.218 s` and from one minute `1 min 5.2 s`
- `--tokens` prints only tokens of the file, nothing runs
- `--no-optimize` leaves the bytecode as it was made, normally `BytecodeOptimizer` makes it shorter and faster
- `--bytecode` prints bytecode of the program before run, without procedures from runtime. Every register has name of the variable which is there, `v0(count)`, and next to it is line of the source code
- `--memory` prints variables of all running procedures, globals and memory from `malloc` at the end of `main`
- `--memory=12` prints the same always before line 12 of the main file, it can be used more times

With `--memory` the program isn't machine code, its bytecode is run by `BytecodeRunner`, because it knows about all variables. It's slower and `#asm` can't be there.
With both of these options the memory is printed also after runtime error. `v0` is register, `+8` is place in memory.

Error shows also line of the code with underlined place, in console it's in color. Environment variable `NO_COLOR` turns the colors off.
```
test.pyr:3,11 error: Unknown identifier 'count'
    3 |     print(count);
      |           ^~~~~
```
Runtime error shows also which procedures were called, from the last one. Procedures from the library are skipped, so when the error is in it, the first is line of your program:
```
test.pyr:1,57 runtime error: Index 5 is out of array with 2 elements
    1 | inner :: (list: s64[], index: s64) -> s64 { return list[index]; }
      |                                                         ^~~~~
  in inner
  called from middle, test.pyr:4,9
  called from main, test.pyr:8,10
```
There are at most 10 calls and then only their count. Procedure with `#inline` or `#caller` has no own line there and nothing is known about calls through system or other library.
It isn't there for errors in `#run` and with `--memory`, which prints all procedures with their variables.

### Tests in the program
Tests are written next to the code which they check, outside of procedures. The name must be there only once in the file:
```
half :: (x: s64) -> s64 { return x / 2; }

#test "half" { assert(half(8) == 4); }
#test "odd number" {
    text := format("%d", 5);
    println(half(5));
    assert(half(5) * 2 == 5);
}
```
`Pyr3 --test half.pyr` runs them. The program ends with 1 when something failed:
```
ok        0.01 ms  half
FAIL      0.06 ms  odd number
    2
    half.pyr:7,5 runtime error: Assert failed
        7 |     assert(half(5) * 2 == 5);
          |     ^~~~~~
    memory: 24 bytes in 1 blocks at the end, 24 bytes at most, malloc was called 1 times
      half.pyr:5,13 24 bytes

failed: odd number
1 of 2 tests passed in 25 ms
```
- Every test runs in its own process, so the others run also after an error and global variables are always new. `main` isn't needed and it doesn't run, code outside of procedures neither.
- What the test printed and its memory are shown only when it failed. Under memory are places of blocks which weren't freed at the moment of the error.
- `#test "name" (check_memory = true) { }` fails also when something from `malloc` wasn't freed at the end of the test. The error is on the line where the first such block was allocated.
  Texts from `format` and `a + b` are such memory too. Memory which stays in global variables also isn't freed.
- Every test has a time limit of one minute, then it fails with the error on the line where it was: `#test "name" (timeout = 500) { }` changes it to 500 ms and `timeout = 0` is without limit.
- More tests run at the same time, one for every core of the processor. Every one is printed as soon as it ends and names of the failed ones are once more at the end. Tests which use the same file or measure time need `#test "name" (alone = true) { }`, such tests run after the others one by one.
- How the tests run is in `library/modules/testing.pyr`, the compiler only calls its procedure `run` for every test. Arguments behind the name are given to it, so new ones can be added there:
  `run :: (name: string, check_memory := false, timeout := 60000, alone := false, times := 1, body: #block)` allows `#test "name" (times = 5) { }`.
- In normal program is nothing from tests, only their syntax is checked. Tests in imported files don't run, use `--test` on that file.
- Constant `IS_TEST` is `true` only with `--test`. Tests always run on this computer, also with `--build --target=linux-x64`.
- VS Code has a button next to every test and shows the error directly in the code, see [vscode](vscode/README.md).

Exe has no source code inside. With `--debug` its errors have the place and the calls. Without it are there no names and instead of calls are addresses in the code:
```
test.pyr:1,57 runtime error: Index 5 is out of array with 2 elements
  in 0x517
  called from 0x56A
```
```
Pyr3 --address=0x56A test.pyr
0x56A is test.pyr:4,9 in middle
    4 |     return inner(list, index) + 1;
      |            ^~~~~
```
Invalid memory and stack overflow have there address also instead of the place and `MemoryCheck` shows place in the library, so for these errors use `--debug` or run without exe.

Exit code is 0 when everything is ok, 1 for error in the program and 2 for wrong arguments.

## Build to exe
```
Pyr3 --build game.pyr
Pyr3 --build --target=linux-x64 game.pyr
Pyr3 --build=game-arm --target=linux-arm64 game.pyr
```
The result is real machine code. It needs no other files and no C runtime, only libraries used by `#foreign`, all of them must exist when the program starts.
On Windows it also uses `kernel32.dll`, on Linux nothing else.

### Targets
| `--target` | System and processor | Result | Debugger with `--debug` |
|---|---|---|---|
| `windows-x64` | 64 bit Windows | `game.exe` | [Visual Studio](#debugging-in-visual-studio), `game.pdb` is next to it |
| `linux-x64` | 64 bit Linux, also WSL | `game` | [gdb](#debugging-in-gdb), everything is in the program |
| `linux-arm64` | 64 bit Linux on ARM, for example Raspberry Pi | `game` | [gdb](#debugging-in-gdb), everything is in the program |
| `wasm` | [WebAssembly](#webassembly) | `game.wasm`, or page with `--build=game.html` | no |

- All of them can be made on every system and both compilers make the same file. `Pyr3` makes `windows-x64` without `--target`, `pyr` makes programs for the computer where it runs.
- Both programs for Linux have the same name, so use `--build=name` when you need both of them.
- After copying to Linux it can need `chmod +x game`:
```
scp game-arm name@address:/tmp/game
ssh -t name@address "chmod +x /tmp/game && /tmp/game"
```
- `--target` is only for `--build`. Run without it, `#run` and [tests](#tests-in-the-program) always work on this computer, also when the exe is for other one.
- Modules work everywhere the same way. When the program needs something special for the system or processor, `OS` and `ARCH` choose it, see below. Also instructions in [`#asm`](#assembler) are different for x64 and ARM64.

### Library
Procedures with `#export` can be called from programs in C, C++ and all languages which can use `.dll` or `.so`:
```
area :: (width: f64, height: f64) -> f64 #export { return width * height; }
greet :: (name: string) -> string #export { return "Hello " + name; }
sum :: (values: s64[..]) -> s64 #export("sum_all") { result := 0; for it: values { result += it; } return result; }
```
```
Pyr3 --build=geometry.dll geometry.pyr
```
It creates `geometry.dll`, `geometry.h` with declarations for C and `geometry.lib` for the linker. `#export("name")` gives the procedure other name outside. `.dll` is for Windows, [`.so`](#library-for-linux) for Linux, for the browser and Node is [`.js`](#library-for-javascript).
- Parameters and result can be numbers, `bool`, enum without values, pointers, `string` and arrays `T[]` and `T[..]` of numbers, pointers or `#c_struct`. Only one value can be returned.
  Struct is given by pointer, `#c_struct` is also in the header. Pointers to other things are `void*` there.
- `string` is `const char*` and ends with zero, `values: s64[..]` is `const int64_t* values, int64_t values_count`. Nothing is copied, so they can be used only until the end of the call, what should stay needs own copy.
- Returned `string` and array are copies for the caller, which must free them by `geometry_free`. Count of the returned array is written to the last parameter `result_count`, it can be `NULL`.
- Code outside of procedures runs before the first call. `main` doesn't have to be there and nobody calls it. In normal program `#export` changes nothing.
- Runtime error prints the same as in the exe and ends the whole program. `--debug` and `--address` work too.
- Only one thread can be inside of the library at once. When the library uses module `thread`, it must be always called from the same one.
- Constant `IS_LIBRARY` is `true` there.

Pyr3 can use the library as any other: `greet :: (name: string) -> string #foreign "geometry.dll";`, but the returned text can't be freed then, for that is the result `ptr`.
For `.dll` it creates also `geometry.lib`. In Visual Studio include `geometry.h`, add `geometry.lib` to Linker > Input > Additional Dependencies (or `cl main.cpp geometry.lib`) and have `geometry.dll` next to the exe.
`LoadLibrary` works without it. File `geometry.lib` of other library isn't replaced.

#### Library for Linux
```
Pyr3 --build=geometry.so geometry.pyr
Pyr3 --target=linux-arm64 --build=geometry.so geometry.pyr
```
It's the same with the same `geometry.h`. The program in C needs only this:
```
gcc main.c ./geometry.so -o main
```
- The program finds it by the path from this command. `gcc main.c -L. -l:geometry.so -Wl,-rpath,'$ORIGIN' -o main` searches it next to the program, `dlopen("./geometry.so", RTLD_NOW)` works too.
- Handler for `SIGSEGV` and `SIGBUS` is set in the first call, errors outside of the library go to the previous one. Stack overflow is reported only in threads with `sigaltstack`, the first calling one gets it when it has none.
- Pyr3 uses it by `#foreign "geometry.so"`, Linux searches it only in folders of the system and in `LD_LIBRARY_PATH`.

#### Library for JavaScript
```
Pyr3 --build=geometry.js geometry.pyr
```
The same procedures are in one module with WebAssembly inside, for the browser, Node and bundlers. Texts and arrays don't have to be freed there and comments in it say types to the editor:
```js
import { area, greet, sum_all } from './geometry.js';
console.log(area(2, 3), greet('Pyr3'), sum_all([1, 2, 3]));
```
- Page needs `<script type="module">` and it must be from a web server, browsers don't import from files on the disk. Node needs `"type": "module"` in `package.json`.
- `string`, `bool` and numbers are the same in JavaScript, enum is number, `char` and `rune` are text with one letter. Whole number of 64 bits is `number`, only when it doesn't fit there exactly, it's `BigInt`. Both can be given.
- Array can be `[1, 2]` or `Float64Array` and others. What the program writes to `T[]` is changed in the array too. Returned one is new `Float64Array`, `Int32Array` and so on, for 64 bit whole numbers, `bool`, `char` and structs it's normal array.
- `#c_struct` is object `{ x: 1, y: 2 }`, also in arrays. Pointer to it takes object and writes changes back. Returned pointers are only numbers, which can be given back to the library.
- Wrong type is `TypeError`. Runtime error is `Error` with its text, then the library can't be used anymore, but the page goes on.
- Code outside of procedures runs when the module is imported. `print` writes to the console.
- What can't be in [WebAssembly](#webassembly) can't be there either.
- It's made from `library.js` in the folder `web` next to the compiler, with window also from `graphics.js` and `events.js`, with downloading from `http.js` with sounds from `sound.js` and with gamepads from `gamepad.js`. Older `geometry.js` is replaced only when Pyr3 created it.

Modules [`window`](#window-with-opengl), `gl`, `keyboard`, `mouse`, `draw`, `sound`, `clipboard`, `gamepad` and `storage` work there too, the program draws to canvas in your page. `examples/coins.pyr` is the same game for Windows, Linux, own page and this:
```js
import page, { play } from './coins.js';
page.canvas = document.querySelector('canvas');
play();             // Window.open and Window.run inside
page.stop();        // closes it as Window.close
```
- Without `page.canvas` is new canvas added to the end of the page. It has as many pixels as `Window.open` wants, but style of the page can show it in other size and the mouse is still right.
- `Http.get` and others from module `http` work in the library too, but the page waits for the answer and `timeout` isn't there. In a worker it's as everywhere.
- Procedure with `Window.run` returns to JavaScript immediately and the browser calls the program for every picture. Code behind `Window.run` never runs, as everywhere.
- Other procedures can be called when the window is opened, for example from buttons in the page. After closing it can be opened again, but only one can be opened at once.
- The program has keyboard only when the canvas has focus, click on it is enough. Until then the wheel moves the page.

### WebAssembly
```
Pyr3 --build=donut.html examples\donut.pyr
Pyr3 --build --target=wasm game.pyr
node library\web\web.js game.wasm
```
Name with `.html` makes one page with everything inside, it can be just opened in the browser. It has console with colors and moving of cursor, buttons to stop the program and run it again,
and the program can wait by `Time.sleep`. It's made from `web.html`, `web.js`, `graphics.js`, `events.js`, `http.js`, `sound.js`, `clipboard.js`, `gamepad.js` and `storage.js` in the folder `web` next to the compiler, you can change them. `game.wasm` is only the program, `web.js` runs it in Node. `OS` is `Web` and `ARCH` is `WASM`, pointers have 8 bytes as everywhere.
- `#asm`, threads, files, input from keyboard in the console and libraries of the system can't be there, the compiler reports them as errors when the program uses them.
- Modules which don't need the system work, also `math`, `random`, `time`, `console`, `sound` and downloading by `http`. `GarbageCollector` can be used, but it doesn't free anything before `gc.free()`, because it can't read local variables there.
- Errors are reported as in other programs, also pointer with address 0, stack overflow and procedures from which it was called. The browser or Node says positions of the calls, `--debug` and `--address` work the same way.
- Memory of WebAssembly starts at address 1024 of the program, so JavaScript must subtract 1024 from every pointer.
- JavaScript can call any procedure of the program. Value of procedure given to `#foreign "web"` is index to the exported `table`, all its parameters are `BigInt`.
- `#foreign "web"` is procedure given by JavaScript and `#foreign "wasm f64.sqrt"` is directly the instruction:
```
square_root :: (x: f64) -> f64 #foreign "wasm f64.sqrt";
```

`print`, `malloc`, reports of errors and everything else what the program needs is written in Pyr3 in `runtime.pyr`, things different
for every system are in `windows.pyr`, `linux.pyr` and `web.pyr`. These files must be next to `Pyr3.exe`, only used procedures are in the result.

Without `--build` is the program the same machine code, only it's placed directly to memory and no file is created (`NativeRunner`).
Constant `IS_DIRECT_RUN` is `false` in the exe and `true` when the program is run without it. `IS_DEBUG` is `false` only in the exe without `--debug`.
Libraries are different in every system, constant `OS` can choose, it's `Windows` or `Linux` from enum `System`. Constant `ARCH` is the processor, `X64` or `ARM64` from enum `Processor`, numbers of system calls are different there. Procedure from `"linked libc.so.6"` is there only when the program uses also some other library, otherwise it returns -1. So the program doesn't need libc only for it. Library `"syscall 39"` is direct call of Linux:
```
#if OS == Linux && ARCH == ARM64 { process_id :: () -> s64 #foreign "syscall 172"; }
else #if OS == Linux { process_id :: () -> s64 #foreign "syscall 39"; }
else {
    GetCurrentProcessId :: () -> u32 #foreign "kernel32.dll";
    process_id :: () -> s64 { return GetCurrentProcessId(); }
}
```

### Debugging in Visual Studio
```
Pyr3 --build --debug --no-optimize game.pyr
```
Next to `game.exe` is created `game.pdb` with lines, procedures, variables and types. Open the exe as project in Visual Studio (`File > Open > Project/Solution`),
open the `.pyr` file and add breakpoints. Local variables and constants are in `Locals`, global ones can be added to `Watch`. Visual Studio shows types by their names in C++ (`s64` is `__int64`)
and expressions are written as in C++ too: `node->next->name`. `s64[]` is there `view<s64>` and enum with values has number of the used one in `tag`.
It works also without `--no-optimize`, the program is then almost as fast as without `--debug` and it's better for big programs or games. Variables keep their values to the end of the block,
but some lines can be joined or skipped there and value which was never computed because nobody needs it is optimized away. Numbers known already by the compiler are there too, but they can't be changed in the debugger. Constants are there only with `--no-optimize`. Code from library which is inlined to your procedure belongs to your line.
The pdb has full paths to the source code.

### Debugging in gdb
```
Pyr3 --build --debug --no-optimize --target=linux-x64 game.pyr
gdb ./game
```
It's the same with `--target=linux-arm64`, there run gdb on the computer with ARM64. Everything is in the program: `break game.pyr:10`, `break main`, `run`, `next`, `step`, `finish`, `bt`, `info locals`, `info args`, `print node->next`. Types have the same names as in Pyr (`s64`).
String in variable is shown with its content, for string in struct use `print *node->name`. Elements of `s64[]` are shown by `print *a.data@a.count`.
Paths to the source code are for WSL when the program is built on Windows (`/mnt/d/game.pyr` for `D:\game.pyr`), elsewhere use `set substitute-path /mnt/d /new/path`.
Don't use `strip`, build the program without `--debug` instead. Without `--no-optimize` it's the same as in Visual Studio, missing values are `<optimized out>`.

How it's made and what is needed for next platform:
- `BytecodeBuilder` makes bytecode from the tree
- `BytecodeOptimizer` changes finished bytecode: it computes known numbers (`2 * 10 * 3`), doesn't repeat the same
  computation, reading of memory and check of index, removes useless copies and code which can't run, and joins texts at once:
  `text = text + "a"; text = text + b;` is one `join`. Members of small structs and slices are in registers when nobody needs address of the variable,
  and constants are set only once before the loop (only floats, other numbers are directly in the instructions).
  Small procedures (to 12 instructions, without loops, calls and anything what can end with error) are placed instead of the call, only with `--debug` not, so debugger can stop in them.
  Multiplying and counting with floats which has always the same result is done before the loop, and condition of the loop is at its end. Otherwise it works inside of one procedure. With `--memory` it's off, all variables must be there
- `NativeCode` prepares it (removes useless instructions, finds which values are needed at the same time), it's same for all processors
- `NativeGenerator` changes it to machine code, the most used values are in registers (floats in `xmm`, or `d` on ARM64), differences between systems are in `NativePlatform`. Instructions are written by `Assembler`: `X64Assembler` or `Arm64Assembler`, registers have names from x64 in both of them
- `AsmEncoder` changes instructions from `#asm` to machine code, `Arm64Encoder` is for ARM64
- `ImageGenerator` finds which procedures are used and prepares data of the program, it's same for machine code and WebAssembly
- `WasmGenerator` changes the bytecode to WebAssembly and writes the whole file
- `PeWriter` writes exe for Windows, `PdbWriter` and `PdbTypes` file for its debugger, `ElfWriter` file for Linux and `DwarfWriter` informations for gdb in it. `DebugWriter` has lines and variables for both debuggers and `DebugText` writes them as text
- `Target.cpp` has list of platforms for `--target=name`

## Prelude
Pyr3 doesn't run your program directly. It runs procedure `start` from `prelude.pyr` and that calls `main` of the program:
```
program :: #program;	//file from the command line
runtime :: #runtime;	//windows.pyr, linux.pyr or web.pyr with runtime.pyr

start :: () {
    program.main();
}
```
Everything from prelude can be used in all files without import. It's normal Pyr3 code, so you can add your own things or change `start`
in `library/prelude.pyr`, the build copies it next to the exe. When the program defines the same name, its definition is used.
Procedures from prelude are compiled only when they are used.

- output: `print`, `println`, also with values in the text, `format` gives it as new string, see below
- numbers: `PI`, `min`, `max`, `abs`, `clamp`
- memory: `malloc`, `free`, `copy_memory`, `take`, `use_memory`, `assert`
- strings: `copy`, `+`, `concat`, `join`, `new_text`, `substring`, `find`, `contains`, `starts_with`, `ends_with`, `is_digit`, `to_string`, `to_number`

### Print with values
```
print("%d apples for %.2f\n", count, price);
println("%-10s|%05d|%x", name, number, 255);
```
| | |
|---|---|
| `%d` | integer or enum as number, `%i` and `%u` are the same |
| `%x` `%X` `%b` | hexadecimal and binary, negative number as bits of its type |
| `%f` | `float` and `f64`, `%.2f` has two decimals, without it 6. Rounding is the same as in C |
| `%s` | anything: string, bool, name of enum or type, number as `%d`, the rest as `%v`. `%.3s` is at most 3 characters |
| `%c` `%p` | character (also `rune`), address |
| `%v` | anything, the same as `print(value)`, struct is `{ x = 1, y = 2 }` and array `[1, 2, 3]` |
| `%%` | % itself |

`%8d` has at least 8 characters, `%-8d` is on the left, `%08d` has zeros and `%+d` always has sign. `l`, `h` and `z` as in `%lld` aren't needed and do nothing.
Different type, missing value or value without place is error already in compilation when the text is written directly in the call or it is a constant.
Text known only when the program runs is checked too, there it ends the program with error on the line of `print`.
`label := format("%d apples", count);` is the same but the result is new string, `free(label.data)` frees it.
Text alone is printed as it is, `print("100%")`. It's normal Pyr3 code in `library/modules/format.pyr`.

## Window with OpenGL
```
Window :: #import "window";
Keyboard :: #import "keyboard";
GL :: #import "gl";

blue: f64;

main :: () {
    Window.open("Game", 800, 600);
    Window.run(draw);
}
draw :: (seconds: f64) {
    if Keyboard.is_down(.Up) { blue += seconds; }
    if Keyboard.is_pressed(.Escape) { Window.close(); }
    GL.clear_color(0.1, 0.1, blue, 1.0);
    GL.clear(GL.COLOR_BUFFER_BIT);
}
```
`Pyr3 game.pyr` opens window, `Pyr3 --build=game.html game.pyr` makes page with it. `examples/triangle.pyr` has also shaders and mouse.
- `Window.run` calls the procedure for every picture of the screen and gives it seconds since the last one, at most `0.25`. Nothing behind `run` is done, the program ends when the window is closed.
  Own endless loop with drawing would stop the page.
- What was pressed is known until the end of the picture. Also press shorter than one picture is there, so `is_down` is `true` at least once.
- Numbers of keys are by letters on the keyboard as in Windows. When the window loses the keyboard, all keys are released.
- Shaders are the best in `#text glsl { }`, they are written without `#version`, `GL.create_program(vertex, fragment)` adds the right one. Error in them ends the program with the report of the driver and its line.
- `Window.width()` and `height()` change with the window in Windows and Linux. In the browser the place has always the size from `open` and it's only shown smaller when it's bigger than the page.
- On Linux it needs desktop with X11 or with Xwayland (Wayland), libraries `libX11.so.6`, `libEGL.so.1` and `libGL.so.1` and driver with OpenGL ES 3.0, which has also Raspberry Pi.
  The program started by ssh doesn't know the screen, `DISPLAY=:0 ./game` says it. Without graphics card (WSL) draws the processor, 60 pictures for second at most.
- It can't be used with `--memory`. File with the name `window.pyr` next to your program is found before the module.

### Drawing
```
Window :: #import "window";
Draw :: #import "draw";

coin: Draw.Image;

main :: () {
    Window.open("Game", 640, 480);
    coin = Draw.load(#embed "coin.png");
    Window.run(draw);
}
draw :: (seconds: f64) {
    Draw.clear(20, 22, 26);
    Draw.color(255, 128, 0);
    Draw.rectangle(100, 100, 50, 30);
    Draw.circle(300, 200, 40);
    Draw.line(0, 0, 640, 480, 3);
    Draw.color(255, 255, 255);
    Draw.image(coin, 200, 100);
    Draw.text("Skóre: 5", 10, 10, 24);
}
```
It's the same in Windows, in Linux and in the browser, `examples/coins.pyr` is small game with it.
- Coordinates are pixels from the left upper corner as in `Mouse.position()`, they can have also part behind the dot. What is drawn later is above.
- `Draw.color(red, green, blue, alpha = 255)` is for everything what is drawn next. Images are multiplied by it, so for white they stay as they are.
- `Draw.image(coin, x, y, width, height)` changes the size. `Draw.load(data, false)` keeps visible pixels in the enlarged picture.
- `Draw.image(hero, x, y, part = { step * 32, 0, 32, 32 }, angle = 15.0, flip = true)` draws only a part of the picture (`x`, `y`, `width` and `height` in its pixels), so all steps of a figure can be in one file.
  It's turned to the right around its middle and `flip` changes the left and right side, `flip_y` the upper and lower one. Everything works also with other size: `Draw.image(hero, x, y, 64, 64, part)`.
  Edges of a turned picture aren't smooth, so leave there one clear pixel in the file.
- `Draw.camera(hero.x, hero.y, 2.0);` is for worlds bigger than the window: everything what is drawn next is moved, so this place is in the middle of the window, and it's 2 times bigger. `Draw.camera();` ends it, for example before score and lives.
  Lines, circles and text stay sharp, images also when the zoom is whole number. `Draw.view()` is the visible part with `x`, `y`, `width` and `height`, so the rest doesn't need to be drawn. Mouse is there at `view.x + mouse.x / zoom`.
- Wrong file ends the program, for files from the user there is `Png.read` and `Draw.create(picture)`. `Draw.delete(coin)` returns the memory.
- Text has the letters of the system, Segoe UI in Windows, in Linux DejaVu Sans or the first known font which is there. The height is `20` when it isn't given, `\n` starts new line. `Draw.text_width("Skóre", 24)` and `Draw.line_height(24)` help with its place.
  In the browser the widths can differ a bit. Arabic letters aren't joined and text always goes from the left.
- Own font looks everywhere the same: `title = Font.load(#embed "title.ttf");` from module `font` is done once and `Draw.font(title);` is for all next texts, there can be more fonts. `Draw.font();` returns the one from the system.
  Letters which aren't in the font are from the system.
- Everything is collected and drawn at once at the end of the picture. Who uses also `GL` calls `Draw.flush()` before it, and sets again own program, `BLEND`, `DEPTH_TEST` and `CULL_FACE`.

## Assembler
Instructions of the processor can be written directly in procedure. Every one is on its own line or ends with `;`:
```
sum :: (data: *s64, count: s64) -> s64 {
    total := 0;
    #asm {
        mov rsi, data
        mov rcx, count
        xor eax, eax
    next:
        test rcx, rcx
        jz done
        add rax, [rsi + rcx * 8 - 8]
        dec rcx
        jmp next
    done:
        mov total, rax
    }
    return total;
}
```
- Names of variables and integer constants are used directly. Variable is as place in memory with its own size (`mov eax, x` is error for `s64`),
  so only one operand can be variable or address. Result must be stored to variable, registers have no meaning behind the block.
- Compiler finds which registers are changed and keeps nothing important there, nothing has to be saved. Only `xmm0` to `xmm5` can be used from the float ones.
- Address is `[register + register * 8 + number]`, instead of number can be constant. Size is known from the other operand, otherwise it's
  written before it: `inc dword [rax]`. For address of variable, struct or array use `lea rax, name`, then the name can't be used in other way in the same block.
- Stack must be at the end the same as at the start. It can be changed by `push`, `pop`, `add rsp` and `sub rsp`, variables work also after it.
- Call from the block (`call rax`) must follow rules of the system: stack aligned to 16 and on Windows 32 free bytes on it.
- There are normal instructions for numbers and bits, jumps, `cmov` and `set`, `rep movsb` and others for texts, `lock`, `syscall`, `cpuid`, `rdtsc`
  and SSE2 for `float`, `f64` and four numbers at once. The list is in the beginning of `AsmEncoder.cpp`. Unknown instruction or wrong operands are normal errors.

`#if` can choose the right one for the system and `#if ARCH == ARM64` for the processor, the other code can have instructions which this processor doesn't know. `linux.pyr` calls Linux this way.

With `--target=linux-arm64` are there instructions of ARM64:
```
#asm {
    ldr x0, a        // variables are only for ldr and str
    add x0, x0, 5
    str x0, result
}
```
- Registers are `x0` to `x17`, `x19` to `x26` (`w0`... for 32 bits), `d0` to `d7` and `s0` to `s7`. The stack can't be changed, `sp` can be only read.
- Address is `[register + number]`, address of variable is `adr x0, name`. Labels are for `b`, `beq`, `bne`, `blt`..., `cbz` and `cbnz`. `blr x5` calls procedure by its address.
- Program which writes instructions to memory must use `dc cvau, x0`, `dsb`, `ic ivau, x0`, `dsb` and `isb` before it runs them, `tests/arm64/new_code.pyr` does it.
- The list of instructions is in the beginning of `Arm64Encoder.cpp`.

## Modules
Files for import in folder `library/modules`, the build copies them to `modules` next to the exe. They are written in Pyr3 and work on all [targets](#targets).

- `arrays` is growing array of any type: `#import "arrays"; numbers: Array(s64); numbers.add(5);`. It has `add`, `insert`, `set`, `remove`, `pop`, `clear`, `reserve`, `free`, `list` and `a[index]`,
  `for value, index: numbers { }` works also with `*`, `<<` and `<< *`. Elements can't be added or removed inside of the loop
- `string` has bigger operations with strings, the basic ones are in prelude. `Builder` is text which grows by `add` (string, number, char, bool),
  so it's fast also in loops: `add`, `add_line`, `remove_last`, `to_string`, `clear`, `reserve`, `free`.
  Others: `split`, `join`, `replace`, `repeat`, `trim`, `trim_start`, `trim_end`, `to_upper`, `to_lower`, `pad_left`, `pad_right`,
  `find_from`, `find_last`, `count_of`, `compare`, `is_space`
  - `to_lower("ŽLUŤ")` is `"žluť"`, it works with letters of all languages and also with one `rune`.
  - `count_letters("Žluť")` is 4, `sub_letters(text, start, count)` is `substring` counted in letters and `shorten("Příliš dlouhý", 8)` is `"Příliš …"`.
    They never cut a letter, also the one made from more parts (accent written alone, emoji with color). `pad_left` and `pad_right` count letters too
- `input` reads from keyboard: `read_line`, `ask`, `read_number`
- `console` has colors and cursor: `color(red, green, blue)`, `background`, `reset`, `clear`, `move_to(column, row)`, `hide_cursor`, `show_cursor`.
  They write nothing when the output isn't console, `prepare()` says whether it is
- `system` has procedures of Windows (`System.Sleep(5)`) and calls of Linux (`System.sys_getpid()`), which the other modules use, so they don't have to be declared again.
  Differences between processors are there too. These are different in every system, so use other modules when they can do it
- `file` works with whole files: `read`, `write`, `append`, `exists`, `delete`
- `maps` is dictionary for any types: `#import "maps"; ages: Map(string, s64); ages["Eva"] = 5;`. It has `set`, `get`, `find`, `contains`, `remove`, `each`, `clear`, `free`,
  `ages["Eva"]` (error when the key isn't there), `ages["Eva"] = 5;`, `points["a"].x = 5;`, `bags["a"].items.add(5);` and `for key, value: ages { }`.
  Key can be string, number, char, bool, enum or pointer
- `array` and `map` are the same with types given in the import, so they have own name: `Ages :: #import "map" (K = string, V = s64); ages: Ages.Map;`.
  `Ages.Map` and `Map(string, s64)` are the same type
- `memory` has allocators for `use_memory`: `Arena` returns all memory at once, `MemoryCheck` finds what wasn't freed, what was changed after `free`
  and what was written behind the end. `arena: Arena; arena.use() { } arena.free();`, `check: MemoryCheck; check.use() { } check.report();`.
  The report has the line of your program, also when the memory is from `+`, `format`, `Array.add` or something else from the library
  - `check.use(strict = true) { }` stops the program right at the wrong place: when freed memory is read or changed, freed again or when something is behind the end of the block.
    The error says also the other place: `game.pyr:8,11 runtime error: This memory was already freed at game.pyr:7,3`. Without `--debug` is the first place only address in exe.
    Only `malloc` and `free` are slower, but every block needs at least 4 kB, so it's only for testing. The end is rounded to 16 bytes, writing to the rest is only in `report`.
    What is before the block, in local variables or far in other block isn't found. In `#run`, in WebAssembly and with `--memory` it's the same as without `strict`
  - `used_memory()` is how many bytes has the whole program from the system, `examples/coins.pyr` shows it. When it still grows, something isn't freed, for example text from `format` in every picture
  - `GarbageCollector` frees alone everything what can't be used anymore: `gc: GarbageCollector; gc.use() { } gc.free();`. Threads started inside of the block use it too.
    When the memory grows twice, all threads are stopped for a moment and it searches addresses in global variables, in stacks and in its own memory. `gc.collect()` does it now.
    Nothing is cleaned under 4 MB for every thread, `gc.use(first_limit = 64 << 20) { }` changes it to 64 MB.
    `gc.used` is how many bytes it has and `gc.collections` how many times was it cleaned.
    In everything called from the block is enough `collect()`, `gc` doesn't have to be a parameter. `current_collector()` returns it, `0` when there is none
  - It doesn't see addresses which are only in other memory: from `malloc` before the block, from `Arena` or in library. What is used from there must be also in some variable.
    Number which looks as address can keep something longer, `operator free` isn't called and threads must be from module `thread`
- `owners` has types which free their memory alone: `List(T)` is array which is copied whole, `Owned(T)` is one value which can be only moved
  and `Shared(T)` is one value for more owners, the last one frees it
- `sort` sorts arrays: `sort(numbers)` or `sort(people, (a: Person, b: Person) -> bool { return a.age < b.age; })`. The same elements stay in the original order.
  Others: `reverse`, `is_sorted` and `search`, which is fast for sorted array. `Array` from `arrays` is sorted by `sort(numbers.list())`
- `math` for `f64` and `float`: `sqrt`, `pow`, `exp`, `log`, `log2`, `log10`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `radians`, `degrees`,
  `floor`, `ceil`, `round`, `trunc`, `sign`, `lerp`, `length`, `mod`, `gcd`, `lcm`, `is_nan`, `is_infinite`. It works also in `#run`
- `random`: `between(1, 6)`, `fraction()`, `chance(0.25)`, `pick(list)`, `shuffle(list)`, `next()`. `seed(5)` or own generator `dice := Random.create(5);`
  gives always the same numbers. It isn't for passwords
- `window` opens window with OpenGL in Windows, in Linux and in the browser, the same program works in all of them. [Example](#window-with-opengl) is below
  `Window.fullscreen(true);` makes it over the whole screen and `Window.is_fullscreen()` says if it's really there. The browser allows it only shortly after key or click, gamepad isn't enough.
  In Chrome and Edge the program gets also Escape there and the user ends it by holding it, other browsers end it by its press.
  `Window.can_close = () -> bool { return is_saved; };` is asked when the user closes the window, `false` keeps it opened, only the browser closes its page without it.
  `Window.cursor(.Text)` changes how the mouse looks, there are `Arrow`, `Text` and `Hand`
- `keyboard` and `mouse` say what happened there: `Keyboard.is_down(.Left)`, `is_pressed`, `is_released`, `Keyboard.text()`, `Mouse.position()`, `moved()`, `wheel()`, `Mouse.is_down(.Left)`
  and everything in the right order is in `Keyboard.events()` and `Mouse.events()`, `event.written` says how many bytes of `Keyboard.text()` were written before the key
- `gamepad` reads Xbox controllers and DualSense (also Edge, by cable and Bluetooth) in Windows and all which the system or the browser knows in Linux and on the web: `Gamepad.left()` and `right()` are sticks with `x` and `y` from -1.0 to 1.0, `Gamepad.is_down(.South)`, `is_pressed` and `is_released`
  are for buttons, `left_trigger()`, `right_trigger()`, `is_connected()` and `Gamepad.rumble(0.8, 0.2);` with power and seconds. It works with up to four of them, `Gamepad.is_down(.Start, player = 1)`,
  without `player` it's the first connected one. It needs opened window and reads only when the window is active.
  In Linux the user needs rights for `/dev/input/event*`, mostly from the desktop or group `input`. The browser shows a gamepad after the first press of its button.
  Vibrations of DualSense must be allowed by the user there, the page has a button for it and own page calls `page.allow_rumble()` from a click. It works in Chrome and Edge.
  `examples/controller.pyr` draws the gamepad with everything what is pressed on it
- `clipboard` copies text between programs, it needs opened window. `Clipboard.write(text);` copies, `Clipboard.ask();` wants the text and in one of the next pictures
  `text, is_there := Clipboard.answer();` has it, because other program or the browser gives it. In the browser do it after key or click
- `storage` keeps small texts for the next start of the program, for example settings or the best time: `Storage.open("my-game");`, `Storage.write("best", "19.8");`
  and `text, is_there := Storage.read("best");`. In Windows they are in `%APPDATA%`, on Linux in `~/.local/share` and in the browser in its storage
- `draw` draws shapes, images and text without shaders, more is in [Drawing](#drawing). `png` reads PNG to pixels: `picture, error := Png.read(data);`
- `font` reads fonts `.ttf` and `.otf` and draws their letters without the system: `face := Font.load(#embed "title.ttf");` and `letter := face.draw(352, 40.0);` has the pixels in `letter.alpha`.
  Wrong file ends the program, for fonts from the user there is `face, error := Font.read(data);`. Files `.woff` aren't supported.
  `face.kerning('A', 'V', 40.0)` says how much closer is the second letter to the first one, `Draw.text` and `Draw.text_width` use it with own font
- `sound` plays sounds: `jump := Sound.load(#embed "jump.wav");` and `Sound.play(jump);`, more of them at once. `Sound.play(jump, volume = 0.5, pan = -1.0, speed = 1.2)` is quieter, on the left side and higher.
  - `music := Sound.play(song, loop = true);` returns the playing with `set_volume`, `set_pan`, `set_speed`, `pause`, `resume`, `stop`, `is_playing` and `wait`. `Sound.set_volume(0.5)` and `Sound.stop_all()` are for everything.
  - `Sound.tone(440.0, 0.2)` is tone without file and `Sound.make(samples, 48000)` is from own `float[..]`. Sound must exist until it's played, `clip.free()` stops it.
  `examples/synth.pyr` is small synthesizer with own instruments, notes are clicked by mouse and the song can be written to `.wav`.
  Its second page has blocks joined by cables, as real modular synthesizers, and "Překvap mě" there makes whole song from them.
  Blocks are copied to the clipboard as text, so they can be sent to someone.
  - `stream := Sound.stream();` is sound which the program counts while it plays. In every picture ask `count := stream.wanted();` how many pairs are missing and give them by `stream.add(samples);`, `float[..]` with left, right, left...
    Changes are heard after 0.08 seconds, `Sound.stream(0.04)` is faster, but slow picture makes gaps there. `stream.playing` has `set_volume`, `pause`, `resume` and `stop`, `stream.free()` ends it.
  - Files are `.wav` with 8, 16, 24 or 32 bits or floats, or much smaller `.ogg` (Vorbis), mono or stereo. The whole `.ogg` is unpacked by `Sound.load`, song with three minutes takes about a second and 60 MB of memory. Wrong file ends the program, for files from the user is `clip, error := Sound.read(data);`. `.mp3` and `.ogg` with Opus aren't supported.
  - It needs no library on Linux, it talks with PulseAudio or PipeWire. Without them or without sound card is only nothing heard, `Sound.is_available()` says it. It can't be used in `#run` and with `--memory`.
  - The browser allows sound after the first click or key in the page. What should already play then continues from the right place.
  - The program doesn't wait for the end of sounds. `Sound.by_hand = true;` and `Sound.mix(samples);` give the mixed samples to the program instead of playing.
- `gl` is OpenGL in the version which is the same everywhere (WebGL 2, in Linux it's OpenGL ES 3.0 and in Windows OpenGL 3.3), `glDrawArrays(GL_TRIANGLES, 0, 3)` is `GL.draw_arrays(GL.TRIANGLES, 0, 3)`
- `time`: `now()` and `utc()` give `Date`, `timestamp()` seconds from year 1970, `local` and `to_date` change it to `Date` and `to_timestamp` back,
  `to_text`, `days_in_month`, `is_leap`, `clock()` is for measuring and `sleep(milliseconds)` waits
- `folder`: `list(path)` gives names, sizes and times, `create`, `rename`, `delete` (only empty), `delete_all`, `exists`, `current`, `change`
  and for paths `join`, `name_of`, `folder_of`, `extension`
- `thread` runs more things at once: `thread := Threads.start(work, &job);`. It's awaited by `thread.wait()` or alone at the end of the block.
  - `Threads.each(images, resize);` divides array to all cores, `cores()` is how many of them there are.
  - Memory changed by more threads needs `lock: Threads.Lock;` and `lock.use() { }`. For one number is enough `add`, `read`, `write` and `replace`.
  - `print`, `format`, `malloc` and `free` work everywhere and printed texts aren't mixed. `use_memory` is only for its own thread,
    one `Arena` or `MemoryCheck` can't be used by more threads at once. `GarbageCollector` can and new threads have it from the one which started them.
  - It can't be used in `#run` and with `--memory`.
    On Linux makes libc the threads when the program uses some library, so all of them can call it.
- `process` runs other programs: `result := Process.run("git status");`. Result has `is_started` (false when there is no such program), `code`, `output` and `errors`,
  `result.free()` returns its memory.
  - `code, ok := Process.run_here("git", { "status" });` lets the program use the same console, so its output isn't returned.
  - `Process.run("git", { "commit", "-m", message })` gives the arguments exactly as they are, without any quotes.
  - `Process.run("sort", input = "b\na\n")` is what the program reads instead of keyboard. Without it there is nothing to read.
  - `program := Process.launch("git", { "fetch" });` runs together with this program. `program.read(&text)` adds to `String.Builder` what was printed from the last time, it never waits
    and returns false behind the end, then `program.code` is known. `program.stop();` ends it now.
    With `Process.launch("sort", { }, has_input = true)` it can be written there: `program.write("text\n");` never waits and `program.close_input();` says that there won't be anything more.
  - `Process.shell("dir | sort")` runs the command by `cmd` or `sh`. Never put there text from somebody else, it could run anything.
- `json` reads and writes JSON: `data, ok, error := Json.parse(text);`. `error` has `text`, `line` and `column`
  - `data["people"][0]["name"].text` is value from it, others are `number`, `integer`, `is_true`, `kind` and `count`. What isn't there is `NULL` with empty text and zeros.
    `for person: data["people"] { }` goes through list or object, where `names[index]` are the names
  - `person: Json.Value; person.set("name", "Eva"); person.add(5);` makes object or list, value given there belongs to it. `data.find("name")` is address for changes inside
  - `Json.write(data)` is on one line, `Json.write(data, "  ")` has every value on its own. The same number is always read back. `data.free()` frees everything inside
  - `person, ok, error := Json.parse(Person, text);` fills struct and `Json.write(person)` writes it. What isn't in the text has its default value, what isn't in the struct is skipped.
    Members can be `string`, `bool`, numbers, `enum` (its name), `Json.Value`, other struct, `Array` from module `arrays`, `Map` from `maps` (it's object, keys can be `string`, `enum` and whole numbers) and `f64[3]`, where the rest stays the same when the list is shorter. `f64[]` has no memory for values, so it can be only written. `error.name` is the place with wrong value, `people[1].color`, and `error.free()` returns memory of its texts
  - Enum with values is `{"Circle": 2.5}`, or only `"Empty"` for value without data
  - `Json.parse(Person, text, only_known = true)` has error also for name which isn't in the struct, so wrong written name is found
- `http` downloads pages and data by `http` and `https` and it can be also server: `response, ok := Http.get("https://example.com/data.json");`. `ok` is false when nobody answered, the reason is in `response.error`.
  Page which isn't there is `ok` with `response.status` 404. Data are in `response.text`, `response.header("Content-Type")` is header and `response.free()` returns the memory
  - `Http.post(url, Json.write(person), "application/json")` sends data. Everything else is in `Request`: `request: Http.Request = { method = "PUT", url = address, text = data, timeout = 5000 };`,
    `request.set_header("Authorization", key); response, ok := Http.send(&request);`
  - `Http.serve(8080, answer)` is server, `answer :: (request: *Http.Request) -> Http.Response { return Http.text("Hello"); }`. The request has `method`, `path`, `text`, `header(name)` and `value(name)` from `?name=Eva` or from form.
    Answers are made by `text`, `html`, `json`, `redirect` and `not_found`. `answer` is called by more threads at once, so what they share needs `Threads.Lock`.
    `server, ok := Http.start(8080, answer);` runs next to the program until `server.stop()`
  - Only programs in this computer can use the server, `serve(8080, answer, everywhere = true)` is for the whole network. Error in `answer` ends the whole program
  - Certificate is always checked by these trusted in the system. Server with own certificate needs its text: `request.trusted = #embed_text "server.pem";`, then nothing else is trusted.
    Own procedure can decide too: `check :: (certificate: *Tls.Certificate) -> bool { return certificate.fingerprint == "5f0c..."; }` and `request.check = check;`. It's called for every connection,
    `certificate` has `host`, `error` (empty when it's right), `owner`, `issuer` and `fingerprint` (SHA-256). `request.check = Tls.accept_any;` takes also wrong certificates, it's only for testing because anybody on the way can read the data.
    Redirect from `https` to `http` is error. The server is only without `https`, programs as nginx or Caddy can give it
  - In [WebAssembly](#webassembly) downloads the browser, so `get`, `post` and `send` are the same, but other servers must allow it by `Access-Control-Allow-Origin` and page with `https` can't read `http`.
    The browser also checks certificates and follows redirects, so `trusted`, `check` and `redirects` can't change it. `timeout` is for the whole answer. The server can't be there
  - The whole server is in `examples/notes.pyr`
- `tls` is safe connection which `https` uses, for other protocols: `connection, ok := Tls.connect("example.com", 443);` with the same `read`, `write` and `close` as in `net`.
  Windows does it alone (Schannel, TLS 1.2). On Linux it needs `libssl.so.3` or `libssl.so.1.1`, without it is only error in `connection.error`.
  Program which downloads by `http` or uses `tls` needs glibc 2.34 or newer there, only server or `net` need nothing
- `net` is for other connections by TCP: `connection, ok := Net.connect("example.com", 80);` with `write`, `read`, `end_writing` and `close`, `server, ok := Net.listen(5000);` with `accept`.
  Nothing waits longer than `connection.timeout`. Names are found without libraries also on Linux, including `.local` in the same network
- `arguments` has arguments from command line: `count` and `get(index)`, the first one has index 0

```
#import "arrays";
Input :: #import "input";
File :: #import "file";

main :: () {
    numbers: Array(s64);
    while true {
        number, ok := Input.read_number();
        if !ok { break; }
        numbers.add(number);
    }
    for i: 0..numbers.count - 1 { println(numbers[i]); }
    numbers.free();

    text, ok := File.read("data.txt");
    if ok { File.write("copy.txt", text); }
}
```

## Tests
After a change it's enough to run only tests for the changed files, they are found by git:
```
powershell -ExecutionPolicy Bypass -File tests\check.ps1
```
Change of a module takes a few seconds, change of the compiler about a minute and a half. `-Since HEAD~1` adds the last commit, `-Files "library/modules/json.pyr"` says the files directly
and `-Full` runs everything in this part for all systems and both compilers, about 10 minutes (`-Remote name@address` also on ARM64).

Every test is a `.pyr` file with expected output next to it. This runs all of them on the last built exe:
```
powershell -ExecutionPolicy Bypass -File tests\run.ps1
powershell -ExecutionPolicy Bypass -File tests\run.ps1 -Build
powershell -ExecutionPolicy Bypass -File tests\run.ps1 -Target linux-x64
powershell -ExecutionPolicy Bypass -File tests\run.ps1 -Pyr
powershell -ExecutionPolicy Bypass -File tests\run.ps1 -Debugger
powershell -ExecutionPolicy Bypass -File tests\run.ps1 -Target linux-arm64 -Remote name@address
powershell -ExecutionPolicy Bypass -File tests\run.ps1 -Target wasm
```
More tests run at the same time, one for every core of the processor (`-Jobs 4` changes it). They are printed as they end and names of the failed ones are once more at the end.
With `-Pyr` the programs are run by the compiler written in Pyr, also with `-Target linux-x64` and `-Target linux-arm64`, there it runs directly on that computer. With `-Debugger` they are built with `--debug --no-optimize`.
Programs for ARM64 are built here and run on other computer by `ssh`, for example on Raspberry Pi. It must work with a key, without asking for password.
They are only in a temporary folder there, two of them run at the same time, and the folder is deleted at the end.
Options for Pyr3 are on the first line, `//run: --memory`, or there can be arguments of the program, `//arguments: one two`.
Programs in `tests\testing` have `#test`, times aren't compared. Programs in `tests\ok` must print exactly the content of `.expected`, programs in `tests\errors` must end with error
which contains every line of `.expected`. File `.input` is what the program reads from keyboard.

## Compiler in Pyr
In `compiler/` is the compiler written in Pyr itself. It creates the same exe as `Pyr3 --build`, byte for byte, for all [targets](#targets), and it can also run programs directly.
How to build it is in the beginning.
```
pyr program.pyr one two                 runs the program
pyr --build program.pyr                 creates program.exe
pyr --build --target=linux-x64 program.pyr
pyr --build --target=linux-arm64 program.pyr
```
It has the same options as `Pyr3` except `--memory`, `--time` and `--tokens`, and it prints the same errors.

Programs are run directly in memory too (`run.pyr`), no file is created. On Linux missing library is reported by the system.
The compiler itself needs `libc.so.6` there (glibc 2.34 or newer), because `#run` can call procedures from any library.

It builds also itself, so for next changes `Pyr3.exe` isn't needed. The result can't replace the running compiler, so it needs other name:
```
pyr --build=pyr2 compiler/pyr3.pyr
```
- `lexer.pyr` makes tokens from `token.pyr`, `parser.pyr` makes tree from `tree.pyr`, `report.pyr` prints errors with colors from `colors.pyr` and in its beginning is how the code continues after them
- `modules.pyr` loads imported files (`paths.pyr` works with their names), `types.pyr` finds types and procedures, `copier.pyr` makes copies of generic procedures
- `builder.pyr` and `expressions.pyr` make instructions from `bytecode.pyr`, `listing.pyr` prints them
- `owners.pyr` calls `operator free` and `operator =`
- `stored.pyr` prepares values of `#run` and `#embed`, `runner.pyr` runs the bytecode for them as `BytecodeRunner` in C++
- `optimizer.pyr` makes them shorter, it's the same as `BytecodeOptimizer` in C++
- `native.pyr` prepares them, `generator.pyr` and `assembler.pyr` make machine code (`arm64.pyr` for ARM64), `asm.pyr` and `arm64_asm.pyr` are for `#asm`, `files.pyr` writes the exe, `pdb.pyr` and `pdb_types.pyr` file for Visual Studio, `dwarf.pyr` informations for gdb, `debug.pyr` has what they need both, `notes.pyr` and `places.pyr` know where are variables in optimized program and `run.pyr` runs it without file
- `.\tests\compiler.ps1` builds the compiler by itself and compares it with the one in C++ on all programs in tests, examples and `compiler/`
- `.\tests\lexer.ps1` compares only lexers, tokens are printed by `compiler/tokens.pyr`

## Good to know
- `print`, `assert`, `malloc` and `free` are normal procedures in `prelude.pyr`, the work is done by procedures in `runtime.pyr`.
  Declaration of them with `#intrinsic` from old programs is ignored. Memory which wasn't returned by `free` is freed
  at the end of the program. `free` needs the same address as `malloc` returned, for other it ends with error, `free(0)` does nothing.
- `#inline` places the body of the procedure directly where it's called: `add :: (a: s64, b: s64) -> s64 #inline { return a + b; }`.
  Results are the same, it's only faster because nothing is called. It's good for short procedures which run very often,
  long ones only make the program bigger, so there is a warning when it has more than 60 instructions of bytecode and it's placed more times. Call of itself inside of the body is normal call.
- `#caller` is `#inline` whose errors are reported on the line where it was called, so it's good for own checks:
  `check :: (value: s64) #caller { assert(value >= 0); }`.
- `#method` is for procedure which can be called only with dot: `twice :: (a: s64) -> s64 #method { return a * 2; }` is `number.twice()` and `twice(number)` is error.
  So short names as `get` aren't mixed with other procedures.
- `#expand` is `#inline` which can also use names from the place where it's called, they are written as `@name`:
  `log :: (text: string) #expand { println("%s: %d", text, @count); }`. So it's clear what is from outside and names can't be mixed.
  - `@count = 5`, `&@count`, `@show()` and `@point.x` work too. It can be variable, procedure, type or constant.
    When the name isn't there, it's error on the line of the call. Every call can have other type of `@count`.
  - `return` ends only the expanded procedure. When it calls other procedure with `#expand`, `@` there is this one.
  - The body is checked only where it's called. It can't call itself, be saved to variable, have `#block` or be operator.
    Procedure written inside of the body can't use `@`.
- Parameter can have default value: `show :: (text: string, count: s64 = 1, end := "\n") { }`. It's used when the argument is missing, `show("a")`,
  and it's computed again in every call. Parameters without it must be first. It sees names around the procedure, but not other parameters.
  - Arguments can have names, `show("a", end = "")` or `show(count = 2, text = "a")`. The ones without name are first.
    Values are computed in the order of parameters.
  - Procedure where nothing is missing is used first.
- `#file`, `#line`, `#column` and `#procedure` are name of the file, position in it and name of the procedure where they are written.
  As default value of parameter they are the place of the call:
  `log :: (text: string, file := #file, line := #line) { print("%s:%d %s\n", file, line, text); }` and `log("start");`.
  - In procedure with `#caller` they are also the place of the call, and `log` called from it reports the same place.
  - Other place can be given by name: `log(text, line = line)`. Outside of procedures is `#procedure` empty.
- `args: $T...` takes any count of values, every one can have different type (`args: s64...` only numbers):
  `show :: (args: $T...) { for it, i: args { print(it); } }`. Compiler makes own copy of the procedure for every count and types, so nothing is slower.
  - `args.count` and `args[0]` are known in compilation, index can be only number or key from `for it, i: args`. `other(args...)` gives all of them to other procedure.
  - `for it: args { }` is the body placed once for every value, so `#if typeof(it) == string { }` works there, but `break` and `continue` not.
  - Parameters behind it can be set only by name, because all values without name belong to `args`:
    `join_all :: (args: $T..., between := ", ") { }` and `join_all(1, 2, between = "-")`. Without default value the name is required.
  - Procedure without `...` is always used first. `last :: (head: $T, rest: $R...) { last(rest...); }` can go through them one by one.
- `if a > 3 then 1 else 2` is value: `b := if a > 3 then 1 else 2;`, more of them can be in a row, `if x < 0 then -1 else if x > 0 then 1 else 0`.
  Sides can be also lists: `p: Point = if big then { 1, 2 } else { 3, 4 };`. Only the right side which is needed runs. With constants it's also constant. Everything behind `else` belongs to it, `(if a then 1 else 2) + 1` needs parentheses.
  Numbers there have the type which is needed, as when they are alone, so `small(if a then 1 else 0)` works for `s32` and a number which doesn't fit is an error.
- `'a'` is `char`, also `'\n'`, `'\t'`, `'\r'`, `'\0'`, `'\''` and `'\\'`. It's one byte. `text[0] - '0'` is number.
- `'č'` is `rune`, one letter in Unicode with 32 bits. `char` changes to it alone, so `letter == 'a'` works with both. `print` and `%c` write it as letter, `%d` as its number,
  `add` of `Builder` in module `string` adds it to text. `letter.count` is count of its bytes in UTF-8, `'ž'.count` is 2, and `for byte, index: letter { }` goes through them, `byte` is `u8`
- Members of struct can have default values: `Window :: struct { title := "window"; width: s64 = 640; }`. They are set in every variable without value
  and for members which are missing in the list. They are computed every time again. Memory from `malloc` doesn't have them.
- List of values can have names, `p: Point = { y = 2, x = 1 };`, the ones without name are first. It can be also in assigment, `return` and arguments:
  `p = { 1, 2 };`, `return { x = 1 };`, `move({ 1, 2 })` and `sum({ 1, 2, 3 })` for `s64[]`. Behind operator it has type of the left side: `if p == { 1, 2 } { }`, `p + { 0, 5 }` and `p += { 0, 5 };`. It can't be given to `$T`, because its type isn't known.
- `Point { x = 1, y = 2 }` is value with the type, so it can be anywhere: `p := Point { 1, 2 };`, `print(Point { 1, 2 });`, `CENTER :: Point { 5, 6 };`, `Pair(s64, string) { 5, "a" }`.
  It's only for structs. In `if`, `while`, `for` and `switch` is `{` start of the body, so there it needs brackets: `switch (Point { 1, 2 }).x { }`.
- `T.is_enum`, `T.is_variant` (enum with values), `T.is_struct`, `T.is_array` (`s64[3]` and `s64[]`), `T.is_view` (only `s64[]` and `s64[..]`), `T.is_integer`, `T.is_signed` and `T.is_type` are answers known in compilation, they are for `#if` in generic procedures
  as in `print` in `runtime.pyr`. `typeof(x).name` is the name as string.
- `#compile_error("Can't use %s", T.name);` is error with own text in compilation, but only when its branch of `#if` is used: `#if !T.is_struct { #compile_error("Only for structs"); }`.
  - In generic procedure it's reported on the line which called it with this type. It can be also outside of procedures: `#if OS == Linux { #compile_error("Only for Windows"); }`.
  - Text can have `%s`, `%d` and `%v` with values known in compilation: name of type, constant, `sizeof(T)`, value of enum, name from `membersof`. Result of `#run` or decimal number can't be there.
- `#assert(sizeof(Point) == 16, "Point has %d bytes", sizeof(Point));` is checked in compilation and nothing from it is in the program, `assert` without `#` is checked when it runs.
  - The text doesn't have to be there and it has the same rules as in `#compile_error`. In generic procedure is the error reported on the line which called it with this type.
  - The condition must be known in compilation: constants, `sizeof`, `T.is_integer`, `Color.count`. Variables can't be there.
  - Results of `#run` can be in the condition and in the text too: `#assert(#run double(2) == 4);` or `#assert(TABLE[3] == 9, "there is %d", TABLE[3]);` with `TABLE :: #run make_table();` or `TABLE : s64[] : { 1, 2 };`. It's checked after everything else is compiled.
- `create :: (type: typeof($T)) -> *T { return malloc(sizeof(T)); }` has type as argument: `point := create(Point);`. Every type has its own copy of the procedure.
  - Inside is `type` the same as `T`. `typeof(*$T)` takes only pointers and `typeof(Pair($A, $B))` only this struct. It can have default type: `type: typeof($T) = s64`.
- `for it, name: membersof(person) { println("%s = %v", name, it); }` goes through members of struct, `name` is constant string.
  `for *it: membersof(person) { }` gives addresses, so the members can be changed. It can be also pointer to struct: `membersof(&person)`.
  - The body is placed once for every member, so `#if typeof(it) == string { }` works there, but `break` and `continue` not.
  - `for type, name: membersof(Person) { }` is only for the type: `type.name`, `sizeof(type)`, `x: type;`. `membersof(Person).count` is count of members.
  - `for it, name: membersof(Color) { }` goes through values of enum. `it` is constant, so also `#if it == Color.RED { }` works there.
  - `colors := membersof(Color);` is array with all values of enum in the order in which they are written, the same as `colors: Color[] = { .RED, .GREEN, .BLUE };`.
    It works also with `T` in generic procedure. It can be also constant: `COLORS :: membersof(Color);`. For struct it's list of their descriptions, see `Type`.
- `t: Type = Person;` is type as value when the program runs, `typeof(x)` returns it too. It's struct from `prelude.pyr` which is filled by the compiler:
  `name`, `kind` (`.STRUCT`, `.POINTER`...), `size`, `element` (of pointer and array, otherwise `void`), `count`, `members` and `values` of enum. `t == string` compares types.
  - `members := membersof(Person);` is `Member[..]`, the same as `t.members`: `for m: members { println("%s: %s at %d", m.name, m.type, m.offset); }`. `m.owner` is the struct where it is.
  - `m.get(&person, s32)` is value of the member, `m.set(&person, value)` changes it and `m.find(&person, s32)` is its address. The type must be written, it isn't known in compilation: `if m.type == s32 { println(m.get(&person, s32)); }`.
    Other type or other struct is error. For enum with values it isn't checked which value is there now.
  - Variable is only address of the description (8 bytes), every type has one and it can't be changed. Only descriptions of used types, and of types inside of them, are in the program.
  - `T.is_struct` and others are only for types known in compilation, here is `t.kind == .STRUCT`. `for it: membersof(Person) { }` is still the body placed once for every member.
  - Program can have own `Type`, then `typeof(x)` works the same way, only its type can't be written.
- `break` and `continue` work in the nearest `for` or `while`. `break i;` and `continue i;` are for the loop with this variable:
  `for i: 0..9 { for j: 0..9 { if i * j == 42 { break i; } } }`. The name must be on the same line.
- Procedure with result must have `return` on every way, otherwise it's error. `while true { }` without `break`, `exit`, `assert(false)`
  and `switch #complete` with `return` in every case are enough too.
- Statement which does nothing is error, for example `a == 5;` or `a + 1;`. Code behind `return`, `break` and `continue` is only warning.
- `.Pear` is short for `Fruit.Pear` where the enum is known: `fruit: Fruit = .Pear;`, `fruit == .Pear`, `case .Pear, .Apple { }`, `peel(.Pear)`,
  `return .Pear;`, also in list of values and `.Read | .Write`. When more procedures match, the whole name is needed.
- `switch` runs only the first right `case`, there is no `break` at the end of it and `break` inside belongs to the loop around:
  `switch x { case 1, 2 { } case 5..9 { } else { } }`. It works for everything what has `==`, also for strings.
  `case` can contain variables. Constants are checked, the same one can't be there twice.
  `switch #complete color { }` is for enum, it's error when some of its values has no `case`. `else` can be there for numbers without name.
  Number which isn't in the enum is error in `case` and `color == 10`, when it's really needed it can be written as `case cast(Color) 10`.
  `color == 0` is always allowed.
- Values of enum can carry data: `Shape :: enum { Circle: float; Rect: Size; Empty; }`. It's good for errors, messages and trees.
  In memory it's number of the value and behind it place for the biggest of them.
  - `shape: Shape = .Circle(2.5);`, `shape = .Rect({ 10, 20 });`, `return .Empty;`. Where the enum isn't known, it's `Shape.Circle(2.5)`.
  - The data can be read only in `switch`, so the wrong one is never used: `switch shape { case .Circle radius { println(radius); } case .Rect size { } else { } }`.
    `radius` is copy, with `case .Circle *radius { *radius = 5; }` it's address of the original. `case .Move, .Resize size { }` is possible when both have the same type.
    The name can be omitted and `#complete` checks that no value is missing. It works also for pointer: `switch node { }` for `node: *Node`.
  - `shape == .Circle` only asks which value is there. To compare also the data add own `operator ==`.
  - `Result :: enum ($T) { Ok: T; Error: string; }` is generic as struct: `load :: (name: string) -> Result(s64) { return .Error("not found"); }`.
  - `print` writes `Circle(2.5)` and `shape.name` is `Circle`. Variable without value has the first one with zeros.
  - Types with `operator free` and `operator =` can be there too, only the value which is there is freed and copied.
  - `T.is_enum` is false for it, it isn't number, so it also can't be in `cast` and `for`. `T.is_variant` is true and `Shape.count` is count of the values.
  - `for it, name: membersof(Shape) { }` goes through all its values, `it` is type of the data: `#if it == void { }` is for value without them.
- `for << it: list { }` goes from the end, also `for << it, index: list`, `for << *it: list` and `for << i: 0..5`, which is 5, 4, 3, 2, 1, 0. Index is always the real one.
- `for letter, index: text { }` goes through a string, also `for <<`. `letter` is `rune`, so `ž` is one step, and `index` is place of its first byte in `text`.
  Bytes are in `text[i]` for `i: 0..text.count - 1`. One letter is read by `letter, next := next_rune(text, place);` and `letter, start := last_rune(text, end);`,
  a wrong byte is alone as `0xFFFD`
- `Point :: struct #compare { x: s64; y: s64; }` allows `p == q` and `p != q`, all members must be the same. Struct inside must have it too, or own `operator ==`,
  which is always used first. Members can't be unions and `s64[]`.
- Procedure is also value: `f: (s64) -> s64 = double;` and `f(5)`. The type can have name, `Action :: (s64) -> s64;`, and names of parameters are only for reading,
  `(left: s64, right: s64) -> bool`. More results are in brackets, `(s64) -> (s64, bool)`. It works for variables, parameters, members of struct, arrays and returned values.
  - When there are more procedures with the name, the right one is chosen by the type. `f := double;` works only for one procedure.
  - It can be written directly in the place: `sort(list, (a: s64, b: s64) -> bool { return a > b; });`. It doesn't see variables around, only globals and constants.
  - In generic procedure it can be `map :: (list: $T[], f: (T) -> $R)`. Values can be compared by `==`, without value it is 0 and call of it ends with error.
  - It can't be generic, `#foreign` or with `#block`, arguments have no names and default values. `#c_call` procedure is `ptr` for the system.
- `p.length()` is only shorter `length(p)` and `p.move(1, 2)` is `move(p, 1, 2)`. It works for all types, `text.trim()`, `list.sum()`, `Color.Red.next()` and `(5).double()`.
  - When the procedure wants `*Point`, `&p` is given alone, and `p` can be also `*Point` for procedure with `Point`. `&` is added only for variables, members and elements
    which are struct, union or array. For numbers and other small values it must be written, `(&count).change()`.
  - Member of struct with the same name is first, so `button.click(1)` still calls procedure from the member.
  - Procedures are searched first in the file or module where is the type declared and then as for normal call. So `numbers.add(5)` is enough for `Numbers.add(&numbers, 5)`.
    Strings and numbers have no module, for them must be the procedure visible: `#import "string";`.
- Struct and array can be constant with values written right there. It can be also in procedure:
  ```
  ORIGIN : Point : { x = 1, y = 2 };
  COLORS : string[] : { "#F00", "#0F0" };	//size is from the values
  NAMES :: { "Red", "Green" };			//string[2]
  ```
  Array doesn't need the type when all values have the same one. Struct, list in the list and short `.Red` need it, the same as variable `names := { ... }`.
  The value is made in compilation as by `#run`, so values can also call procedures and use other constants, but not local variables.
  Global variable has there its value from the start of the program. The constant is only for reading, `p := ORIGIN;` makes copy which can be changed.
  It can have the same types as result of `#run`, so not `ptr` and types with `operator free`, and it isn't known for `#if` and for size of array.
- `TABLE :: #run make_table();` runs everything behind `#run` in compilation, also reading of files, and only the result is in the exe.
  The result can be number, `bool`, `char`, enum (also with values), `string`, struct, `s64[3]` and also `s64[]` with all elements (it's then `s64[..]`), but not procedure or `ptr`.
  It can't be changed, only its copy: `table := TABLE;`.
  - Bytecode of the program runs directly in the compiler (`BytecodeRunner`), no other process is started. Globals are initialized first but `main` isn't called.
    What it prints is visible in compilation and its error ends the compilation. It's slower than the finished program.
  - Result can have also pointers like `*Node` to memory from `malloc`, so it can be for example list or `Map`. The whole blocks of memory are placed to the exe and pointers in them are right.
    This memory can be changed but `free` can't be used for it, so don't add to such list. Pointer to variable is error.
  - It runs again in every compilation, always on this computer, so also for `--target=linux-x64` it's code for Windows.
  - Compiler knows only type of the value, so it can't be size of array or in condition of `#if`.
- `ICON :: #embed "icon.png";` puts content of the file to the exe as `u8[..]` and `#embed_text "help.txt"` as `string`. The file is searched next to the file with the code.
- `|`, `&`, `^` and `~` work with bits, `0b1010` is binary number. All of them have also short version: `|=`, `&=`, `^=`, `<<=`, `>>=` and `%=`.
- `<<` and `>>` move bits, the result has type of the left side: `a: u8 = 200;` and `a << 1` is 144. `>>` of negative number stays negative.
  Shift is 0 to 63. They are calculated after `+` and before `&`, `x >> 4 & 15` is `(x >> 4) & 15`.
- `HELP :: #text { ... }` is `string` with everything up to the matching `}`, nothing inside is changed: `"`, `\n` and `#` stay as they are written.
  Indentation which all lines have and empty line behind `{` and before `}` aren't there. Ends of lines are always `\n`. It can be anywhere as other texts, also `#run add_version(#text { ... })`.
  - `#text glsl { ... }` says what is inside. The compiler ignores it, the [editor](vscode/README.md) has colors for it: `glsl`, `html`, `css`, `js`, `json`, `sql`, `xml`, `md` and `c`. For `glsl` also completion.
  - Brackets `{` and `}` are only counted, so also the ones in comments must be in pairs. Other texts must be in `"`.
- Procedure with `#block` as the last parameter is called with block behind it: `repeat(10) { }`. Everything is placed directly where it's called,
  so it's as fast as normal loop and the block can read and change variables around it. It doesn't see variables of the procedure.
  - `continue` ends the block, `break` ends the whole call and `return` ends the procedure where the block is written.
    After `break` and `return` the rest of the procedure with `#block` doesn't run, so put for example closing of file to `defer`.
  - The call must be a statement, so not in condition of `if`. The procedure can't return value and can't call itself.
    The block can't be stored, only called or used inside of block for other procedure.
- When only conversion like `ptr` to `*List` matches in the nearest scope, procedure with exactly the same types from the next one is better,
  so `free(address)` works also next to own `free :: (list: *List)`.
- `defer` runs at the end of the block where it is, also after `break`, `continue` and `return`. The last one runs first:
  `data := malloc(8); defer free(data);`. Value of `return` is computed before it. `return` can't be used in `defer`.
- Generic type can be also inside of pointer or array: `swap :: (a: *$T, b: *T)`, `last :: (list: $T[]) -> T { return list[list.count - 1]; }`.
  Array can be given to `*$T` and `$T[]`, for `s64[3]` is `$T[]` better than `$T`. When more procedures match, `*s64` is better than `*$T` and that is better than `$T`.
- `Pair :: struct ($A, $B) { first: A; second: B; }` is struct for any types, they are given where it's used: `item: Pair(s64, string) = { 1, "one" };`.
  Every combination has own copy made in compilation and the same types are always the same struct, so nothing is slower. It works also for `union`.
  - It can have own name `Names :: Pair(string, string);` and pointer to itself `next: *Node(T)`.
  - Types in procedure are found from the argument: `swap :: (it: Pair($A, $B)) -> Pair(B, A)`, `add :: (array: *Array($T), value: T)`.
    `Pair(s64, $T)` is better than `Pair($A, $B)` and that is better than `$T`.
  - Operators can have them too: `operator + :: (a: Vector($T), b: Vector(T)) -> Vector(T)`, also `[]`, `[]=`, `for` and `cast`. `$T` must be inside of struct there.
- `s64[3]` is array with its own memory. `s64[]` is address of elements which are somewhere else and their `count`, so it always knows its end:
  `sum :: (list: s64[]) -> s64 { result := 0; for it: list { result += it; } return result; }`. It can be parameter, returned value, variable
  and member of struct. Only `name: s64[] = { 1, 2, 3 };` is array with size from the list.
  - `s64[3]` changes to `s64[]` alone and nothing is copied, change of the element is visible in both. Without value it has no elements.
  - From pointer it must be made by hand: `list: s64[]; list.data = address; list.count = 10;`. `s64[]` can be given to `*s64`.
  - It doesn't own the memory, so it can't be used longer than the original array. Returning of local array as `s64[]` is error,
    but only when it's written directly in `return`. It's the same with address of local variable, `return &x;`.
  - `Array` from module `arrays` changes to `T[]` and `T[..]` alone, for generic procedures there is `numbers.list()`.
    It's valid until the next change of the count.
- `s64[..]` is `s64[]` only for reading: `sum :: (list: s64[..]) -> s64`. `list[0] = 5`, `list[0].x = 5`, `&list[0]` and `for *it: list` are errors in compilation, in the program it costs nothing.
  - `s64[3]` and `s64[]` change to it alone and nothing is copied, but it never changes back, also not by `cast`. `list[1..3]` of it is `s64[..]` too.
  - The variable itself can be changed to other array, `list = other;`. The owner of the original array can still change the elements and it's visible.
  - Pointers and `s64[]` inside of elements still allow changes of what they point to.
  - `list.data` is error, address for `#foreign` procedure is given alone and otherwise it must be written by hand, `cast(ptr) list`.
  - When there is `show` for both `s64[]` and `s64[..]`, the first one is used for everything what can be changed.
- `a[1..3]` is part of array as `s64[]`, both ends are included as in `for`. `a[2..]` goes to the end and `a[..3]` from the start, `a[2..1]` is empty.
  Nothing is copied, so change is visible in the original. Pointer needs the end, `pointer[0..9]`.
- `text[1..3]` is part of string as `char[..]`, `"hello"[1..3]` is `ell`. It only shows the letters and nothing is copied, so it can be used only as long as the original text exists.
  - `name := text[1..3].copy();` is own new `string`, `free(name.data)` frees it. `substring(text, 1, 3)` makes also copy, it has start and count.
  - `char[..]` works as text: `println(part)`, `%s`, `part == "ell"`, `switch part { case "ell" { } }`, `part + "!"` (new string), `for letter: part` goes by whole letters.
  - `string` changes to `char[..]` alone, so `show :: (text: char[..])` takes both and `find`, `contains`, `starts_with`, `ends_with`, `to_number` and module `string` too. Back it's only by `copy()`.
- `for it: { ".exe", ".pdb" } { }` goes through values written directly there. All must have the same type, `{ 1, 2 }` and `.Red` take it from the first value which has some:
  `for it: { Point { 1, 2 }, { 3, 4 } } { }`. Values which must be freed have to be in variables.
- `for *it: list { it.x = 1; }` gives pointer to the element, so it can be changed. Number is `*it += 1;`.
- Index of array and string is checked, wrong one ends the program with error. Pointers (`*s64`) don't know their size, so they are not checked.
- `float` has 32 bits and `f64` has 64 bits. Number like `0.1` is `f64`, but it's `float` when `float` is needed: `x: float = 0.1;`, `x * 0.1` or in call.
  It's the same for constant without written type, `HALF :: 0.5;`
  `float` changes to `f64` alone, variable of `f64` back needs `cast(float)`.
- `cast` belongs only to the nearest value as in C, `cast(f64) a / b` is `(cast(f64) a) / b`. For the whole expression use `cast(f64) (a / b)`.
- `print` of enum prints name of the value, or number when the value has no name. `color.name` is the name as string, empty when there is none.
- `for color: Color { }` goes through all values of enum in the order as they are written, `for color, index: Color` has also index.
  `Color.count` is number of the values, it can be size of array: `names: string[Color.count];`. Own value named `count` is used first.
- Code outside of procedures runs before `main`.
- The end of range is included, `0..3` is 0, 1, 2, 3.
- Members of struct are without padding. `Name :: struct #c_struct { }` has them aligned as in C, it's for structs used by foreign procedures.
- Foreign procedures can have numbers, floats, pointers and strings as parameters. Struct is passed by its address.
- `#c_call` procedures must have four parameters like window procedure, only numbers and pointers.
- `#import "file.pyr";` adds everything from other file, extension `.pyr` is optional. It's searched next to the file with the import,
  then in the current folder, next to the exe and in its folder `modules`. Every file is imported only once and only one of them can have `main`.
- `name :: #import "file.pyr";` keeps the file in its own namespace, everything is used as `name.something`. The file doesn't see
  the program which imports it and its `main` is ignored. Operators work everywhere.
- `operator for :: (range: Range, body: #block (value: s64, index: s64)) { }` is loop through own type: `for value, index: range { }`.
  It calls `body(5, 0);` for every value, everything is placed directly to the program as with other `#block`, so it's as fast as normal loop.
  - The block can have any count and types of values, for example key and value in `Map`. `break`, `continue`, `return` and `break value` work.
    Code behind the loop in the operator doesn't run after `break`, put it to `defer`.
  - `operator for *`, `operator for <<` and `operator for << *` are for `for *value: range`, `for << value: range` and `for << *value: range`.
  - The parameter can be `Range` (copy) or `*Range` (the original one), the loop is written the same way for both. Type with `operator free` needs `*Range` or `operator =`, also in `for value: &range`.
- `operator []= :: (list: *List, index: s64, value: T) { }` is `list[0] = 5;`. With `operator []` it's also for `list[0] += 5;`, `list[0]++;`
  and `a[0], a[1] = a[1], a[0];`. The assigment has no value.
- `operator [] * :: (list: *List, index: s64) -> *T { }` is address of the element. It's used for `list[0].x = 5;`, `&list[0]` and `list[0].items.add(5);`, because `operator []` gives only copy.
  Without it `list[0].x = 5;` and `list[0].items.add(5);` are errors, because only the copy would be changed. Procedure which only reads can be called. `Array` and `Map` have it. The address in `Map` is valid until the next added or removed key.
- `operator + :: (a: Vector, b: Vector) -> Vector { }` defines operator, at least one side must be struct, union, array or string.
  Exact types are used first. Strings can be joined with `+` from prelude. `a + b + c` is one `join` with one block of memory
  and texts written next to each other (`"a" + "b"`) are joined already in compilation. `free(text.data)` frees the result. `a += b;` is `a = a + b;` with the same operator and it's the same for `-=`, `*=` and others,
  only the place on the left is computed once. So `text += "b";` makes new text and the old one isn't freed, `Builder` is better for long texts.
- `operator free :: (list: *List) { }` is called for every local variable of this type at the end of its block, also after `break`, `continue` and `return`,
  and before the variable gets other value. Types without it don't change and nothing is slower.
  - Value from call and local variable in `return` are only moved, so nothing is copied.
    `take(&list)` moves the value from any place and leaves zeros there, so `operator free` must do nothing for zeros.
  - `operator = :: (to: *List, from: *List) { }` makes copy in `b := a`, `b = a`, parameter `f(a)` and in `for it: lists`. Memory in `to` has only zeros.
    It can copy everything, count owners or anything else. Without it copying of the type with `operator free` is error, then use `*List` or `take`.
  - Struct with such member (or `List[3]`) has both alone, but members of `union` aren't freed. The parameter is freed by the called procedure.
  - Global variables and memory behind pointers aren't freed: `*T` is still only address, so it can be used after its memory was freed.
    `MemoryCheck` from module `memory` helps to find that.
- `use_memory(&memory) { }` changes `malloc`, `free` and `copy_memory` in the block and in everything called from it. `use_memory(&memory) #below;`
  is for the rest of the current block. `Memory` is struct with procedures, `0` means the normal way:
  `allocate: (state: ptr, size: s64) -> ptr`, `release: (state: ptr, address: ptr, size: s64)`, `copy: (to: ptr, from: ptr, size: s64)` and `state: ptr`.
  Threads started inside have the normal memory. With `enter: (state: ptr) -> *Memory` they use what it returns and `leave: (state: ptr)` is called at their end.
  - `free` always returns memory to the allocator from which it is, so it works also behind the block. `Memory` must exist as long as its memory.
  - Inside of these procedures is the normal `malloc`. With `--memory` is used only `copy`, other memory is watched by the compiler.
- `#below` can be used for every procedure with `#block`: the block is everything to the end of the current one. `break`, `continue` and `return` there
  work as without it.
- `operator cast :: (v: Vector3) -> Vector4 { }` defines own conversion for `cast(Vector4) v`. With `#implicit` after the return type it's used
  also alone: in assigment, arguments, `return` and for sides of operators. Normal conversions are used first, they can't be changed,
  and only one own conversion is used for one value. Number can be smaller than the parameter, so `s64` is enough also for `s32`.
  With `operator cast :: (number: s64) -> string #implicit { return to_string(number); }` works `"count = " + 10` and `10 + " apples"`.
  Constants can't use own operators.
- `#param` in the imported file is constant which can be changed by the import. Without default value it's required.
  Value can be number, text, type (also `*Node`) or procedure.
- The same file with the same arguments is one module with common variables, different arguments create new one.
  Only arguments written directly (`3`, `"text"`, `s64`, `*s64`) are compared, any other expression always creates new module.

## Examples
Folder `examples` has programs which can be run directly, `Pyr3 examples/01_variables.pyr`. All directives are described in `examples/20_directives.pyr`.

- `01_variables`, `02_conditions_and_loops`, `03_procedures`, `04_arrays`, `05_strings`, `06_structs`, `07_enums`, `08_pointers_and_memory`
- `09_generics`, `10_operators`, `11_blocks_and_defer`, `12_modules`, `13_compile_time`, `14_files`, `15_input`, `16_foreign`,
  `17_map`, `18_arguments`, `19_assembler`, `21_memory`, `22_library`, `23_threads`
- `calculator` counts expressions from text, `life` is Game of Life, `guess` is game with numbers, `donut` is 3D animation in console,
  `triangle` is OpenGL in window or in the browser, `coins` is game drawn by module `draw`, `platformer` is a whole small game with level written as text, animation, enemies, best times and sounds made by the program, `editor` is editor of code in own window with colors, finding, tabs, running by F5, offered names and arguments, going to declaration by F12, renaming by F2, replacing, files of the folder and finding in all of them, wrapping of long lines, errors underlined while you write, menu with all of it and debugging with breakpoints (also with condition), steps, pausing and variables, also in optimized program. It opens the same files after the next start (`Pyr3 examples\editor.pyr file.pyr`), `notes` is web server with notes, `letters` draws text to the console by font from file, `window_system` opens window only by procedures of Windows,
  `geometry` is library for programs in C

Example of Factorial!

```
main :: () {
    fact := factorial(20);
    print(fact);
    if(fact != 2432902008176640000){
        print("\nThis is not correct answer!");
    }
}

factorial :: (x: u64) -> u64 {
    if x > 1 {
        return x * factorial(x - 1);
    }

    return 1;
}
```

Example of typeof conditions
```
number:s64 = 13;
if typeof(number) == s16 {
    print("number is s16");
}else{
    print("number = ");
    print(typeof(number));
}
```

Example of `#if`, only the right branch is compiled, so the other one can contain things which don't work for the type.
The condition must be known in compilation. Outside of procedures it can choose definitions, but `#import` can't be inside.
```
size :: (value: $T) -> s64 {
    #if T == string { return value.count; }
    else #if T == s64 { return value; }
    else { return sizeof(T); }
}
main :: () { print(size("hello")); }

#if OS == Windows { separator :: "\\"; } else { separator :: "/"; }
```

Example of for loop and range operator
```
start :: 0;
for value, index: start..start + 10 {
    print(index);
    print(": ");
    print(value);
    print("\n");
}
```

Example of procedure with own block. Parameters of the block are values which it gets from the procedure
```
repeat :: (count: s64, block: #block (index: s64)) {
    for i: 0..count - 1 { block(i); }
}

main :: () {
    repeat(10) { print(index); }
    repeat(3) row: {                //other name for index
        repeat(3) column: { print(row * column); }
    }
}
```

Example of return list
```
main :: (){
    a, b := swap(1,2);
    print(a);
    print(" -- ");
    print(b);
}

swap :: (a: s64, b: s64) -> s64, s64 {
    return b, a;
}
```
The last values can be omitted, `a := swap(1, 2);` takes only the first one. Value marked by `#must` can't be omitted
```
open :: (name: string) -> s64, bool #must { ... }

file := open("a.txt");      //error, value 2 must be used
file, ok := open("a.txt");
```
Procedures which make new text have it too, so `text.copy();` or `String.trim(text);` alone is an error: the text itself isn't changed and nobody could free the new one.
All values of other procedure can be returned at once, every one is converted as in `file, ok := open("a.txt");`
```
open_text :: (name: string) -> s64, bool { return open(name); }
```

Example of typeof, sizeof
```
main :: () {
    print(typeof(Types));
    print("\n");
    print(sizeof(string) + sizeof(Types));
    print("\n");
    print(sizeof(TypeDefinition));
}

Types :: enum {
    NUMBER;
    STRING;
    FLOAT;
    BOOL;
}

TypeDefinition :: struct {
    name: string;
    type: Types;
}
```

Example of foreign procedures from system library
```
GetForegroundWindow :: () -> ptr #foreign "USER32.DLL";
```

Example of custom array with pointer index skip
```
arr: *s64;
arr= malloc(128);
arr[0] = 50;
arr[1] = 100;
arr[2] = 200;
print(arr[0]);
print(arr[1]);
print(arr[2]);
```

Example of build in Array
```
main :: () {
    arr: s64[2];        
    arr[0] = 50;
    arr[1] = 100;
    print(arr.count);
    print(arr[0]);
    print(arr[1]);
}
```

Example of import
```
//math.pyr
square :: (x: s64) -> s64 { return x * x; }

//main.pyr
#import "math";
main :: () { print(square(5)); }
```

Example of named import with arguments
```
//circle.pyr
#param PI: float = 3.14159;
area :: (r: float) -> float { return PI * r * r; }

//main.pyr
circle :: #import "circle";
rough  :: #import "circle" (PI = 3);
main :: () {
    print(circle.area(2));
    print(rough.area(2));
}
```

Example of Union in Struct
```
Test :: struct {
    size: s16;
    x: s64;
    value: union {
        number: s64;
        text: string;        
        x: s64;
        y: s64;
    }
}

main :: () {
    test: Test;
    test.value.x = 36;
    test.value.text = "Hello";
    print(test.value.text);
}
```
