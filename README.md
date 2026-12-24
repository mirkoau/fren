<p align="center"><img src="res/fren.png" width="96" alt=""></p>
<h1 align="center">fren</h1>
<p align="center">A small, fast launcher for Windows. Press <b>Alt+Space</b>, type, press <b>Enter</b>.</p>

![fren searching inside documents](assets/glass_default.png)

fren finds apps, games, Windows settings, files, folders and the text inside your documents. It is a native Win32 program written in C, about 2.6 MB in size, with no browser engine or runtime behind it. Your index stays on your PC.

## What it looks up

| Source | What you get |
|---|---|
| Start menu | Shortcuts for you and for all users |
| Installed apps | Apps registered with Windows, including Microsoft Store apps |
| Program Files | Apps that never made it to the Start menu |
| Steam | Your installed games |
| Windows tools | Settings pages, Control Panel, Task Manager and similar |
| Files and folders | Names on all fixed drives, or only the folders you choose |
| Document text | Word, Excel, PowerPoint, PDF, EPUB, HTML, Markdown, CSV, plain text and source code |

You can also search inside documents: start with `?`, as in `?invoice 2024`, and browse the matches in a live preview. The text index is stored unencrypted in your Windows profile.

fren is also a calculator: type a sum and press Enter to copy the answer.

## How results are graded

The closer a name is to what you typed, the higher it ranks. From best to weakest:

1. **The exact name**: `firefox` finds Firefox
2. **The start of the name**: `fire` finds Firefox
3. **Initials**: `vsc` finds Visual Studio Code
4. **Part of the name**: `shop` finds Photoshop
5. **The company or description**: `mozilla` finds Firefox
6. **Skipped letters and typos**: `ffx` or `fierfox` still finds Firefox

fren also learns from you. Apps you open often and recently move up, and what you picked for a search before comes first the next time. You can pin a result to the top with **Ctrl+P**, or give an app a short name of your own, like `ff` for Firefox.

Files are ranked by name in much the same way: exact names first, then names that start with what you typed, then names that contain it. Files in system folders or deep inside other folders rank lower, and when two match equally well, the newer one comes first.

## Themes

Three colors and two corner styles, in any combination. The search bar, results, and previews of text and code follow the theme you pick. Word, PDF, book and slide previews look like paper in all of them.

**Glass**: translucent, picks up what is behind it

![Glass theme](assets/glass_default.png)

**Charcoal**: solid and dark

![Charcoal theme](assets/charcoal_default.png)

**Cream**: solid and light

![Cream theme](assets/cream_default.png)

**Round or sharp corners**, here with Charcoal

| Round | Sharp |
|---|---|
| ![Charcoal theme with round corners](assets/charcoal_default.png) | ![Charcoal theme with sharp corners](assets/charcoal_sharp.png) |

## Light on CPU and RAM

**CPU**
- fren sleeps until something happens. Windows tells it when apps or files change, so it doesn't keep rescanning your disk.
- When apps change, only the affected source is scanned again.
- Text is prepared once when it is indexed, not on every key press. A new key press cancels the file search before it.
- The index is saved to disk, so results are there right after a restart.

**RAM**
- The file list costs about 120 bytes per file: a 16-byte record, plus its name and a lookup table.
- Icons load only when shown.
- Document text stays in a database on disk, not in memory.

Measured on one PC, with about 750,000 files and folders indexed and document search on:

| | |
|---|---|
| CPU while idle | under 0.1% of a 12-thread processor, over 50 seconds |
| RAM in use (working set) | about 165 MB |
| Memory reserved (private) | about 263 MB, of which about 90 MB is the file list |
| Drawing the launcher | about 1 ms |
| Key press to document results, 10,000 test documents | 24 ms at the 95th percentile |

These figures are for fren itself. The optional file search service keeps its own list of files and used about 145 MB more on the same PC.

Indexing fewer folders, or turning file search off, lowers memory use.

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

Search for "fren settings" to change anything.

## Build

You need Windows, Visual Studio with the C++ desktop tools, and CMake 3.20 or later.

```sh
cmake -B build
cmake --build build --config Release --target fren
```

The program is `build/Release/fren.exe`. To run the tests:

```sh
cmake --build build --config Release --target fren_tests
./build/Release/fren_tests.exe
```

With Rust 1.90 or later installed, the build also makes `fren_svc.exe`, an optional Windows service for faster file search. It is never installed unless you ask for it in Settings.

## Built with

[SQLite](https://sqlite.org), [cJSON](https://github.com/DaveGamble/cJSON) and [miniz](https://github.com/richgel999/miniz).
