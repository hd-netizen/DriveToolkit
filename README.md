# DriveToolkit 2.7.3

DriveToolkit is a portable Windows disk inventory and data-discovery application based on WinDirStat. It uses the native scanner, treemap, directory tree, file statistics and search.

## Download and run

Open [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases) and download **DriveToolkit-portable-x64.zip** under **Assets**. Extract the ZIP and run `DriveToolkit-portable.exe` from a writable folder or USB drive. The ZIP contains the executable, an INI settings file, a transfer log, and this README. The INI records the latest copy summary and points to its detailed verification history in the destination job folder. The log records transfers and destination checks, including errors that occur before a job folder is created.

See [TESTING.md](TESTING.md) for validation coverage. Use an external destination on a different local volume for raw recovery.

## Workspace

On first launch, Analyzer lists connected drive letters. **Scan drive or folder** opens the native drive/folder chooser, including capacity information; **Open saved scan** reopens a recorded inventory. Explorer starts in **Live browse** when no scan is open. The view selector or **Browse files** on the empty Analyze screen also opens the live browser. It lists direct filesystem entries asynchronously, with Folder Peek and path navigation, without reading file contents or scanning descendants. Choose **Scan folder** to calculate recursive sizes, search descendants or create a transfer selection. The live view is deliberately read-only and does not change the stored inventory or checked selection. **AI review** exposes inventory export, selection template/import and a copyable analysis prompt. Transfer has **Copy history** shortcuts and Audit has direct **Random files** access. These shortcuts preserve the original copy and sampling safeguards. Explorer Back/Forward keeps navigation history within the current inventory. Click the breadcrumb for bookmarks and recent folders, or press Ctrl+L in a file list to enter a path within the open scan. Recent locations and bookmarks are stored locally in portable settings. Use **Checked → Save checked list** to save a named `.dtbasket` file and **Open selection basket** to restore it against the same inventory root. Saved folder entries include current inventory descendants; review before copying. Ctrl+Z undoes the last extraction selection change. No Explorer tabs are introduced. The top workspace bar replaces the sidebar and leaves more room for browsing. The audit preview lets you revise settings without discarding the seed and parameters; verified-copy confirmation reports destination free space when available.

The sidebar opens **Disk Analyzer**, **Explorer**, **Transfer**, and **Audit**. Press **Alt+A** for Advanced or **Alt+1** through **Alt+4** to switch workspaces. Use **Advanced → Scan and snapshots** to open a saved scan or configure a multi-drive scan.

- **Disk Analyzer** opens the Flame graph by default on a fresh setup. Scroll to zoom around the pointer and use Shift+wheel to scroll vertically. **View layout** also offers the file treemap, category map, sunburst, and pane arrangement.
- **Explorer** opens in Details. Browse with the folder tree, breadcrumbs, double-click, or Enter. Click or use the arrow keys to focus an item and update Folder Peek. Click its checkbox or press Space to include it for extraction. Ctrl and Shift build a row selection that you can check together. Checked folders include their descendants, and folders with exceptions show a mixed checkbox. Details, Graph, Gallery, and Peek share the same extraction selection.
- **Folder Peek** shows the focused folder’s contents, a compact structure, or a metadata summary. Its back and parent buttons browse independently. Pin keeps the current Peek location while you use the main list. A focused file shows inventory metadata. **Preview text** explicitly reads up to 64 KiB of an eligible UTF-8 or UTF-16 LE text file. **Preview image** uses the thumbnail cache for eligible local image files. Drag the panel dividers to resize or use **Folders** and **Peek** to hide either side. Panel sizes and visibility are restored on restart.
- **Search** searches names and paths in the current folder, its subfolders, or all scanned locations. Open **Filters** for extension, category, size in bytes, modification date, checked state, parent-folder path, recovery suggestions, and backup status. Columns can be sorted, resized, reordered, and hidden. The extraction bar includes checked items outside the current view. **Select files** distinguishes the visible viewport, all matching rows, and the entire current folder. Use **Review**, **Export list**, **Transfer**, or **Send to Audit** to act on that selection.
- **Graph** keeps zoom, panning, branch expansion, and manual node positioning. Double-click a folder or use its +/− control to open or close a branch. **Graph…** controls depth, fit, and hidden branches. Select **…** to reveal 47 more entries at a time. Scroll to zoom, drag empty space to pan, drag a node to move it, and right-click a node to add a session note. Gallery loads visible image thumbnails on demand for eligible local files. Recovery suggestions are based on file types. Use **Advanced → Explorer · Load backup status report** to show recorded outcomes in the Backup column and search with `backup:verified`, `backup:changed`, `backup:missing`, `backup:failed`, or `backup:mixed`.
- Click a node to focus it. Ctrl-click toggles its extraction checkbox state. Shift-click checks the visible range. Drag a box from empty space to add nodes, or Shift-drag to remove them. Ctrl-drag from empty space pans. Selecting a folder includes its descendants. Deselecting it clears selections below it. Use **Export filing list** when the selection is ready.

