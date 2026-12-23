## 2.11.22 — Local document-to-Markdown conversion

- Add a Convert to Markdown home module powered by Microsoft MarkItDown: select documents, review, batch convert locally to new UTF-8 Markdown files, and report success/failure individually.
- Bundle and test the offline worker in the Windows portable package; preserve existing source and output files.

## 2.11.21 — Photo Audit and Explorer refinements

- Give Photo Audit one selection percentage and keep single-photo folders and companions together by default.
- Make destination flattening independent of Copy layout and fit folder-only Analysis labels down to 6 pt.
- Add common file-type icons and automatic Peek for photos, PDF first pages, and Word document text.

## 2.11.3 — packaged filing list template

- Remove Export template from the Copy workspace.
- Include a reusable `tool/Filing_List_Template.tsv` with commented examples and a source-root placeholder in every portable ZIP.
- Verify the template and its exact archive path during packaging.

## 2.11.2 — clean copy output and filing list layout

- Consolidate completed verified copy into one Copied-filing-list.tsv, with actual destination layout and SHA-256.
- Isolate job state, retain on failure, clean only reserved generated state after finalization.
- Export editable filing-list template and choose whether to use custom destination-relative paths or preserve/flatten source folders.

## 2.11.1 — size target and actual output preview

- Target MB optimization using up to eight actual candidate compressions, preserving method and other settings.
- Separate full-document temporary preview and Save; show achieved size and unmet targets. Save exact preview bytes.
- Cursor-centred wheel zoom 50–600% of fit, reset, 192 DPI preview with fallback.
- Fix Ghostscript raster JPEG compression option and add target regression tests.

## 2.11.0 — module launcher and advanced PDF

- Four large Home tiles and module-local navigation.
- Dedicated PDF workspace with page preview, separate vector and raster modes and configurable compression.
- QPDF and pinned Ghostscript engines; original preserved and checked output only.

## 2.10.0 — Utilities

- Add an independent Utilities workspace for offline PDF compression and timestamped Downloads packing.
- Package QPDF with pinned upstream checksum; lossless and optional image modes, original preservation and structural checks.
- Preview Downloads moves, preserve prior archives and protected paths, recheck identities, no overwrite, report partial results.
- Add synthetic integration tests and light/dark workspace captures.

## DriveToolkit 2.7.3 — ten first-use usability passes

- 1. First launch: three clear starting actions.
- 2. Navigation: distinguish primary and secondary actions; shorten scan controls.
- 3. File list: fit columns to available width, preserve manual arrangements.
- 4. Search: one-click clear and accurate item count.
- 5. Peek: follow current item immediately; clear stale contents.
- 6. Checked list: explicit return from review, other actions remain available during search.
- 7. Live browse: sorting, refresh, retained state and readable errors.
- 8. Copy: straightforward input buttons, missing-input hints, accurate recovery instructions.
- 9. Audit: direct source selection, clearer preview and multi-root choice.
- 10. Dialogs and progress: safer default choices in both themes, clearer stop and status text.

Combined Windows CI and manual visual/physical validation remain release gates.

## DriveToolkit 2.7.2 — explicit checked list

- Separate ordinary Explorer highlights from the checked list in Details, Photos, Map and Folder Peek.
- Green checkbox states, Checked count, direct Export list and Copy checked actions. Review and explicit bulk-check commands live in the Checked menu.
- Remove fallback from checked-list export to legacy row selection. Keep separate Audit selection and prevent cross-mode undo.
- Add mouse and exact-output regression coverage; correct the dark-mode three-button audit confirmation control ID.

## DriveToolkit 2.7.1 — simplified interface

- Replace the sidebar and duplicate workspace headings with one compact top navigation bar.
- Reduce Analyze to scan/open/browse actions before scanning and a compact source summary afterward.
- Use a vertical From/To/Files form for Copy instead of duplicated cards and controls.
- Keep the conventional Explorer and Peek; reduce the selection footer to Selection, Review and Copy selected. Move secondary actions into Selection.
- Provide click-to-apply filter presets and remove duplicate Peek and graph controls.
- Exercise direct Audit access and simplified control visibility in workspace tests.
- Copy selected files directly into the Copy workspace without a separate export-location dialog; retain explicit export in Selection and preserve copy setup during navigation.

