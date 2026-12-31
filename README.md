# DriveToolkit

DriveToolkit is a portable Windows app for scanning drives and folders, choosing files to keep, and copying them with SHA-256 verification. It is based on WinDirStat.

## Download

Download **DriveToolkit-portable-x64.zip** from [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases). Extract the ZIP to a writable folder and run `DriveToolkit-portable.exe`.

## Scan, select, and copy

1. **Start** shows connected drives, their capacity and free space. New installations use light mode and standard scanning. Choose a drive or folder to scan, or open an existing inventory.
2. **Analysis** shows the folder structure only, with up to 100 subfolders per parent. File counts still include files hidden from the diagram. A completed scan is saved in Downloads with a timestamp.
3. **Explorer** reviews the saved inventory. Common documents use recognizable file-type icons. Click a file to preview it in Peek: photos, the first page of a PDF, or text from a Word .docx/.docm document. Click a folder to peek inside. Tick a checkbox to include it in the filing list. Tick **Name** to check the current list. **Review checked** shows your selection in its original folders. Export the list as a TSV.
4. **Copy** opens the last filing list. Import several relative lists together to combine matching source roots; duplicate source rows are removed and conflicting mappings rejected. A merged list is saved in Downloads; completed merged jobs also export a reusable net list of files actually copied. Confirm the source and destination. Choose all listed files or a random percentage, then review the proposed paths. Choose **Use filing list layout** or **Keep source folders** first. The independent **Flatten folders** control can then flatten folders with up to one or three selected files in either layout. The destination preview shows the combined result; source folders are never changed. Review the file count, known size and available space. Review & copy opens a confirmation window. Starting the transfer creates a new job folder. The same window tracks SHA-256 verification, elapsed time and estimated finish.

**Photo Audit** creates a filing list from a photo sample. Choose a source folder and enter the selection percentage. Single-photo folders are always included by default, and files belonging to the same photo are kept together. Open **Advanced settings** to review these rules. Preview the sample before exporting it to Copy.

## Permanent file formats

Both files use **UTF-8 tab-separated text (.tsv)**. Keep the header and end marker. Edit a copy in a text editor that preserves tabs and timestamps.

| File | Open in | Purpose |
| --- | --- | --- |
| [Saved_Scan_Template.tsv](tool/Saved_Scan_Template.tsv) | Start | Reopen an offline inventory. The sample contains fictional data. |
| [Filing_List_Template.tsv](tool/Filing_List_Template.tsv) | Copy | Choose what to copy and where to place it. |

**Saved scan** — The timestamped TSV in Downloads supports offline analysis without opening the original files.

| Columns | How to interpret them |
| --- | --- |
| Type, Path | F for file, D for directory. The full path preserves the folder hierarchy. |
| Extension | Lowercase filename suffix. The scan contains metadata only. It does not read document text or assign categories. |
| DirectFiles, DirectFolders | Items immediately inside this folder. |
| TotalFiles, TotalFolders | All descendants, including the direct children. Blank on file rows. |
| Bytes, DiskBytes | File length and allocated space on the source. For overall file totals, sum F rows only to avoid counting folders twice. Hard links can share storage. |
| ModifiedUTC, Flags | Last modification time and Windows attributes such as hidden, compressed or offline. |
| Status | Check for incomplete folders before treating a count as final. The last line `DriveToolkit Scan End` confirms that writing finished. |

**Filing list** — Replace `C:\REPLACE_WITH_SOURCE_FOLDER` and add rows above `DriveToolkit Filing List End`. Use real tabs between the fields. Lines starting with `#` are examples.

1. Enter `F` for a file or `D` for a directory. List each file separately, even inside a listed directory.
2. Enter the source path relative to the root.
3. Optionally enter a destination path relative to the new copy folder, including the filename for files. Choose **Use filing list layout** to apply it. Omit this field to retain the source path.

**Compatibility** — These TSV layouts are the compatibility baseline from 2.11.8 onward. Future changes must use separate formats and keep these readers. Older localized scans may require their original display language. CSV and JSON imports remain available. Copy also reads older v1/v2 lists and identity-bound v3 lists from live sources. Preserve their original root metadata. Completed jobs retain only `Net-filing-list.tsv` and copied data. Prior `Copied-filing-list.tsv` receipts remain readable. Before copying a filing list, DriveToolkit checks the chosen destination and earlier jobs for identical files, asks for confirmation, and skips verified matches. For existing paths choose Ignore or explicitly Replace. Replacement is limited to regular, independent, unambiguous destination files, after the new file is verified. Identical files are skipped. Existing files are never replaced without the explicit choice.

**Privacy** — Scans and lists can contain full paths and filenames. Review them before sharing.

## Flat Explorer

