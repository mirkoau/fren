# AddressSanitizer and fuzzing

Both are opt-in CMake options (default OFF) and need MSVC 14.44+ x64. Use separate build
directories; everything under `build/` is ignored by git. The commands below run from the
repository root in Git Bash.

Neither can touch `%APPDATA%\fren`: these targets are compiled with `FREN_TESTS` (see
`src/file_util.h`). Any new target that compiles `file_util.c` for tests must define it too.

## Unit tests under ASan

```sh
cmake -B build/asan -DFREN_ASAN=ON
cmake --build build/asan --config Release --target fren_tests
./build/asan/Release/fren_tests.exe
```

Success is `=== ALL PASSED ===` with no `ERROR: AddressSanitizer` report (ASan aborts at the
first finding). The ASan runtime DLL is copied next to the exe by the build.

## Fuzz targets

| Target | Code under test |
|---|---|
| `fuzz_svc_proto` | `svc_proto.c` decoders (accepted frames must re-encode identically) |
| `fuzz_everything` | `everything_ipc.c` reply parsing and request building |
| `fuzz_steam_appinfo` | `steam_appinfo.c` binary KeyValues |
| `fuzz_steam_vdf` | `steam.c` libraryfolders.vdf / appmanifest text |
| `fuzz_index_cache` | `index_cache.c` index.bin (hash fixed up, save/load round trip) |
| `fuzz_file_persist` | `file_persist.c` files.bin (checksum fixed up) and the resulting `FileStore` |
| `fuzz_lnk_parse` | `lnk_parse.c` |
| `fuzz_markup` | `markup.c` and the text, CSV and HTML extractors |
| `fuzz_extract_proto` | `extract_proto.c`: replies from the extraction worker |
| `fuzz_office` | `zip_read.c`, `ooxml.c` and the Word, Excel, PowerPoint and EPUB extractors |

```sh
cmake -B build/fuzz -DFREN_FUZZ=ON
cmake --build build/fuzz --config Release
python tests/fuzz/gen_seeds.py build/fuzz/seeds     # synthetic inputs only
t=svc_proto
mkdir -p build/fuzz/corpus/$t build/fuzz/crashes
./build/fuzz/tests/fuzz/Release/fuzz_$t.exe -max_total_time=60 -max_len=4096 -len_control=0 \
    -artifact_prefix=build/fuzz/crashes/$t- build/fuzz/corpus/$t build/fuzz/seeds/$t
```

New inputs go to the first directory. A finding prints the report and saves the input under
the artifact prefix; replay it with `fuzz_<t>.exe <file>`. Fix the bug, then add the case to
the matching suite in `tests/`. Never commit corpora or seeds made from real user files.
