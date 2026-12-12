# DriveToolkit architecture

## Inventory and selection

WinDirStat's native window, Finder implementations and CItem tree provide the scan inventory. CWinDirStatModel owns the tree and labels opened snapshots in the workspace. Changing workspaces does not start a scan. Explorer uses virtual list controls for Details, Gallery, and Folder Peek. They share extraction rules with the folder map. A checked folder includes its descendants, and per-path exceptions preserve unchecked children. Browsing focus and native multi-row focus are independent of those rules. Search and Peek process inventory entries in bounded UI batches. Folder sizes and descendant counts come directly from the inventory. Gallery queues thumbnails only when its list requests them and checks live file attributes in the thumbnail worker before reading. Audit can sample the Explorer extraction population and has separate selection controls.

Inventory reports and filing-list exports consume the settled tree on a worker. The report walker retains one frame per depth. Split CSV writers buffer rows, while the largest-file report uses a bounded heap. Exact relative paths within a stated root identify files in the AI Review Package. These identifiers can change when a file moves.

## Interchange

| Format | Use and validation |
| --- | --- |
| Inventory report v1 | Detailed split CSV reports and JSON export manifest. |
| Saved scan TSV v2 (frozen) | Retain the seven-column v1 reader. Extension and Category are derived from the filename. Direct and recursive counts are derived from the tree. Exact 13-column header in tool/Saved_Scan_Template.tsv. UTF-8, tabs, parent before child, first row is root, required DriveToolkit Scan End. Types D/F/Drive/Computer/Free/Unknown. Bytes and DiskBytes are decimal, blank disk means unknown. ModifiedUTC uses UTC seconds. Flags use RHSACEOZ and @ for reparse, optional pipe-delimited storage labels. Status is complete, partial, missing, not-started, cancelled, enumeration-error or connection-error. |
| Snapshot filing list v1 TSV (frozen) | See tool/Filing_List_Template.tsv. Absolute root, F/D rows with relative source and optional relative target, mandatory end marker. |
| Legacy scan imports | Reopen the recorded inventory. TXT requires a completion marker. A sample of existing entries can be checked against live paths. |
| Filing list v3 | UTF-8 TSV with folder name, creation time, volume serial and directory file index. Relative F and D rows can specify an output layout. Footer required. Transfer also reads v1 absolute paths and v2 relative lists. |
| Recovery selection v1 | UTF-8 TSV with one declared inventory root, exact relative file rows and a footer. Advance to Transfer after matching against the open inventory and confirming the preview. |
| AI Review Package v1 | Metadata-based suggestions and the complete recorded inventory. Export manifest is the completion marker. |
| Transfer job v2 | The job directory is the ID. Job.tsv binds the source, destination and job identities to the SHA-256 of a complete relative plan. The job lock serializes attempts. Each attempt writes a new receipt and history. Legacy jobs and lists remain readable. |
| General Audit package v1 | Split CSV population, sample and strata, complete manifest with method and seed, and a relative filing list for Transfer. |
| Snapshot comparison v1 | Relative path and before/after size and modification metadata, with a completed manifest and scope limitations. |
| Backup reconciliation CSV | Each selected file receives a recorded verification outcome and the report ends with a completion record. Explorer can display these recorded states. |
| Recovery rules v1 | Bounded UTF-8 TSV of field, pattern and reason for extending AI Review suggestions. |
| Sample plan | Filing list v3 plus an algorithm, seed and percentage record. The completed plan is published before copy begins. |

## Transfer boundary

Transfer pins directory handles and opens source files read-only. Component-aware containment and directory identity checks help detect paths outside an approved root and recursive copies. Drive-letter and UNC paths use the same validation. Junctions and symlinks are excluded from this copy workflow. Cloud files that require a recall must be downloaded separately.

A new file is written under a unique partial name, flushed, read back and compared by SHA-256 before it is renamed without replacement. Cancellation can leave a partial file in the job directory. A verified copy is recorded only after publication. Reuse of prior copies requires the requested output layout and matching source and output digests. The copy mode preserves the primary data stream and file creation and modification times. Alternate streams, ACLs, ownership, extended attributes and other file or directory metadata are outside its guarantee.

A sealed relative plan is reused on resume. Every existing final output is rehashed before it is accepted. This covers interruption after a file is published and before the history is written. A mismatched output is reported and preserved. Attempts create exclusive receipt and history files and leave partial files for inspection. An interrupted plan has no sealed job metadata and cannot be resumed. This design uses portable files and requires no database. Partitioning a selection across drive capacities and integrated job indexing remain separate work.

## Safety surface

Upstream mutating cleanup routes and menu entries remain disconnected. Source checks prevent their reintroduction through common cleanup IDs and filesystem mutation APIs. Recovery writes copies to a separate output location. Neither a successful report nor a completed copy is a disposal decision.


## Local utilities
`UtilityTools.h` is independent of the inventory engine. QPDF is bundled from a pinned, SHA-256 checked official archive in `tools/qpdf/bin`; invoke it with an absolute executable path and no shell. Output is streamed to an exclusively created `.partial` file, checked and renamed without replacement. Downloads uses the Windows Known Folder API; plan first, then verify each source identity and rename by handle into a newly created folder on the same volume. This is the only new user-confirmed relocation operation; it is not part of scanning or transfer. No delete or overwrite primitives are introduced. Skipped, failed and cancelled items are reported; no automatic rollback.


## PDF workspace
Separate QPDF structural optimization from Ghostscript pdfwrite and pdfimage devices. Both run as external console programs with absolute paths, no shell, cancellation and no replacement of original files. Preview PNG and page count captured through a bounded pipe and copied into a GDI+ bitmap. Page preview is at 96 DPI, independent of output DPI. No network access at runtime. Ghostscript SAFER mode is enabled; rewriting is not equivalent to lossless preservation of PDF interactive features. Exact upstream binary/source provenance recorded in package.


## Copy finalization
New UI jobs reserve `.DriveToolkit-state` and `Copied-filing-list.tsv` at job root. All plan/receipt/lock/history/retry/partial artifacts stay in the state directory. A checked final manifest is published without replacement before cleanup; source and copy contents are untouched. Cleanup is limited to known generated filenames inside the pinned state directory and checks file identities, links and attributes. No recursive deletion. Incomplete jobs retain state; legacy root-level state is preserved. Final manifests are read as prior verification history, and actual output bytes are rehashed before deduplication. The copied list is a receipt, not an input selection template.