## DriveToolkit 2.7.0 — first-use consolidation

- Surface the native drive chooser and connected drive letters in the empty Analyzer; add a separate metadata-only, asynchronous live browser in Explorer with a focused-folder Peek and explicit transition to a scoped scan.
- Expose AI handoff, random file sampling and recent transfer actions from workspace headers.
- Add Explorer forward navigation, editable in-inventory paths, bookmarks, recent folders and clearer selection terminology; retain one Explorer workspace without tabs.
- Consolidate duplicated AI, random sampling and transfer verification menu entries when direct workspace shortcuts are available.
- Save and reopen named selection baskets with exact path checks, undo the previous selection change and retain recent single-destination transfer jobs.
- Show last transfer outcome, destination capacity at copy confirmation and explicit verification scope.
- Add compact navigation, a revise-sample loop, and live browsing smoke-test coverage.
- Pending: Windows CI, manual Windows/USB validation, direct extraction selection in live mode, multi-root transfer, full job history and remaining UI refinements.

## DriveToolkit 2.6.1 prerelease

- Export a standalone recovery selection template and import AI-selected paths using a saved inventory.
- Document the snapshot-first workflow for reviewing the directory on another computer.

## DriveToolkit 2.6.0 prerelease

- Seal and resume scoped transfer plans. Add capacity checks, pause, progress, independent multi-destination jobs, and reconciliation reports.
- Add configurable recovery classifications, all-file General Audit, and saved-snapshot comparison.
- Load recorded backup states in Explorer, share filters with Graph, and preview small text files on demand.

## DriveToolkit 2.5.1 prerelease

- Open Explorer in virtualized Details with a directory tree, pinned Folder Peek, and persistent layout preferences.
- Retain Graph, add Gallery, and share extraction selection across Explorer views.

## DriveToolkit 2.5.0 prerelease

- Add PC Retirement commands under Advanced for AI Review Package export and recovery selection import.
- Preview matching, unmatched and duplicate rows against the open inventory before handing a filing list to Transfer.

## DriveToolkit 2.4.0

- Add component-aware transfer boundaries, stronger filing-list identity, and layout-aware verified history.
- Save a reproducible plan before sampling copies. Record job identities and disclose metadata preservation limits.
- Label saved inventory data, retain folder-map selection across workspaces, and rename Photo Audit to Audit.

## DriveToolkit 2.2.0

- Publish tested portable x64 builds on GitHub Releases.
- Export root-scoped relative filing lists from Explorer and Photo Audit.
- Add additive, range, and rectangle selection to the folder map.
- Prefill Transfer and verify previously copied files using persistent destination history.

## DriveToolkit 2.1.0

- Default to Flame graph and add cursor-centered zoom to Analyzer and Explorer.
- Save and reopen TXT inventory snapshots with completion checks and a quick check for changed files.
- Add size-ranked folder expansion, larger pages, draggable nodes and notes.
- Add guided A/B/C transfers and a folder-based Photo Audit preview with selectable export depth.
- Hide deleted-file recovery from the workspace.

## DriveToolkit 2.0.0

- Verify each folder and filing-list copy with a SHA-256 read-back before publishing the file.
- Show per-file copy and verification progress and record outcomes in a job receipt.
- Check available destination space before starting each file.
- Generate a filing list of failed individual files for a selective retry.

## DriveToolkit 0.1 development

- Add streaming, split and redacted inventory reports.
- Port seeded per-folder JPEG sampling from Photo Cleaner.
- Add portable Windows CI artifacts and disable destructive cleanup actions in the desktop shell.

## Upstream WinDirStat history

<a name="windirstat-2.10.0"></a>
# WinDirStat 2.10.X (Upcoming)

