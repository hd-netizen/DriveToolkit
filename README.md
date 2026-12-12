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

See [Architecture](ARCHITECTURE.md) for file formats and [Testing](TESTING.md) for validation. DriveToolkit builds from `windirstat.sln` with Visual Studio. See [Upstream](UPSTREAM.md) for WinDirStat attribution and [License](LICENSE.md) for GPL terms.


## Utilities (v2.10.0)

- **Compress PDF:** choose lossless compression (default) or optional JPEG optimization. Choose one PDF; save a timestamped new PDF beside it after QPDF checks both source and output. The original remains unchanged. Encrypted PDFs are not supported. Signed PDFs can lose signature validity; inspect important files before use. Files may not shrink if already optimized. Extract the whole portable ZIP, including `tools/qpdf` (QPDF 12.4.3 and its accompanying license/dependencies). No network is required at runtime.
- **Pack Downloads:** use the actual Windows Downloads known folder, preview all eligible top-level files/folders, then move them into `Downloads_YYYYMMDD_HHMMSS_mmm` inside Downloads. The archive uses local Windows time. Previous archives, active partial downloads, system/linked/online-only items and active toolkit paths stay put. Files changed since preview, locked items or failures remain at their original locations. New arrivals are not moved. No overwrite or deletion. Cancellation leaves completed moves in the new folder; move them back manually if needed. Reopen/rescan inventories after changing paths.


## Module launcher and advanced PDF (2.11.0)
Home offers Drive Analysis, PDF, Pack Downloads and Others. Drive tabs appear only inside Drive Analysis. The PDF workspace uses QPDF for lossless optimization and Ghostscript 10.08.1 (AGPL, unmodified; corresponding source linked in tools/ghostscript/SOURCE.txt) for vector-preserving resampling and raster PDF. See settings for DPI, image quality, monochrome DPI, color, layers and annotations. Rendering and compression run locally; output is a separate timestamped file. Rewriting may change interactive features; raster output has no searchable text unless OCR is added later.

The PDF preview shows the selected page at 96 DPI, its approximate visible physical dimensions, previous/next page navigation, fit-page or central 1:1 zoom, and original/compressed comparison. Open PDF launches the current version in the default viewer. Vector mode defaults to 250 DPI and high quality; monochrome linework remains at 600 DPI. JPEG quality tiers for Ghostscript vector mode use Distiller QFactor, while raster mode uses JPEGQ. Flattening layers discards hidden content and rasterizing removes searchable text. Flate encoding is lossless at the selected resolution, not a guarantee of lossless overall transformation. Preserve the original.


## PDF target size and preview (2.11.1)
Enter an optional target in decimal MB (1 MB = 1,000,000 bytes). Preview compress runs the selected mode and, for vector/raster modes, tries up to eight progressively smaller DPI/quality combinations within the selected ceilings. It stops at the first candidate meeting the target, or shows the smallest successful trial if not achievable. Other settings never change automatically. This is a bounded heuristic, not a globally optimal guarantee. The exact complete candidate is rendered, not estimated from the original; toggle original/compressed at the same page and zoom, and Save PDF saves those exact bytes. Changing settings requires generating a new preview. Mouse wheel over the preview zooms around the cursor from 50% to 600% of fit; Fit resets. Previews render at 192 DPI with a 96 DPI fallback. Temporary files are isolated in a newly created private scratch folder, and cleanup checks their identities; locked files or interrupted sessions may leave scratch files in Windows TEMP.


## Copy output and optional filing layout (2.11.2)
Copy offers Use filing list layout, Keep source folders, and flatten options. A reusable UTF-8 TSV template with commented examples is bundled at `tool/Filing_List_Template.tsv` in every portable release ZIP. Copy it to a working file, replace `C:\REPLACE_WITH_SOURCE_FOLDER` on the root line with the actual absolute source folder, uncomment or insert the desired F/D rows (tab-separated), and import the edited file. Keep the header and footer intact. The original packaged template is not modified by DriveToolkit. The optional third column is a destination-relative path; leave it blank or omit it for the source-relative path. D rows create directories but do not recursively select files. Keep source folders and flatten modes disregard custom destination paths. Preview and execution use the same choice. A new completed copy contains only copied data and `Copied-filing-list.tsv` (source absolute path, actual copied relative path, SHA-256, directory entries). Files verified in other jobs are not claimed as present in the new folder. A private `.DriveToolkit-state` folder holds operational records and partial files while the job is incomplete. After successful verification and publication of the final list, only known state artifacts are removed. Unknown, locked or linked files are left alone; legacy jobs with intermingled records are not automatically cleaned. The final list also supports verified duplicate detection on future jobs; completed jobs cannot be resumed.
