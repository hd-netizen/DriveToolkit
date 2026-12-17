"""Verify conservative shared-image scaling and preserved document content."""
import importlib.util
import io
import random
from pathlib import Path
import tempfile
import pymupdf as pdf

spec = importlib.util.spec_from_file_location("worker", Path(__file__).with_name("Compress-Images.py"))
worker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(worker)

with tempfile.TemporaryDirectory() as folder:
    source = Path(folder) / "source.pdf"
    dest = Path(folder) / "output.pdf"
    with pdf.open() as doc:
        pix = pdf.Pixmap(pdf.csRGB, 1600, 1200, random.Random(17).randbytes(1600*1200*3), False)
        page = doc.new_page(width=600, height=600)
        page.insert_text((20,20), "Vector text")
        x = page.insert_image(pdf.Rect(20,40,92,94), pixmap=pix)
        doc.xref_set_key(x, 'ColorSpace', '/DeviceRGB')
        page = doc.new_page(width=600, height=600)
        page.insert_image(pdf.Rect(20,40,308,256), xref=x)
        doc.save(str(source), deflate=True)
    with pdf.open(source) as doc:
        signature = worker.signature(doc)
        images = worker.eligible_images(doc)
        assert x in images, images
        limits = worker.placement_limits(doc, images)
        assert x in limits and limits[x][0] >= 288, limits
        changed, down = worker.rewrite(doc, images, limits, 150, 75)
        assert changed == 1 and down == 1
        assert 600 <= int(doc.xref_get_key(x,'Width')[1]) < 1600
        doc.save(str(dest), garbage=0, deflate=True, use_objstms=1)
    with pdf.open(dest) as doc:
        assert worker.signature(doc) == signature
        assert len(doc) == 2
        for page in doc:
            assert page.get_pixmap().width > 0
    assert dest.stat().st_size < source.stat().st_size
    output=io.BytesIO()
    worker.compress(str(source), 90, output, 150, 300000)
    with pdf.open(stream=output.getvalue(),filetype='pdf') as doc:
        assert worker.signature(doc) == signature
    print("PASS adaptive compression, shared placement resolution and unchanged page content")