Open **Flat Explorer** from Home to browse a live folder without scanning. Use Browse or paste a path and press Enter. Normal folders lists immediate children. Flatten levels brings files up by the specified number of levels and leaves deeper folders available to open. All files recursively lists files only. Small folders replaces immediate nonempty leaf folders containing up to the chosen number of files with their contents. Press Enter after typing a limit.

Search filters names and original folders. Click column headings to sort. Double-click to open, use Show in Explorer to locate the original, or select multiple rows and use Ctrl+C to copy full paths. Alt+Left, Alt+Right, Alt+Up and F5 navigate and refresh. Linked entries are skipped. Flattening only changes the view. No files are moved or renamed.

## Other tools

- **Convert to Markdown** uses Microsoft MarkItDown 0.1.10 locally. Select one or more PDF, DOCX, PPTX, XLSX/XLS, CSV, HTML, JSON, XML, TXT, EPUB or Outlook MSG files; choose a destination folder and review the selection. A new timestamped folder receives individual UTF-8 `.md` files, with numbered names for collisions. Originals and existing outputs are not replaced. Conversion supports document text, tables and headings where extractable, not page-perfect layout. Image-only PDFs may need OCR. Cloud services, URL conversion, plugins and transcription are disabled. The portable package includes the engine; no Python installation is required. The worker limits inputs to 250 MiB, output to 32 MiB and each conversion to five minutes.

- **PDF** previews and compresses PDFs locally using QPDF and Ghostscript. Target size is approximate. Standard colour JPEG compression first uses the bundled image-only worker (PyMuPDF), retaining page content streams, geometry, annotations and searchable text. It edits only eligible RGB photo streams; no rasterization or annotation flattening. If unavailable or unsuccessful, Ghostscript and QPDF remain available. The explicit Ghostscript rewrite mode uses the original DPI and image settings. If rewriting fails, DriveToolkit can repair unresolved optional-content markers in a temporary copy only when rendered pixels, annotation inventory and text of affected pages match; strict validation still applies. No valid layer mapping is removed. Engine errors are shown instead of a generic exit code. Target sizes are approximate; the image-only result preserves content rather than forcing smaller raster output. Compare the result before saving a new file. Raster mode can remove searchable text, and rewriting may invalidate signatures. Encrypted PDFs are unsupported.
- **Merge & extract PDFs** creates a new PDF locally. Add multiple PDFs, order them with Move up and Move down, then merge. For extraction, add one PDF and enter pages such as `1-3, 5`. Use a new filename. Check the resulting pages, especially for forms, bookmarks and signatures.
- **Pack Downloads** previews eligible items and moves them into a timestamped folder in Downloads. Cancelled moves stay in that folder. Check the preview before confirming.

Extract the entire ZIP. Keep `tools` for the PDF engines and `file_formats` for the templates. A verified copy retains the copied data and receipt. Incomplete jobs keep their recovery files in `.DriveToolkit-state`.

## Development

Build `windirstat.sln` with Visual Studio. See [Architecture](ARCHITECTURE.md), [Testing](TESTING.md), [Upstream](UPSTREAM.md) and [License](LICENSE.md).

### PDF compression

The main panel uses a target-size slider, editable MB and original-size percentage, with 3 MB, 25 MB and 50% shortcuts. Advanced controls are collapsed by default. The default Preserve vectors (auto) mode prioritises PyMuPDF image-only compression; explicit raster mode can progressively reduce colour-page DPI and JPEG quality for small targets. Rasterisation removes searchable text, editable graphics and annotations; it is never selected without confirmation. Target size is not guaranteed at acceptable quality. The original and compressed previews show the first ten pages continuously, with mouse-wheel scrolling and Ctrl+wheel zoom.

Adaptive image-only compression performs a bounded target search in one PyMuPDF worker. It can reduce resolution of proved direct page image placements and simple photo annotation appearances, using the largest placement across all uses; other images retain their original dimensions. It packs PDF object streams without regenerating drawings. QPDF validates accepted candidates, and Ghostscript remains the conventional rewrite fallback. Rasterisation requires explicit approval. Every compressed trial starts from the original PDF, not a prior lossy result.

Copy previews show selected source and proposed destination trees side by side with independent expansion depth. Flattening is independent of layout choice. Copy review checks for an exact interrupted plan and offers resume; otherwise choose Ignore or Replace within the same review dialog. Source/destination trees must not overlap. The source is opened read-only; app settings, logs, temporary files and selected deliverables are the only intended writes, with explicit replacement confined to the destination.

Copy review lists existing conflicts individually. Identical files remain skipped; check differing files to authorize replacement, or leave unchecked to ignore. Unreviewed conflicts are ignored, and approved destination identity and modification time are checked again before replacement. Copy dialogs can be minimized; preview header minus/plus controls change the expanded depth.
