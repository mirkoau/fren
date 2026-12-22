#include "code_tint.h"
#include <stdbool.h>
#include <string.h>

typedef enum { NAMES_NONE, NAMES_ASSIGNED, NAMES_KEYS } NameRule;   /* what counts as a name: x = 1, x: 1 */

typedef struct {
    const wchar_t *exts;
    const char *line, *line2, *open, *close;   /* comments */
    const char *quotes;
    bool triple;            /* """ and ''' */
    NameRule names;
    const char *keywords;   /* spaces around each */
} Lang;

#define C_WORDS " auto break case catch char class const constexpr continue default delete do double else enum " \
    "explicit extern false final float for foreach friend goto if inline int interface internal is long namespace new null " \
    "nullptr operator out override private protected public readonly ref return sealed short signed sizeof static " \
    "struct switch template this throw true try typedef typename union unsigned using var virtual void volatile " \
    "while async await bool byte string object package import extends implements throws super instanceof abstract " \
    "function let of in typeof export from undefined yield type func go defer chan map range select fallthrough fn " \
    "mut pub impl trait use mod match loop crate self where as dyn move unsafe val fun when data init guard " \
    "protocol extension nil late required "
#define PY_WORDS " and as assert async await break class continue def del elif else except False finally for from " \
    "global if import in is lambda None nonlocal not or pass raise return True try while with yield " \
    "end begin module require unless until then do nil self true false local function repeat elsif rescue ensure my sub use "
#define SH_WORDS " if then else elif fi for while do done case esac in function return local export set unset echo exit " \
    "param foreach switch try catch finally begin process end throw not exist goto call rem endif endfunction endforeach " \
    "true false on off null yes no "
#define SQL_WORDS " select from where and or not insert into values update set delete create table index view drop alter " \
    "add primary key foreign references join left right inner outer full on group by order having limit offset union all " \
    "distinct as in is null like between exists case when then else end begin commit rollback default unique check " \
    "integer text varchar int real blob asc desc with "

static const Lang LANGS[] = {
    { L" c h cc cpp cxx hpp cs java kt go swift dart js jsx mjs cjs ts tsx gradle ", "//", 0, "/*", "*/", "\"'`", false, NAMES_ASSIGNED, C_WORDS },
    { L" rs ", "//", 0, "/*", "*/", "\"", false, NAMES_ASSIGNED, C_WORDS },   /* ' also starts a lifetime */
    { L" php ", "//", "#", "/*", "*/", "\"'", false, NAMES_ASSIGNED, C_WORDS },
    { L" py pyw rb pl r ", "#", 0, 0, 0, "\"'", true, NAMES_ASSIGNED, PY_WORDS },
    { L" lua ", "--", 0, "--[[", "]]", "\"'", false, NAMES_ASSIGNED, PY_WORDS },
    { L" sql ", "--", 0, "/*", "*/", "'\"", false, NAMES_NONE, SQL_WORDS },
    { L" css scss less ", 0, 0, "/*", "*/", "\"'", false, NAMES_KEYS, " " },
    { L" json jsonc ", "//", 0, "/*", "*/", "\"", false, NAMES_KEYS, " true false null " },
    { L" yaml yml ", "#", 0, 0, 0, "\"'", false, NAMES_KEYS, " true false null yes no " },
    { L" toml ini cfg conf ", "#", ";", 0, 0, "\"'", false, NAMES_ASSIGNED, " true false " },
    { L" sh bash ps1 psm1 cmake bat cmd ", "#", 0, "<#", "#>", "\"'", false, NAMES_ASSIGNED, SH_WORDS },
    { L" xml xaml props csproj vcxproj vue svelte ", 0, 0, "<!--", "-->", "\"", false, NAMES_NONE, " " },
};

static const Lang *lang_for(const wchar_t *path)
{
    wchar_t ext[16] = L" ";
    const wchar_t *dot = wcsrchr(path, L'.');
    if (!dot || wcslen(dot) > 10) return NULL;
    wcscat_s(ext, 16, dot + 1);
    wcscat_s(ext, 16, L" ");
    _wcslwr_s(ext, 16);
    for (int i = 0; i < (int)(sizeof LANGS / sizeof *LANGS); i++) if (wcsstr(LANGS[i].exts, ext)) return &LANGS[i];
    return NULL;
}

