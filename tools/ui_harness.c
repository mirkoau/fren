/*
 * ui_harness.c — dev-only UI harness (CMake target `ui_harness`, not built by default,
 * never shipped). Renders the real launcher, chips and settings painting code over a
 * synthetic index, so UI changes can be compared without driving the live desktop.
 *
 *   ui_harness shots <outdir> [dpi ...]   PNG of every state x theme x shape
 *   ui_harness bench                      time per paint and private memory
 *   ui_harness live <outdir>              the real windows on screen for a few seconds, over
 *                                         a private backdrop, grabbing only that area
 *
 * Built with FREN_TESTS: its data directory is private, never %APPDATA%\fren.
 */
#define COBJMACROS
#include "../src/window.c"
#include "../src/file_util.h"
#include "../src/settings.h"
#include "../src/settings_widgets.h"
#include <wincodec.h>
#include <psapi.h>
#include <stdarg.h>

static LauncherWindow g_win;
static Indexer     g_ix;
static UsageData   g_usage;
static QueryMemory g_qm;
static AliasData   g_al;
static BlockList   g_bl;
static FrenConfig  g_cfg;
static wchar_t     g_out[MAX_PATH];

static void add_entry(const wchar_t *name, const wchar_t *path, int launches)
{
    Index *ix = g_ix.index;
    IndexEntry *e = &ix->entries[ix->count++];
    wcscpy_s(e->name, 260, name);
    ExpandEnvironmentStringsW(path, e->path, MAX_PATH);
    e->type = INDEX_TYPE_APP;
    for (int i = 0; i < launches; i++) usage_record_launch(&g_usage, e->path);
}

static bool setup(void)
{
    static wchar_t dir[MAX_PATH];
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(dir, MAX_PATH, L"%sfren_ui_harness_%lu", tmp, GetCurrentProcessId());
    dir[MAX_PATH - 1] = L'\0';
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    file_data_set_dir(dir);

    config_defaults(&g_cfg);
    g_cfg.index_files = false;
    g_cfg.use_everything = false;
    g_cfg.sound_effects = false;
    usage_init(&g_usage);
    query_memory_init(&g_qm);
    blocklist_init(&g_bl);
    aliases_init(&g_al);
    indexer_init(&g_ix);

    add_entry(L"Visual Studio Code", L"%SystemRoot%\\explorer.exe", 9);
    add_entry(L"Visual Studio 2022", L"%SystemRoot%\\System32\\mspaint.exe", 0);
    add_entry(L"Notepad", L"%SystemRoot%\\System32\\notepad.exe", 7);
    add_entry(L"Visual Regression \xD83D\xDE80 Viewer", L"%SystemRoot%\\System32\\cmd.exe", 0);
    add_entry(L"An Application With A Very Long Name Indeed", L"%SystemRoot%\\regedit.exe", 5);
    add_entry(L"Paint", L"%SystemRoot%\\System32\\Taskmgr.exe", 3);
    index_finalize(g_ix.index);

    aliases_add_user(&g_al, L"ff", L"Firefox");
    aliases_add_user(&g_al, L"code", L"Visual Studio Code");
    aliases_add_user(&g_al, L"np", L"Notepad");
    blocklist_add(&g_bl, L"C:\\x\\old.exe", L"Old Tool");
    blocklist_add(&g_bl, L"C:\\x\\other.exe", L"Other Tool");
    g_cfg.indexed_dir_count = 20;
    for (int i = 0; i < 20; i++)
        _snwprintf(g_cfg.indexed_directories[i], MAX_PATH, L"C:\\Games\\Folder number %d%s", i + 1,
                   i == 2 ? L"\\with\\a\\very\\long\\path\\that\\does\\not\\fit\\the\\row\\because\\it\\just\\keeps\\going\\on" : L"");
    g_cfg.file_root_count = 2;
    wcscpy(g_cfg.file_roots[0], L"C:\\");
    wcscpy(g_cfg.file_roots[1], L"D:\\Work");

    if (!window_create(&g_win, GetModuleHandleW(NULL), &g_ix)) return false;
    g_win.usage = &g_usage;
    g_win.query_memory = &g_qm;
    g_win.aliases = &g_al;
    g_win.blocklist = &g_bl;
    g_win.config = &g_cfg;
    return true;
}

