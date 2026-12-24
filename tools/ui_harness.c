/*
 * ui_harness.c â€” dev-only UI harness (CMake target `ui_harness`, not built by default,
 * never shipped). Renders the real launcher, chips and settings painting code over a
 * synthetic index, so UI changes can be compared without driving the live desktop.
 *
 *   ui_harness shots <outdir> [dpi ...]   PNG of every state x theme x shape
 *   ui_harness bench [dpi]                time per paint and private memory
 *   ui_harness open                       time from window_show to fully visible (on screen)
 *   ui_harness widths                     GDI vs gfx text extents and metrics
 *   ui_harness textbench <folder>         index the folder, then time typing and browsing
 *   ui_harness live <outdir>              the real windows on screen for a few seconds, over
 *                                         a private backdrop, grabbing only that area
 *
 * FREN_WARP=1 in the environment forces the software device.
 * Built with FREN_TESTS: its data directory is private, never %APPDATA%\fren.
 */
#define COBJMACROS
#include "../src/window.c"
#include "../src/file_util.h"
#include "../src/extract_worker.h"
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
    if (!index_reserve(ix, ix->count + 1)) return;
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
    add_entry(L"Visitor Log", L"%SystemRoot%\\System32\\charmap.exe", 0);
    add_entry(L"Visual Studio Installer", L"%SystemRoot%\\System32\\mstsc.exe", 0);
    add_entry(L"Visio", L"%SystemRoot%\\System32\\magnify.exe", 0);
    add_entry(L"Visual Diff", L"%SystemRoot%\\System32\\calc.exe", 0);
    add_entry(L"VisualVM", L"%SystemRoot%\\System32\\perfmon.exe", 0);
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

/* Offscreen surface all shots are drawn into. */
static GfxSurface *g_off;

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

/* Reads g_off back and does what DWM does with the window's premultiplied pixels:
 * src + backdrop * (1 - a), over a fixed dark stand-in for the blur. */
static void shot_save(const wchar_t *name, int w, int h, int shot_h)
{
    DWORD *px = (DWORD *)malloc((size_t)w * h * 4);
    if (px && gfx_read_pixels(g_off, px)) {
        for (int y = 0; y < shot_h; y++)
            for (int x = 0; x < w; x++) {
                DWORD p = px[y * w + x], out = 0;
                int a = (int)(p >> 24);
                int bg[3] = { 78 - 20 * y / shot_h, 56, 48 + 24 * x / w };   /* b, g, r */
                for (int c = 0; c < 3; c++) {
                    int v = (int)((p >> (c * 8)) & 0xFF) + bg[c] * (255 - a) / 255;
                    out |= (DWORD)(v > 255 ? 255 : v) << (c * 8);
                }
                px[y * w + x] = out | 0xFF000000u;
            }
        save_png(name, w, shot_h, px);
    } else {
        printf("no pixels for %ls\n", name);
    }
    free(px);
}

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
        merge_late_rows(&g_win);
    }
    if (g_win.result_count > 0) set_dropdown_visible(&g_win, true);
    g_win.icon_anim_start_tick = 0;
    g_win.icon_shown = g_win.icon_anim_target = g_win.preview_entry_idx;
    g_win.selected = row;
    g_win.view_tween = g_win.select_tween = (MotionTween){0};
    for (int i = 0; i < g_ix.index->count; i++)
        icon_cache_get(&g_win.icon_cache, entry_icon_key(&g_ix.index->entries[i]), dpi_px(ICON_SIZE, g_win.dpi));
}

/* ---- text search ------------------------------------------------------- */

typedef struct { const wchar_t *path; const char *text; int current, count; } FakeDoc;   /* count 0 = as found */

static const FakeDoc DOCS[] = {
    { L"C:\\Users\\Sam\\Documents\\Finance\\Q4 supplier summary.docx",
      "Freight costs rose 4 % against Q3, mostly on the Rotterdam route.\nSupplier payments, Q4\n"
      "Northwind Traders confirmed receipt of every outstanding balance. The final amount on invoice 2024-117 was settled "
      "on 12 December, after the credit note for damaged stock had been applied.\nContoso asked that each future invoice "
      "quote the 2024 framework agreement number.\n", 0, 17 },
    { L"C:\\Users\\Sam\\Documents\\Finance\\Ledgers\\Invoices 2024.xlsx",
      "Invoice 2024-118\tContoso Ltd\t1 240,00\tPaid\n", 0, 46 },
    { L"C:\\Users\\Sam\\Downloads\\Lease agreement \x2013 signed by every tenant.pdf",
      "The Landlord shall issue an invoice no later than the 25th and the tenant shall pay each invoice within 14 days of receipt.", 1, 0 },
    { L"C:\\Users\\Sam\\repos\\ledger\\src\\billing.py", "import x\ndef render_invoice(customer, year=2024):\n    pass\n", 0, 0 },
    { L"C:\\Users\\Sam\\Documents\\Notes\\a folder\\another rather long folder name\\Tax notes.md", "Send invoice", 0, 1 },
    { L"C:\\Users\\Sam\\Downloads\\logs\\server.log", "12:04:11 POST /api/invoice/send 200 14ms", 0, 1000 },
    { L"D:\\slides.pptx", "Billing changes for 2024\nOne invoice per project", 1, 0 },
    { L"D:\\ledger.epub", "Inside was a single invoice, dated the ninth of March, 2024, for a clock", 0, 0 },
    { L"D:\\notes.txt", "ask Ana about the invoice numbering \xF0\x9F\x9A\x80 today", 0, 0 },
};

static void find_fake(ContentDoc *d)
{
    static const char *words[] = { "invoice", "2024" };
    d->match_count = 0;
    for (size_t at = 0; at < d->doc.len; at++)
        for (int w = 0; w < 2; w++) {
            size_t n = strlen(words[w]);
            if (at + n <= d->doc.len && !_strnicmp(d->doc.text + at, words[w], n))
                d->matches[d->match_count++] = (ContentMatch){ (uint32_t)at, (uint32_t)n, w };
        }
}

