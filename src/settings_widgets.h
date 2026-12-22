#ifndef FREN_SETTINGS_WIDGETS_H
#define FREN_SETTINGS_WIDGETS_H

#include <windows.h>
#include <stdbool.h>
#include "config.h"
#include "aliases.h"
#include "blocklist.h"
#include "dpi.h"
#include "gfx.h"
#include "settings.h"

/* ---- Panel geometry ----------------------------------------------------
 * Written in logical px and scaled by the settings window's current DPI (one modal
 * window at a time), so every SET_* length below is in device px. */
extern int g_settings_dpi;
#define SP(v)  dpi_px((v), g_settings_dpi)
#define SPF(v) dpi_pxf((v), g_settings_dpi)

#define SET_PANEL_W      SP(840)
#define SET_PANEL_H      SP(500)
#define SET_PAD          SP(15)
#define SET_DWM_RADIUS    8     /* DWMWCP_ROUND ~8px */

#define SET_CLOSE_SZ     SP(24)
#define SET_CLOSE_R       SPF(4.0f)
#define SET_HEADER_DIV_Y SP(62)

#define SET_SIDEBAR_X    SP(15)
#define SET_SIDEBAR_Y    SP(78)
#define SET_SIDEBAR_W   SP(167)
#define SET_NAV_H        SP(27)    /* 14px text + py ~6 */
#define SET_NAV_GAP       SP(4)
#define SET_NAV_R         SPF(6.0f)

#define SET_CONTENT_X   SP(232)
#define SET_CONTENT_Y    SP(78)
#define SET_CONTENT_RIGHT (SET_PANEL_W - SET_PAD)   /* 825 */
#define SET_CONTENT_BOTTOM (SET_PANEL_H - SET_PAD)  /* 485 (General, no action bar) */
#define SET_LIST_DIV_Y  (SET_PANEL_H - SP(64))          /* 436: divider above action bar */
#define SET_LIST_TOP    SP(108)   /* first list row y (below the page description) */

#define SET_ROW_GAP      SP(20)
#define SET_CTRL_GAP     SP(25)

#define SET_TOGGLE_W     SP(42)
#define SET_TOGGLE_H     SP(26)
#define SET_TOGGLE_R      SPF(4.0f)
#define SET_TOGGLE_KNOB  SP(20)
#define SET_TOGGLE_KNOB_R SPF(2.0f)
#define SET_TOGGLE_INSET  SP(3)
#define SET_TOG_ANIM_MS  150   /* knob slide duration on state change */
#define SET_TOG_ANIM_TICK  8   /* anim timer interval (ms); motion is time-based */

#define SET_PILL_PX      SP(10)
#define SET_PILL_PY       SP(5)
#define SET_PILL_R        SPF(6.0f)
#define SET_PILL_GAP      SP(5)

#define SET_BODY_H       SP(19)   /* line height of the 14px body font */
#define SET_BTN_H       (SET_BODY_H + SET_BTN_PY * 2)
#define SET_PILL_H      (SET_BODY_H + SET_PILL_PY * 2)
#define SET_BTN_PX       SP(10)
#define SET_BTN_PY        SP(5)
#define SET_BTN_R         SPF(6.0f)
#define SET_BTN_ICON     SP(24)
#define SET_BTN_ICON_GAP SP(10)

#define SET_LISTROW_PX    SP(8)
#define SET_LISTROW_PY    SP(4)
#define SET_LISTROW_H    SP(27)
#define SET_LISTROW_R     SPF(6.0f)

#define SET_SLOT_R        SPF(6.0f)
#define SET_SLOT_PX       SP(8)
#define SET_SLOT_PY       SP(4)

#define SET_SCROLL_X    SP(820)
#define SET_SCROLL_THUMB_W SP(5)
#define SET_SCROLL_THUMB_R SPF(1.0f)
#define SET_SCROLL_BOTTOM_GAP SP(12)   /* keep the scrollbar clear of the action-bar divider */
/* Right edge for row content (toggles, list rows, wrapped descriptions): stops
 * 18px short of the thumb's left edge (SET_SCROLL_X - 2) so the scrollbar
 * never crowds controls. Full-width chrome (dividers, clip) still uses
 * SET_CONTENT_RIGHT. */
#define SET_ROW_RIGHT   (SET_SCROLL_X - SP(20))          /* 800 */

/* Action-bar button x positions (spec: left-242 / left-364 / left-478). */
#define SET_BAR_X0      SP(242)
#define SET_BAR_X1      SP(364)
#define SET_BAR_X2      SP(478)
#define SET_BAR_Y       (SET_PANEL_H - SET_PAD - SET_BTN_H)

