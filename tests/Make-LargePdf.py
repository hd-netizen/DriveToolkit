"""Generate a disposable 200+ MiB annotated PDF for Windows integration tests."""
import random
import sys
import pymupdf as pdf
from pathlib import Path
rng = random.Random(20261217)
path = Path(sys.argv[1])
with pdf.open() as doc:
    for i in range(10):
        page = doc.new_page(width=842, height=595)
        page.insert_text((35, 30), f"Engineering test page {i+1}")
        page.draw_rect(pdf.Rect(20, 45, 822, 570), color=(0, 0, 0), width=0.4)
        if i < 7:
            width = height = 3300
            pix = pdf.Pixmap(pdf.csRGB, width, height, rng.randbytes(width*height*3), False)
            image = page.insert_image(pdf.Rect(40, 55, 800, 550), pixmap=pix)
            # This synthetic image is explicitly device RGB, without an ICC profile.
            doc.xref_set_key(image, 'ColorSpace', '/DeviceRGB')
        annot = page.add_rect_annot(pdf.Rect(40, 55, 160, 130))
        annot.set_info(content=f"Editable annotation {i+1}")
        annot.update()
    doc.save(str(path), deflate=True)
assert path.stat().st_size >= 200 * 1024 * 1024
print(f"Generated {path.stat().st_size} bytes, 10 pages")
