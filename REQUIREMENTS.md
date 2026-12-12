# DriveToolkit requirements

DriveToolkit is a portable native Windows disk inventory, recovery and audit toolkit. Target Windows 10 and 11 on x64. Revisit x86 if needed and practical. Default workflows work offline without installation, compulsory elevation, registration or telemetry.

| Module | Requirements |
| --- | --- |
| Dashboard and shell | Unified navigation, keyboard and context actions, appearance modes, DPI support, saved layout and adjustable panes and columns. |
| Disk Analyzer | Reuse the scanner, directory tree, treemap and file statistics. Support multiple roots, search, cancellation, saved inventories, Unicode, long paths, large files, inaccessible folders, reparse points and hard links. |
| File Explorer | Browse, filter and select from the shared inventory. |
| Report and Export | Highest priority. Complete UTF-8 inventories, escaped CSV, JSON manifests, optional hashes, configurable splits, redacted sharing exports and reopenable scan snapshots. |
| Transfer | Preview capacity and destination constraints. Preserve hierarchy and metadata, verify copies, handle conflicts, pause, resume, retry and report errors. Preserve source files. |
| Audit | Preview and sample inventory, folders, searches or file lists. Support simple, fixed, percentage, stratified, systematic, date and filtered sampling. Record population, method, seed, parameters, selection and extraction results. |
| Duplicate Finder | Staged size and hash checks, full SHA-256 verification, groups, exports and verified copy. Exclude hard-link aliases from reclaimable-space estimates. |
| Discovery and PC Retirement | Reviewable metadata heuristics, a complete recorded inventory package, safe external selection import and backup reconciliation. Retain original storage until independently verified. |
| Snapshots | Offline comparisons for additions, removals, modifications, growth and backups. Label heuristic matches and use hashes where available. |
| Settings | Portable configuration and persistent layout preferences. |

Support large drives with asynchronous scanning, background operations, streaming output, bounded resource usage and clear failure reporting. Apply the prerelease and stable release gates in TESTING.md. ROADMAP.md tracks delivery against these requirements.

| PDF compression | Local QPDF engine, lossless default, explicit lossy choice, new output only, validation, cancellation and size comparison. |
| Downloads packing | Explicit preview and confirmation, dated local folder, no replacement, same-volume identity-checked rename of top-level entries, skipped and failed items reported. |

PDF workspace: module launcher; left page preview, page navigation and dimensions; right mode, DPI, monochrome DPI, image encoding/quality, colour and flattening; compare original and output, preserve source and validate new PDF. Do not claim digital signature preservation after rewriting.

Completed copy jobs should contain copied data and a single verified copied-file manifest. Preserve interrupted job state, refuse unsafe cleanup, and support optional destination-relative filing paths with explicit adopt/ignore choice.