Enhancements
- Added a download fallback for MSI upgrades when the original installer is missing
- Added a scan command to the Explorer folder background menu
- Added animated zoom to the treemap, sunburst, and flame graph (thanks @harryytm)
- Added recovery confidence ratings and preselected the scanned volume when available
- Added CSV output to standard output (thanks @elsoran)
- Added forced portable mode via `-portable.exe` (thanks @harryytm)
- Added incomplete scan markers to results and reports
- Added native WSL 2 scanning and virtual disk inspection (thanks @yutamago)
- Added scans and cleanup for S3-compatible storage, Azure Blob, and WebDAV
- Added saved cloud storage connections
- Added support for queuing more deletions while one is in progress
- Added Windows Run support for MSI and Store installations
- Improved bulk refresh responsiveness (thanks @djdomi)
- Improved Italian translation (thanks @bovirus)
- Improved NTFS scan, search, duplicate hashing, and export performance
- Improved visualization context menu consistency
- Opened files from elevated sessions through Explorer when desktop permissions allow
- Raised the scan thread limit on systems with over 16 logical processors (thanks @djdomi)
- Reduced memory usage in the scan tree and Largest Files view
- Reduced hard drive seeks when the NTFS master file table is fragmented (thanks @kanevbg)
- Restored optional grouping under `<Files>` in the file tree

Bug Fixes
- Corrected checkbox background colors
- Corrected clipping of file and extension icons
- Corrected completion handling and exit codes for elevated exports
- Corrected CSV imports beyond 255 columns and tightened CSV/JSON tree validation
- Corrected Ctrl-click deselection in graph views
- Corrected dialog clipping at large text sizes (thanks @djdomi)
- Corrected directory filtering and regex-based extension exclusions
- Corrected duplicate detection with cryptographic hashes on Windows 7 and Server 2008 R2
- Corrected File Watcher reporting active monitoring before a directory could be watched
- Corrected forced portable mode falling back to the registry on read-only media
- Corrected scan tree crashes, premature completion while paused, and startup cancellation
- Corrected shell operations continuing after cancellation (thanks @djdomi)
- Corrected stale scan results after emptying the Recycle Bin
- Corrected stale timestamps and filtering after refresh
- Corrected stale toolbar commands after scans
- Corrected dark mode tooltips and font sizing in tooltips and toolbars (thanks @harryytm)
- Prevented concurrent writes while making files sparse
- Protected unscanned and replaced files during deletion and handled read-only files
- Rechecked NTFS metadata and allocation before finalizing recovery
- Restored the last scanned folder and scrolled to the prior drive selection in the picker
- Verified all file streams before hardlink replacement
- Hardened WinGet publishing against command injection

<a name="windirstat-2.9.3"></a>
# WinDirStat 2.9.3

Enhancements
- Improved NTFS direct volume scanning performance
- Reduced memory usage in File Watcher
- Reduced memory allocations during file enumeration and path filtering

Bug Fixes
- Corrected list column alignment when scrolling horizontally

<a name="windirstat-2.9.2"></a>
# WinDirStat 2.9.2

Enhancements
- Added deleted file recovery for FAT12, FAT16, and FAT32 volumes
- Added original filename and path detection for Recycle Bin recovery
- Improved duplicate view responsiveness for large duplicate groups
- Improved progress reporting and cancellation when creating sparse files (thanks @harryytm)
- Improved General settings page layout (thanks @harryytm)
- Improved Storage Analytics translations across supported languages

Bug Fixes
- Corrected list column widths and order not being restored after restart
- Corrected window and column settings not being saved before administrator restart
- Corrected column resizing ignoring disabled autosizing or revealing hidden columns
- Corrected sorting and navigation with hidden or reordered columns
- Corrected tooltip rendering and dialog column widths after font changes
- Corrected filtering tooltips retaining outdated examples after changing regex mode
- Corrected pane visibility and resizing across window layouts
- Corrected menu, checkbox, and radio button scaling with the font size setting
- Corrected an assertion when rendering very small squarified treemap regions
- Corrected refresh crashes and preserved matching search results after refreshing items
- Corrected directory regular expressions losing escape sequences
- Corrected crashes when loading malformed settings or CSV/JSON reports
- Corrected treemap height slider labels and settings persistence
- Corrected NTFS scans skipping valid files after encountering damaged records
- Corrected MSI upgrades across installation languages

Miscellaneous
- Changed application license to GPL v3 or later

<a name="windirstat-2.9.0"></a>
# WinDirStat 2.9.0

