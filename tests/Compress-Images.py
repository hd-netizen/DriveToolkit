"""Offline image-only PDF compression. SPDX-License-Identifier: AGPL-3.0-or-later."""
import argparse
import hashlib
import re
import struct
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
            if (key('Subtype') != '/Image' or key('Filter') not in ('/FlateDecode', '/DCTDecode')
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


# Only repair direct page-content references for pages with an explicit
# Resources dictionary but no Properties dictionary at all. Never guess a
# valid layer's identity or change a real optional-content mapping.
def repair_layer_references(source, output):
    pattern = re.compile(rb'(?m)^([ \t]*)/OC[ \t]*/([A-Za-z0-9_.-]+)[ \t]+BDC[ \t]*(\r?)$')
    with tempfile.TemporaryDirectory() as folder:
        path = folder + "/repaired.pdf"
        shutil.copyfile(source, path)
        with pdf.open(source) as original, pdf.open(path) as doc:
            if not doc.is_pdf or doc.is_encrypted or not doc.can_save_incrementally():
                raise ValueError('PDF cannot be safely repaired incrementally')
            from collections import Counter
            uses = Counter(x for page in doc for x in page.get_contents())
            changed = {}
            for page in doc:
                resources = doc.xref_get_key(page.xref, 'Resources')
                if resources[0] not in ('dict', 'xref'):
                    continue
                if resources[0] == 'xref':
                    resource_xref = int(resources[1].split()[0])
                    properties = doc.xref_get_key(resource_xref, 'Properties')
                else:
                    properties = doc.xref_get_key(page.xref, 'Resources/Properties')
                if properties[0] != 'null':
                    continue
                for xref in page.get_contents():
                    if uses[xref] != 1:
                        continue
                    raw = doc.xref_stream(xref)
                    if not raw:
                        continue
                    repaired, count = pattern.subn(rb'\1/Span BMC\3', raw)
                    if count:
                        doc.update_stream(xref, repaired)
                        changed[xref] = (page.number, count)
            if not changed:
                raise ValueError('No supported unresolved layer markers found')
            doc.saveIncr()
            with pdf.open(path) as checked:
                if len(checked) != len(original):
                    raise ValueError('Page count changed')
                for i in set(page for page, _ in changed.values()):
                    before, after = original[i], checked[i]
                    if (before.rect != after.rect or before.get_text() != after.get_text()
                            or before.annot_xrefs() != after.annot_xrefs()):
                        raise ValueError('Page metadata changed during repair')
                    for zoom in (1, 2):
                        mat = pdf.Matrix(zoom, zoom)
                        a, b = before.get_pixmap(matrix=mat), after.get_pixmap(matrix=mat)
                        if (a.width, a.height, a.samples) != (b.width, b.height, b.samples):
                            raise ValueError('Unresolved-layer repair changed visible page')
            print(f'Repaired {sum(n for _, n in changed.values())} unresolved layer markers', file=sys.stderr)
        with open(path, 'rb') as temp:
            shutil.copyfileobj(temp, output, length=1024*1024)


def raster_pages(source, dpi, quality, colour, encoding, output):
    """Explicit lossy page rasterization; no source modification or silent mode change."""
    with tempfile.TemporaryDirectory() as folder:
        path = folder + "/raster.pdf"
        with pdf.open(source) as doc, pdf.open() as result:
            if not doc.is_pdf or doc.is_encrypted or not len(doc):
                raise ValueError('Expected a readable, unencrypted PDF')
            for page in doc:
                scale = dpi / 72
                if page.rect.width * page.rect.height * scale * scale > 40_000_000:
                    raise ValueError('Selected raster resolution is too large; lower DPI')
                pix = page.get_pixmap(matrix=pdf.Matrix(scale,scale),
                    colorspace=pdf.csGRAY if colour == 'gray' else pdf.csRGB,
                    alpha=False,annots=True)
                image = pix.tobytes('jpeg',jpg_quality=quality) if encoding == 'jpeg' else pix.tobytes('png')
                dest = result.new_page(width=page.rect.width,height=page.rect.height)
                dest.insert_image(dest.rect,stream=image)
            result.save(path,garbage=3,deflate=True)
            count = len(doc)
        with pdf.open(path) as checked:
            if len(checked) != count:
                raise ValueError('Raster page count changed')
        with open(path,'rb') as temp:
            shutil.copyfileobj(temp,output,length=1024*1024)


def preview_pages(source, count, output):
    with pdf.open(source) as doc:
        if not doc.is_pdf or doc.is_encrypted:
            raise ValueError('Cannot preview PDF')
        for i in range(min(count, len(doc), 10)):
            page = doc[i]
            scale = min(2, 1600 / max(1, page.rect.width, page.rect.height))
            try:
                data = page.get_pixmap(matrix=pdf.Matrix(scale, scale), alpha=False).tobytes('png')
            except (ValueError, RuntimeError):
                data = b''
            output.write(struct.pack('<I', len(data)))
            output.write(data)
        output.flush()


def main():
    parser = argparse.ArgumentParser()
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument('--quality', type=int, choices=range(1, 101))
    modes.add_argument('--repair-layer-references', action='store_true')
    modes.add_argument('--preview-pages',type=int,choices=range(1,11))
    modes.add_argument('--raster-pages',type=int,choices=range(36,601))
    parser.add_argument('--raster-quality',type=int,choices=range(1,101),default=90)
    parser.add_argument('--raster-colour',choices=('rgb','gray'),default='rgb')
    parser.add_argument('--raster-encoding',choices=('jpeg','flate'),default='jpeg')
    parser.add_argument('source')
    args = parser.parse_args()
    if args.repair_layer_references:
        repair_layer_references(args.source, sys.stdout.buffer)
    elif args.preview_pages:
        preview_pages(args.source,args.preview_pages,sys.stdout.buffer)
    elif args.raster_pages:
        raster_pages(args.source,args.raster_pages,args.raster_quality,args.raster_colour,args.raster_encoding,sys.stdout.buffer)
    else:
        compress(args.source, args.quality, sys.stdout.buffer)


if __name__ == '__main__':
    try:
        main()
    except Exception as exc:
        print(f'Image compression failed: {exc}', file=sys.stderr)
        sys.exit(1)
