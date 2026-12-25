# Pyr3 for VS Code
Syntax highlighting, code completion, hints for arguments, hover and go to definition (F12 or Ctrl+click) in `.pyr` files.

Completion knows variables, procedures, types, members behind the dot, enums, modules with their parameters (`Numbers.Array` with `T = s64`),
values given to blocks (`repeat(5) { index }`), directives and files for `#import`. Comments next to declarations are shown as help.

## Install
```
node build.js
code --install-extension pyr3.vsix
```

`prelude.pyr` and `modules` are searched in the folders above the opened file, then the copy inside of the extension is used.
Setting `pyr3.path` can choose another folder.

## Tests
```
node test/test.js
```
