"""Offline image-only PDF compression. SPDX-License-Identifier: AGPL-3.0-or-later."""
import argparse
import hashlib
import math
import os
import re
import struct
import shutil
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
import pymupdf as pdf


def signature(doc):
    return [(tuple(p.rect), tuple(p.mediabox), tuple(p.cropbox), p.rotation,
             tuple((kind, name) for _, kind, name in p.annot_xrefs()),
             hashlib.sha256(p.get_text().encode('utf-8')).digest(),
             tuple(hashlib.sha256(doc.xref_stream(x)).digest() for x in p.get_contents()))
            for p in doc]


def eligible_images(doc):
    result = {}
    for x in range(1, doc.xref_length()):
        if not doc.xref_is_image(x):
            continue
        key = lambda k: doc.xref_get_key(x, k)[1]
        if (key('Subtype') != '/Image' or key('Filter') not in ('/FlateDecode', '/DCTDecode')
                or key('ColorSpace') not in ('/DeviceRGB', '/DeviceGray')
                or key('BitsPerComponent') != '8'
                or any(key(k) != 'null' for k in ('Mask', 'SMask', 'Decode', 'ImageMask', 'Alternates', 'SMaskInData', 'OPI'))):
            continue
        try:
            length, width, height = (int(key(k)) for k in ('Length', 'Width', 'Height'))
            if length >= 65536 and 0 < width * height <= 40_000_000:
                result[x] = (width, height, length)
        except ValueError:
            continue
    return result


def placement_limits(doc, images):
    """Largest proved display dimensions in PDF points, including simple stamp photos."""
    from collections import defaultdict
    allowed = defaultdict(set)
    dependencies = defaultdict(set)
    limits, blocked = {}, set()

    def owner(kind, val, parent):
        if kind == 'xref':
            n = int(val.split()[0])
            allowed[n].add(parent)
            return n
        return parent if kind == 'dict' else None

    def record(x, width, height):
        if not math.isfinite(width + height) or min(width, height) <= 0:
            blocked.add(x)
            return
        a, b = limits.get(x, (0, 0))
        limits[x] = (max(a, width), max(b, height))

    for page in doc:
        resources = page.get_images(full=True)
        entries = [e for e in resources if e[0] in images]
        if not entries:
            continue
        r = owner(*doc.xref_get_key(page.xref, 'Resources'), page.xref)
        if r is None:
            blocked.update(e[0] for e in entries)
            continue
        xo = owner(*doc.xref_get_key(r, 'XObject' if r != page.xref else 'Resources/XObject'), r)
        if xo is None:
            blocked.update(e[0] for e in entries)
            continue
        try:
            info = page.get_image_info(xrefs=True)
            contents = b'\n'.join(doc.xref_stream(x) for x in page.get_contents())
        except (ValueError, RuntimeError):
            blocked.update(e[0] for e in entries)
            continue
        for e in entries:
            x, name = e[0], e[7]
            if e[-1] != 0 or e[1] != 0 or not re.fullmatch(r'[A-Za-z0-9_.-]+', name):
                blocked.add(x)
                continue
            if any(q[2:4] == e[2:4] and q[0] != x for q in resources):
                blocked.add(x)
                continue
            matches = [item for item in info if item['xref'] == x]
            count = len(re.findall(rb'/' + re.escape(name.encode()) +
                        rb'[\x00\t\n\f\r ]+Do(?=[\x00\t\n\f\r /%]|$)', contents))
            if not matches or count != len(matches):
                blocked.add(x)
                continue
            for item in matches:
                a,b,c,d,_,_ = item['transform']
                record(x, math.hypot(a,b), math.hypot(c,d))
            allowed[x].add(xo)
            dependencies[x].update(n for n in (r,xo) if n != page.xref)

    # Support one-image normal annotation appearances only. Other appearances
    # are not guessed. The backlink audit below detects any additional uses.
    for page in doc:
        for annot, _, _ in page.annot_xrefs():
            kind, val = doc.xref_get_key(annot, 'AP/N')
            if kind != 'xref':
                continue
            ap = int(val.split()[0])
            if doc.xref_get_key(ap, 'Subtype')[1] != '/Form':
                continue
            matrix = doc.xref_get_key(ap, 'Matrix')[1]
            try:
                if matrix != 'null' and [float(n) for n in matrix.strip('[]').split()] != [1,0,0,1,0,0]:
                    continue
                bbox = [float(n) for n in doc.xref_get_key(ap, 'BBox')[1].strip('[]').split()]
                if len(bbox) != 4 or bbox[:2] != [0,0] or min(bbox[2:]) <= 0:
                    continue
                data = doc.xref_stream(ap)
                match = re.fullmatch(rb'\s*q\s+([0-9.]+)\s+0\s+0\s+([0-9.]+)\s+0\s+0\s+cm\s+/([A-Za-z0-9_.-]+)\s+Do\s+Q\s*', data)
                if not match or [float(match[1]),float(match[2])] != bbox[2:]:
                    continue
                name = match[3].decode('ascii')
                k, val = doc.xref_get_key(ap, 'Resources/XObject/' + name)
                if k != 'xref':
                    continue
                x = int(val.split()[0])
                if x not in images:
                    continue
                rect = pdf.Rect([float(n) for n in doc.xref_get_key(annot, 'Rect')[1].strip('[]').split()]) * page.transformation_matrix
                if rect.is_empty or rect.is_infinite:
                    continue
                record(x, rect.width, rect.height)
                allowed[x].add(ap)
                allowed[ap].add(annot)
                dependencies[x].add(ap)
            except (ValueError, RuntimeError, TypeError):
                continue

    # Do not downsample images or resource dictionaries used in an unproved
    # context, including nested forms, alternate appearances and thumbnails.
    candidates = set(limits) - blocked
    watched = candidates | set().union(*(dependencies[x] for x in candidates)) if candidates else set()
    bad = set()
    if watched:
        refs = re.compile(r'\b(\d+)\s+\d+\s+R\b')
        for x in range(1, doc.xref_length()):
            try:
                obj = doc.xref_object(x, compressed=True)
            except (ValueError, RuntimeError):
                return {}
            for match in refs.finditer(obj):
                n = int(match[1])
                if n in watched and x not in allowed[n]:
                    bad.add(n)
    return {x: limits[x] for x in candidates if x not in bad and not dependencies[x] & bad}


