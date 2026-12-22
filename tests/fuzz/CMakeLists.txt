# libFuzzer targets for the parsers of external bytes. See README.md.
if(NOT MSVC)
    message(FATAL_ERROR "FREN_FUZZ needs MSVC (/fsanitize=fuzzer)")
endif()

# One instrumented library; each target links only the objects it uses.
set(src ${CMAKE_SOURCE_DIR}/src)
add_library(fren_fuzz_core STATIC
    ${src}/svc_proto.c ${src}/everything_ipc.c ${src}/lnk_parse.c
    ${src}/steam.c ${src}/steam_appinfo.c ${src}/icon_util.c
    ${src}/index_cache.c ${src}/index.c ${src}/search.c ${src}/usage.c ${src}/query_memory.c
    ${src}/aliases.c ${src}/blocklist.c ${src}/segments.c ${src}/dedup.c
    ${src}/file_persist.c ${src}/file_store.c ${src}/fold.c
    ${src}/file_util.c ${src}/json_io.c ${src}/strconv.c
    ${src}/doc_text.c ${src}/markup.c ${src}/extract_proto.c ${src}/extract.c ${src}/extract_text.c ${src}/zip_read.c ${src}/ooxml.c
    ${src}/extract_docx.c ${src}/extract_xlsx.c ${src}/extract_pptx.c ${src}/extract_epub.c
    ${CMAKE_SOURCE_DIR}/vendor/miniz.c ${CMAKE_SOURCE_DIR}/vendor/cJSON.c)
set(defs UNICODE _UNICODE WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
         FREN_TESTS)   # no access to the real %APPDATA%\fren, see file_util.h
target_include_directories(fren_fuzz_core PUBLIC ${src} ${CMAKE_SOURCE_DIR}/vendor)
target_compile_definitions(fren_fuzz_core PUBLIC ${defs})
target_compile_options(fren_fuzz_core PRIVATE /MP /fsanitize=address /fsanitize=fuzzer /Zi)
target_link_libraries(fren_fuzz_core PUBLIC user32 gdi32 shell32 shlwapi ole32 advapi32 gdiplus)

foreach(t svc_proto everything steam_appinfo steam_vdf index_cache file_persist lnk_parse markup office extract_proto)
    add_executable(fuzz_${t} fuzz_${t}.c)
    target_link_libraries(fuzz_${t} PRIVATE fren_fuzz_core)
    target_compile_options(fuzz_${t} PRIVATE /fsanitize=fuzzer /W4)
    fren_enable_asan(fuzz_${t})
endforeach()