Enhancements
- Added selection of multiple individual folders (thanks @djdomi)
- Added scanning support for MTP portable devices
- Added volume / free space stats for administrative share drive paths
- Added size proportion tooltips showing percentages of the total scan and parent folder
- Added configurable font / toolbar scaling with Windows text size support
- Added support for an arbitrary number of custom cleanups
- Added greater-than / less-than comparisons for file size and age exclusions
- Added style presets for treemap visualization
- Added cancellation support while loading NTFS MFT records
- Added optional sparse hashing for duplicate detection in files over 64 MiB
- Added live path filtering with regular expressions in File Watcher
- Added search filters for size ranges, item type, and owner (thanks @djdomi)
- Added size totals for search results
- Added option to display seconds in timestamps
- Added deleted file recovery for NTFS and exFAT volumes
- Added free / unknown space labels to sunburst and flame graphs
- Added option to exclude Dropbox "ignored" files and folders (thanks @djdomi)
- Added Arabic translation (thanks @Alhlhli, @harryytm)
- Added Hindi translation for the application and installer
- Improved hardlink processing performance and memory usage
- Improved scanning, tree update, and file watcher performance through batched updates
- Improved duplicate file and largest file tracking performance using incremental updates
- Improved memory usage and responsiveness in Permissions and Storage Analytics views
- Reduced memory usage for large scans and tree views
- Improved visualization backgrounds and placeholders to match light and dark modes
- Improved Advanced settings page layout (thanks @harryytm)
- Improved legacy Windows OS compatibility when using modern build tools
- Improved Simplified Chinese translation (thanks @wcxu21)
- Improved Traditional Chinese (Hong Kong) translation (thanks @harryytm)
- Improved Italian translation (thanks @bovirus)
- Improved translation grammar and keyboard mnemonics across supported languages
- Migrated the UI framework from MFC to native Win32/GDI (reduced executable size)

Bug Fixes
- Corrected hardlink deduplication overwriting files for multiple selected hash groups
- Corrected hardlink size accounting and references after refreshing or removing files
- Corrected size proportion sorting with Pacman animation size modes
- Corrected inflated sizes for WSL pseudo-files accessed through network shares
- Corrected clipped comparison controls in filtering settings (thanks @harryytm)
- Corrected progress dialog flickering during text updates
- Corrected toolbar buttons displaying unrelated tooltip text
- Corrected a crash when requesting administrator elevation
- Corrected lost scan settings after administrator restart
- Corrected crashes on custom cleanup errors
- Corrected scan completion stalls during memory cleanup
- Corrected Remove Empty Folders potentially removing reparse point targets
- Corrected folder counts and zoom state after removing multi-root scan targets
- Corrected invalid attributes being lost when loading CSV/JSON results
- Corrected WinGet upgrades for MSI installations using non-English locales
- Corrected language IDs and text encoding in localized MSI installers
- Corrected opening properties for "This PC" items (thanks @harryytm)
- Corrected directory enumeration in recursive user-defined cleanups
- Corrected directory modification timestamps being overwritten during parallel scans
- Corrected potential race condition when releasing MFT indexes during scan cancellation
- Corrected unresponsive drives blocking drive selection and elevated drive mapping
- Corrected extensions pane remaining collapsed when restored
- Corrected folder expansion during active scans
- Corrected indentation for deeply nested directories
- Corrected Permissions view actions to resolve items in the current scan
- Corrected pending File Watcher operations being released before cancellation completes
- Corrected NTFS file references losing their sequence numbers
- Corrected shadow copy menu when running without administrator privileges
- Restored support for volume path formats (thanks @harryytm)

<a name="windirstat-2.8.0"></a>
# WinDirStat 2.8.0