/* ---- Acrylic tint (AABBGGRR for ACCENT_POLICY.GradientColor) ----------- */
#define SET_ACRYLIC_TINT 0x66000000u   /* 40% black */

/* ---- Fills: ARGB 0xAARRGGBB -------------------------------------------- */
#define SET_ARGB_ACCENT      0xFFE3713Fu
#define SET_ARGB_DIVIDER     0x1AFFFFFFu
#define SET_ARGB_NAV_SEL     0x1AFFFFFFu
#define SET_ARGB_HOVER       0x0DFFFFFFu   /* light overlay: nav + list rows */
/* Unified dark hover for pill/button surfaces (pills, action buttons, Revert,
 * Close). Darkens on hover; slightly heavier than the old 0x55 so it reads. */
#define SET_ARGB_HOVER_DARK  0x66000000u
#define SET_ARGB_CLOSE_BG    0x33000000u
#define SET_ARGB_REVERT_BG   0x33000000u
#define SET_ARGB_REVERT_BORDER 0x33FFFFFFu
#define SET_ARGB_TOG_OFF_TRACK 0x66000000u
#define SET_ARGB_TOG_OFF_KNOB  0xFFFFFFFFu   /* pure opaque white knob (no grey/alpha bleed) */
#define SET_ARGB_TOG_ON_TRACK  0xFFE3713Fu
#define SET_ARGB_TOG_ON_KNOB   0xCC303030u
#define SET_ARGB_TOG_OFF_HOVER 0x40E3713Fu   /* slight accent tint when hovering an off toggle */
#define SET_ARGB_PILL_SEL_BG   0xFFE3713Fu
#define SET_ARGB_PILL_BORDER   0x33FFFFFFu
#define SET_ARGB_PILL_UNSEL_BG 0x33000000u
#define SET_ARGB_LISTROW_SEL   0x1AFFFFFFu
#define SET_ARGB_SLOT_BG       0x1AFFFFFFu
#define SET_ARGB_SCROLL_TRACK  0x1AD9D9D9u
#define SET_ARGB_SCROLL_THUMB  0xFFFFFFFFu

/* ---- Text: COLORREF, drawn as ink over the acrylic (see gfx.h) ---------- */
#define SET_TXT_WHITE  RGB(255,255,255)
#define SET_TXT_80     RGB(204,204,204)
#define SET_TXT_60     RGB(153,153,153)
#define SET_TXT_40     RGB(102,102,102)
#define SET_TXT_20     RGB(51,51,51)
#define SET_ARGB_PILL_SEL_TXT 0xFF303030u   /* dark text on accent pill */

/* ---- Item kinds (spec) ------------------------------------------------- */
typedef enum {
    SI_NAV, SI_TOGGLE, SI_PILL, SI_LIST_ROW, SI_BUTTON,
    SI_TEXT_SLOT, SI_SCROLL_THUMB, SI_CLOSE, SI_REVERT
} SettingsItemKind;

typedef struct {
    SettingsItemKind kind;
    RECT rect;       /* client coords, post-scroll */
    int  index;      /* see encoding constants below */
    bool disabled;   /* e.g. Show Popular Shortcuts */
} SettingsItem;

/* Pill index encoding: group*100 + option (keeps SettingsItem.index a plain int
 * per spec). */
#define SET_PG_FREQ   0
#define SET_PG_COLOR  1
#define SET_PG_SHAPE  2
#define SET_PG_RESULTS 3   /* option o = SHOWN_RESULTS_MIN + o rows */
#define SET_PILL_GROUP(i)  ((i) / 100)
#define SET_PILL_OPTION(i) ((i) % 100)
#define SET_PILL_ENCODE(g,o) ((g) * 100 + (o))

/* Pill option -> value maps, one per group. Single definition lives in
 * settings_render.c; both the render side (pill_selected) and the dispatch
 * side (settings_dispatch_page) reference these so the encode/decode pair
 * can never drift out of sync. Order is the on-screen pill order. */
extern const IndexFrequency FREQ_PILL_ORDER[5];
extern const ColorThemeId   COLOR_PILL_ORDER[3];
extern const ShapeThemeId   SHAPE_PILL_ORDER[2];

/* Toggle ids (SI_TOGGLE.index). */
enum { SET_TOG_STARTUP, SET_TOG_FULLSCREEN, SET_TOG_POPULAR,
       SET_TOG_STEAM, SET_TOG_PF, SET_TOG_SOUND, SET_TOG_SYSSHORTCUTS,
       SET_TOG_FILES, SET_TOG_HIDDEN, SET_TOG_EVERYTHING,
       SET_TOG_CONTENT, SET_TOG_MIXED };
