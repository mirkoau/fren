#include "system_shortcuts.h"
#include <shellapi.h>
#include <string.h>

typedef enum { SC_URI, SC_SYSTEM_PATH } ShortcutKind;

typedef struct {
    const wchar_t *name;
    /* SC_URI: literal launch target (e.g. "ms-settings:bluetooth").
       SC_SYSTEM_PATH: path relative to %SystemRoot% (e.g. "System32\\appwiz.cpl",
       "regedit.exe" — regedit lives directly under the Windows root, not
       System32, hence per-row paths rather than a single fixed prefix). */
    const wchar_t *target;
    const wchar_t *keywords;      /* synonyms folded into IndexEntry.description */
    ShortcutKind   kind;
    const wchar_t *icon_dll;      /* SC_URI only; NULL = shell32.dll, ignored if icon_idx < 0 */
    int            icon_idx;      /* SC_URI only; positional ExtractIconEx index,
                                      verified by hand against a rendered contact
                                      sheet of shell32.dll/imageres.dll — not a
                                      remembered "dll,-N" resource-id constant.
                                      -1 = no close DLL match found; synthesize
                                      the Windows logo instead (see
                                      create_windows_logo_icon) rather than
                                      show an unrelated icon. */
} ShortcutRow;

/* Icon indices verified visually (contact-sheet extraction) against this
   repo's dev machine shell32.dll/imageres.dll. Neither shell32.dll nor
   imageres.dll ships an extractable Windows-flag icon on modern Windows (the
   Start button is a font glyph, not a raster resource) — rows with no close
   category match fall back to a procedurally drawn logo (icon_idx = -1)
   rather than an unrelated DLL icon. */
