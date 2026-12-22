"""Writes docs.h: small, fully synthetic Office, EPUB and PDF files as byte arrays.
python tests/fixtures/gen_docs.py   (only needed after changing this script)"""
import hashlib
import io
import os
import struct
import zipfile

out = []
DATA = {}


def emit(name, data):
    DATA[name] = data
    rows = [", ".join("0x%02x" % b for b in data[i:i + 20]) for i in range(0, len(data), 20)]
    out.append("static const unsigned char %s[] = {\n%s\n};\n" % (name, ",\n".join(rows)))


def pack(files, method=zipfile.ZIP_DEFLATED):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w", method) as z:
        for n, d in files:
            i = zipfile.ZipInfo(n, (2026, 1, 1, 0, 0, 0))
            i.compress_type = method
            z.writestr(i, d)
    return b.getvalue()


X = '<?xml version="1.0" encoding="UTF-8"?>'
RELNS = 'xmlns="http://schemas.openxmlformats.org/package/2006/relationships"'
R = 'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'


def rels(*items):
    return X + "<Relationships %s>" % RELNS + "".join(
        '<Relationship Id="%s" Type="http://x/%s" Target="%s"/>' % i for i in items) + "</Relationships>"


# --- Word
W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"'
r = lambda t: '<w:r><w:t xml:space="preserve">%s</w:t></w:r>' % t
p = lambda body, ppr="": "<w:p>%s%s</w:p>" % ("<w:pPr>%s</w:pPr>" % ppr if ppr else "", body)
body = (p(r("Report"), '<w:pStyle w:val="Title"/>') +
        p(r("Supplier pay") + r("ments"), '<w:pStyle w:val="Nadpis1"/>') +
        p(r("Final ") + '<w:del><w:r><w:delText>removed</w:delText></w:r></w:del>' + r("amount &amp; more")) +
        p(r("Details"), '<w:pStyle w:val="Heading3"/>') +
        p(r("first item"), '<w:numPr><w:ilvl w:val="0"/></w:numPr>') +
        p("<w:r><w:t>a</w:t><w:tab/><w:t>b</w:t><w:br/><w:t>c</w:t></w:r>") +
        "<w:tbl><w:tr><w:tc>" + p(r("cell1")) + "</w:tc><w:tc>" + p(r("cell2")) + "</w:tc></w:tr></w:tbl>" +
        "<w:p><w:r><w:instrText>PAGEREF</w:instrText></w:r></w:p>")
part = lambda tag, t: X + "<w:%s %s>%s</w:%s>" % (tag, W, p(r(t)), tag)
styles = X + '<w:styles %s><w:style w:styleId="Nadpis1"><w:name w:val="heading 1"/></w:style></w:styles>' % W
docx = [("[Content_Types].xml", X + "<Types/>"), ("word/styles.xml", styles),
        ("word/document.xml", X + "<w:document %s><w:body>%s</w:body></w:document>" % (W, body)),
        ("word/header1.xml", part("hdr", "Headertext")), ("word/footer2.xml", part("ftr", "Footertext")),
        ("word/footnotes.xml", part("footnotes", "Footnotetext")),
        ("word/endnotes.xml", part("endnotes", "Endnotetext")),
        ("word/comments.xml", part("comments", "Commenttext"))]
emit("FX_DOCX", pack(docx))
emit("FX_DOCX_STORED", pack(docx, zipfile.ZIP_STORED))
emit("FX_ZIP_PLAIN", pack([("a.txt", "x")]))