/* ---- capture ----------------------------------------------------------- */

typedef struct { int w, h; HDC dc; HBITMAP bmp, old; DWORD *px; } Shot;

static Shot shot_begin(int w, int h)
{
    BITMAPINFO bi = { .bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
    Shot s = { w, h };
    s.dc = CreateCompatibleDC(NULL);
    s.bmp = CreateDIBSection(s.dc, &bi, DIB_RGB_COLORS, (void **)&s.px, NULL, 0);
    s.old = (HBITMAP)SelectObject(s.dc, s.bmp);
    return s;
}

static void save_png(const wchar_t *name, int w, int h, const DWORD *px)
{
    wchar_t path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%s\\%s.png", g_out, name);
    IWICImagingFactory *f = NULL;
    IWICStream *st = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *fr = NULL;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGR;
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IWICImagingFactory, (void **)&f))) return;
    IWICImagingFactory_CreateStream(f, &st);
    IWICStream_InitializeFromFilename(st, path, GENERIC_WRITE);
    IWICImagingFactory_CreateEncoder(f, &GUID_ContainerFormatPng, NULL, &enc);
    IWICBitmapEncoder_Initialize(enc, (IStream *)st, WICBitmapEncoderNoCache);
    IWICBitmapEncoder_CreateNewFrame(enc, &fr, NULL);
    IWICBitmapFrameEncode_Initialize(fr, NULL);
    IWICBitmapFrameEncode_SetSize(fr, w, h);
    IWICBitmapFrameEncode_SetPixelFormat(fr, &fmt);
    IWICBitmap *src = NULL;
    IWICImagingFactory_CreateBitmapFromMemory(f, w, h, &GUID_WICPixelFormat32bppBGR, w * 4,
                                              w * h * 4, (BYTE *)px, &src);
    IWICBitmapFrameEncode_WriteSource(fr, (IWICBitmapSource *)src, NULL);
    IWICBitmapFrameEncode_Commit(fr);
    IWICBitmapEncoder_Commit(enc);
    IWICBitmap_Release(src);
    IWICBitmapFrameEncode_Release(fr);
    IWICBitmapEncoder_Release(enc);
    IWICStream_Release(st);
    IWICImagingFactory_Release(f);
}

/* What DWM does with the window's premultiplied pixels: src + backdrop * (1 - a).
 * Opaque windows ignore alpha; translucent ones get a fixed dark blur stand-in. */
static void shot_end(Shot *s, const wchar_t *name, bool opaque)
{
    GdiFlush();
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            DWORD p = s->px[y * s->w + x], out = 0;
            int a = opaque ? 255 : (int)(p >> 24);
            int bg[3] = { 78 - 20 * y / s->h, 56, 48 + 24 * x / s->w };   /* b, g, r */
            for (int c = 0; c < 3; c++) {
                int v = (int)((p >> (c * 8)) & 0xFF) + bg[c] * (255 - a) / 255;
                out |= (DWORD)(v > 255 ? 255 : v) << (c * 8);
            }
            s->px[y * s->w + x] = out | 0xFF000000u;
        }
    save_png(name, s->w, s->h, s->px);
    SelectObject(s->dc, s->old);
    DeleteObject(s->bmp);
    DeleteDC(s->dc);
}

static void render_launcher(Shot *s) { paint_window(&g_win, s->dc); }
static void render_chip(FrenChip *c, Shot *s) { paint_chip(c, s->dc); }
static void render_settings(SettingsState *st, Shot *s) { settings_paint(st, s->dc); }

/* ---- states ------------------------------------------------------------ */

