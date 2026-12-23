# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the same worker from source and from the frozen executable."""
import subprocess
import sys
import tempfile
from pathlib import Path
from zipfile import ZipFile

from openpyxl import Workbook
from pptx import Presentation
from pptx.util import Inches


def simple_pdf(path):
    content = b"BT /F1 18 Tf 25 100 Td (PDF fixture) Tj ET"
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        b"<< /Length " + str(len(content)).encode() + b" >>\nstream\n" + content + b"\nendstream",
    ]
    data = b"%PDF-1.4\n"
    offsets = []
    for i, obj in enumerate(objects, 1):
        offsets.append(len(data))
        data += f"{i} 0 obj\n".encode() + obj + b"\nendobj\n"
    xref = len(data)
    data += b"xref\n0 6\n0000000000 65535 f \n"
    data += b"".join(f"{offset:010d} 00000 n \n".encode() for offset in offsets)
    data += f"trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode()
    path.write_bytes(data)


def run(command, source):
    return subprocess.run([*command, str(source)], capture_output=True, timeout=120)


def main():
    command = sys.argv[1:] or [sys.executable, str(Path(__file__).with_name("Convert-Markdown.py"))]
    with tempfile.TemporaryDirectory(prefix="DriveToolkit markdown ") as folder:
        root = Path(folder)
        html = root / "工程 報告.html"
        html.write_text('<h1>工程報告</h1><table><tr><th>Item</th></tr><tr><td>Concrete</td></tr></table>', encoding="utf-8")
        csv = root / "data.csv"
        csv.write_text("Name,Count\nConcrete,12\n", encoding="utf-8")
        txt = root / "note.txt"
        txt.write_text("Site progress fixture", encoding="utf-8")
        xlsx = root / "schedule.xlsx"
        book = Workbook()
        book.active.append(["Activity", "Quantity"])
        book.active.append(["Excavation", 42])
        book.save(xlsx)
        pptx = root / "slides.pptx"
        deck = Presentation()
        slide = deck.slides.add_slide(deck.slide_layouts[6])
        slide.shapes.add_textbox(Inches(1), Inches(1), Inches(5), Inches(1)).text = "Presentation fixture"
        deck.save(pptx)
        docx = root / "report.docx"
        with ZipFile(docx, "w") as archive:
            archive.writestr("[Content_Types].xml", '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>')
            archive.writestr("_rels/.rels", '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>')
            archive.writestr("word/document.xml", '<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body><w:p><w:r><w:t>Word fixture</w:t></w:r></w:p></w:body></w:document>')
        pdf = root / "report.pdf"
        simple_pdf(pdf)
        for path, expected in [(html, "# 工程報告"), (csv, "Concrete"), (txt, "Site progress fixture"),
                               (xlsx, "Excavation"), (pptx, "Presentation fixture"), (docx, "Word fixture"), (pdf, "PDF fixture")]:
            before = path.read_bytes()
            result = run(command, path)
            assert result.returncode == 0, (path.name, result.stderr.decode(errors="replace"))
            assert expected in result.stdout.decode("utf-8"), (path.name, result.stdout)
            assert path.read_bytes() == before, path.name
        for path in [root / "missing.pdf", "https://example.com/test.pdf"]:
            result = run(command, path)
            assert result.returncode != 0 and not result.stdout
        unsupported = root / "test.exe"
        unsupported.write_bytes(b"not a document")
        result = run(command, unsupported)
        assert result.returncode != 0 and not result.stdout
    print("MarkItDown document, Unicode, read-only and local-input tests passed.")


if __name__ == "__main__":
    main()
