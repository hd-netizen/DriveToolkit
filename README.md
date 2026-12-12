# DriveToolkit

DriveToolkit is a portable Windows app for scanning drives and folders, choosing files to keep, and copying them with SHA-256 verification. It is based on WinDirStat.

## Download

Download **DriveToolkit-portable-x64.zip** from [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases). Extract the ZIP to a writable folder and run `DriveToolkit-portable.exe`.

## Scan, select, and copy

1. **Start** shows connected drives, their capacity and free space. New installations use light mode and standard scanning. Choose a drive or folder to scan, or open an existing inventory.
2. **Analysis** opens every folder level and shows up to 100 subfolders per parent. Counts include files hidden from this view. A completed scan is saved in Downloads with a timestamp.
3. **Explorer** reviews the saved inventory. Click a row to peek inside. Tick a checkbox to include it in the filing list. Tick **Name** to check the current list. **Review checked** shows your selection in its original folders. Export the list as a TSV.
4. **Copy** opens the last filing list. Confirm the source and destination. Choose all listed files or a random percentage, then review the proposed paths. Keep the folders or flatten folders containing at most one or three selected files. Review the file count, known size and available space. Start copy creates a new job folder. The same window tracks SHA-256 verification, elapsed time and estimated finish.

**Audit** creates a filing list from a sample. Choose a folder in the inventory, select random or systematic sampling, and optionally filter by extension. Compare the file counts and sizes before and after sampling, then export the sample to Copy. **Photo sampling** opens the folder-layer sampler with thumbnail and destination previews, including custom year/month folders.

## Permanent file formats

Both templates are in the ZIP’s `tool` folder. Work on a copy in a UTF-8 text editor. Keep the first and last lines intact.

| File | Purpose | Template |
| --- | --- | --- |
| Saved scan v1 · `.txt` | Reopen an offline inventory in Start. UTF-8 comma-separated records with a required completion line. | [Saved_Scan_Template.txt](tool/Saved_Scan_Template.txt) |
| Snapshot filing list v1 · `.tsv` | Import a selection in Copy. UTF-8 tab-separated records with an absolute source root. | [Filing_List_Template.tsv](tool/Filing_List_Template.tsv) |

**Saved scan** — The sample opens as a fictional folder. For real work, use the scan saved in Downloads. Keep parents before children, sizes in bytes, UTC timestamps and the final `# DriveToolkit snapshot complete` line. The 11 column names and their order stay fixed across languages and display settings. The marker confirms the file finished writing. Check ScanOutcome for skipped or inaccessible items.

**Filing list** — Replace `C:\REPLACE_WITH_SOURCE_FOLDER` and add rows above `DriveToolkit Filing List End`. Use real tabs between the fields. Lines starting with `#` are examples.

1. Enter `F` for a file or `D` for a directory. List each file separately, even inside a listed directory.
2. Enter the source path relative to the root.
3. Optionally enter a destination path relative to the new copy folder, including the filename for files. Choose **Use filing list layout** to apply it. Omit this field to retain the source path.

**Compatibility** — These two formats are frozen. Future changes must use separate formats and keep these readers. Older localized scans may require their original display language. CSV and JSON imports remain available. Copy also reads older v1/v2 lists and identity-bound v3 lists from live sources. Preserve their original root metadata. The verified output receipt `Copied-filing-list.tsv` is separate from the input list.

**Privacy** — Scans and lists can contain full paths and filenames. Review them before sharing.

## Other tools

- **PDF** previews and compresses PDFs locally using QPDF and Ghostscript. Target size is approximate. Compare the result before saving a new file. Raster mode can remove searchable text, and rewriting may invalidate signatures. Encrypted PDFs are unsupported.
- **Pack Downloads** previews eligible items and moves them into a timestamped folder in Downloads. Cancelled moves stay in that folder. Check the preview before confirming.

Extract the entire ZIP. Keep `tools` for the PDF engines and `tool` for the templates. A verified copy retains the copied data and receipt. Incomplete jobs keep their recovery files in `.DriveToolkit-state`.

## Development

Build `windirstat.sln` with Visual Studio. See [Architecture](ARCHITECTURE.md), [Testing](TESTING.md), [Upstream](UPSTREAM.md) and [License](LICENSE.md).