static void set_state(const wchar_t *query, int row, bool files)
{
    g_win.dropdown_visible = false;
    wcscpy(g_win.query, query);
    g_win.query_len = (int)wcslen(query);
    g_win.cursor_visible = true;
    g_win.icon_anim_start_tick = 0;
    update_results(&g_win);
    if (files) {
        FileResultSet *fs = (FileResultSet *)calloc(1, sizeof(*fs));
        fs->gen = g_win.file_gen;
        fs->count = 1;
        wcscpy(fs->rows[0].name, L"visual.txt");
        wcscpy(fs->rows[0].path, L"C:\\Windows\\System32\\a folder\\another rather long folder name\\yet another one\\visual.txt");
        fs->rows[0].score = 500;
        g_win.file_set = fs;
        merge_file_results(&g_win);
    }
    if (g_win.result_count > 0) set_dropdown_visible(&g_win, true);
    g_win.icon_anim_start_tick = 0;
    g_win.icon_shown = g_win.icon_anim_target = g_win.preview_entry_idx;
    g_win.selected = row;
    for (int i = 0; i < g_ix.index->count; i++)
        icon_cache_get(&g_win.icon_cache, entry_icon_key(&g_ix.index->entries[i]), dpi_px(ICON_SIZE, g_win.dpi));
}

static void name_shot(wchar_t *out, int dpi, const wchar_t *what, int c, int s)
{
    _snwprintf(out, MAX_PATH, L"%03d_%s_%hs_%hs", dpi, what, theme_color_key(c), theme_shape_key(s));
}

static void shot_launcher(int dpi, const wchar_t *what, int c, int s)
{
    RECT r;
    wchar_t name[MAX_PATH];
    GetClientRect(g_win.hwnd, &r);
    Shot sh = shot_begin(r.right, r.bottom);
    render_launcher(&sh);
    name_shot(name, dpi, what, c, s);
    shot_end(&sh, name, g_win.color->opaque);
}

static void settings_state(SettingsState *st, int dpi)
{
    static bool reg;
    if (!reg) {
        WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL),
                         .lpszClassName = L"HarnessSettings" };
        RegisterClassW(&wc);
        reg = true;
    }
    memset(st, 0, sizeof(*st));
    st->cfg = &g_cfg; st->aliases = &g_al; st->blocklist = &g_bl;
    st->list_sel = -1; st->edit_index = -1;
    settings_layout_init(st, dpi);
    st->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"HarnessSettings", L"", WS_POPUP, 0, 0,
                               SET_PANEL_W, SET_PANEL_H, NULL, NULL, NULL, NULL);
    settings_anim_init(st);
}

static void shot_settings(SettingsState *st, int dpi, const wchar_t *what)
{
    wchar_t name[MAX_PATH];
    Shot sh = shot_begin(SET_PANEL_W, SET_PANEL_H);
    render_settings(st, &sh);
    _snwprintf(name, MAX_PATH, L"%03d_settings_%s", dpi, what);
    shot_end(&sh, name, false);
}

