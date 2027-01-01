<p align="center"><img src="assets/cover.png" width="800" alt=""></p>
<h1 align="center">fren</h1>
<p align="center">A small, fast launcher for Windows. Press <b>Alt+Space</b>, type, press <b>Enter</b>.</p>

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

**Glass** is see-through and matches the Windows 11 base theme.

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

The list of your files lives on disk too. Windows loads the parts a search needs and can take that memory back whenever something else wants it. Icons are loaded when you first see them, and the text of your documents stays on disk.

When it's idle, fren uses 15 MB of RAM with 760,000 files on its list. The other launchers tested on the same PC had far fewer files on their lists and still used more: Flow Launcher up to 4 times as much, Command Palette up to 9 times and Raycast up to 26 times.

| | RAM in use | Memory reserved |
|---|---|---|
| **fren**, searching file names and inside documents | **15 MB** | **30 MB** |
| Command Palette 0.14 (PowerToys) | 49 to 135 MB | 159 MB |
| Flow Launcher 2.1.4 | 18 to 61 MB | 83 MB |
| **fren** with the optional file name service | **about 153 MB** | **about 300 MB** |
| Raycast 2.18.1 | 280 to 390 MB | 430 to 564 MB |

RAM in use is the memory only that app uses. It drops when Windows moves an idle app out of the way, so some apps have a range. For fren, up to about 25 MB of the file list can be in RAM on top of this after a search.

fren had about 760,000 files and folders on its list. Flow Launcher and Command Palette use the Windows Search index, which had about 10,500 files. Raycast had about 21,000 entries and was not fully set up. The numbers were taken at different times on one day in December 2026, so yours will differ.

You don't need the service to search inside documents: fren does that itself, and it was on in both rows. The service only looks up file names, using the list Windows keeps of every change on a drive. It holds its own copy of the file names in memory, which is where the extra goes.

Some other numbers from the same PC:

| | |
|---|---|
| CPU when idle | under 0.1% (12-thread processor, over 50 seconds) |
| Opening the launcher | about 16 ms |
| Key press to document results | 24 ms or less for 95% of key presses, with 10,000 test documents |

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

If you have Rust 1.90 or later, the build also makes `fren_svc.exe`, the optional file name service.

## License

fren is free to copy, change, share and sell, in whole or in part, with or without credit. It's released under [MIT No Attribution](LICENSE) (MIT-0), which is the MIT license without the requirement to keep the copyright notice.

The libraries in `vendor/` keep their own licenses: SQLite is public domain, and cJSON and miniz are MIT, so copies of those files need to keep their notices.
