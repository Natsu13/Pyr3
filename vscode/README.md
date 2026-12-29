# Pyr3 for VS Code
Syntax highlighting, code completion, hints for arguments, hover, go to definition (F12 or Ctrl+click) and tests in `.pyr` files.

Completion knows variables, procedures, types, members behind the dot, enums, modules with their parameters (`Numbers.Array` with `T = s64`),
values given to blocks (`repeat(5) { index }`), directives and files for `#import`. Comments next to declarations are shown as help.

Text in `#text glsl { }` has colors by the name, there can be `glsl`, `html`, `css`, `js`, `json`, `sql`, `xml`, `md` and `c`. In `glsl` are also completed
functions, types, own variables and members (`place.xy`), with hover and hints for arguments.

## Install
```
node build.js
code --install-extension pyr3.vsix
```
On Windows `install.cmd` does both. Then run `Developer: Reload Window` in VS Code.

`prelude.pyr` and `modules` are searched in the folders above the opened file, then the copy inside of the extension is used.
Setting `pyr3.path` can choose another folder.

## Tests of your program
Every `#test "name" { }` has a button on its line which runs it, all of them are in the view Testing. Error is shown directly in the code
together with output of the test and its memory. Files are saved before it, because the compiler reads them from the disk.

Compiler is searched next to the library, in the folders above the file and in PATH. Setting `pyr3.compiler` can choose another one.

## Tests of the extension
```
node test/test.js
node test/test.js --quick
```