static bool at(const char *s, int n, const char *what)
{
    int len = what ? (int)strlen(what) : 0;
    return len > 0 && len <= n && !memcmp(s, what, (size_t)len);
}

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool ident(char c) { return digit(c) || c == '_' || (c | 32) >= 'a' && (c | 32) <= 'z' || (c & 0x80); }

static bool keyword(const Lang *l, const char *s, int n)
{
    char w[20] = " ";
    if (n > 16) return false;
    for (int i = 0; i < n; i++) w[i + 1] = l->keywords[0] && !strncmp(l->keywords, " select", 7) ? (char)(s[i] | 32) : s[i];
    w[n + 1] = ' ';
    w[n + 2] = 0;
    return strstr(l->keywords, w) != NULL;
}

/* From i to just after `end`, or to the end of the line (then *closed is false). */
static int until(const char *s, int i, int n, const char *end, bool escapes, bool *closed)
{
    int len = (int)strlen(end);
    *closed = false;
    for (; i < n; i++) {
        if (escapes && s[i] == '\\') i++;
        else if (at(s + i, n - i, end)) { *closed = true; return i + len; }
    }
    return n;
}

enum { OPEN_COMMENT = 1, OPEN_TRIPLE2, OPEN_TRIPLE1, OPEN_BACKTICK };
static const char *const ENDS[] = { "", "", "\"\"\"", "'''", "`" };

int code_tint_line(const wchar_t *path, const char *s, int n, int *state, uint8_t *cls)
{
    const Lang *l = lang_for(path);
    memset(cls, TINT_PLAIN, (size_t)n);
    if (!l) return 0;
    for (int i = 0, from; i < n; ) {
        bool closed;
        from = i;
        int kind = TINT_PLAIN;
        if (!*state) {
            if (l->open && at(s + i, n - i, l->open)) { *state = OPEN_COMMENT; i += (int)strlen(l->open); }
            else if (l->triple && at(s + i, n - i, ENDS[2])) { *state = OPEN_TRIPLE2; i += 3; }
            else if (l->triple && at(s + i, n - i, ENDS[3])) { *state = OPEN_TRIPLE1; i += 3; }
            else if (s[i] == '`' && strchr(l->quotes, '`')) { *state = OPEN_BACKTICK; i++; }
        }
        if (*state) {
            bool comment = *state == OPEN_COMMENT;
            i = until(s, i, n, comment ? l->close : ENDS[*state], !comment, &closed);
            if (closed) *state = 0;
            kind = comment ? TINT_COMMENT : TINT_STRING;
        } else if (at(s + i, n - i, l->line) || at(s + i, n - i, l->line2)) {
            bool hash = s[i] == '#' || s[i] == ';';
            if (hash && i > 0 && s[i - 1] != ' ' && s[i - 1] != '\t') { i++; continue; }
            i = n;
            kind = TINT_COMMENT;
        } else if (strchr(l->quotes, s[i]) && s[i]) {
            const char q[2] = { s[i], 0 };
            i = until(s, i + 1, n, q, l->keywords[1] != 's' || l->names, &closed);
            int k = i;
            while (k < n && s[k] == ' ') k++;
            kind = l->names == NAMES_KEYS && k < n && s[k] == ':' ? TINT_NAME : TINT_STRING;
        } else if (digit(s[i])) {
            while (i < n && (ident(s[i]) || s[i] == '.')) i++;
            kind = TINT_NUMBER;
        } else if (ident(s[i])) {
            while (i < n && (ident(s[i]) || (l->names == NAMES_KEYS && s[i] == '-'))) i++;
            int k = i;
            while (k < n && s[k] == ' ') k++;
            char c = k < n ? s[k] : 0, next = k + 1 < n ? s[k + 1] : 0;
            if (keyword(l, s + from, i - from)) kind = TINT_KEYWORD;
            else if (i < n && s[i] == '(') kind = TINT_FUNCTION;
            else if ((l->names == NAMES_ASSIGNED && c == '=' && next != '=' && next != '>') || (l->names == NAMES_KEYS && c == ':' && next != '/')) kind = TINT_NAME;
        } else {
            i++;
        }
        memset(cls + from, kind, (size_t)(i - from));
    }
    return 1;
}
