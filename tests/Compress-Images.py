"""Offline image-only PDF compression. SPDX-License-Identifier: AGPL-3.0-or-later."""
import argparse
import hashlib
import shutil
import sys
import tempfile
import pymupdf as pdf


def signature(doc):
    return [(tuple(p.rect), tuple(p.mediabox), tuple(p.cropbox), p.rotation,
             tuple((kind, name) for _, kind, name in p.annot_xrefs()),
             hashlib.sha256(p.get_text().encode('utf-8')).digest(),
             tuple(hashlib.sha256(doc.xref_stream(x)).digest() for x in p.get_contents()))
            for p in doc]


def compress(source, quality, output):
    with tempfile.TemporaryDirectory() as folder:
        doc = pdf.open(source)
        if not doc.is_pdf or doc.is_encrypted or not len(doc):
            raise ValueError('Expected a readable, unencrypted PDF')
        before = signature(doc)
        for xref in range(1, doc.xref_length()):
            if not doc.xref_is_image(xref):
                continue
            key = lambda name: doc.xref_get_key(xref, name)[1]
            if (key('Subtype') != '/Image' or key('Filter') != '/FlateDecode'
                    or key('ColorSpace') != '/DeviceRGB' or key('BitsPerComponent') != '8'
                    or any(key(k) != 'null' for k in ('Mask', 'SMask', 'Decode', 'ImageMask', 'Alternates'))):
                continue
            try:
                raw = doc.xref_stream_raw(xref)
                if not raw or len(raw) < 65536:
                    continue
                pix = pdf.Pixmap(doc, xref)
                if pix.alpha or pix.n != 3:
                    continue
                jpeg = pix.tobytes('jpeg', jpg_quality=quality)
                if len(jpeg) >= len(raw):
                    continue
            except (RuntimeError, ValueError):
                continue
            doc.update_stream(xref, jpeg, compress=False)
            doc.xref_set_key(xref, 'Filter', '/DCTDecode')
            doc.xref_set_key(xref, 'DecodeParms', 'null')
        # Do not flatten, rasterize or regenerate page content. Keep object IDs.
        path = folder + "/compressed.pdf"
        doc.save(path, garbage=0, deflate=True)
        doc.close()
        pdf.TOOLS.store_shrink(100)
        with pdf.open(path) as checked:
            if signature(checked) != before:
                raise ValueError('Page content, text, geometry or annotation inventory changed')
        with open(path, "rb") as temp:
            shutil.copyfileobj(temp, output, length=1024 * 1024)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--quality', type=int, choices=range(1, 101), required=True)
    parser.add_argument('source')
    args = parser.parse_args()
    compress(args.source, args.quality, sys.stdout.buffer)


if __name__ == '__main__':
    try:
        main()
    except Exception as exc:
        print(f'Image compression failed: {exc}', file=sys.stderr)
        sys.exit(1)
