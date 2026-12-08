# DriveToolkit

DriveToolkit is a portable Windows disk inventory and data-discovery application based on WinDirStat. It uses the native scanner, treemap, directory tree, file statistics and search.

## Download and run

Open the [portable build checks for the safety-audited PR](https://github.com/hd-netizen/DriveToolkit/pull/1/checks) and use the successful run for the current revision. Under **Artifacts**, choose **DriveToolkit-portable-x64** for 64-bit Windows or **DriveToolkit-portable-x86** for 32-bit Windows. Sign in to GitHub to download, then extract the artifact and the portable ZIP inside it. Run `DriveToolkit-portable.exe` from a writable folder or USB drive. The app stores its settings beside the executable.

See [TESTING.md](TESTING.md) for validation coverage. Use an external destination on a different local volume for raw recovery.

## Workspace

The sidebar opens **Disk Analyzer**, **Explorer**, **Transfer**, **Photo Audit**, and **Reports**. Each workspace shows its main actions. **Advanced** opens settings, scan filters, visualization choices, duplicate and activity views, and snapshot tools. Use **Scan and snapshots** for a multi-drive scan or scan-specific options. Press **Alt+A** for Advanced or **Alt+1** through **Alt+5** to switch workspaces.

- **Disk Analyzer** opens a simple drive or folder picker and shows size and counts alongside a storage map grouped by file category. Use **Advanced → Visualization** for the interactive file treemap and pane layout.
- **Explorer** gives the file tree the full workspace. Use **Find files** to search the current scan.
- **Transfer** opens copy-only raw recovery. Choose the source volume and a different local destination volume in the recovery dialog. Bulk copy and live transfer metrics are planned.
- **Photo Audit** sets up the JPEG sampling workflow. **Reports** exports inventory or opens a saved snapshot.

## Inventory workflow

1. Scan one or more drives or folders. Elevation is optional for protected locations.
2. When the scan settles, choose **Export inventory** in Disk Analyzer or Reports. Choose the row limit and a destination parent folder. DriveToolkit creates a separate output directory.
3. Start with `Summary.txt` and review `Scan_Errors.txt` and `Export_Manifest.json`. Use **Advanced → Scan and snapshots** for separately reopenable CSV/JSON scan snapshots.

For script use, run `DriveToolkit-portable.exe /inventoryto "D:\NewInventory" "C:\Source"` with a destination folder that does not exist. Wait for the process to exit. Code 0 represents a successful export of the enumerated scope. Code 2 represents a completed export with limited scan scope. Code 1 indicates invalid input or failure. This command runs without requesting elevation.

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

Select a drive or folder or use the whole scan, then open **Photo Audit** and select **Set up sampling**. Enter a percentage and optional 64-bit seed. Review the counts before choosing a destination. The app produces population and sample registers, folder statistics, and a methodology JSON.

The module ports Photo Cleaner’s case-insensitive JPEG sampling and chooses independently from each folder. It rounds ties to even, skips singleton folders and samples at most N minus one files from every folder. At 1%, a folder of two can yield one photo. At 100%, every eligible folder still leaves one photo outside the sample. The same folder paths, eligible names, percentage and seed reproduce the selection. This workflow writes audit registers and preserves source photos. Copying selected photos is planned for the verified transfer milestone. See [ROADMAP.md](ROADMAP.md).

## Build and attribution

See [TESTING.md](TESTING.md) and [UPSTREAM.md](UPSTREAM.md) for portable build instructions and the source baseline. DriveToolkit retains the [GPL licence](LICENSE.md) and [upstream credits](CONTRIBUTORS.md). [WinDirStat user guide](https://github.com/windirstat/windirstat/wiki)
