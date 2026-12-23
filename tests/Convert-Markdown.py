# SPDX-License-Identifier: GPL-3.0-or-later
"""DriveToolkit's local-only Microsoft MarkItDown worker."""
import argparse
from pathlib import Path
import sys

SUPPORTED = {".pdf", ".docx", ".pptx", ".xlsx", ".xls", ".csv", ".html",
             ".htm", ".json", ".xml", ".txt", ".epub", ".msg"}
MAX_INPUT = 250 * 1024 * 1024
MAX_OUTPUT = 32 * 1024 * 1024


def prevent_external_io(event, args):
    # Defense in depth, not a sandbox. Do not enable remote converters/plugins.
    if event.startswith("socket.") or event in {"subprocess.Popen", "os.system",
                                                 "os.startfile", "os.exec", "os.spawn"}:
        raise PermissionError("External services and processes are disabled")


def convert(path: Path) -> bytes:
    if not path.is_absolute() or not path.is_file() or path.suffix.lower() not in SUPPORTED:
        raise ValueError("Choose a supported local document")
    if path.stat().st_size > MAX_INPUT:
        raise ValueError("Input exceeds the 250 MiB limit")
    sys.addaudithook(prevent_external_io)
    from markitdown import MarkItDown
    result = MarkItDown(enable_plugins=False).convert_local(str(path))
    markdown = result.text_content
    if not markdown or not markdown.strip():
        raise ValueError("No text extracted; image-only PDFs may require OCR")
    data = (markdown.rstrip() + "\n").encode("utf-8")
    if len(data) > MAX_OUTPUT:
        raise ValueError("Markdown exceeds the 32 MiB output limit")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    try:
        data = convert(args.source)
        sys.stdout.buffer.write(data)
        sys.stdout.buffer.flush()
    except Exception as exc:
        print(f"{type(exc).__name__}: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