static bool fake_doc(const FakeDoc *f, ContentDoc *d)
{
    wcscpy_s(d->path, MAX_PATH, f->path);
    wcscpy_s(d->name, 260, wcsrchr(f->path, L'\\') + 1);
    d->format = doc_format_for_path(f->path);
    d->matches = (ContentMatch *)calloc(CONTENT_MATCH_MAX, sizeof(ContentMatch));
    if (!d->matches || !doc_text_append(&d->doc, f->text, strlen(f->text))) return false;
    find_fake(d);
    d->current = f->current;
    return true;
}

static void content_state(const wchar_t *query, int row, int first, int count)
{
    set_state(query, 0, false);
    ContentResultSet *set = (ContentResultSet *)calloc(1, sizeof(*set));
    if (!set) return;
    set->gen = g_win.content_gen;
    for (; set->count < count; set->count++) fake_doc(&DOCS[first + set->count], &set->docs[set->count]);
    for (int i = 0; i < count; i++) {   /* counters larger than these texts */
        ContentDoc *d = &set->docs[i];
        if (DOCS[first + i].count) { d->match_count = DOCS[first + i].count; d->capped = d->match_count == 1000; }
        if (DOCS[first + i].count == 17) { d->current = 2; d->browsed = true; }
    }
    on_content_results(&g_win, set);
    g_win.selected = row;
    g_win.tag_tween = (MotionTween){ 1.0f, 1.0f, 0, 0 };
}

static void add_files(int count)
{
    static const wchar_t *EXT[] = { L"docx", L"zip", L"md", L"xlsx", L"png" };
    FileResultSet *fs = (FileResultSet *)calloc(1, sizeof(*fs));
    if (!fs) return;
    fs->gen = g_win.file_gen;
    for (; fs->count < count; fs->count++) {
        FileResult *f = &fs->rows[fs->count];
        _snwprintf_s(f->name, 260, _TRUNCATE, L"visual report %d.%ls", fs->count + 1, EXT[fs->count % 5]);
        _snwprintf_s(f->path, MAX_PATH, _TRUNCATE, L"D:\\Clients\\Reports\\%ls", f->name);
        f->score = 700 - fs->count;
    }
    g_win.file_set = fs;
    merge_late_rows(&g_win);
}

/* The given numbers of apps, files by name and text matches, at rest (design frames 04, 07). */
static void split_state(const wchar_t *query, int files, int docs)
{
    g_win.open_section = SECTION_NONE;
    set_state(query, 0, false);
    if (files) add_files(files);
    ContentResultSet *set = (ContentResultSet *)calloc(1, sizeof(*set));
    if (docs && set) {
        set->gen = g_win.content_gen;
        for (; set->count < docs; set->count++) fake_doc(&DOCS[set->count], &set->docs[set->count]);
        on_content_results(&g_win, set);
    } else {
        free(set);
    }
    set_dropdown_visible(&g_win, true);
    g_win.selected = 0;
    g_win.view_tween = g_win.select_tween = g_win.scroll_tween = (MotionTween){0};
}

/* Everything that moves in the list, stopped at t (0..1) of its time. */
static void freeze(float t)
{
    DWORD now = GetTickCount(), dur = 1000000;
    g_win.view_tween = (MotionTween){ 0.0f, 1.0f, now - (DWORD)(t * (float)dur), dur };
    g_win.select_tween = (MotionTween){ 1.0f, 0.0f, now - (DWORD)(t * (float)dur), dur };
    g_win.bar_tween = (MotionTween){ 1.0f, 1.0f, 0, 0 };
}

static void rest(void)
{
    g_win.view_tween = g_win.select_tween = (MotionTween){0};
    g_win.bar_tween = (MotionTween){0};
    if (g_win.list.scrolls != SECTION_NONE) g_win.bar_tween.to = 1.0f;
}

static void status_state(const wchar_t *query, ContentLine line)
{
    content_state(query, 0, 0, 0);
    g_win.content_status = line;
    g_win.content_done = 1240;
    g_win.content_total = 5000;
    g_win.line_tween = (MotionTween){0};
    g_win.progress_tween = (MotionTween){ 0.248f, 0.248f, 0, 0 };
}

static void name_shot(wchar_t *out, int dpi, const wchar_t *what, int c, int s);

