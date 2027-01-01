<p align="center"><img src="assets/cover.png" width="800" alt=""></p>
<h1 align="center">fren</h1>
<p align="center">A small, fast launcher for Windows. Press <b>Alt+Space</b>, type, press <b>Enter</b>.</p>

![fren searching inside documents](assets/glass_default.png)

Hi, this is fren. Press Alt+Space, type a few letters of what you want and hit Enter. fren opens it for you.

It's a native Windows program written in C, and the whole app is about 2.6 MB. Everything it knows about your files stays on your PC.

## Install

1. Download `fren-setup.exe` from [Releases](https://github.com/mirkoau/fren/releases/latest).
2. Run it, pick a folder, and choose whether fren opens when Windows starts.

You don't need admin rights. If Windows says it doesn't recognise the app, click **More info**, then **Run anyway**. To remove fren, go to **Settings → Apps → Installed apps**.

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

The list of your files lives on disk too. Windows loads the parts a search needs and can take that memory back whenever something else wants it.

| Memory when idle | |
|---|---|
| **fren** | **15 MB** |
| Flow Launcher | 18–61 MB |
| Command Palette | 49–135 MB |
| Raycast | 280–390 MB |

| fren | |
|---|---|
| Opens in | 16 ms |
| Results while typing | under 24 ms |
| CPU when idle | under 0.1% |

The optional file name service, which makes file search even faster, adds about 140 MB.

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