static const ShortcutRow SYSTEM_SHORTCUTS[] = {
    /* --- Settings pages (ms-settings:) --- */
    { L"Bluetooth", L"ms-settings:bluetooth",
      L"bluetooth pair device wireless", SC_URI, NULL, -1 },
    { L"Wi-Fi", L"ms-settings:network-wifi",
      L"wifi wireless network internet connect", SC_URI, L"imageres.dll", 331 },
    { L"Display", L"ms-settings:display",
      L"display screen resolution brightness monitor", SC_URI, L"imageres.dll", 146 },
    { L"Sound", L"ms-settings:sound",
      L"sound volume audio speaker microphone", SC_URI, L"imageres.dll", 167 },
    { L"Windows Update", L"ms-settings:windowsupdate",
      L"windows update upgrade patch", SC_URI, L"imageres.dll", 229 },
    { L"Apps & Features", L"ms-settings:appsfeatures",
      L"uninstall apps programs features remove add or remove programs", SC_URI, L"imageres.dll", 250 },
    { L"Privacy & Security", L"ms-settings:privacy",
      L"privacy security permissions camera microphone location", SC_URI, L"imageres.dll", 208 },
    { L"Power & Sleep", L"ms-settings:powersleep",
      L"power sleep screen timeout hibernate", SC_URI, NULL, 96 },
    { L"Notifications & Actions", L"ms-settings:notifications",
      L"notifications alerts action center", SC_URI, NULL, -1 },
    { L"Storage", L"ms-settings:storagesense",
      L"storage disk space cleanup", SC_URI, NULL, 7 },
    { L"Background", L"ms-settings:personalization-background",
      L"wallpaper background personalization theme desktop", SC_URI, NULL, 42 },
    { L"Default Apps", L"ms-settings:defaultapps",
      L"default apps browser email program associations", SC_URI, L"imageres.dll", 251 },
    { L"Battery Saver", L"ms-settings:batterysaver",
      L"battery power saver charge", SC_URI, L"imageres.dll", 334 },
    { L"Mouse & Touchpad", L"ms-settings:mousetouchpad",
      L"mouse touchpad pointer cursor speed", SC_URI, NULL, -1 },
    { L"Typing", L"ms-settings:typing",
      L"typing keyboard autocorrect spelling", SC_URI, L"imageres.dll", 173 },
    { L"Fonts", L"ms-settings:fonts",
      L"fonts typeface install", SC_URI, NULL, 38 },
    { L"Date & Time", L"ms-settings:dateandtime",
      L"date time clock timezone", SC_URI, NULL, 167 },
    { L"About", L"ms-settings:about",
      L"about this pc system specs version device name", SC_URI, L"imageres.dll", 63 },

    /* --- Control Panel applets (real files: own icon, no curation needed) --- */
    { L"Add or Remove Programs", L"System32\\appwiz.cpl",
      L"uninstall install programs features remove apps", SC_SYSTEM_PATH, NULL, 0 },
    { L"Network Connections", L"System32\\ncpa.cpl",
      L"network adapter ethernet wifi connections", SC_SYSTEM_PATH, NULL, 0 },
    { L"Power Options", L"System32\\powercfg.cpl",
      L"power plan sleep battery", SC_SYSTEM_PATH, NULL, 0 },
    { L"System Properties", L"System32\\sysdm.cpl",
      L"system properties computer name hardware advanced", SC_SYSTEM_PATH, NULL, 0 },
    { L"Date and Time (Classic)", L"System32\\timedate.cpl",
      L"date time clock timezone", SC_SYSTEM_PATH, NULL, 0 },
    { L"Internet Options", L"System32\\inetcpl.cpl",
      L"internet options proxy browser", SC_SYSTEM_PATH, NULL, 0 },
    { L"Sound Control Panel", L"System32\\mmsys.cpl",
      L"sound audio playback recording devices", SC_SYSTEM_PATH, NULL, 0 },
    { L"Screen Resolution", L"System32\\desk.cpl",
      L"screen resolution display monitor", SC_SYSTEM_PATH, NULL, 0 },
    { L"Mouse Properties", L"System32\\main.cpl",
      L"mouse pointer cursor buttons", SC_SYSTEM_PATH, NULL, 0 },
    { L"Add Hardware", L"System32\\hdwwiz.cpl",
      L"add hardware device wizard", SC_SYSTEM_PATH, NULL, 0 },
    { L"Windows Firewall", L"System32\\firewall.cpl",
      L"firewall network security", SC_SYSTEM_PATH, NULL, 0 },
    { L"Security and Maintenance", L"System32\\wscui.cpl",
      L"security maintenance windows defender action center", SC_SYSTEM_PATH, NULL, 0 },

    /* --- System tools --- */
    { L"Task Manager", L"System32\\taskmgr.exe",
      L"task manager processes performance end task", SC_SYSTEM_PATH, NULL, 0 },
    { L"Registry Editor", L"regedit.exe",
      L"registry editor regedit", SC_SYSTEM_PATH, NULL, 0 },
    { L"Event Viewer", L"System32\\eventvwr.msc",
      L"event viewer logs errors", SC_SYSTEM_PATH, NULL, 0 },
    { L"Services", L"System32\\services.msc",
      L"services background processes", SC_SYSTEM_PATH, NULL, 0 },
    { L"Disk Management", L"System32\\diskmgmt.msc",
      L"disk management partition drive volume format", SC_SYSTEM_PATH, NULL, 0 },
    { L"Device Manager", L"System32\\devmgmt.msc",
      L"device manager drivers hardware", SC_SYSTEM_PATH, NULL, 0 },
    { L"Computer Management", L"System32\\compmgmt.msc",
      L"computer management admin tools", SC_SYSTEM_PATH, NULL, 0 },
    { L"Local Group Policy Editor", L"System32\\gpedit.msc",
      L"group policy editor gpedit", SC_SYSTEM_PATH, NULL, 0 },
    { L"Local Security Policy", L"System32\\secpol.msc",
      L"security policy local secpol", SC_SYSTEM_PATH, NULL, 0 },
    { L"Local Users and Groups", L"System32\\lusrmgr.msc",
      L"users groups accounts lusrmgr", SC_SYSTEM_PATH, NULL, 0 },
    { L"Task Scheduler", L"System32\\taskschd.msc",
      L"task scheduler automate schedule", SC_SYSTEM_PATH, NULL, 0 },
    { L"Command Prompt", L"System32\\cmd.exe",
      L"command prompt cmd terminal console", SC_SYSTEM_PATH, NULL, 0 },
    { L"Windows PowerShell", L"System32\\WindowsPowerShell\\v1.0\\powershell.exe",
      L"powershell terminal console shell", SC_SYSTEM_PATH, NULL, 0 },
    { L"System Configuration", L"System32\\msconfig.exe",
      L"system configuration msconfig startup boot", SC_SYSTEM_PATH, NULL, 0 },
    { L"System Information", L"System32\\msinfo32.exe",
      L"system information specs msinfo", SC_SYSTEM_PATH, NULL, 0 },
    { L"Performance Monitor", L"System32\\perfmon.exe",
      L"performance monitor perfmon", SC_SYSTEM_PATH, NULL, 0 },
    { L"Resource Monitor", L"System32\\resmon.exe",
      L"resource monitor resmon cpu memory", SC_SYSTEM_PATH, NULL, 0 },
    { L"Disk Cleanup", L"System32\\cleanmgr.exe",
      L"disk cleanup free space cleanmgr", SC_SYSTEM_PATH, NULL, 0 },
    { L"Character Map", L"System32\\charmap.exe",
      L"character map special characters symbols", SC_SYSTEM_PATH, NULL, 0 },
    { L"DirectX Diagnostic Tool", L"System32\\dxdiag.exe",
      L"directx diagnostic dxdiag graphics", SC_SYSTEM_PATH, NULL, 0 },
    { L"Control Panel", L"System32\\control.exe",
      L"control panel classic", SC_SYSTEM_PATH, NULL, 0 },
};
#define SYSTEM_SHORTCUTS_COUNT (int)(sizeof(SYSTEM_SHORTCUTS) / sizeof(SYSTEM_SHORTCUTS[0]))