static void shots(int dpi)
{
    launcher_set_dpi(&g_win, dpi);
    for (int c = 0; c < COLOR_THEME_COUNT; c++)
        for (int s = 0; s < SHAPE_THEME_COUNT; s++) {
            window_set_theme(&g_win, c, s);
            set_state(L"", 0, false);       shot_launcher(dpi, L"empty", c, s);
            set_state(L"visual", 1, true);  shot_launcher(dpi, L"results", c, s);
            set_state(L"12*3.5", 0, false); shot_launcher(dpi, L"calc", c, s);
            set_state(L"", 0, false);
            chips_show(&g_win);
            for (int i = 0; i < g_win.chip_count; i++) {
                RECT r;
                wchar_t what[16], name[MAX_PATH];
                GetClientRect(g_win.chips[i].hwnd, &r);
                if (i == 1) g_win.chips[i].hover = (MotionTween){ 1.0f, 1.0f, 0, 0 };
                Shot sh = shot_begin(r.right, r.bottom);
                render_chip(&g_win.chips[i], &sh);
                _snwprintf(what, 16, L"chip%d", i + 1);
                name_shot(name, dpi, what, c, s);
                shot_end(&sh, name, g_win.color->opaque);
            }
            chips_hide(&g_win);
        }

    static const wchar_t *pages[SET_PAGE_COUNT] = { L"general", L"theme", L"dirs", L"files",
        L"roots", L"excluded", L"aliases", L"blacklist" };
    SettingsState st;
    settings_state(&st, dpi);
    for (int p = 0; p < SET_PAGE_COUNT; p++) {
        st.page = p;
        st.list_sel = p == SET_PAGE_DIRS || p == SET_PAGE_ALIASES ? 1 : -1;
        shot_settings(&st, dpi, pages[p]);
    }
    st.page = SET_PAGE_GENERAL;
    st.scroll[SET_PAGE_GENERAL] = 1 << 20;
    settings_clamp_scroll(&st);
    shot_settings(&st, dpi, L"general_scrolled");
    st.page = SET_PAGE_ALIASES;
    st.editing = true; st.edit_index = -1; st.edit_slot = 1; st.caret_on = true;
    wcscpy(st.edit_key, L"vs"); wcscpy(st.edit_target, L"Visual St");
    shot_settings(&st, dpi, L"alias_edit");
    DestroyWindow(st.hwnd);
    settings_layout_free(&st);
}

/* ---- bench ------------------------------------------------------------- */

static double now_ms(void)
{
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

static void print_mem(const char *what)
{
    PROCESS_MEMORY_COUNTERS_EX m = { sizeof(m) };
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&m, sizeof(m));
    printf("%-22s private %.1f MB\n", what, m.PrivateUsage / 1048576.0);
}

static void bench(int dpi)
{
    enum { N = 300 };
    launcher_set_dpi(&g_win, dpi);
    window_set_theme(&g_win, COLOR_THEME_GLASS, SHAPE_THEME_DEFAULT);
    set_state(L"visual", 1, true);
    RECT r;
    GetClientRect(g_win.hwnd, &r);
    Shot sh = shot_begin(r.right, r.bottom);
    double t = now_ms();
    render_launcher(&sh);
    printf("dpi %d launcher first paint %.2f ms\n", dpi, now_ms() - t);
    t = now_ms();
    for (int i = 0; i < N; i++) render_launcher(&sh);
    printf("dpi %d launcher paint %.3f ms\n", dpi, (now_ms() - t) / N);

    SettingsState st;
    settings_state(&st, dpi);
    Shot ss = shot_begin(SET_PANEL_W, SET_PANEL_H);
    render_settings(&st, &ss);
    t = now_ms();
    for (int i = 0; i < N; i++) render_settings(&st, &ss);
    printf("dpi %d settings paint %.3f ms\n", dpi, (now_ms() - t) / N);
    DestroyWindow(st.hwnd);
    settings_layout_free(&st);
}

int wmain(int argc, wchar_t **argv)
{
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (argc < 2) { printf("usage: ui_harness shots <outdir> [dpi...] | bench | live <outdir>\n"); return 2; }
    if (argc > 2) wcscpy_s(g_out, MAX_PATH, argv[2]);
    if (!setup()) { printf("setup failed\n"); return 1; }

    if (!wcscmp(argv[1], L"shots") && argc > 2) {
        if (argc == 3) shots(96);
        for (int i = 3; i < argc; i++) shots(_wtoi(argv[i]));
    } else if (!wcscmp(argv[1], L"bench")) {
        bench(96);
        if (argc > 2) bench(_wtoi(argv[2]));
        print_mem("after bench");
    }
    window_destroy(&g_win);
    wchar_t dir[MAX_PATH];
    static const wchar_t *files[] = { L"usage.json", L"query_memory.json", L"blocklist.json",
                                      L"config.json", L"aliases.json", L"" };
    for (int i = 0; i < 6; i++)
        if (file_data_path(files[i], dir, MAX_PATH) && files[i][0]) DeleteFileW(dir);
        else { dir[wcslen(dir) - 1] = L'\0'; RemoveDirectoryW(dir); }
    CoUninitialize();
    return 0;
}