Enhancements
- Added flame graph as an alternative visualization view (thanks @P403n1x87)
- Added sunburst graph as an alternative visualization view
- Added Hilbert and Moore treemap visualization layouts
- Added additional window layouts
- Added per-user Explorer context menu registration
- Added configurable process CPU and I/O priority
- Added absolute/relative percentage display modes
- Added confirmation prompt for potentially destructive actions
- Added list-header column choosers
- Added File Watcher toolbar controls
- Added cancellable file hashing progress (thanks @harryytm)
- Added folder frames color customization and draw threshold (thanks @harryytm)
- Improved populating large message box lists (thanks @harryytm)
- Improved File Watcher defaults and autoscroll behavior (thanks @harryytm)
- Improved percentage progress messages
- Improved message box dialog performance for massive lists (thanks @harryytm)
- Improved logical/physical size menu item generalization
- Improved font refresh behavior after settings changes
- Improved remote volume scanning performance using smaller buffers
- Modernized locale string retrieval functions (thanks @harryytm)

Bug Fixes
- Corrected archive compatibility issues
- Corrected indeterminate progress dialog repainting
- Corrected layout view type identifiers (thanks @harryytm)
- Corrected menu mnemonic conflicts across translations
- Corrected OLE dependency on context menu
- Corrected optional pane resizing across window layouts
- Corrected shell context menu clipboard operations
- Corrected some argument passing issues
- Corrected time accounting when scan is paused
- Corrected keyboard focus navigation between data panes
- Restored the option to hide the visualization pane

<a name="windirstat-2.7.0"></a>
# WinDirStat 2.7.0

Enhancements
- Added Storage Analytics and cost optimization view
- Added permissions scanning and export capabilities
- Added window layout chooser for the main panes
- Added tools to remove empty folders and change folder dates to last change
- Added folder frames option to treemap visualization
- Added multilingual support for MSI installer
- Added file deletion warning before profile deletions
- Added profile deletion progress tracking
- Added xxHash (XXH3) as a selectable file hashing algorithm
- Added option to group unregistered file extensions
- Added shortcut to launch Microsoft Storage Settings
- Added extension search on double-click in extension list (thanks @harryytm)
- Added selected items count and statistics to status bar (thanks @harryytm)
- Added UTF-8 BOM support for CSV/JSON files
- Improved column width autosizing performance in list and tree views
- Improved progress control rendering and layout behavior
- Improved multi-file operations and multi-selection properties dialog
- Improved CSV/JSON loading performance using buffered reads
- Improved tab spacing in light mode
- Improved Italian translation (thanks @bovirus)

Bug Fixes
- Corrected accelerated scanning on Linux-created NTFS file systems
- Corrected potential crash when scanning root network shares
- Corrected potential shutdown hang or delay after a scan completes
- Corrected potential scan cancellation hang when worker thread is blocked
- Corrected progress bar behavior dropping from 100% back to 99% at scan completion
- Corrected layout alignment and spacing in setting dialogs
- Corrected localization language fallback logic regression (thanks @harryytm)
- Corrected various other minor issues

Miscellaneous
- Added MSIX bundle publishing support in WinGet
- Updated build script to default to the beta configuration after a short delay

<a name="windirstat-2.6.2"></a>
# WinDirStat 2.6.2

Enhancements
- Improved extension-checking performance during scan
- Improved icon-loading behavior to skip downloads for offline files
- Improved window flashing using non-interactive command line options
- Improved numeric display precision for percentages and sizes
- Improved security by preventing DLL sideloading
- Improved file select and document icons
- Improved Simplified Chinese translation
- Improved treemap rendering on low color depth Remote Desktop

Bug Fixes
- Corrected compression options not showing for a folder-based scan
- Corrected potential crash in file watcher component
- Corrected potential copy/paste path handling in the Select Drives dialog
- Corrected potential COM initialization to occur on the UI thread
- Corrected potential hang for unresponsive drive mappings

<a name="windirstat-2.6.1"></a>
# WinDirStat 2.6.1

Enhancements
- Improved gear, pause, filter, and refresh icon rendering
- Improved icon lookups on latent networks
- Improved treemap rendering performance

Bug Fixes
- Corrected some glyphs not rendering on Windows 7
- Corrected potential compressed size detection issue 
- Corrected potential reparse point enumeration issues
- Corrected file-based exclusions context menu option
- Corrected potential race condition during icon rendering
- Corrected minor handle leak in drive selection dialog
- Corrected potential crash when excluding reserved files
- Corrected Windows Store manifest generation issues
- Addressed folders not appearing in search results

