# SPDX-License-Identifier: GPL-3.0-or-later
"""Record distribution metadata and ship dependency licenses with the worker."""
from importlib.metadata import distributions
from pathlib import Path
import shutil
import sys

target = Path(sys.argv[1]) / "licenses"
target.mkdir(parents=True, exist_ok=True)
for dist in distributions():
    name = dist.metadata["Name"]
    folder = target / name
    folder.mkdir(exist_ok=True)
    # Preserve the original distribution metadata, including multiline descriptions.
    # Serializing dist.metadata as an email message rejects valid legacy headers.
    raw_metadata = dist.read_text("METADATA")
    if raw_metadata is None:
        raw_metadata = dist.read_text("PKG-INFO")
    if raw_metadata is None:
        raise RuntimeError(f"Missing distribution metadata for {name}")
    (folder / "METADATA.txt").write_text(raw_metadata, encoding="utf-8")
    for entry in dist.files or []:
        if any(word in entry.name.lower() for word in ("license", "licence", "copying", "notice", "copyright")):
            source = dist.locate_file(entry)
            if source.is_file():
                relative = Path(*[part for part in entry.parts if part not in (".", "..")])
                output = folder / relative
                output.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(source, output)
for filename in ("LICENSE.txt", "LICENSE"):
    source = Path(sys.base_prefix) / filename
    if source.is_file():
        shutil.copyfile(source, target / ("Python-" + filename))
(target.parent / "SOURCE.txt").write_text(
    "Microsoft MarkItDown 0.1.10 (MIT): https://github.com/microsoft/markitdown\n"
    "PyInstaller 6.16.0: https://github.com/pyinstaller/pyinstaller\n"
    "Packaged dependencies and their versions: DEPENDENCIES.txt; metadata and license files: licenses/\n"
    "DriveToolkit integration source: Convert-Markdown.py\n", encoding="utf-8")