## Filing lists and Transfer

Transfer accepts Windows filesystem paths on local disks, removable drives, mounted sync folders, mapped network drives, and direct network shares. Shell-only items such as phone MTP folders and ZIP contents need to be copied or extracted to a filesystem folder first. Cloud files marked online-only need to be downloaded before transfer.

Explorer and Audit export UTF-8 TSV filing lists. Current filing lists record the source folder name, creation time, volume serial and directory file index. Entries store relative paths, with an optional relative output path for flattened photo samples. Transfer validates the chosen root and rejects unsafe paths and incomplete lists. Earlier absolute-path lists can still be imported.

**Transfer** opens with the most recently exported list, its source folder, and the last destination. Use **Choose source**, **Choose files** and **Choose destination** to configure the job. **Copy history** gives access to the last saved job, up to 15 recent single-destination jobs, backup verification, the transfer log and destination folder. Stored job records retain the source and destination; resumption still validates source and destination identity. Start the copy when the choices are correct.

Each job records SHA-256 verification in its receipt and keeps its history at the destination. Scoped jobs save a fixed plan and check estimated space before copying. **Pause** holds the job at its next checkpoint. Cancel, reopen DriveToolkit, select the source and destination, and use **Copy method → Resume a saved transfer job** to finish a saved plan. DriveToolkit rechecks existing files in that job and reports conflicting output. Keep the job directory, plan, and receipt with the backup. Resume requires the original source and destination identities. Older absolute-path lists still work for a single run.

Use **Copy method → Export backup reconciliation report** to verify a filing list against the matching paths at the destination and prior job history. The CSV identifies verified, missing, changed, and failed files. Load the completed report into Explorer to filter on these recorded results. Use **Copy method → Copy the filing list to several destinations** to give each selected destination its own copy job and receipt. Every destination receives the same filing list.

When you import a list again, DriveToolkit skips a file if an earlier verified copy uses the requested layout and still matches the current source and recorded hash. A missing or changed earlier copy is eligible for a new job.

## Save and reopen an inventory

Use **Save scan** and **Open saved scan** in Disk Analyzer. The default TXT snapshot includes a completion marker so DriveToolkit can reject an interrupted save. Existing CSV and JSON scan snapshots are supported. Opening a snapshot checks up to 512 existing local file records for size and timestamp differences or missing files. Choose **Refresh from disk** if you need the current view, including new files. Use **Advanced → Scan and snapshots → Export Inventory Package** to create the detailed reports below. **Advanced → Compare with a saved snapshot** compares the current folder inventory with a complete TXT baseline and records newly listed, previously listed, and metadata-changed paths. Inventory comparisons describe the recorded scope and metadata.

## Photo Audit in the Audit workspace

Explorer and Audit open the current Disk Analyzer scan or saved inventory. In Explorer, browse into a folder. In Audit, use Folder options to focus a subfolder. **Send to Audit** starts photo sampling with the checked Explorer items. The photo folder map displays directories and image files with thumbnails when available. Scroll over a folder to adjust the sampling rate for that layer in 5-point steps. Ctrl+wheel zooms in Photo Audit. **Folder actions** can add or remove an extra layer at a selected folder to give its contents a separate sampling depth.

Use **Preview sample** to hide unselected images. **Export photo list** records the same sample, including selected images in branches outside the visible page. In **Folder actions**, choose the original folder structure or choose how many folder layers to keep when copying. Zero puts all selected images in one folder. When flattening produces duplicate filenames, DriveToolkit adds a numeric suffix. Open Transfer to copy the exported sample. The JPEG audit registers remain available under **Folder actions**.

## General Audit

Open **Audit → Random files**. Choose a fixed count or percentage and either random or systematic selection. Apply the sample size to the entire population or separately to each parent folder, modification year, file extension, or custom relative-folder group. Enter a seed to repeat the sampling. General Audit supports singleton groups and includes all eligible files at 100%.