#define LOGO_ICON_SIZE 48

/* Draws the four-pane Windows logo as a 32bpp alpha-blended HICON. No DLL on
   this Windows version ships it as an extractable ICO resource (the taskbar
   Start button renders it from a font glyph, not a raster asset) — so rows
   without a closer category-specific match get this instead of an unrelated
   gear/folder icon. Vector-drawn, so it's crisp at ICON_SIZE rather than an
   upscaled 16/32px DLL icon. */
static HICON create_windows_logo_icon(int size)
{
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size; /* top-down */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(NULL);
    HDC memDC = CreateCompatibleDC(screen);
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        DeleteDC(memDC);
        return NULL;
    }
    memset(bits, 0, (size_t)size * size * 4);

    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, color);
    int gap = size / 12;
    if (gap < 1) gap = 1;
    int half = (size - gap) / 2;
    RECT quads[4] = {
        { 0, 0, half, half },
        { half + gap, 0, half + gap + half, half },
        { 0, half + gap, half, half + gap + half },
        { half + gap, half + gap, half + gap + half, half + gap + half },
    };
    HBRUSH brush = CreateSolidBrush(RGB(0, 120, 212)); /* Windows blue */
    for (int i = 0; i < 4; i++) FillRect(memDC, &quads[i], brush);
    DeleteObject(brush);
    SelectObject(memDC, oldBmp);
    DeleteDC(memDC);

    /* GDI's FillRect leaves the DIB's alpha byte at 0 (fully transparent)
       even where it painted opaque color — stamp alpha=255 on drawn pixels
       so the 32bpp icon composites correctly instead of vanishing. */
    DWORD *px = (DWORD *)bits;
    for (int i = 0; i < size * size; i++) {
        if (px[i] & 0x00FFFFFFu) px[i] |= 0xFF000000u;
    }

    HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(mask);
    DeleteObject(color);
    return hIcon;
}

static HICON extract_shortcut_icon(const wchar_t *winroot, const wchar_t *dll_name, int icon_idx)
{
    if (icon_idx < 0) return create_windows_logo_icon(LOGO_ICON_SIZE);

    wchar_t dll_path[MAX_PATH];
    _snwprintf(dll_path, MAX_PATH, L"%s\\System32\\%s", winroot, dll_name ? dll_name : L"shell32.dll");
    dll_path[MAX_PATH - 1] = L'\0';
    HICON large = NULL;
    UINT n = ExtractIconExW(dll_path, icon_idx, &large, NULL, 1);
    if (n == 0 || !large) return NULL;
    return large;
}

static void add_shortcut_entry(Index *idx, DedupSet *dedup, const wchar_t *name,
                               const wchar_t *path, const wchar_t *keywords, HICON icon)
{
    if (idx->count >= MAX_INDEX_ENTRIES) {
        if (icon) DestroyIcon(icon);
        return;
    }
    if (!dedup_try_insert_named(dedup, path, name)) {
        if (icon) DestroyIcon(icon);
        return;
    }
    IndexEntry *e = &idx->entries[idx->count];
    memset(e, 0, sizeof(*e));
    wcsncpy(e->name, name, 259);
    e->name[259] = L'\0';
    wcsncpy(e->path, path, MAX_PATH - 1);
    e->path[MAX_PATH - 1] = L'\0';
    if (keywords) {
        wcsncpy(e->description, keywords, 255);
        e->description[255] = L'\0';
    }
    wcsncpy(e->company, L"Windows", 127);
    e->company[127] = L'\0';
    e->type = INDEX_TYPE_APP;
    e->source = ENTRY_SOURCE_SPECULATIVE;
    e->icon = icon;
    idx->count++;
}

void system_shortcuts_scan(Index *idx, DedupSet *dedup)
{
    if (!idx || !dedup) return;

    wchar_t winroot[MAX_PATH];
    if (!GetWindowsDirectoryW(winroot, MAX_PATH)) return;

    for (int i = 0; i < SYSTEM_SHORTCUTS_COUNT; i++) {
        const ShortcutRow *row = &SYSTEM_SHORTCUTS[i];
        if (row->kind == SC_URI) {
            HICON icon = extract_shortcut_icon(winroot, row->icon_dll, row->icon_idx);
            add_shortcut_entry(idx, dedup, row->name, row->target, row->keywords, icon);
        } else {
            wchar_t full[MAX_PATH];
            _snwprintf(full, MAX_PATH, L"%s\\%s", winroot, row->target);
            full[MAX_PATH - 1] = L'\0';
            /* Fail-soft: some tools are edition-gated (e.g. gpedit.msc on
               Windows Home) — skip rather than index a dead shortcut. */
            if (GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) continue;
            add_shortcut_entry(idx, dedup, row->name, full, row->keywords, NULL);
        }
    }
}