<a name="windirstat-2.6.0"></a>
# WinDirStat 2.6.0

Enhancements
- Improved treemap navigation, zooming, and context-menu behavior
- Improved FileTreeView keyboard navigation and scroll-to-selection behavior
- Improved selection handling when sorting file-tree results
- Improved Select Drives dialog layout and local-drive display
- Added double-click scan behavior in the Select Drives dialog
- Added include filters and file age filtering
- Added filter exclusion context-menu actions
- Added pruning for previous-folder history
- Added larger toolbar icon support and runtime-generated toolbar icons
- Added Settings button to toolbar
- Improved toolbar rendering with Unicode glyph support
- Added selectable file hash algorithms
- Increased size and percentage display precision
- Changed subtree percentage display to size proportion terminology
- Added JSON support for saving/loading scan results and duplicate lists
- Expanded cleanup and system-tool handling
- Improved localization resources and multiple language updates
- Added installer option to add WinDirStat to the system PATH, disabled by default
- Removed OLE dependency to allow execution on Server Core
- Various performance, memory, and internal refactoring improvements

Bug Fixes
- Corrected custom folder icon resolution failures
- Corrected extension column autosizing issues
- Corrected extension calculations after refresh
- Correct legacy uninstall registry key removal
- Addressed selection regressions in owner-data tree/list handling
- Corrected drive handling when volume names or trailing slashes are missing
- Corrected cloud-duplication-detection warning behavior
- Corrected clipboard memory handling

Miscellaneous
- Added Microsoft Store MSIX packaging support
- Added Chocolatey release publishing automation
- Microsoft Windows Server Core now supported
- Microsoft Windows 7 supported again
- Microsoft Windows Server 2008 R2 supported again

## Breaking Changes
- Command line options for saving and loading have changed (see Wiki)

<a name="windirstat-2.5.0"></a>
# WinDirStat 2.5.0

Enhancements
- Added dark mode
- Added direct NTFS MFT scanning option
- Added hardlink tracking
- Added progress dialogs for long-running operations
- Added ability to search scan results
- Added ability to auto-search from extensions menu
- Added ability to move files
- Added ability to compute and display file hashes
- Added ability to save duplicate files to CSV file
- Added elevation eligibility detection and prompting
- Added new keyboard shortcuts
- Added previous folder tracking history
- Added option to launch programs and features applet
- Added option to optimize virtual hard disk files
- Added command line scanning options
- Added dism analyze option
- Added option to toggle Explorer context menu within application
- Added automatic copying of drive mapping when launched as admin
- Enhanced DPI awareness
- Changed sizes to use binary prefixes
- Changed treemap ability to show logical or physical sizes
- Changed file scan output to be sorted by path
- Changed column autosize to respect header width
- Changed volume display to show free, total, and percentages
- Changed compression option to recurse directories
- Changed CSV file output to be sorted by path
- Improved command-line parsing for target directory
- Improved delete and empty folder interface behaviors
- Improved various translations
- Added Swedish translation
- Added Japanese translation
- Added Turkish translation
- Various performance enhancements

Bug Fixes
- Corrected icon caching issues that could result in freezing
- Corrected exclusion case sensitivity selection for filtering
- Corrected extension colorization not working on file load
- Corrected highlight offset when not zoomed
- Corrected Explorer selection in treemap view
- Corrected potential crash when exiting program
- Corrected last-sibling node rendering
- Various other minor bug fixes

Miscellaneous
- Microsoft Windows 7 no longer supported
- Microsoft Windows Server 2008 R2 no longer supported
- ARM 32-Bit builds no longer supported
- CSV files created with previous versions will not be loadable

<a name="windirstat-2.2.2"></a>
# WinDirStat 2.2.2

## Enhancements
- Traditional Chinese language support (thanks @harryytm)
- Korean language updates (thanks @VenusGirl)
- Gray out user defined submenu if none are present
- Basic support for scanning \\\\?\\Volume{GUID} formatted paths
- Fallback deletion for hiberfil.sys 
- Various performance enhancements