# --- Excel: the second sheet file is the first sheet of the workbook
S = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"'
emit("FX_XLSX", pack([
    ("xl/workbook.xml", X + '<workbook %s %s><sheets><sheet name="Ledger" sheetId="2" r:id="rId2"/>'
     '<sheet name="Other" sheetId="1" r:id="rId1"/></sheets></workbook>' % (S, R)),
    ("xl/_rels/workbook.xml.rels", rels(("rId1", "worksheet", "worksheets/sheet1.xml"),
                                        ("rId2", "worksheet", "/xl/worksheets/sheet2.xml"))),
    ("xl/sharedStrings.xml", X + "<sst %s><si><t>Invoice</t></si><si><r><t>Con</t></r><r><t>toso</t></r>"
     "<rPh><t>phonetic</t></rPh></si></sst>" % S),
    ("xl/worksheets/sheet1.xml", X + '<worksheet %s><sheetData><row r="1"><c r="A1" t="inlineStr"><is><t>second</t></is>'
     '</c></row></sheetData></worksheet>' % S),
    ("xl/worksheets/sheet2.xml", X + '<worksheet %s><sheetData><row r="1"><c r="A1" t="s"><v>0</v></c>'
     '<c r="C1" t="s"><v>1</v></c></row><row r="2"><c r="A2"><v>1240.5</v></c><c r="B2" t="str"><f>A1&amp;"x"</f>'
     '<v>Paid</v></c></row><row r="115"><c r="A115" t="s"><v>99</v></c><c r="B115" t="b"><v>1</v></c></row>'
     '<row r="116"><c r="XFD116"><v>7</v></c><c r="A116"><v>8</v></c></row></sheetData></worksheet>' % S)]))

# --- PowerPoint: slide2 comes first
PN = 'xmlns:p="http://p" xmlns:a="http://a"'
sp = lambda t, ph: '<p:sp><p:nvSpPr><p:nvPr><p:ph type="%s"/></p:nvPr></p:nvSpPr><p:txBody>%s</p:txBody></p:sp>' % (
    ph, "".join("<a:p><a:r><a:t>%s</a:t></a:r></a:p>" % x for x in t))
slide = lambda tag, *s: X + "<p:%s %s><p:cSld><p:spTree>%s</p:spTree></p:cSld></p:%s>" % (tag, PN, "".join(s), tag)
emit("FX_PPTX", pack([
    ("ppt/presentation.xml", X + '<p:presentation %s %s><p:sldIdLst><p:sldId id="257" r:id="rId3"/>'
     '<p:sldId id="256" r:id="rId2"/></p:sldIdLst></p:presentation>' % (PN, R)),
    ("ppt/_rels/presentation.xml.rels", rels(("rId2", "slide", "slides/slide1.xml"), ("rId3", "slide", "slides/slide2.xml"))),
    ("ppt/slides/slide1.xml", slide("sld", sp(["Last"], "title"))),
    ("ppt/slides/slide2.xml", slide("sld", sp(["Billing changes"], "ctrTitle"), sp(["One invoice", "Net 14"], "body"))),
    ("ppt/slides/_rels/slide2.xml.rels", rels(("rId1", "notesSlide", "../notesSlides/notesSlide1.xml"))),
    ("ppt/notesSlides/notesSlide1.xml", slide("notes", sp(["Speak slowly"], "body"), sp(["42"], "sldNum")))]))

# --- EPUB
OPF = ('<package xmlns="http://www.idpf.org/2007/opf"><manifest><item id="a" href="text/one%%20a.xhtml"/>'
       '<item id="b" href="two.xhtml"/><item id="x" href="../../../evil.xhtml"/></manifest>'
       '<spine><itemref idref="b"/><itemref idref="a"/><itemref idref="x"/><itemref idref="none"/></spine></package>')
epub = [("mimetype", "application/epub+zip"),
        ("META-INF/container.xml", '<container><rootfiles><rootfile full-path="OEBPS/c.opf"/></rootfiles></container>'),
        ("OEBPS/c.opf", OPF.replace("%%", "%")), ("evil.xhtml", "<p>evil</p>"),
        ("OEBPS/text/one a.xhtml", "<html><head><title>skip</title></head><body><h1>The Ledger</h1><p>Marta</p></body></html>"),
        ("OEBPS/two.xhtml", "<html><body><p>Preface</p></body></html>")]
emit("FX_EPUB", pack(epub))
emit("FX_EPUB_DRM", pack(epub + [("META-INF/encryption.xml", '<encryption><EncryptedData><CipherData>'
     '<CipherReference URI="OEBPS/two.xhtml"/></CipherData></EncryptedData></encryption>')]))