The preview reports population and sample counts and representative paths. The export saves the population, selected rows, stratum totals, seed, parameters, and the exact sample as a filing list. Open it in Transfer to verify the copied files and keep the transfer receipt with the audit package.

## Review an inventory on another computer

1. On the source computer, scan the whole drive or folder you want to review. In Disk Analyzer, choose **Save scan**. The default TXT snapshot includes the recorded directory tree and file metadata. Choose CSV if the analysis tool expects a CSV extension.
2. Send the snapshot to the analysis computer. It contains filenames, paths, sizes and modification times. File contents stay on the source computer. If the scan covered several roots, make one selection per root.
3. Ask the analysis tool to return a UTF-8 recovery selection TSV. Optionally use **Advanced → Export recovery selection template** to supply the exact root and format. Keep the header, root line and footer below, with literal tabs as separators. Every `F` row must use a file path from the snapshot relative to the selected root.
4. On the source computer, keep the same inventory open or reopen it. Use **Advanced → Import recovery selection**. Review the inventory matches and live metadata differences, then save the matched filing list and open **Transfer** to copy it.

For a source folder of `D:\Old PC`, a recovery selection could contain:

```tsv
DriveToolkit Recovery Selection v1
root	D:\Old PC
F	Documents\Tax\2024.pdf
F	Photos\Family\IMG_0001.jpg
DriveToolkit Recovery Selection End
```

You can ask the analysis tool to “Review this inventory for files worth keeping under my criteria. Return a DriveToolkit Recovery Selection v1 TSV. Keep the template’s root unchanged. Use the exact spelling of files listed in the snapshot, one relative path per `F` row. Leave directory rows and uncertain or invented paths out of the TSV.” Review any uncertain choices separately.

The importer checks the returned paths against the open inventory and creates the transfer-ready filing list with the source folder’s identity. The **PC Retirement · Export optional review reports** command adds heuristic suggestions, summaries, and split tables for workflows that need them.

Use **Advanced → PC Retirement · Choose classification rules** to add your own suggestions. Save a UTF-8 text file with the header `DriveToolkit Recovery Rules v1` and up to 128 tab-separated rules. Each row has a field, pattern, and reason. The fields are `extension` for an exact extension, `filename` for a filename substring, and `folder` for a relative parent-path substring. Matching ignores letter case. Rules add review suggestions based on inventory metadata.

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

The specialized JPEG register in **Audit → Folder options** keeps Photo Cleaner’s round-to-even behavior. It skips singleton folders and leaves at least one photo outside the sample per folder. Use General Audit when the whole population or singletons must be eligible.

## Build and attribution

See [TESTING.md](TESTING.md) and [UPSTREAM.md](UPSTREAM.md) for portable build instructions and the source baseline. DriveToolkit retains the [GPL licence](LICENSE.md) and [upstream credits](CONTRIBUTORS.md). [WinDirStat user guide](https://github.com/windirstat/windirstat/wiki)


### Copy selected files
Tick the required files in Explore and click **Copy checked**. DriveToolkit prepares the file list locally next to its portable log in `DriveToolkit-Selections`, then opens Copy with the source and selection filled in. No intermediate export folder dialog is required. This folder contains filenames and paths, not file contents; retain it if you need to reuse the selection. Explicit export remains available from the Selection menu. The normal verified-copy confirmation and safety checks still apply.


### Highlight versus check
A blue highlighted row is only the current browsing selection (including Ctrl/Shift row selection). Only ticked boxes enter Export list and Copy checked. A ticked folder includes all descendants; a dash indicates a partial check. Space toggles only the focused checkbox. Use Checked → Check highlighted rows for deliberate bulk checking. The graphical Explorer and Peek Structure have independent checkboxes and a right-click check action; clicking a node body only focuses it. Photo Audit retains its separate sampling rules. Live files have no export checkboxes until a scoped scan is made.


### First-time browsing
The empty Analyze screen offers Scan drive or folder, Browse files, and Open saved scan with their purposes. Explorer fits default columns to its available width; Columns → Fit columns automatically restores that behaviour after manual changes. Clear the search using the × beside it. Folder Peek follows the current item without retaining stale contents from a previous focus.


### First-use refinements (v2.7.3)
Use F5 in Live files to refresh the focused pane, or in a saved scan to refresh only the displayed inventory. Sort live folders by name, size or modified date. The checked-list review has an explicit Back to files action. Copy displays the next missing input, then a review step with verification. Audit offers Choose source when no scan is open; after scanning, Random files opens sample setup. Dark confirmation dialogs honor the same default choice as light mode.
