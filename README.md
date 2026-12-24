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
| Program Files | Apps that never made it to the Start menu (ranked lower until you use them) |
| Steam | Your installed games, with their own icons |
| Windows tools | Settings pages, Control Panel, Task Manager and similar |
| Files and folders | Names on all fixed drives, or only the folders you choose |
| Document text | Word, Excel, PowerPoint, PDF, EPUB, HTML, Markdown, CSV, plain text and source code |

Document search is off until you turn it on in Settings. Then start a search with `?`, as in `?invoice 2024`, and browse the matches in a live preview. The text index is stored unencrypted in your Windows profile.

fren also does sums. Type `12*3.5` or `15% of 80` and press Enter to copy the answer.

![A calculation](assets/calc.png)

## How results are graded

Every app gets a score for how well its name matches what you typed. The best kind of match counts:

| Match | Example | Base score |
|---|---|---:|
| Exact name | `firefox` → Firefox | 2000 |
| Start of the name | `fire` → Firefox | 1500 |
| Initials, in order | `vsc` → Visual Studio Code | 1200 |
| Starts of some words | `vc` → Visual Studio Code | 800 |
| Anywhere in the name | `shop` → Photoshop | 400 |
| Company or description | `mozilla` → Firefox | 250–350 |
| Letters in order, with gaps | `ffx` → Firefox | about 100 |
| Typo | `fierfox` → Firefox | 60–80 |

Small bonuses separate matches of the same kind: shorter names, more of the name typed, and matches at the start of a word all help. Case and accents don't matter.

The score is then adjusted:

- **Your habits.** Apps you open often and recently get up to 2×. Each launch counts half as much after 14 days. Weak matches you haven't opened in 90 days drop to 0.6×; strong matches never do.
- **Aliases.** A short name you set, such as `ff` for Firefox, adds 500.
- **Location.** Items buried deep in folders lose a few points.
- **Trust.** An unused app found only by scanning Program Files keeps 30% of its score, and shows up only for strong matches.
- **Memory.** What you recently opened for the same search goes to the top. **Ctrl+P** pins a result there for good.

Files use a simpler scale:

| File name match | Base score |
|---|---:|
| Exact name with extension | 1000 |
| Exact name without extension | 950 |
| Start of the name | 700 |
| Start of a word | 500 |
| Anywhere in the name | 300 |

Folders get a small bonus. Hidden, deeply nested and system files rank lower. When files tie, the most recently changed comes first. Strong app matches rank ahead of files, and exact file names rank ahead of weak app matches.

## Themes

Three colors and two corner styles, in any combination. The search bar, results, and previews of text and code follow the theme you pick. Word, PDF, book and slide previews look like paper in all of them.

**Glass**: translucent, picks up what is behind it

![Glass theme](assets/glass_default.png)

**Charcoal**: solid and dark

![Charcoal theme](assets/charcoal_default.png)

**Cream**: solid and light

![Cream theme](assets/cream_default.png)

**Sharp corners**, here with Charcoal

![Charcoal theme with sharp corners](assets/charcoal_sharp.png)

Animations follow the Windows "Animation effects" setting.

## Light on CPU and RAM

**CPU**
- fren sleeps until something happens. Windows tells it when apps or files change, so it doesn't keep rescanning your disk.
- When apps change, only the affected source is scanned again.
- Text is prepared once when it is indexed, not on every key press. A new key press cancels the file search before it.
- The index is saved to disk, so results are there right after a restart.

**RAM**
- The file list costs about 120 bytes per file: a 16-byte record, plus its name and a lookup table.
- Icons load only when shown, and only the 512 most recent are kept.
- Document text stays in a database on disk, not in memory.
- With document search off, none of its threads or processes run.

Measured on one PC, with about 750,000 files and folders indexed and document search on:

| | |
|---|---|
| CPU while idle | under 0.1% of a 12-thread processor, over 50 seconds |
| RAM in use (working set) | about 165 MB |
| Memory reserved (private) | about 263 MB, of which about 90 MB is the file list |
| Drawing the launcher | about 1 ms |
| Key press to document results, 10,000 test documents | 24 ms at the 95th percentile |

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
