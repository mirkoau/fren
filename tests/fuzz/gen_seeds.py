"""Writes small, fully synthetic seed inputs: python gen_seeds.py <outdir>
Creates <outdir>/<target>/<seed> for every fuzz target."""
import os
import struct
import sys

out = sys.argv[1]


def seed(target, name, data):
    d = os.path.join(out, target)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, name), "wb") as f:
        f.write(data)


def u16(*v): return struct.pack("<%dH" % len(v), *v)
def u32(*v): return struct.pack("<%dI" % len(v), *v)
def w(s): return s.encode("utf-16-le")


# --- svc_proto
def frame(t, body=b""): return u32(0x4E504652) + u16(1, t) + body
row = lambda flags, p: u16(flags, len(p)) + w(p)
seed("svc_proto", "query", frame(1, u32(7, 50, 6) + w("report")))
seed("svc_proto", "status_req", frame(2))
seed("svc_proto", "create_req", frame(3, u16(ord("D"), 0) + u32(0x4C4E4A43)))
seed("svc_proto", "results", frame(0x101, u32(7, 2) + row(0, "C:\\a\\b.txt") + row(5, "D:\\dir")))
# Fields at their maximum length, so one mutation crosses the limit.
seed("svc_proto", "results_max", frame(0x101, u32(7, 2) + row(0, "p" * 259) + row(0, "q" * 259)))
seed("svc_proto", "results_over", frame(0x101, u32(7, 1) + row(0, "p" * 260)))   # must be rejected
seed("svc_proto", "query_max", frame(1, u32(7, 50, 256) + w("q" * 256)))
seed("svc_proto", "status", frame(0x102, u32(2) + u16(67, 0) + u32(0, 5, 0) + u16(68, 1) + u32(0, 9, 1)))
seed("svc_proto", "create_resp", frame(0x103, u16(ord("D"), 0) + u32(0)))
seed("svc_proto", "error", frame(0x1FF, u32(1)))

# --- everything (EVERYTHING_IPC_LIST2: name | path | attributes)
items = [(0, "a.txt", "C:\\docs", 0x20), (1, "dir", "C:\\", 0x12), (3, "C:", "", 0x16)]
head, blob = b"", b""
base = 20 + 8 * len(items)
for flags, name, path, attrs in items:
    head += u32(flags, base + len(blob))
    blob += u32(len(name)) + w(name + "\0") + u32(len(path)) + w(path + "\0") + u32(attrs)
seed("everything", "list", u32(3, 3, 0, 0x103, 1) + head + blob)
long = u32(200) + w("n" * 200 + "\0") + u32(58) + w("p" * 58 + "\0") + u32(0)   # 259 chars joined
seed("everything", "max_path", u32(1, 1, 0, 0x103, 1) + u32(0, 28) + long)
seed("everything", "empty", u32(0, 0, 0, 0x103, 1))

# --- steam_appinfo (v29)
def kv(ci, ic):
    s = b"\x00" + u32(1) + b"\x00" + u32(2)
    if ci: s += b"\x01" + u32(3) + ci + b"\0"
    if ic: s += b"\x01" + u32(4) + ic + b"\0"
    s += b"\x02" + u32(0, 5) + b"\x07" + u32(0) + b"\0" * 8
    return s + b"\x08\x08\x08"
def app(i, blob): return u32(i, 60 + len(blob)) + b"\0" * 60 + blob
apps = app(1000001, kv(b"0123456789abcdef0123", b"fedcba9876543210")) + app(1000002, kv(None, b"icononly")) + u32(0)
keys = [b"filler", b"appinfo", b"common", b"clienticon", b"icon"]
seed("steam_appinfo", "two_apps", u32(0x07564429, 1) + struct.pack("<q", 16 + len(apps)) + apps +
     u32(len(keys)) + b"".join(k + b"\0" for k in keys))
over = u32(1000001, 0x1000) + b"\0" * 60 + kv(b"01", b"02")   # entry size past the end: must be rejected
seed("steam_appinfo", "oversized_entry", u32(0x07564429, 1) + struct.pack("<q", 16 + len(over)) + over +
     u32(len(keys)) + b"".join(k + b"\0" for k in keys))

# --- steam_vdf
seed("steam_vdf", "libraries", b'"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"C:\\\\Steam"\n\t\t"label"\t""\n\t}\n'
     b'\t"1"\n\t{\n\t\t"path"\t\t"D:\\\\Games \xc3\xa9\\\\"\n\t}\n}\n')
seed("steam_vdf", "legacy", b'"LibraryFolders"\n{\n\t"1"\t\t"D:\\\\SteamLibrary"\n\t"2"\t"\\\\\\\\srv\\\\share"\n}\n')
seed("steam_vdf", "manifest", b'"AppState"\n{\n\t"appid"\t\t"1000001"\n\t"name"\t\t"A \\"Game\\""\n\t"installdir"\t"Game"\n}\n')