/* One document per kind of preview. "{H1}" and the like stand for marks. */
static const FakeDoc PREVIEWS[] = {
    { L"D:\\Invoices.xlsx", "{R112}Invoice 2024-115\tFabrikam\t980,00\nInvoice 2024-116\tNorthwind\t3 410,50\nInvoice 2024-117\tNorthwind\t2 075,00\n"
      "Invoice 2024-118\tContoso Ltd\t1 240,00\nInvoice 2024-119\tLitware\t615,20\nCredit note 2024-03 for damaged stock\tNorthwind Traders International\t-210,00\n"
      "Invoice 2024-120\tAdatum\t4 900,00\n", 6, 0 },
    { L"D:\\Billing.pptx", "{S1}{H1}Billing changes for 2024\n{B}One invoice per project, not per order\n{B}Net 14 days for all new customers\n{B}PDF by email, paper on request\n"
      "{N}Customers asked for a single monthly invoice after the 2024 price review. Finance agreed in October; rollout is January.\n", 1, 0 },
    { L"D:\\billing.py", "from templates import Template\n\n# Rates changed for 2024, see TAX.md\nVAT = 0.22\n\n\ndef render_invoice(customer, year=2024):\n"
      "    \"\"\"Build the PDF for one customer.\"\"\"\n    lines = fetch_lines(customer.id, year)\n    total = sum(l.amount for l in lines)\n"
      "    doc = Template(\"invoice.html\")\n    return doc.render(lines=lines,\n                      total=total * (1 + VAT))\n\n\ndef send_reminder(customer):\n", 1, 0 },
    { L"D:\\Tax notes.md", "# Tax notes\n\n## What to keep\n- Receipts for the home office\n- Every invoice from 2024 until the audit closes\n- Bank statements, January \xE2\x80\x93 December\n\n"
      "## Deadlines\nFile by 30 April. The accountant needs the folder `Finance/2024` a week before.\n", 0, 0 },
    { L"D:\\ledger.epub", "{C}{H1}The Ledger\nMarta found the envelope under the ledger, its corner soft from handling. Inside was a single invoice, dated the ninth of March, 2024, "
      "for a clock that nobody in the house had ever seen.\nShe read it twice, then a third time, as if the numbers might change.\n", 0, 0 },
    { L"D:\\Q4.docx", "Freight costs rose 4 % against Q3, mostly on the Rotterdam route. The quarter was reviewed by finance on 2 January.\n{H1}Supplier payments, Q4\n"
      "Northwind Traders confirmed receipt of every outstanding balance. The final amount on invoice 2024-117 was settled on 12 December, after the credit note for damaged stock had been applied.\n"
      "Contoso asked that each future invoice quote the 2024 framework agreement number in its header, so payments can be matched without a manual review.\nLitware remains on 30-day terms until further notice.\n", 0, 0 },
    { L"D:\\Lease.pdf", "{P1}The Tenant shall give notice to the Landlord in writing within thirty (30) days.\n{P2}4.2 Payment terms The rent is payable monthly in advance. The Landlord shall issue an "
      "invoice no later than the 25th day of the preceding month, and the tenant shall pay each invoice within 14 days of receipt. Late payment accrues interest at 0.05 % per day. A disputed invoice does not suspend the obligation to pay the undisputed amount.\n", 1, 0 },
};

/* The marks of a FakeDoc's text, which fake_doc would take literally. */
static void fake_preview(const FakeDoc *f, ContentDoc *d)
{
    static const char LETTERS[] = "HCPSNRB";
    static const DocMarkKind KINDS[] = { MARK_HEADING, MARK_CHAPTER, MARK_PAGE, MARK_SLIDE, MARK_NOTES, MARK_ROW, MARK_BULLET };
    FakeDoc plain = { f->path, "", 0, 0 };
    fake_doc(&plain, d);
    for (const char *p = f->text; *p; ) {
        if (*p == '{') {
            doc_text_mark(&d->doc, KINDS[strchr(LETTERS, p[1]) - LETTERS], (uint32_t)atoi(p + 2));
            p = strchr(p, '}') + 1;
        } else {
            size_t n = strcspn(p, "{");
            doc_text_append(&d->doc, p, n);
            p += n;
        }
    }
    find_fake(d);
    d->current = f->current;
}

static void shot_preview(int dpi, int i, int c, int s)
{
    static const wchar_t *names[] = { L"pv_sheet", L"pv_slide", L"pv_code", L"pv_text", L"pv_book", L"pv_word", L"pv_pdf" };
    wchar_t name[MAX_PATH];
    int w = dpi_px(OVERLAY_WIDTH, dpi), h = dpi_px(398, dpi);
    ContentDoc d = { 0 };
    fake_preview(&PREVIEWS[i], &d);
    if (!gfx_begin(g_off, w, h, window_bg(&g_win))) return;
    preview_window_draw(&g_win, &d, g_off, w, h);
    gfx_end(g_off);
    name_shot(name, dpi, names[i], c, s);
    shot_save(name, w, h, h);
    content_doc_free(&d);
}

static void name_shot(wchar_t *out, int dpi, const wchar_t *what, int c, int s)
{
    _snwprintf(out, MAX_PATH, L"%03d_%s_%hs_%hs", dpi, what, theme_color_key(c), theme_shape_key(s));
}

static void shot_launcher(int dpi, const wchar_t *what, int c, int s)
{
    RECT r;
    wchar_t name[MAX_PATH];
    int h = list_max_height(dpi);
    GetClientRect(g_win.hwnd, &r);
    if (!gfx_begin(g_off, r.right, h, window_bg(&g_win))) return;
    draw_launcher(&g_win, g_off);
    gfx_end(g_off);
    name_shot(name, dpi, what, c, s);
    shot_save(name, r.right, h, r.bottom);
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
    settings_set_dpi(st, dpi);
    st->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"HarnessSettings", L"", WS_POPUP, 0, 0,
                               SET_PANEL_W, SET_PANEL_H, NULL, NULL, NULL, NULL);
    st->surface = gfx_surface_create(st->hwnd);
    settings_anim_init(st);
}

