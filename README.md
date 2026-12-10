# DriveToolkit 2.5.1

DriveToolkit is a portable Windows disk inventory and data-discovery application based on WinDirStat. It uses the native scanner, treemap, directory tree, file statistics and search.

## Download and run

Open [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases) and download **DriveToolkit-portable-x64.zip** under **Assets**. Extract the ZIP and run `DriveToolkit-portable.exe` from a writable folder or USB drive. The ZIP contains the executable, an INI settings file, a transfer log, and this README. The INI records the latest copy summary and points to its detailed verification history in the destination job folder. The log records transfers and destination checks, including errors that occur before a job folder is created.

See [TESTING.md](TESTING.md) for validation coverage. Use an external destination on a different local volume for raw recovery.

## Workspace

The sidebar opens **Disk Analyzer**, **Explorer**, **Transfer**, and **Audit**. Press **Alt+A** for Advanced or **Alt+1** through **Alt+4** to switch workspaces. Use **Advanced → Scan and snapshots** to open a saved scan or configure a multi-drive scan.

- **Disk Analyzer** opens the Flame graph by default on a fresh setup. Scroll to zoom around the pointer and use Shift+wheel to scroll vertically. **View layout** also offers the file treemap, category map, sunburst, and pane arrangement.
- **Explorer** opens in Details. Browse with the folder tree, breadcrumbs, double-click, or Enter. Click or use the arrow keys to focus an item and update Folder Peek. Click its checkbox or press Space to include it for extraction. Ctrl and Shift build a row selection that you can check together. Checked folders include their descendants, and folders with exceptions show a mixed checkbox. Details, Graph, Gallery, and Peek share the same extraction selection.
- **Folder Peek** shows the focused folder’s contents, a compact structure, or a metadata summary. Its back and parent buttons browse independently. Pin keeps the current Peek location while you use the main list. A focused file shows inventory metadata. Drag the panel dividers to resize or use **Folders** and **Peek** to hide either side. Panel sizes and visibility are restored on restart.
- **Search** searches names and paths in the current folder, its subfolders, or all scanned locations. Open **Filters** for extension, category, size in bytes, modification date, checked state and recovery-suggestion syntax. Columns can be sorted, resized, reordered, and hidden. The extraction bar includes checked items outside the current view. **Check items** distinguishes the visible viewport, all matching rows, and the entire current folder. Use **Review**, **Export list**, **Transfer**, or **Send to Audit** to act on that selection.
- **Graph** keeps zoom, panning, branch expansion, and manual node positioning. Double-click a folder or use its +/− control to open or close a branch. **Graph…** controls depth, fit, and hidden branches. Select **…** to reveal 47 more entries at a time. Scroll to zoom, drag empty space to pan, drag a node to move it, and right-click a node to add a session note. Gallery loads visible image thumbnails on demand for eligible local files. Recovery suggestions are based on file types. Backup status appears as unavailable until an inventory reconciliation source is connected.
- Click a node to toggle it. Shift-click selects the visible range. Drag a box from empty space to add nodes, or Shift-drag to remove them. Ctrl-drag from empty space pans. Selecting a folder includes its descendants. Deselecting it clears selections below it. Use **Export filing list** when the selection is ready.

## Filing lists and Transfer

Transfer accepts Windows filesystem paths on local disks, removable drives, mounted sync folders, mapped network drives, and direct network shares. Shell-only items such as phone MTP folders and ZIP contents need to be copied or extracted to a filesystem folder first. Cloud files marked online-only need to be downloaded before transfer.

Explorer and Photo Audit export timestamped UTF-8 TSV lists. Current filing lists record the source folder name, creation time, volume serial and directory file index. Entries store relative paths, with an optional relative output path for flattened photo samples. Transfer validates the chosen root and rejects unsafe paths and incomplete lists. Earlier absolute-path lists can still be imported.

**Transfer** opens with the most recently exported list, its source folder, and the last destination. Use **A** to change the source, **B** to import a different list or change the copy method, and **C** to change the destination. Start the copy when the choices are correct.

Each job records SHA-256 verification in its receipt and keeps a history file at the destination. When you import a list again, DriveToolkit skips an entry if an earlier verified copy uses the requested layout and still matches the current source and the recorded hash. Use **B → Check filing list against destination** to check history without copying files. Keep the job folders and their history files to preserve these checks across restarts. A missing or changed previous copy is eligible to be copied into a new job.

## Save and reopen an inventory

Use **Save inventory** and **Open inventory** in Disk Analyzer. The default TXT snapshot includes a completion marker so DriveToolkit can reject an interrupted save. Existing CSV and JSON scan snapshots are supported. Opening a snapshot checks up to 512 existing local file records for size and timestamp differences or missing files. Choose **Refresh from disk** if you need the current view, including new files. Use **Advanced → Scan and snapshots → Export Inventory Package** to create the detailed reports below.

## Photo Audit in the Audit workspace

Explorer and Audit open the current Disk Analyzer scan or saved inventory. In Explorer, browse into a folder. In Audit, use Folder options to focus a subfolder. **Send to Audit** starts photo sampling with the checked Explorer items. The photo folder map displays directories and image files with thumbnails when available. Scroll over a folder to adjust the sampling rate for that layer in 5-point steps. Ctrl+wheel zooms in Photo Audit. **Folder options** can add or remove an extra layer at a selected folder to give its contents a separate sampling depth.

Use **Preview sample** to hide unselected images. **Export photo list** records the same sample, including selected images in branches outside the visible page. In **Folder options**, choose the original folder structure or choose how many folder layers to keep when copying. Zero puts all selected images in one folder. When flattening produces duplicate filenames, DriveToolkit adds a numeric suffix. Open Transfer to copy the exported sample. The JPEG audit registers remain available under **Folder options**.

## PC Retirement

1. Scan the old drive or open its saved inventory. For a scan with several roots, focus one filesystem folder in Explorer.
2. Open **Advanced → PC Retirement · Export AI Review Package**. Start with `AI_Summary.md`. The complete inventory and heuristic suggestions contain real paths, so review them before sharing.
3. Copy `Recovery_Selection.template.tsv` and insert exact relative file paths from the package. Under **Advanced → PC Retirement · Import recovery selection**, review match counts and examples, then save the matched filing list and open Transfer. Pick the destination and confirm the copy there.

Use UTF-8 TSV. Preserve the first line, the `root` line and the last line of the template. Insert each selected file on a row starting with `F`, followed by a tab and the exact, unquoted `relative_path` from the package. Use Windows backslashes. Keep the original until an independent backup check confirms the data you need.

To generate the package from a script, run `DriveToolkit-portable.exe /aireviewto "D:\NewReview" "C:\Source"`. The output directory must be new. Exit code 2 means the export records incomplete scan coverage.

Random sampling creates `Sample-plan.tsv` before copying. Import that file to rerun the same sample. Copies preserve only the primary stream and file creation and modification times. The job receipt and verified history describe the files produced.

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
