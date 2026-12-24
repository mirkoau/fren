<p align="center"><img src="res/fren.png" width="96" alt=""></p>
<h1 align="center">fren</h1>
<p align="center">Your friendly launcher for Windows.</p>

![fren searching inside documents](assets/glass_default.png)

Hi, this is fren. Press Alt+Space, type a few letters of what you want and hit Enter. fren opens it for you.

It's a native Windows program written in C, and the whole app is about 2.6 MB. Everything it knows about your files stays on your PC.

## What fren looks up

| Source | What you get |
|---|---|
| Start menu | Shortcuts for you and for all users |
| Installed apps | Apps registered with Windows, including Microsoft Store apps |
| Program Files | Apps that forgot to add themselves to the Start menu |
| Steam | Your installed games |
| Windows tools | Settings pages, Control Panel, Task Manager and similar |
| Files and folders | Names on all fixed drives, or only the folders you choose |
| Document text | Word, Excel, PowerPoint, PDF, EPUB, HTML, Markdown, CSV, plain text and source code |

Can't remember what a file was called? Start with a `?` and type something you remember from the text, like `?invoice 2024`. fren shows you the documents and a preview of each match. To do this it keeps a copy of the text in your Windows profile, and that copy is not encrypted.

fren can do maths too. Type a sum and press Enter to copy the answer.

## How fren picks the best result

The closer a name is to what you typed, the higher it goes. From best to weakest:

1. The exact name: `firefox` finds Firefox
2. The start of the name: `fire` finds Firefox
3. Initials: `vsc` finds Visual Studio Code
4. Part of the name: `shop` finds Photoshop
5. The company or description: `mozilla` finds Firefox
6. Skipped letters and typos: `ffx` and even `fierfox` find Firefox

fren gets to know you as you use it. Apps you open a lot move up, and if you search for the same thing again, your last pick is usually waiting at the top. If you always want a certain result first, pin it with Ctrl+P. You can also give apps nicknames, like `ff` for Firefox.

Files work in much the same way. Those in system folders, or buried deep inside other folders, go further down the list. If two files match equally well, you see the newer one first.

## Themes

There are three colors and two kinds of corners, and you can mix them however you like.

**Glass** is see-through and picks up the colors behind it.

![Glass theme](assets/glass_default.png)

**Charcoal** is solid and dark.

![Charcoal theme](assets/charcoal_default.png)

**Cream** is solid and light.

![Cream theme](assets/cream_default.png)

Corners can be round or sharp. Here are both in Charcoal:

| Round | Sharp |
|---|---|
| ![Charcoal theme with round corners](assets/charcoal_default.png) | ![Charcoal theme with sharp corners](assets/charcoal_sharp.png) |

## Easy on your PC

fren spends most of its time asleep. Windows wakes it up when an app or a file changes, and then it only looks at what changed. It also saves its list to disk, so you can search right after a restart.

Each file on the list takes up about 120 bytes of memory. Icons are loaded when you first see them, and the text of your documents stays on disk.

This was measured on one PC with about 750,000 files and folders, with document search on:

| | |
|---|---|
| CPU when idle | under 0.1% (12-thread processor, over 50 seconds) |
| RAM in use (working set) | about 165 MB |
| Memory reserved (private) | about 263 MB, of which about 90 MB is the file list |
| Drawing the launcher | about 1 ms |
| Key press to document results | 24 ms or less for 95% of key presses, with 10,000 test documents |

So fren uses about 165 MB, and that includes searching the text inside your documents. That's less than half of the [350 to 450 MB Raycast reports](https://www.raycast.com/blog/a-technical-deep-dive-into-the-new-raycast) for its version 2. For PowerToys Command Palette, [one user reported](https://github.com/microsoft/PowerToys/issues/47094) 200 to over 300 MB. These numbers come from different computers, so treat them as a rough guide.

There is also an optional service that makes file search faster. It keeps its own list and used about 145 MB more on the same PC.

If you want fren to use less memory, give it fewer folders to search or turn file search off.

## Keys

| Key | Action |
|---|---|
| Alt+Space | Open or close fren |
| Enter | Open the result |
| Ctrl+Enter | Show the file in Explorer |
| Tab | Accept the suggested name |
| Ctrl+Down / Ctrl+Up | Show all results of a section / close it |
| Left / Right | Previous / next match in a document |
| Ctrl+P / Ctrl+Shift+P | Pin / unpin a result for this search |
| Shift+Del | Hide a result (undo in Settings) |
| Shift+1 to 4 | Open one of your most used apps, when the search bar is empty |
| Esc | Close |

To change how fren looks or works, search for "fren settings".

## Build it yourself

You need Windows, Visual Studio with the C++ desktop tools, and CMake 3.20 or later.

```sh
cmake -B build
cmake --build build --config Release --target fren
```

You'll find fren in `build/Release/fren.exe`. To run the tests:

```sh
cmake --build build --config Release --target fren_tests
./build/Release/fren_tests.exe
```

If you have Rust 1.90 or later, the build also makes `fren_svc.exe`, the optional file search service.

## Thanks to

[SQLite](https://sqlite.org), [cJSON](https://github.com/DaveGamble/cJSON) and [miniz](https://github.com/richgel999/miniz).