#define SET_TOG_COUNT (SET_TOG_MIXED + 1)

/* Button ids (SI_BUTTON.index). */
enum { SET_BTN_ADD_DIR, SET_BTN_REMOVE_DIR,
       SET_BTN_ALIAS_ADD, SET_BTN_ALIAS_REMOVE, SET_BTN_ALIAS_EDIT,
       SET_BTN_BLOCK_REMOVE, SET_BTN_CANCEL,
       SET_BTN_ADD_ROOT, SET_BTN_REMOVE_ROOT, SET_BTN_ADD_EXCL, SET_BTN_REMOVE_EXCL,
       SET_BTN_SVC_INSTALL, SET_BTN_SVC_UNINSTALL, SET_BTN_SVC_JOURNAL,
       SET_BTN_ADD_CROOT, SET_BTN_REMOVE_CROOT, SET_BTN_INDEX_REBUILD, SET_BTN_INDEX_DELETE };

/* Pages (SI_NAV.index, SettingsState.page). */
enum { SET_PAGE_GENERAL, SET_PAGE_THEME, SET_PAGE_DIRS,
       SET_PAGE_FILES, SET_PAGE_FILE_ROOTS, SET_PAGE_FILE_EXCL,
       SET_PAGE_CONTENT, SET_PAGE_CONTENT_ROOTS,
       SET_PAGE_ALIASES, SET_PAGE_BLACKLIST, SET_PAGE_COUNT };

#include "motion.h"

typedef struct {
    HWND        hwnd;
    GfxSurface *surface;
    HINSTANCE   hInstance;
    FrenConfig *cfg;
    AliasData  *aliases;
    BlockList  *blocklist;

    int  page;
    int  scroll[SET_PAGE_COUNT];   /* per-page vertical scroll offset (>=0) */
    int  list_sel;                 /* selected list row on active page, -1 none */

    SettingsItemKind hover_kind;
    int  hover_index;
    bool has_hover;
    /* Hover fade: the hovered item eases in while the one just left eases out. */
    MotionTween hover_in, hover_out;
    SettingsItemKind prev_kind;
    int  prev_index;

    bool editing;                  /* alias inline editor active */
    int  edit_index;               /* alias entry idx, -1 = new row */
    int  edit_slot;                /* 0 shortcut, 1 name */
    wchar_t edit_key[ALIAS_KEY_MAX];
    wchar_t edit_target[ALIAS_TARGET_MAX];

    bool dragging;                 /* scrollbar thumb drag */
    int  drag_offset;              /* cursor-to-thumb-top delta at drag start */

    bool caret_on;                 /* blink state for focused slot */
    bool done;                     /* close requested */
    SettingsActions actions;       /* for main.c to carry out after closing */

    /* Toggle knob animation (per toggle id). tog_pos is the eased 0..1 slide
     * position the renderer draws; an animation eases it from tog_from toward
     * the current bool state over SET_TOG_ANIM_MS starting at tog_t0. */
    float tog_pos[SET_TOG_COUNT];
    float tog_from[SET_TOG_COUNT];
    DWORD tog_t0[SET_TOG_COUNT];
    bool  tog_anim[SET_TOG_COUNT];

} SettingsState;

/* settings_render.c */
/* Sets the DPI every SET_* length scales to, keeping each page's scroll position. */
void settings_set_dpi(SettingsState *st, int dpi);
void settings_paint(SettingsState *st);                 /* a whole frame into st->surface */
void settings_draw(SettingsState *st, GfxSurface *g);   /* inside a gfx_begin/gfx_end */
int  settings_build_items(SettingsState *st, SettingsItem *out, int max);
int  settings_content_height(SettingsState *st);
void settings_clamp_scroll(SettingsState *st);
void settings_scroll_drag(SettingsState *st, int cursor_y);

/* Toggle knob animation. _init seeds positions to the current bool state with
 * no animation; _kick starts an ease toward a toggle's (already-flipped) state;
 * _tick advances all active animations and returns true while any is running. */
void settings_anim_init(SettingsState *st);
void settings_anim_kick(SettingsState *st, int id);
bool settings_anim_tick(SettingsState *st);
/* Moves hover to (has, kind, index), cross-fading from the previous item. */
void settings_hover_set(SettingsState *st, bool has, SettingsItemKind kind, int index);

#define SET_MAX_ITEMS 512

#endif /* FREN_SETTINGS_WIDGETS_H */
