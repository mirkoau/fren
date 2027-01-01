cmake_minimum_required(VERSION 3.20)
project(fren VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)

option(FREN_ASAN "Build fren_tests with AddressSanitizer (see tests/fuzz/README.md)" OFF)
option(FREN_FUZZ "Build the libFuzzer targets in tests/fuzz (see its README.md)" OFF)
if(MSVC AND (FREN_ASAN OR FREN_FUZZ))
    string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")   # incompatible with ASan
endif()

# ASan for one target; the runtime DLL lives next to cl.exe, so put it beside the exe.
function(fren_enable_asan target)
    target_compile_options(${target} PRIVATE /fsanitize=address /Zi)
    target_link_options(${target} PRIVATE /INCREMENTAL:NO /DEBUG)
    get_filename_component(cl_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${cl_dir}/clang_rt.asan_dynamic-x86_64.dll" $<TARGET_FILE_DIR:${target}> VERBATIM)
endfunction()

add_executable(fren WIN32
    src/main.c
    src/window.c
    src/motion.c
    src/dpi.c
    src/gfx.cpp
    src/search.c
    src/indexer.c
    src/config.c
    src/index_cache.c
    src/index.c
    src/segments.c
    src/watcher.c
    src/app_paths.c
    src/tray.c
    src/settings.c
    src/settings_render.c
    src/usage.c
    src/frequent.c
    src/fullscreen.c
    src/steam.c
    src/steam_appinfo.c
    src/icon_util.c
    src/icon_loader.c
    src/dir_scan.c
    src/file_util.c
    src/json_io.c
    src/strconv.c
    src/dedup.c
    src/installed_apps.c
    src/uwp_apps.c
    src/pe_metadata.c
    src/program_files.c
    src/query_memory.c
    src/lnk_parse.c
    src/aliases.c
    src/blocklist.c
    src/calc.c
    src/theme.c
    src/sound.c
    src/system_shortcuts.c
    src/fold.c
    src/file_store.c
    src/file_crawl.c
    src/file_watch.c
    src/file_persist.c
    src/file_search.c
    src/file_indexer.c
    src/file_search_worker.c
    src/result_merge.c
    src/list_layout.c
    src/list_view.c
    src/svc_proto.c
    src/svc_client.c
    src/svc_install.c
    src/sha256.c
    src/svc_policy.c
    src/doc_text.c
    src/content_view.c
    src/preview_window.c
    src/content_db.c
    src/code_tint.c
    src/preview_layout.c
    src/doc_glyphs.c
    src/content_search.c
    src/content_match.c
    src/content_query.c
    src/content_indexer.c
    src/content_scan.c
    src/extract_proto.c
    src/extract_worker.c
    src/extract_client.c
    src/extract_pdf.c
    src/zip_read.c
    src/ooxml.c
    src/extract_docx.c
    src/extract_xlsx.c
    src/extract_pptx.c
    src/extract_epub.c
    src/extract.c
    src/extract_text.c
    src/markup.c
    vendor/cJSON.c
    vendor/sqlite3.c
    vendor/miniz.c
    res/fren.rc
    res/fren.manifest
)

# Optional LocalSystem indexing service (svc/, Rust), installed on demand by
# `fren.exe --install-service`. fren.exe embeds the SHA-256 of the fren_svc.exe built
# alongside, so it only ever installs that exact binary (see svc_install.c). Without cargo
# the hash is empty: fren.exe still builds, and refuses to install a service.
option(FREN_BUILD_SVC "Build the optional indexing service (needs cargo)" ON)
find_program(CARGO_EXECUTABLE cargo HINTS "$ENV{CARGO_HOME}/bin" "$ENV{USERPROFILE}/.cargo/bin")
set(FREN_SVC_EXE $<TARGET_FILE_DIR:fren>/fren_svc.exe)
set(FREN_SVC_HASH_DIR ${CMAKE_BINARY_DIR}/gen/$<CONFIG>)
if(FREN_BUILD_SVC AND CARGO_EXECUTABLE)
    # The caller's RUSTFLAGS would replace the hardening flags in svc/.cargo/config.toml.
    set(FREN_CARGO ${CMAKE_COMMAND} -E env --unset=RUSTFLAGS --unset=CARGO_ENCODED_RUSTFLAGS
        --unset=CARGO_BUILD_TARGET SVC_XCHECK=$<TARGET_FILE:svc_xcheck> ${CARGO_EXECUTABLE})
    set(FREN_CARGO_ARGS --locked --target-dir ${CMAKE_BINARY_DIR}/cargo)
    # Always runs; cargo and the *_if_different steps make it a no-op when nothing changed.
    add_custom_target(fren_svc ALL
        COMMAND ${FREN_CARGO} build ${FREN_CARGO_ARGS} --profile $<IF:$<CONFIG:Debug>,dev,release>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${CMAKE_BINARY_DIR}/cargo/$<IF:$<CONFIG:Debug>,debug,release>/fren_svc.exe ${FREN_SVC_EXE}
        COMMAND ${CMAKE_COMMAND} -DEXE=${FREN_SVC_EXE} -DOUT=${FREN_SVC_HASH_DIR}/svc_hash.h
                -P ${CMAKE_SOURCE_DIR}/tools/gen_svc_hash.cmake
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/svc
        COMMENT "Building fren_svc.exe and embedding its SHA-256"
        VERBATIM
    )
else()
    message(WARNING "cargo not found or FREN_BUILD_SVC off: fren_svc.exe is not built and this fren.exe will refuse to install the service")
    add_custom_target(fren_svc ALL
        COMMAND ${CMAKE_COMMAND} -DOUT=${FREN_SVC_HASH_DIR}/svc_hash.h -P ${CMAKE_SOURCE_DIR}/tools/gen_svc_hash.cmake
        VERBATIM
    )
endif()
add_dependencies(fren fren_svc)

target_include_directories(fren PRIVATE src vendor ${FREN_SVC_HASH_DIR})

target_link_libraries(fren PRIVATE
    user32 gdi32 shell32 ole32 uuid
    dwmapi comctl32 shlwapi gdiplus version winmm advapi32 shcore
    d3d11 dxgi d2d1 dwrite dcomp windowscodecs
)

if(MSVC)
    target_link_libraries(fren PRIVATE delayimp)
    target_link_options(fren PRIVATE /DELAYLOAD:gdiplus.dll)   # Steam JPEG icons only
endif()

target_compile_definitions(fren PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
)

add_executable(fren_tests
    tests/test_main.c
    tests/test_search.c
    tests/test_config.c
    tests/test_usage.c
    tests/test_dedup.c
    tests/test_installed_apps.c
    tests/test_uwp_apps.c
    tests/test_program_files.c
    tests/test_query_memory.c
    tests/test_lnk_parse.c
    tests/test_aliases.c
    tests/test_blocklist.c
    tests/test_calc.c
    tests/test_theme.c
    tests/test_frequent.c
    tests/test_index_cache.c
    tests/test_steam_appinfo.c
    tests/test_steam_vdf.c
    tests/test_strconv.c
    tests/test_icon_cache.c
    tests/test_segments.c
    tests/test_watcher.c
    tests/test_app_paths.c
    tests/test_file_store.c
    tests/test_file_crawl.c
    tests/test_file_watch.c
    tests/test_file_persist.c
    tests/test_file_search.c
    tests/test_file_indexer.c
    tests/test_result_merge.c
    tests/test_svc_proto.c
    tests/test_svc_policy.c
    tests/test_motion.c
    tests/test_dpi.c
    tests/test_list_layout.c
    tests/test_content_db.c
    tests/test_code_tint.c
    tests/test_preview_layout.c
    tests/test_doc_glyphs.c
    tests/test_content_search.c
    tests/test_content_match.c
    tests/test_content_query.c
    tests/test_content_indexer.c
    tests/test_content_scan.c
    tests/test_extract_worker.c
    tests/test_extract_office.c
    tests/test_extract.c
    src/doc_text.c
    src/content_db.c
    src/code_tint.c
    src/preview_layout.c
    src/doc_glyphs.c
    src/content_search.c
    src/content_match.c
    src/content_query.c
    src/content_indexer.c
    src/content_scan.c
    src/extract_proto.c
    src/extract_worker.c
    src/extract_client.c
    src/extract_pdf.c
    src/zip_read.c
    src/ooxml.c
    src/extract_docx.c
    src/extract_xlsx.c
    src/extract_pptx.c
    src/extract_epub.c
    src/extract.c
    src/extract_text.c
    src/markup.c
    vendor/sqlite3.c
    vendor/miniz.c
    src/motion.c
    src/sha256.c
    src/svc_policy.c
    src/svc_proto.c
    src/svc_client.c
    src/result_merge.c
    src/list_layout.c
    src/file_indexer.c
    src/file_search_worker.c
    src/search.c
    src/config.c
    src/index_cache.c
    src/index.c
    src/segments.c
    src/watcher.c
    src/app_paths.c
    src/usage.c
    src/frequent.c
    src/dedup.c
    src/installed_apps.c
    src/uwp_apps.c
    src/icon_util.c
    src/steam.c
    src/steam_appinfo.c
    src/dir_scan.c
    src/file_util.c
    src/json_io.c
    src/strconv.c
    src/pe_metadata.c
    src/program_files.c
    src/query_memory.c
    src/lnk_parse.c
    src/aliases.c
    src/blocklist.c
    src/calc.c
    src/theme.c
    src/fold.c
    src/file_store.c
    src/file_crawl.c
    src/file_watch.c
    src/file_persist.c
    src/file_search.c
    vendor/cJSON.c
)

# Test-only: checks the Rust service against the C search and protocol code.
add_executable(svc_xcheck
    tools/svc_xcheck.c
    src/svc_proto.c
    src/file_search.c
    src/file_store.c
    src/fold.c
)
target_include_directories(svc_xcheck PRIVATE src)
target_compile_definitions(svc_xcheck PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
)

target_include_directories(fren_tests PRIVATE src vendor)

target_link_libraries(fren_tests PRIVATE
    shell32 shlwapi ole32 advapi32 gdiplus
)

target_compile_definitions(fren_tests PRIVATE
    FREN_TESTS   # no access to the real %APPDATA%\fren, see file_util.h
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
)

# Dev only: renders the UI offscreen (tools/ui_harness.c). cmake --build build --target ui_harness
get_target_property(FREN_UI_SOURCES fren SOURCES)
list(REMOVE_ITEM FREN_UI_SOURCES src/main.c src/window.c)
add_executable(ui_harness EXCLUDE_FROM_ALL tools/ui_harness.c ${FREN_UI_SOURCES})
target_include_directories(ui_harness PRIVATE src vendor ${FREN_SVC_HASH_DIR})
add_dependencies(ui_harness fren_svc)   # generates svc_hash.h
target_link_libraries(ui_harness PRIVATE $<TARGET_PROPERTY:fren,LINK_LIBRARIES>)
target_compile_definitions(ui_harness PRIVATE FREN_TESTS $<TARGET_PROPERTY:fren,COMPILE_DEFINITIONS>)

set_source_files_properties(vendor/sqlite3.c PROPERTIES COMPILE_DEFINITIONS
    "SQLITE_ENABLE_FTS5;SQLITE_OMIT_LOAD_EXTENSION;SQLITE_DQS=0;SQLITE_THREADSAFE=2")

if(MSVC)
    foreach(t fren fren_tests svc_xcheck ui_harness)
        target_compile_options(${t} PRIVATE /W4 /MP)
    endforeach()
    set_source_files_properties(vendor/cJSON.c vendor/miniz.c PROPERTIES COMPILE_OPTIONS /W3)
    set_source_files_properties(vendor/sqlite3.c PROPERTIES COMPILE_OPTIONS "/W3;$<$<CONFIG:Release>:/O1>")   # 430 KB smaller than /O2, no slower
    if(FREN_ASAN)
        fren_enable_asan(fren_tests)
    endif()
endif()

if(FREN_FUZZ)
    add_subdirectory(tests/fuzz)
endif()

enable_testing()
add_test(NAME unit_tests COMMAND fren_tests)
if(FREN_BUILD_SVC AND CARGO_EXECUTABLE)
    add_test(NAME svc_rust_tests COMMAND ${FREN_CARGO} test ${FREN_CARGO_ARGS}
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/svc)
endif()

# Installer (installer/fren.iss, Inno Setup 6): cmake --build build --config Release --target installer
# → build/installer/fren-setup.exe. Only defined when ISCC is found.
find_program(ISCC_EXECUTABLE ISCC HINTS
    "$ENV{LOCALAPPDATA}/Programs/Inno Setup 6" "$ENV{ProgramFiles}/Inno Setup 6" "C:/Program Files (x86)/Inno Setup 6")
if(ISCC_EXECUTABLE)
    add_custom_target(installer
        COMMAND ${ISCC_EXECUTABLE} /Qp /DAppVersion=${PROJECT_VERSION} /DBinDir=$<TARGET_FILE_DIR:fren>
                /O${CMAKE_BINARY_DIR}/installer ${CMAKE_SOURCE_DIR}/installer/fren.iss
        COMMENT "Building fren-setup.exe"
        VERBATIM)
    add_dependencies(installer fren)
endif()