## Bug Fixes
- Corrected hash entry inconsistencies in duplicate viewer
- Corrected tallying of physical sizes in duplicate viewer
- Corrected treemap zoomed view hit detection and highlighting
- Corrected treemap custom grid color not being applied

<a name="windirstat-2.2.1"></a>
# WinDirStat 2.2.1

## Enhancements
* Added "Largest Files" tab to the interface
* Increased the number of colorized extensions in TreeMap
* Added file extension information to duplicate list
* Numerous duplicate detection performance improvements
* Performance improvements when refreshing selected items
* Added Korean language support (thanks @VenusGirl)
* Added cleanup option to disable hibernate (hiberfil.sys)
* Added additional metadata to MSI installer
* Modified chocolatey installer to allow internalization
* Allow production / beta to update each other
* Improved legacy installer cleanup logic

## Bug Fixes
* Fixed missing overlays on some icons (e.g. .lnk files)
* Right-aligned numerical data in columns
* Allow WinDirStat.exe to accept folder as command line argument
* Addressed numerous potential hanging / crashing scenarios
* Addressed copy / paste not always working
* Addressed hiding toolbar and status bar setting persistence

<a name="windirstat-2.1.1"></a>
# WinDirStat 2.1.1

## Enhancements
* Ability to exclude folders by path
* Ability to exclude files by name
* Ability to exclude files by minimum file size
* Scans now stop quicker when requested during duplicate scan
* Slightly reduced executable size
* Better Norwegian translations (thanks @TilKenneth)
* Improved keyboard navigation on the file deletion dialog box
* Cleanup option to empty folder
* Improved file deletion progress indicator
* Display free space percentage next to volume label
* Other translation improvements (thanks @EricPossato, @tferrerm)
  
## Bug Fixes
* Addressed not being able to scan CSC directory
* Addressed not being able to scan SUBST'd drives
* Addressed save/load files on Windows Server 2016 not working
* Addressed hover over treemap not showing filename properly
* Addressed not being able to scan in some Acronis folders

<a name="windirstat-2.0.3"></a>
# WinDirStat 2.0.3

## Enhancements
* Added status pane space usage summation for selected items
* Added attribute display character for sparse file (Z)

## Bug Fixes
* Addressed MSI installer not cleaning up old version properly
* Addressed potential hang when rendering tree icons
* Addressed behavior when calculating size for docker images
* Addressed size format not displaying after setting change 
* Addressed Norwegian language loading Dutch language
* Addressed Portuguese mistranslation (thanks @PedroBittarBarao)
* Addressed various typos in code comments (thanks @NathanBaulch)

<a name="windirstat-2.0.1"></a>
# WinDirStat 2.0.1

## Enhancements
* Multiple item selection
* Scanning performance enhancements
* Duplicate file finder based on file hashes
* Native 64-bit build now available
* Native ARM build now available
* Switched to MSI-based installer
* Menu shortcuts for popular native cleanup utilities
* Portable settings mode using WinDirStat.ini file
* Export scan results to CSV file
* Compress files using transparent compression capabilities
* Context menu option to display full Explorer context menu
* Context menu option to launch PowerShell
* Right-click explorer menu
* Toolbar icons enhanced
* Long file names are now supported
* Option to relaunch with elevated credentials
* Utilize backup / restore privileges to scan inaccessible files
* Pacman drawing enhancements
* Resolution scaling improvements
* Reparse point scanning exclusions
* Per-drive scanning multithreading
* Column to display file owner
* Column to distinguish logical versus physical allocation
* Built-in alternate language translations
* Shell menu entry (legacy menu only)
* Numerous bug fixes
    
## Breaking Changes / Removed Features
* Non-default settings from 1.x will have to be set again
* Removed Files pseudo folder
* Removed option to email owner
* Removed help files


## 2.7.4 — screenshot-driven polish
- Prioritize the main file list at compact widths; hide the folder tree below 780 logical pixels and Peek below 560 without changing saved preferences.
- Improve graph connector contrast in both themes and reserve more room for Peek summaries.
- Default new installations to the space-filling treemap; preserve existing visualization preferences.
- Outline Copy fields and highlight the next required action.

- Add page zoom, open-current-PDF action, compact settings spacing and real vector/raster/preview integration checks.