def rewrite(doc, images, limits, dpi, quality):
    changed = downsampled = 0
    for x, (w,h,old) in images.items():
        try:
            pix = pdf.Pixmap(doc, x)
            if pix.alpha or pix.n not in (1,3) or pix.width != w or pix.height != h:
                continue
            reduced = False
            if dpi and x in limits:
                a,b = limits[x]
                ratio = max(a*dpi/(72*w), b*dpi/(72*h))
                if ratio < 0.85:
                    pix = pdf.Pixmap(pix, max(1,math.ceil(w*ratio)), max(1,math.ceil(h*ratio)))
                    reduced = True
            jpeg = pix.tobytes('jpeg', jpg_quality=quality)
            if len(jpeg) >= old:
                continue
        except (ValueError, RuntimeError):
            continue
        doc.update_stream(x, jpeg, compress=False)
        doc.xref_set_key(x, 'Filter', '/DCTDecode')
        doc.xref_set_key(x, 'DecodeParms', 'null')
        if reduced:
            doc.xref_set_key(x, 'Width', str(pix.width))
            doc.xref_set_key(x, 'Height', str(pix.height))
            downsampled += 1
        changed += 1
    return changed, downsampled


def compress(source, quality, output, dpi=250, target=0):
    """One engine process, one inventory, at most three independent source trials."""
    with tempfile.TemporaryDirectory() as folder:
        with pdf.open(source) as original:
            if not original.is_pdf or original.is_encrypted or not len(original):
                raise ValueError('Expected a readable, unencrypted PDF')
            before = signature(original)
            images = eligible_images(original)
            source_size = os.path.getsize(source)
            best_path, best_size = None, source_size
            limits = None
            # For small targets skip the unlikely high-resolution first pass.
            initial_dpi = min(dpi, max(72, round(dpi * math.sqrt(target / source_size)))) if target and target < source_size * .25 else 0
            profiles = [(initial_dpi, min(quality, 75) if initial_dpi else quality)]
            seen = set()
            for trial in range(3):
                if trial >= len(profiles):
                    break
                resolution, jpeg_quality = profiles[trial]
                seen.add((resolution, jpeg_quality))
                if resolution and limits is None:
                    limits = placement_limits(original, images)
                path = os.path.join(folder, f'trial-{trial}.pdf')
                # Independent original pixels, never recompress a lossy trial.
                with pdf.open(source) as doc:
                    changed, downsampled = rewrite(doc, images, limits or {}, resolution, jpeg_quality)
                    doc.save(path, garbage=0, deflate=True, use_objstms=1)
                size = os.path.getsize(path)
                if size < best_size:
                    with pdf.open(path) as checked:
                        if signature(checked) == before:
                            best_path, best_size = path, size
                            print(f'Accepted trial: {changed} images, {downsampled} downsampled, DPI {resolution or "original"}, JPEG {jpeg_quality}, {size} bytes', file=sys.stderr)
                if best_path and (not target or best_size <= target):
                    break
                if not target:
                    break
                factor = math.sqrt(target / max(1, best_size))
                proposed = (min(dpi, max(72, round((resolution or dpi)*factor))), min(quality, 65))
                if trial == 1:
                    proposed = (min(dpi, max(48, round((resolution or dpi)*factor*.8))), min(quality,45))
                if proposed in seen:
                    proposed = (min(dpi,48),min(quality,45))
                if proposed in seen:
                    break
                profiles.append(proposed)
            if not best_path:
                raise ValueError('No smaller image-only result preserving page content was found')
            with open(best_path, 'rb') as temp:
                shutil.copyfileobj(temp, output, length=1024*1024)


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