emit("FX_EPUB_FONT", pack(epub + [("META-INF/encryption.xml", '<encryption><EncryptedData><CipherData>'
     '<CipherReference URI="OEBPS/font.otf"/></CipherData></EncryptedData></encryption>')]))


# --- PDF: each page is a list of (x, y, text)
def rc4(key, data):
    s, j, o = list(range(256)), 0, bytearray()
    for i in range(256):
        j = (j + s[i] + key[i % len(key)]) & 255
        s[i], s[j] = s[j], s[i]
    i = j = 0
    for b in data:
        i = (i + 1) & 255
        j = (j + s[i]) & 255
        s[i], s[j] = s[j], s[i]
        o.append(b ^ s[(s[i] + s[j]) & 255])
    return bytes(o)


# Standard 40-bit encryption: opening it needs the password.
def encrypt_dict(password):
    pad = bytes.fromhex("28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A")
    pw, fid = (password + pad)[:32], b"0123456789abcdef"
    o = rc4(hashlib.md5(pw).digest()[:5], pw)
    key = hashlib.md5(pw + o + struct.pack("<i", -4) + fid).digest()[:5]
    return (b"<< /Filter /Standard /V 1 /R 2 /P -4 /O <%s> /U <%s> >>" % (o.hex().encode(), rc4(key, pad).hex().encode()),
            b" /ID [<%s> <%s>]" % (fid.hex().encode(), fid.hex().encode()))


def pdf(pages, password=None):
    objs = [b"<< /Type /Catalog /Pages 2 0 R >>", b"",
            b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>"]
    kids = []
    for page in pages:
        s = b"BT /F1 12 Tf\n" + b"".join(
            b"1 0 0 1 %d %d Tm (%s) Tj\n" % (x, y, t.encode("cp1252").replace(b"\\", b"\\\\").replace(b"(", b"\\(").replace(b")", b"\\)"))
            for x, y, t in page) + b"ET"
        n = len(objs) + 1
        kids.append(n)
        objs.append(b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >>"
                    b" /Contents %d 0 R >>" % (n + 1))
        objs.append(b"<< /Length %d >>\nstream\n%s\nendstream" % (len(s), s))
    objs[1] = b"<< /Type /Pages /Count %d /Kids [%s] >>" % (len(kids), b" ".join(b"%d 0 R" % k for k in kids))
    extra = b""
    if password:
        d, fid = encrypt_dict(password)
        objs.append(d)
        extra = b" /Encrypt %d 0 R" % len(objs) + fid
    o, off = b"%PDF-1.4\n", []
    for i, b in enumerate(objs):
        off.append(len(o))
        o += b"%d 0 obj\n%s\nendobj\n" % (i + 1, b)
    x = len(o)
    o += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objs) + 1) + b"".join(b"%010d 00000 n \n" % a for a in off)
    return o + b"trailer << /Size %d /Root 1 0 R%s >>\nstartxref\n%d\n%%%%EOF" % (len(objs) + 1, extra, x)


emit("FX_PDF", pdf([[(72, 720, "First page alpha"), (72, 700, "line bravo")], [(72, 720, "Second page invoice 2024")]]))
emit("FX_PDF_COLUMNS", pdf([[(x, 720 - 16 * i, "%s%02d word" % (c, i)) for x, c in ((72, "left"), (330, "right"))
                             for i in range(20)]]))
emit("FX_PDF_ACCENTS", pdf([[(72, 720, "Caf\xe9 na\xefve \u017elut\xfd \u2013 r\xe9sum\xe9")]]))
emit("FX_PDF_EMPTY", pdf([[]]))
emit("FX_PDF_LOCKED", pdf([[(72, 720, "secret")]], b"open sesame"))

if __name__ == "__main__":
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "docs.h")
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("/* Generated by gen_docs.py: synthetic documents, no real data. */\n" + "\n".join(out))