# --- index_cache (the target recomputes the hash)
def rec(t, s, *f): return bytes([t, s]) + u16(*[len(x) for x in f]) + b"".join(w(x) for x in f)
recs = [rec(0, 0, "App", "C:\\a\\app.exe", "Acme", "An App", "", "app2"),
        rec(1, 1, "n.txt", "D:\\n.txt", "", "", "icon:C:\\x.dll,3", ""), rec(0, 0, "x", "", "", "", "", "")]
seed("index_cache", "three", b"FRNI" + u32(4, 3) + b"\0" * 8 + b"".join(recs))
seed("index_cache", "max_fields", b"FRNI" + u32(4, 2) + b"\0" * 8 +
     rec(0, 0, "n" * 259, "p" * 259, "c" * 127, "d" * 255, "i" * 259, "a" * 63) +
     rec(0, 0, "n", "p", "", "", "", "a" * 63))
seed("index_cache", "empty", b"FRNI" + u32(4, 0) + b"\0" * 8)

# --- file_persist (the target recomputes the checksum; serial 111 = root on C:)
NONE = 0xFFFFFFFF
def store(roots, recs):
    names, table = "", b""
    for parent, name, flags in recs:
        table += u32(parent, len(names)) + u16(len(name), flags) + u32(0)
        names += name
    b = u32(0x464E5246, 1, len(roots), len(recs), len(names))
    for path, serial, r in roots:
        b += u32(len(path)) + w(path + ("\0" if len(path) % 2 else "")) + u32(serial, r) + b"\0" * 8
    b += b"\0" * (-len(b) % 8)
    return b + table + w(names) + b"\0" * 4
seed("file_persist", "two_roots", store([("C:\\", 111, 0), ("D:\\data", 5, 3)],
     [(NONE, "C:\\", 1), (0, "Users", 1), (1, "a.txt", 4), (NONE, "D:\\data", 1), (3, "b.bin", 2)]))
seed("file_persist", "one_root", store([("C:\\", 111, 0)], [(NONE, "C:\\", 1), (0, "dup", 0), (0, "DUP", 0)]))
seed("file_persist", "empty", store([], []))

# --- lnk_parse ("args|workdir" / "exe path|display name")
seed("lnk_parse", "squirrel", w('--processStart "App.exe" --flag|C:\\Users\\u\\App\\app-1.2.3'))
seed("lnk_parse", "alt_name", w("C:\\Program Files\\VS\\Code.exe|Visual Studio Code"))
seed("lnk_parse", "same_name", w("C:\\x\\Tool.EXE|tool"))

# --- markup: selector byte (bits 0-1 format, bit 2 HTML scanner), then the document
seed("markup", "html", b"\x05<!DOCTYPE html><h1 a='b&amp;c'>T</h1><script>x</script><ul><li>i&#233;</li></ul><table><tr><td>1<td>2</table>")
seed("markup", "xml", b"\x00<?xml version='1.0'?><w:p w:a=\"1\"><![CDATA[x]]><w:br/>&lt;</w:p><!-- c -->")
seed("markup", "csv", b"\x02a;b\n\"x \"\"y\"\"\";2\n")
seed("markup", "utf16", b"\x00\xff\xfe" + w("text"))

# --- office: selector (bits 0-1 format, bit 7 raw ZIP), then the parts separated by 0xFF,
# taken from the synthetic test fixtures
import importlib.util
import io
import zipfile
fx = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "fixtures", "gen_docs.py")
spec = importlib.util.spec_from_file_location("gen_docs", fx)
docs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(docs)
OFFICE = [("docx", "FX_DOCX", ["word/document.xml", "word/styles.xml", "word/footnotes.xml"]),
          ("xlsx", "FX_XLSX", ["xl/workbook.xml", "xl/_rels/workbook.xml.rels", "xl/sharedStrings.xml",
                               "xl/worksheets/sheet1.xml", "xl/worksheets/sheet2.xml"]),
          ("pptx", "FX_PPTX", ["ppt/presentation.xml", "ppt/_rels/presentation.xml.rels", "ppt/slides/slide1.xml",
                               "ppt/slides/_rels/slide2.xml.rels", "ppt/notesSlides/notesSlide1.xml"]),
          ("epub", "FX_EPUB", ["META-INF/container.xml", "OEBPS/c.opf", "OEBPS/two.xhtml"])]
for i, (name, fixture, parts) in enumerate(OFFICE):
    raw = docs.DATA[fixture]
    z = zipfile.ZipFile(io.BytesIO(raw))
    body = b"\xff".join(z.read(p) for p in parts)
    if name == "epub":
        body = body.replace(b"OEBPS/c.opf", b"c.opf").replace(b"two.xhtml", b"a.xhtml")
    seed("office", name, bytes([i]) + body)
    seed("office", name + "_zip", bytes([0x80 | i]) + raw)

# --- extract_proto: reply header (magic, status, text length, marks), text, marks
seed("extract_proto", "ok", struct.pack("<4sIIII", b"FXR1", 0, 6, 2, 0) + "a\u00e9b\nc".encode() +
     struct.pack("<6I", 0, 1, 1, 5, 8, 0))
seed("extract_proto", "failed", struct.pack("<4sIIII", b"FXR1", 4, 0, 0, 0))
