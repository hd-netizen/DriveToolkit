"""Synthetic 50-page full-colour scan; no private source files."""
import random
import sys
import pymupdf as pdf
rng = random.Random(20261217)
with pdf.open() as scans:
    for i in range(50):
        with pdf.open() as paper:
            page=paper.new_page(width=595,height=842)
            page.draw_rect(pdf.Rect(30,30,565,95), color=(.15,.35,.55), fill=(.9,.94,.98))
            page.insert_text((45,62),f'Construction inspection report {i+1}',fontsize=17)
            for j in range(22):
                page.insert_text((45,120+j*18),f'{j+1:02d}  Site inspection / observation / reference {i+1}-{j+1}',fontsize=10)
            for j in range(20):
                x=45+(j%5)*100;y=550+(j//5)*50
                page.draw_rect(pdf.Rect(x,y,x+95,y+45),fill=(rng.random(),rng.random(),rng.random()),color=None)
            pix=page.get_pixmap(matrix=pdf.Matrix(1.5,1.5),alpha=False)
            scan=scans.new_page(width=595,height=842)
            scan.insert_image(scan.rect,stream=pix.tobytes('jpeg',jpg_quality=90))
    scans.save(sys.argv[1],garbage=3,deflate=True)