static void shot_settings(SettingsState *st, int dpi, const wchar_t *what)
{
    wchar_t name[MAX_PATH];
    if (!gfx_begin(g_off, SET_PANEL_W, SET_PANEL_H, 0)) return;
    settings_draw(st, g_off);
    gfx_end(g_off);
    _snwprintf(name, MAX_PATH, L"%03d_settings_%s", dpi, what);
    shot_save(name, SET_PANEL_W, SET_PANEL_H, SET_PANEL_H);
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
            g_cfg.content_search = true;
            content_state(L"?invoice 2024", 0, 0, 5);  shot_launcher(dpi, L"content", c, s);
            content_state(L"?invoice", 2, 4, 5);       shot_launcher(dpi, L"content2", c, s);
            content_state(L"?invoice 2024 from the supplier", 0, 0, 1);
            browse_matches(&g_win, 1);
            g_win.browse_tween = (MotionTween){ 0.8f, 0.8f, GetTickCount(), 100000 };
            shot_launcher(dpi, L"content_browse", c, s);
            status_state(L"?invoice", CONTENT_LINE_OFF);      shot_launcher(dpi, L"status_off", c, s);
            status_state(L"?i", CONTENT_LINE_SHORT);          shot_launcher(dpi, L"status_short", c, s);
            status_state(L"?invoice", CONTENT_LINE_INDEXING); shot_launcher(dpi, L"status_indexing", c, s);
            status_state(L"?zzqx", CONTENT_LINE_NONE);        shot_launcher(dpi, L"status_none", c, s);
            g_cfg.content_mixed = true;
            split_state(L"code", 2, 1);   shot_launcher(dpi, L"04_mixed", c, s);
            split_state(L"vis", 7, 2);    shot_launcher(dpi, L"07_split", c, s);
            highlight_row(&g_win, g_win.app_rows + 1); rest();
            g_win.head_hover[SECTION_FILES] = (MotionTween){ 1.0f, 1.0f, 0, 0 };
            shot_launcher(dpi, L"07_split_file", c, s);
            open_list_section(&g_win, SECTION_FILES);
            for (int i = 1; i < 6; i += 2) {
                wchar_t what[24];
                freeze(0.1f * (float)i);
                _snwprintf_s(what, 24, _TRUNCATE, L"08_opening_%d", i);
                shot_launcher(dpi, what, c, s);
            }
            rest(); shot_launcher(dpi, L"08_files_hover", c, s);
            g_win.head_hover[SECTION_FILES] = (MotionTween){0};
            shot_launcher(dpi, L"08_files", c, s);
            open_list_section(&g_win, SECTION_APPS); freeze(0.1f); shot_launcher(dpi, L"08_switching", c, s);
            rest(); shot_launcher(dpi, L"08b_apps", c, s);
            open_list_section(&g_win, SECTION_NONE); rest();
            g_cfg.content_mixed = false;
            for (int i = 0; i < (int)ARRAYSIZE(PREVIEWS); i++) shot_preview(dpi, i, c, s);
            g_cfg.content_search = false;
            set_state(L"", 0, false);
            chips_show(&g_win);
            for (int i = 0; i < g_win.chip_count; i++) {
                RECT r;
                wchar_t what[16], name[MAX_PATH];
                GetClientRect(g_win.chips[i].hwnd, &r);
                if (i == 1) g_win.chips[i].hover = (MotionTween){ 1.0f, 1.0f, 0, 0 };
                if (!gfx_begin(g_off, r.right, r.bottom, window_bg(&g_win))) return;
                draw_chip(&g_win.chips[i], g_off);
                gfx_end(g_off);
                _snwprintf(what, 16, L"chip%d", i + 1);
                name_shot(name, dpi, what, c, s);
                shot_save(name, r.right, r.bottom, r.bottom);
            }
            chips_hide(&g_win);
        }

    static const wchar_t *pages[SET_PAGE_COUNT] = { L"general", L"appearance", L"apps", L"files", L"documents",
        L"aliases", L"hidden", L"dirs", L"roots", L"excluded", L"document_folders" };
    SettingsState st;
    settings_state(&st, dpi);
    for (int p = 0; p < SET_PAGE_COUNT; p++) {
        st.page = p;
        st.list_sel = p == SET_PAGE_DIRS || p == SET_PAGE_ALIASES ? 1 : -1;
        shot_settings(&st, dpi, pages[p]);
    }
    g_cfg.index_files = g_cfg.content_search = true;
    settings_anim_init(&st);
    st.page = SET_PAGE_FILES; shot_settings(&st, dpi, L"files_on");
    st.scroll[SET_PAGE_FILES] = 1 << 20;
    settings_clamp_scroll(&st);
    shot_settings(&st, dpi, L"files_scrolled");
    st.page = SET_PAGE_DOCS;  shot_settings(&st, dpi, L"documents_on");
    g_cfg.index_files = g_cfg.content_search = false;
    settings_anim_init(&st);
    st.page = SET_PAGE_GENERAL;   /* the toggles at five moments of turning on */
    for (int i = 0, ms = 0; i < 5; i++, ms += i < 3 ? 25 : 60) {
        wchar_t what[24];
        int id = SET_TOG_STARTUP;
        g_cfg.open_on_startup = true;
        st.tog_from[id] = st.tog_tail_from[id] = 0.0f;
        st.tog_to[id] = 1.0f;
        st.tog_t0[id] = GetTickCount() - ms;
        st.tog_anim[id] = true;
        settings_anim_tick(&st);
        _snwprintf_s(what, 24, _TRUNCATE, L"toggle_%dms", ms);
        shot_settings(&st, dpi, what);
    }
    g_cfg.open_on_startup = false;
    settings_anim_init(&st);
    st.page = SET_PAGE_DIRS;
    st.page_dir = 1;
    st.page_in = (MotionTween){ 0.5f, 0.5f, 0, 0 };
    shot_settings(&st, dpi, L"dirs_sliding");
    settings_anim_init(&st);
    st.page = SET_PAGE_ALIASES;
    st.editing = true; st.edit_index = -1; st.edit_slot = 1; st.caret_on = true;
    wcscpy(st.edit_key, L"vs"); wcscpy(st.edit_target, L"Visual St");
    shot_settings(&st, dpi, L"alias_edit");
    gfx_surface_destroy(st.surface);
    DestroyWindow(st.hwnd);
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
    double t = now_ms();
    gfx_prewarm();
    printf("dpi %d device %.2f ms (%ls)\n", dpi, now_ms() - t, gfx_test_adapter());
    t = now_ms();
    paint_window(&g_win);
    printf("dpi %d launcher first paint %.2f ms\n", dpi, now_ms() - t);
    t = now_ms();
    for (int i = 0; i < N; i++) paint_window(&g_win);
    printf("dpi %d launcher paint %.3f ms\n", dpi, (now_ms() - t) / N);

    SettingsState st;
    settings_state(&st, dpi);
    settings_paint(&st);
    t = now_ms();
    for (int i = 0; i < N; i++) settings_paint(&st);
    printf("dpi %d settings paint %.3f ms\n", dpi, (now_ms() - t) / N);
    gfx_surface_destroy(st.surface);
    DestroyWindow(st.hwnd);
}