def preview_word(source, output):
    # Read only the bounded main document part. Never resolve relationships,
    # run macros, extract archive paths, or fetch external content.
    max_xml = 2 * 1024 * 1024
    with zipfile.ZipFile(source) as archive:
        info = archive.getinfo('word/document.xml')
        if info.file_size > max_xml:
            raise ValueError('Word preview exceeds the size limit')
        with archive.open(info) as stream:
            data = stream.read(max_xml + 1)
    # OOXML supports UTF-8. Reject other encodings and XML DTD/entities
    # rather than allowing entity expansion in a preview parser.
    xml = data.decode('utf-8-sig')
    if len(data) > max_xml or '\0' in xml or '<!DOCTYPE' in xml or '<!ENTITY' in xml:
        raise ValueError('Unsupported document XML')
    root = ET.fromstring(xml)
    namespaces = ('http://schemas.openxmlformats.org/wordprocessingml/2006/main',
                  'http://purl.oclc.org/ooxml/wordprocessingml/main')
    if not any(root.tag == f'{{{ns}}}document' for ns in namespaces):
        raise ValueError('Invalid Word document')
    ns = root.tag.split('}')[0] + '}'
    body = root.find(ns + 'body')
    paragraphs = []
    total = 0
    truncated = False
    if body is not None:
        for paragraph in body.iter(ns + 'p'):
            parts = []
            for run in paragraph.iter():
                if run.tag == ns + 't':
                    parts.append(run.text or '')
                elif run.tag == ns + 'tab':
                    parts.append('    ')
                elif run.tag in (ns + 'br', ns + 'cr'):
                    parts.append('\n')
            text = ''.join(parts)
            if not text:
                continue
            remaining = 12000 - total
            if len(text) > remaining or len(paragraphs) >= 100:
                if len(paragraphs) < 100:
                    paragraphs.append(text[:remaining])
                truncated = True
                break
            total += len(text)
            paragraphs.append(text)
    heading = 'Word preview · document text\n\n'
    contents = '\n\n'.join(paragraphs) or 'No readable body text.'
    suffix = '\n\n[Preview limited to the first 100 paragraphs or 12,000 characters.]' if truncated else ''
    output.write((heading + contents + suffix).encode('utf-8'))


def main():
    parser = argparse.ArgumentParser()
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument('--quality', type=int, choices=range(1, 101))
    parser.add_argument('--image-dpi', type=int, choices=range(48, 1201), default=250)
    parser.add_argument('--target-bytes', type=int, default=0)
    modes.add_argument('--repair-layer-references', action='store_true')
    modes.add_argument('--preview-word',action='store_true')
    modes.add_argument('--preview-pages',type=int,choices=range(1,11))
    modes.add_argument('--raster-pages',type=int,choices=range(36,601))
    parser.add_argument('--raster-quality',type=int,choices=range(1,101),default=90)
    parser.add_argument('--raster-colour',choices=('rgb','gray'),default='rgb')
    parser.add_argument('--raster-encoding',choices=('jpeg','flate'),default='jpeg')
    parser.add_argument('source')
    args = parser.parse_args()
    if args.repair_layer_references:
        repair_layer_references(args.source, sys.stdout.buffer)
    elif args.preview_word:
        preview_word(args.source, sys.stdout.buffer)
    elif args.preview_pages:
        preview_pages(args.source,args.preview_pages,sys.stdout.buffer)
    elif args.raster_pages:
        raster_pages(args.source,args.raster_pages,args.raster_quality,args.raster_colour,args.raster_encoding,sys.stdout.buffer)
    else:
        compress(args.source, args.quality, sys.stdout.buffer, args.image_dpi, max(0,args.target_bytes))


if __name__ == '__main__':
    try:
        main()
    except Exception as exc:
        print(f'Image compression failed: {exc}', file=sys.stderr)
        sys.exit(1)
