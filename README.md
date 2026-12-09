# DriveToolkit 2.1

DriveToolkit is a portable Windows disk inventory and data-discovery application based on WinDirStat. It uses the native scanner, treemap, directory tree, file statistics and search.

## Download and run

Open [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases) and download **DriveToolkit-portable-x64.zip** under **Assets**. Extract the ZIP and run `DriveToolkit-portable.exe` from a writable folder or USB drive. The app stores its settings beside the executable.

See [TESTING.md](TESTING.md) for validation coverage. Use an external destination on a different local volume for raw recovery.

## Workspace

The sidebar opens **Disk Analyzer**, **Explorer**, **Transfer**, and **Photo Audit**. Press **Alt+A** for Advanced or **Alt+1** through **Alt+4** to switch workspaces. Use **Advanced → Scan and snapshots** to open a saved scan or configure a multi-drive scan.

- **Disk Analyzer** opens the Flame graph by default on a fresh setup. Scroll to zoom around the pointer and use Shift+wheel to scroll vertically. **View layout** also offers the file treemap, category map, sunburst, and pane arrangement.
- **Explorer** ranks folders by total size, then files by size. Double-click a folder to expand or collapse it. Select **…** to reveal 47 more entries at a time. Scroll to zoom, drag empty space to pan, drag a node to move it, and right-click a node to add a session note. Node colors identify PDF, PowerPoint, Word, Excel, images, and other files. A folder uses the most common type among its immediate files.
- Ctrl+click to select several nodes. **Folder options** can focus a folder, hide or restore branches, and reset zoom and pan. **Export filing list** includes all inventoried descendants of the selected folders, subject to scan coverage.

## Transfer

1. Choose the source folder under **A**.
2. Choose **B** and select **Copy all**, **Import a filing list**, or random sampling with a preset or custom percentage. Filing-list copies use only the listed files within the chosen source folder. Random sampling selects files independently.
3. Choose the destination under **C**, then start the copy.

DriveToolkit creates a new job folder, preserves source files, and checks each copy by rereading and comparing size and SHA-256 before publishing its filename. The receipt records verified copies and failures. Import a generated retry list to retry individual failures.

## Save and reopen an inventory

Use **Save inventory** and **Open inventory** in Disk Analyzer. The default TXT snapshot includes a completion marker so DriveToolkit can reject an interrupted save. Existing CSV and JSON scan snapshots are supported. Opening a snapshot checks up to 512 existing local file records for size and timestamp differences or missing files. Choose **Refresh from disk** if you need the current view, including new files. Use **Advanced → Scan and snapshots → Export Inventory Package** to create the detailed reports below.

## Photo Audit

Choose a folder to scan. The folder map displays directories and image files with thumbnails when available. Scroll over a folder to adjust the sampling rate for that layer in 5-point steps. Ctrl+wheel zooms in Photo Audit. **Folder options** can add or remove an extra layer at a selected folder to give its contents a separate sampling depth.

Use **Preview sample** to hide unselected images. **Copy photo sample** copies the same sample, including selected images in branches outside the visible page. In **Folder options**, choose the original folder structure or choose how many folder layers to keep when copying. Zero puts all selected images in one folder. When flattening produces duplicate filenames, DriveToolkit adds a numeric suffix. The JPEG audit registers remain available under **Folder options**.

## Export schema

Exports use UTF-8 and standard CSV escaping. The first part keeps the base filename. Subsequent parts use suffixes such as `_part002` and repeat the header. The final JSON manifest describes completion and report sizes in rows.

| File | Contents |
| --- | --- |
| Summary.txt | Counts, logical bytes, scope limitations and export time. |
| Directory_Tree.txt | Directory hierarchy and scan status. |
| Directory_Summary.csv | Directory and drive records, hierarchy and scan aggregates. |
| All_Files.csv | Every included scan file record, including listed link entries with status. |
| File_Types.csv | Counts and logical sizes by extension. |
| Largest_Files.csv | Up to 1,000 files by logical size. |
| Recovery_Candidates.csv | Extension-based suggestions across photos, media, documents, records, archives, databases, CAD and source code. |
| Scan_Errors.txt | Directory scan issues and explicit export exclusions. |
| Export_Manifest.json | Schema version, scope flags, report counts and parts. |

Local record IDs use full paths. Parent IDs link to directory rows. Relative paths are relative to a scan root. Redaction replaces path identifiers with package-local IDs and omits names, paths and detailed errors. Extension, size, date and category metadata remain.

Sizes are bytes. File allocation is the scanner’s raw value when present. Multiple hard-link aliases can represent the same storage, so raw allocation should not be summed across aliases. Directory allocation reflects the scanner’s accounting. UTC timestamps reflect scan metadata and can represent the newest descendant for directories. Creation timestamps and content hashes are unavailable in this version. A listed file’s content has not been verified. Scan settings can exclude entries before export.

## Photo audit

Select a drive or folder or use the whole scan, then open **Photo Audit** and select **Set up sampling**. Enter a percentage and optional 64-bit seed. Review the counts before choosing a destination. The app produces population and sample registers, folder statistics, a methodology JSON, and a filing list for the sampled local files.

The module ports Photo Cleaner’s case-insensitive JPEG sampling and chooses independently from each folder. It rounds ties to even, skips singleton folders and samples at most N minus one files from every folder. At 1%, a folder of two can yield one photo. At 100%, every eligible folder still leaves one photo outside the sample. The same folder paths, eligible names, percentage and seed reproduce the selection. This workflow writes audit registers and preserves source photos. Open the audit’s `Filing_List.txt` in **Transfer → Copy from list** to extract the sampled files.

## Build and attribution

See [TESTING.md](TESTING.md) and [UPSTREAM.md](UPSTREAM.md) for portable build instructions and the source baseline. DriveToolkit retains the [GPL licence](LICENSE.md) and [upstream credits](CONTRIBUTORS.md). [WinDirStat user guide](https://github.com/windirstat/windirstat/wiki)
