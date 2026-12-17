"""Two-page synthetic PDF with one unresolved optional-content reference."""
import sys
import pymupdf as pdf
with pdf.open() as doc:
    page=doc.new_page()
    page.insert_text((30,40), 'Unresolved layer regression')
    content=page.get_contents()[0]
    data=doc.xref_stream(content)
    doc.update_stream(content,b'/OC/oc4 BDC\n'+data+b'\nEMC\n')
    # Explicit resources exist but the named Properties entry is absent.
    page=doc.new_page()
    page.insert_text((30,40), 'Ordinary page')
    doc.save(sys.argv[1],deflate=True)