/* ---- text search over a folder of documents ------------------------------ */

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void print_times(const char *what, double *t, int n)
{
    if (!n) return;
    qsort(t, (size_t)n, sizeof *t, cmp_double);
    printf("%-24s n %4d  median %7.3f  p95 %7.3f  max %7.3f ms\n", what, n, t[n / 2], t[n * 95 / 100], t[n - 1]);
}

static double wait_answer(void)
{
    MSG m;
    double t = 0;
    for (double end = now_ms() + 5000; now_ms() < end;) {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            bool ours = m.message == WM_FREN_CONTENT_RESULTS && m.wParam == g_win.content_gen;
            t = now_ms();
            DispatchMessageW(&m);
            if (ours) return now_ms() - t;
        }
    }
    printf("no answer for a query\n");
    return 0;
}

static void text_bench(const wchar_t *folder)
{
    static const wchar_t *WORDS[] = { L"?invoice", L"?supplier invoice", L"?contract", L"?quagga", L"?invoice contract",
                                      L"?banana", L"?\"supplier contract\"", L"?the zu", L"?ba", L"?supplier -invoice" };
    enum { MAX_N = 2000 };
    static double answer[MAX_N], ui[MAX_N], browse[MAX_N], plain[2][MAX_N];
    int n = 0, nb = 0;
    ContentStatus st;
    g_cfg.content_search = true;
    g_cfg.content_mixed = false;
    g_cfg.content_root_count = 1;
    wcscpy_s(g_cfg.content_roots[0], MAX_PATH, folder);
    double t = now_ms();
    content_indexer_start(&g_cfg);
    do {
        Sleep(20);
        content_indexer_status(&st);
    } while (st.state != CI_IDLE && now_ms() - t < 600000);
    printf("indexed %d (skipped %d) in %.1f s, index %.1f MB\n", st.stats.indexed, st.stats.skipped,
           (now_ms() - t) / 1000, st.stats.bytes / 1048576.0);
    content_search_start(g_win.hwnd, WM_FREN_CONTENT_RESULTS, &g_usage);
    gfx_prewarm();            /* as fren does at start */
    paint_window(&g_win);

    for (int round = 0; round < 5; round++)
        for (int w = 0; w < (int)ARRAYSIZE(WORDS); w++)
            for (int len = 1; WORDS[w][len - 1]; len++) {
                wcsncpy_s(g_win.query, MAX_QUERY_LEN, WORDS[w], (size_t)len);
                g_win.query_len = len;
                uint32_t gen = g_win.content_gen;
                double a = now_ms();
                update_results(&g_win);
                double b = now_ms();
                if (g_win.content_status == CONTENT_LINE_SHORT && !g_win.content && g_win.result_count == 0 &&
                    g_win.content_gen != gen && len < 4) continue;
                double handled = wait_answer();
                answer[n] = now_ms() - a;
                ui[n++] = b - a + handled;
                g_win.dropdown_visible = true;
                ContentDoc *d = selected_doc(&g_win);
                if (WORDS[w][len] || !d) continue;
                int pw = dpi_px(OVERLAY_WIDTH, g_win.dpi), ph = dpi_px(398, g_win.dpi);
                for (int i = 0; i < 20; i++) {
                    double c = now_ms();
                    browse_matches(&g_win, 1);
                    paint_window(&g_win);
                    if (gfx_begin(g_off, pw, ph, window_bg(&g_win))) {
                        preview_window_draw(&g_win, d, g_off, pw, ph);
                        gfx_end(g_off);
                    }
                    browse[nb++] = now_ms() - c;
                }
            }
    print_times("keystroke to results", answer, n);
    print_times("UI thread, ? mode", ui, n);
    print_times("next match, both windows", browse, nb);

    for (int mixed = 0; mixed < 2; mixed++) {
        g_cfg.content_mixed = mixed == 1;
        for (int i = 0; i < 500; i++) {
            wcscpy_s(g_win.query, MAX_QUERY_LEN, i & 1 ? L"visual" : L"visua");
            g_win.query_len = (int)wcslen(g_win.query);
            double a = now_ms();
            update_results(&g_win);
            plain[mixed][i] = now_ms() - a;
            if (mixed) plain[mixed][i] += wait_answer();
        }
    }
    print_times("UI thread, normal", plain[0], 500);
    print_times("UI thread, mixed", plain[1], 500);
    content_search_stop();
    content_indexer_stop();
    content_indexer_delete_index();
}

/* ---- text widths against GDI ------------------------------------------- */

static void widths(void)
{
    static const wchar_t *text[] = { L"Enter", L"=", L"4", L"Visual Studio Code", L"Application",
        L"An Application With A Very Long Name Indeed", L"AVATAR To Wave", L"C:\\Windows\\System32" };
    static const int px[] = { 10, 12, 14, 18, 21, 24, 36, 48 }, wt[] = { FW_NORMAL, FW_SEMIBOLD, FW_BOLD };
    HDC dc = CreateCompatibleDC(NULL);
    for (int w = 0; w < 3; w++)
        for (int p = 0; p < 8; p++) {
            HFONT f = CreateFontW(-px[p], 0, 0, 0, wt[w], 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                  CLEARTYPE_QUALITY, FF_SWISS, L"Segoe UI");
            HGDIOBJ old = SelectObject(dc, f);
            printf("%d/%d:", px[p], wt[w]);
            for (int i = 0; i < 8; i++) {
                SIZE sz;
                GetTextExtentPoint32W(dc, text[i], (int)wcslen(text[i]), &sz);
                printf(" %ld/%d", sz.cx, gfx_text_width((GfxFont){ (float)px[p], wt[w] }, text[i],
                                                        (int)wcslen(text[i])));
            }
            TEXTMETRICW tm;
            int a, d;
            GetTextMetricsW(dc, &tm);
            gfx_font_metrics((GfxFont){ (float)px[p], wt[w] }, &a, &d);
            printf("  asc %ld/%d desc %ld/%d\n", tm.tmAscent, a, tm.tmDescent, d);
            SelectObject(dc, old);
            DeleteObject(f);
        }
    DeleteDC(dc);
}

