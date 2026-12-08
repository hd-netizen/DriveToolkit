# DriveToolkit architecture

The native shell uses WinDirStat’s CMainFrame, directory tree, file tabs, treemap and saved layout. CWinDirStatModel owns the shared CItem inventory. The scan engine selects a Finder implementation. CsvLoader keeps the upstream reopenable CSV/JSON snapshot format.

ToolkitReports.cpp consumes the settled tree on a progress worker and emits the report package. Its iterative traversal keeps one frame per depth and uses scanner metadata. Export holds one summary entry per distinct extension and a bounded heap for the 1,000 largest files. Photo sampling sorts the direct JPEGs in one folder at a time. ReportSupport.h contains the platform-independent CSV, part writer and sampling logic.

The workspace sidebar exposes the everyday inventory, recovery and photo audit flows. The Advanced popup groups the remaining scan, diagnostics, visualization and settings commands. Built-in mutating cleanup commands are disconnected from menus, hotkeys and command routes. Reuse the existing appearance and DPI infrastructure when adding the next module.

For transfer, use immutable selected-file records with source path, size, modified time, relative destination and job state. A filesystem boundary verifies containment, media identity and output integrity. Persist conflict, failure and verification state in the queue. Audit and discovery should both feed this queue.