/* ---- live -------------------------------------------------------------- */

static RECT g_area;      /* the backdrop: the only part of the screen ever captured */
static HWND g_backdrop;

static LRESULT CALLBACK backdrop_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg != WM_PAINT) return DefWindowProcW(hwnd, msg, wp, lp);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    static const COLORREF cols[] = { RGB(220,60,50), RGB(240,190,40), RGB(40,160,90),
                                     RGB(40,110,220), RGB(250,250,250), RGB(20,20,20) };
    RECT r;
    GetClientRect(hwnd, &r);
    for (int x = 0; x < r.right; x += 70) {
        RECT s = { x, 0, x + 70, r.bottom };
        HBRUSH b = CreateSolidBrush(cols[x / 70 % 6]);
        FillRect(dc, &s, b);
        DeleteObject(b);
    }
    EndPaint(hwnd, &ps);
    return 0;
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms, now;
    MSG m;
    while ((now = GetTickCount()) < end) {
        MsgWaitForMultipleObjects(0, NULL, FALSE, end - now, QS_ALLINPUT);
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
}

static void grab(const wchar_t *name)
{
    int w = g_area.right - g_area.left, h = g_area.bottom - g_area.top;
    DWORD *px;
    BITMAPINFO bi = { .bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    BitBlt(dc, 0, 0, w, h, screen, g_area.left, g_area.top, SRCCOPY);
    GdiFlush();
    save_png(name, w, h, px);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
}

static void type_text(const wchar_t *s)
{
    for (; *s; s++) SendMessageW(g_win.hwnd, WM_CHAR, *s, 0);
}

static void key(WPARAM vk) { SendMessageW(g_win.hwnd, WM_KEYDOWN, vk, 0); }

static void mouse(UINT msg, int y) { SendMessageW(g_win.hwnd, msg, 0, MAKELPARAM(100, dpi_px(y, g_win.dpi))); }

static HWND own_window(const wchar_t *cls)
{
    HWND h = NULL;
    DWORD pid;
    while ((h = FindWindowExW(NULL, h, cls, NULL)) != NULL)
        if (GetWindowThreadProcessId(h, &pid) && pid == GetCurrentProcessId()) return h;
    return NULL;
}

/* Runs inside settings_show's modal loop. */
static void CALLBACK settings_tick(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    static int step;
    (void)hwnd; (void)msg; (void)time;
    HWND st = own_window(L"FrenSettings");
    if (!st) return;
    if (step == 0) { grab(L"live_settings"); gfx_test_lose_device(); InvalidateRect(st, NULL, FALSE); }
    if (step == 1) {
        RECT r;
        grab(L"live_settings_device_lost");
        GetWindowRect(st, &r);
        SendMessageW(st, WM_DPICHANGED, MAKEWPARAM(96, 96),
                     (LPARAM)&(RECT){ r.left, r.top, r.left + 750, r.top + 560 });
    }
    if (step == 2) grab(L"live_settings_to_96");
    if (step == 3) { KillTimer(NULL, id); SendMessageW(st, WM_CLOSE, 0, 0); }
    step++;
}

static void open_bench(void)
{
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    g_cfg.show_popular = true;
    for (int i = 0; i < 8; i++) {
        BYTE alpha = 0;
        QueryPerformanceCounter(&a);
        window_show(&g_win);
        for (;;) {
            GetLayeredWindowAttributes(g_win.hwnd, NULL, &alpha, NULL);
            if (alpha == 255) break;
            pump(1);
        }
        QueryPerformanceCounter(&b);
        printf("open %d: %.1f ms\n", i, (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
        pump(150);
        window_hide(&g_win);
        pump(300);
        if (window_is_visible(&g_win)) printf("still visible after hide\n");
    }
}

static void live(void)
{
    WNDCLASSW wc = { .lpfnWndProc = backdrop_proc, .hInstance = GetModuleHandleW(NULL),
                     .lpszClassName = L"HarnessBackdrop" };
    RegisterClassW(&wc);
    int w = 1100, h = 900;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    g_area = (RECT){ x, y, x + w, y + h };
    g_backdrop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                 L"HarnessBackdrop", L"", WS_POPUP, x, y, w, h,
                                 NULL, NULL, NULL, NULL);
    ShowWindow(g_backdrop, SW_SHOWNOACTIVATE);
    pump(150);

    for (int c = 0; c < COLOR_THEME_COUNT; c++) {
        wchar_t n[64];
        window_set_theme(&g_win, c, c == COLOR_THEME_CHARCOAL ? SHAPE_THEME_SHARP : SHAPE_THEME_DEFAULT);
        window_show(&g_win);
        pump(45);
        _snwprintf(n, 64, L"live_%hs_1_open", theme_color_key(c));  grab(n);
        pump(500);
        _snwprintf(n, 64, L"live_%hs_2_chips", theme_color_key(c));    grab(n);
        type_text(L"visual");
        pump(DROPDOWN_DELAY_MS + 60);
        _snwprintf(n, 64, L"live_%hs_3_growing", theme_color_key(c));  grab(n);
        pump(500);
        _snwprintf(n, 64, L"live_%hs_4_results", theme_color_key(c));  grab(n);
        if (c == COLOR_THEME_GLASS) {
            add_files(9); pump(50); grab(L"live_glass_4a_files_arrive");
            pump(400);              grab(L"live_glass_4b_split");
            mouse(WM_LBUTTONDOWN, 291 + 17);
            pump(40);               grab(L"live_glass_4c_opening");
            pump(500);              grab(L"live_glass_4d_files");
            key(VK_ESCAPE); pump(30); grab(L"live_glass_4e_closing");
            pump(400);
            gfx_test_lose_device();
            InvalidateRect(g_win.hwnd, NULL, FALSE);
            pump(150);
            grab(L"live_glass_5_device_lost");
            int old = g_win.dpi;
            RECT r;
            GetWindowRect(g_win.hwnd, &r);
            SendMessageW(g_win.hwnd, WM_DPICHANGED, MAKEWPARAM(96, 96), (LPARAM)&r);
            pump(200);
            grab(L"live_glass_6_to_96");
            SendMessageW(g_win.hwnd, WM_DPICHANGED, MAKEWPARAM(old, old), (LPARAM)&r);
            pump(150);
        }
        window_hide(&g_win);
        pump(45);
        _snwprintf(n, 64, L"live_%hs_7_fade_out", theme_color_key(c)); grab(n);
        pump(400);
        if (window_is_visible(&g_win)) printf("still visible after hide\n");
    }
    SetTimer(NULL, 0, 500, settings_tick);
    settings_show(g_backdrop, GetModuleHandleW(NULL), &g_cfg, &g_al, &g_bl);
    DestroyWindow(g_backdrop);
}

/* ---- clicks: drives the real settings window and checks what it did ------ */

static int g_click_fails;
#define EXPECT(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); g_click_fails++; } } while (0)

/* Presses item (kind, index); at_x is 0..1 across it. The button stays down. */
static bool press(SettingsState *st, SettingsItemKind kind, int index, float at_x)
{
    SettingsItem items[SET_MAX_ITEMS];
    int n = settings_build_items(st, items, SET_MAX_ITEMS);
    for (int i = 0; i < n; i++) {
        const RECT *r = &items[i].rect;
        if (items[i].kind != kind || items[i].index != index) continue;
        SendMessageW(st->hwnd, WM_LBUTTONDOWN, 0, MAKELPARAM(r->left + (int)((r->right - r->left - 1) * at_x),
                                                             (r->top + r->bottom) / 2));
        return true;
    }
    printf("no item %d/%d on page %d\n", kind, index, st->page);
    g_click_fails++;
    return false;
}


/* Turns the wheel over y (logical px). */
static void wheel(int notches, int y)
{
    POINT p = { 100, dpi_px(y, g_win.dpi) };
    ClientToScreen(g_win.hwnd, &p);
    SendMessageW(g_win.hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, notches * WHEEL_DELTA), MAKELPARAM(p.x, p.y));
}


static void ctrl_key(WPARAM vk)
{
    BYTE keys[256], held[256];
    GetKeyboardState(keys);
    memcpy(held, keys, sizeof(held));
    held[VK_CONTROL] = 0x80;
    SetKeyboardState(held);
    key(vk);
    SetKeyboardState(keys);
}

/* Keys, wheel and mouse on both sections, and on one that is open. */
static void scroll_checks(void)
{
    #define AT(sel, px) EXPECT(g_win.selected == (sel) && scroll_target(&g_win) == dpi_px(1, g_win.dpi) * (px))
    #define OPEN(s) EXPECT(g_win.list.open == (s) && dropdown_height(&g_win) == list_max_height(g_win.dpi))
    launcher_set_dpi(&g_win, 96);
    split_state(L"vis", 26, 0);
    int apps = g_win.app_rows, last = g_win.result_count - 1;
    EXPECT(apps == 8 && last == 33);
    OPEN(SECTION_NONE); AT(0, 0);
    key(VK_DOWN); key(VK_DOWN); AT(2, 0);
    key(VK_DOWN); AT(apps, 0);                          /* over the header */
    key(VK_TAB); key(VK_TAB); AT(apps + 2, 0);
    key(VK_DOWN); AT(0, 0);                             /* wraps */
    key(VK_UP); AT(apps + 2, 0);

    ctrl_key(VK_DOWN); OPEN(SECTION_FILES); AT(apps + 2, 0);
    key(VK_UP); key(VK_UP); key(VK_UP); AT(last, 26 * 44 - 318);
    key(VK_DOWN); AT(apps, 0);
    wheel(-1, 139 + 50); AT(apps + 2, 44);              /* the highlight stays under the mouse */
    wheel(-3, 5); AT(apps + 4, 4 * 44);                 /* or at least on screen */
    wheel(-99, 5); AT(apps + 19, 26 * 44 - 318);
    wheel(99, 5); AT(apps + 6, 0);
    ctrl_key(VK_DOWN); OPEN(SECTION_APPS); AT(0, 0);    /* the other one */
    key(VK_UP); AT(apps - 1, 8 * 62 - 318);
    key(VK_ESCAPE); OPEN(SECTION_NONE); AT(2, 0);       /* back, and still open */
    ctrl_key(VK_DOWN); ctrl_key(VK_UP); OPEN(SECTION_NONE);

    mouse(WM_LBUTTONDOWN, 291 + 17); g_win.view_tween = (MotionTween){0};
    OPEN(SECTION_FILES); AT(apps, 0);
    mouse(WM_MOUSEMOVE, 105 + 17); EXPECT(g_win.head_hot == SECTION_FILES && g_win.selected == apps);
    mouse(WM_MOUSEMOVE, 139 + 100); AT(apps + 2, 0); EXPECT(g_win.head_hot == SECTION_NONE);
    key(VK_DOWN); AT(apps + 3, 0);
    mouse(WM_MOUSEMOVE, 139 + 100); AT(apps + 3, 0);    /* it didn't really move */
    mouse(WM_LBUTTONDOWN, 105 + 17); g_win.view_tween = (MotionTween){0};
    OPEN(SECTION_NONE); AT(apps + 2, 0);

    /* The files of the last query stay until the answer; the highlight is on an app meanwhile. */
    g_cfg.index_files = true;
    wcscpy(g_win.query, L"visu"); g_win.query_len = 4;
    update_results(&g_win);
    EXPECT(g_win.app_rows > 0 && g_win.result_count == g_win.app_rows + 26 && row_is_stale(&g_win, g_win.app_rows));
    EXPECT(g_win.selected == 0 && !row_is_stale(&g_win, 0));
    add_files(0);
    EXPECT(g_win.result_count == g_win.app_rows);
    g_cfg.index_files = false;

    set_dropdown_visible(&g_win, false);
    key(VK_DOWN);
    EXPECT(g_win.dropdown_visible && g_win.selected == 1);
    #undef AT
    #undef OPEN
}

static void CALLBACK click_tick(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    static int step;
    (void)hwnd; (void)msg; (void)time;
    HWND w = own_window(L"FrenSettings"), box = own_window(L"#32770");
    if (box) { PostMessageW(box, WM_COMMAND, IDYES, 0); return; }
    if (!w) return;
    SettingsState *st = (SettingsState *)GetWindowLongPtrW(w, GWLP_USERDATA);
    switch (step++) {
    case 0:
        g_cfg.open_on_startup = false;
        press(st, SI_TOGGLE, SET_TOG_STARTUP, 0.05f);   /* on the text, not the switch */
        EXPECT(g_cfg.open_on_startup);
        press(st, SI_NAV, SET_PAGE_LOOK, 0.5f);
        press(st, SI_PILL, SET_PILL_ENCODE(SET_PG_COLOR, 2), 0.5f);
        EXPECT(g_cfg.color_theme == COLOR_THEME_CREAM);
        press(st, SI_NAV, SET_PAGE_FILES, 0.5f);        /* file search is off in the harness */
        g_cfg.file_include_hidden = false;
        press(st, SI_TOGGLE, SET_TOG_HIDDEN, 0.5f);
        EXPECT(!g_cfg.file_include_hidden);
        press(st, SI_TOGGLE, SET_TOG_FILES, 0.5f);
        press(st, SI_TOGGLE, SET_TOG_HIDDEN, 0.5f);
        EXPECT(g_cfg.index_files && g_cfg.file_include_hidden);
        press(st, SI_BUTTON, SET_BTN_OPEN_PAGE + SET_PAGE_FILE_ROOTS, 0.5f);
        EXPECT(st->page == SET_PAGE_FILE_ROOTS);
        press(st, SI_LIST_ROW, 0, 0.5f);
        press(st, SI_BUTTON, SET_BTN_REMOVE_FOLDER, 0.5f);
        EXPECT(g_cfg.file_root_count == 1);
        press(st, SI_BACK, 0, 0.5f);
        EXPECT(st->page == SET_PAGE_FILES);
        press(st, SI_NAV, SET_PAGE_APPS, 0.5f);
        press(st, SI_BUTTON, SET_BTN_OPEN_PAGE + SET_PAGE_DIRS, 0.5f);
        SendMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
        EXPECT(IsWindow(w) && st->page == SET_PAGE_APPS);
        press(st, SI_REVERT, 0, 0.5f);                  /* returns once the box is answered */
        EXPECT(!g_cfg.open_on_startup && !g_cfg.indexed_dir_count);
        break;
    case 5:   /* the toggles have come to rest */
        EXPECT(st->tog_pos[SET_TOG_STARTUP] == 0.0f && st->tog_tail[SET_TOG_STARTUP] == 0.0f);
        EXPECT(st->tog_pos[SET_TOG_HIDDEN] == 0.0f && st->tog_pos[SET_TOG_SOUND] == 1.0f);
        KillTimer(NULL, id);
        SendMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
        break;
    }
}

int wmain(int argc, wchar_t **argv)
{
    const wchar_t *args = wcsstr(GetCommandLineW(), L"--extract-worker ");
    if (args) return extract_worker_main(args);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (argc < 2) { printf("usage: ui_harness shots <outdir> [dpi...] | bench [dpi] | widths | clicks | textbench <folder> | live <outdir>\n"); return 2; }
    if (argc > 2) wcscpy_s(g_out, MAX_PATH, argv[2]);
    if (argc > 1 && GetEnvironmentVariableW(L"FREN_WARP", NULL, 0)) gfx_test_force_warp(true);
    if (!setup()) { printf("setup failed\n"); return 1; }

    g_off = gfx_surface_create(NULL);
    if (!wcscmp(argv[1], L"shots") && argc > 2) {
        if (argc == 3) shots(96);
        for (int i = 3; i < argc; i++) shots(_wtoi(argv[i]));
    } else if (!wcscmp(argv[1], L"bench")) {
        bench(96);
        if (argc > 2) bench(_wtoi(argv[2]));
        print_mem("after bench");
    } else if (!wcscmp(argv[1], L"widths")) {
        widths();
    } else if (!wcscmp(argv[1], L"textbench") && argc > 2) {
        text_bench(argv[2]);
    } else if (!wcscmp(argv[1], L"open")) {
        open_bench();
    } else if (!wcscmp(argv[1], L"live") && argc > 2) {
        live();
    } else if (!wcscmp(argv[1], L"clicks")) {
        scroll_checks();
        SetTimer(NULL, 0, 200, click_tick);
        settings_show(g_win.hwnd, GetModuleHandleW(NULL), &g_cfg, &g_al, &g_bl);
        printf("clicks: %d failures\n", g_click_fails);
    }
    gfx_surface_destroy(g_off);
    window_destroy(&g_win);
    gfx_shutdown();
    wchar_t dir[MAX_PATH];
    static const wchar_t *files[] = { L"usage.json", L"query_memory.json", L"blocklist.json",
                                      L"config.json", L"aliases.json", L"" };
    for (int i = 0; i < 6; i++)
        if (file_data_path(files[i], dir, MAX_PATH) && files[i][0]) DeleteFileW(dir);
        else { dir[wcslen(dir) - 1] = L'\0'; RemoveDirectoryW(dir); }
    CoUninitialize();
    return 0;
}
