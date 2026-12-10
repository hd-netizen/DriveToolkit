# DriveToolkit architecture

## Inventory and selection

WinDirStat's native window, Finder implementations and CItem tree provide the scan inventory. CWinDirStatModel owns the tree and labels opened snapshots in the workspace. Changing workspaces does not start a scan. Explorer uses virtual list controls for Details, Gallery, and Folder Peek. They share extraction rules with the folder map. A checked folder includes its descendants, and per-path exceptions preserve unchecked children. Browsing focus and native multi-row focus are independent of those rules. Search and Peek process inventory entries in bounded UI batches. Folder sizes and descendant counts come directly from the inventory. Gallery queues thumbnails only when its list requests them and checks live file attributes in the thumbnail worker before reading. Audit can sample the Explorer extraction population and has separate selection controls.

Inventory reports and filing-list exports consume the settled tree on a worker. The report walker retains one frame per depth. Split CSV writers buffer rows, while the largest-file report uses a bounded heap. Exact relative paths within a stated root identify files in the AI Review Package. These identifiers can change when a file moves.

## Interchange

| Format | Use and validation |
| --- | --- |
| Inventory report v1 | Detailed split CSV reports and JSON export manifest. |
| Scan snapshot TXT, CSV or JSON | Reopen the recorded inventory. TXT requires a completion marker. A sample of existing entries can be checked against live paths. |
| Filing list v3 | UTF-8 TSV with folder name, creation time, volume serial and directory file index. Relative F and D rows can specify an output layout. Footer required. Transfer also reads v1 absolute paths and v2 relative lists. |
| Recovery selection v1 | UTF-8 TSV with one declared inventory root, exact relative file rows and a footer. Advance to Transfer after matching against the open inventory and confirming the preview. |
| AI Review Package v1 | Metadata-based suggestions and the complete recorded inventory. Export manifest is the completion marker. |
| Transfer job v1 | Directory name is the job ID. Job.tsv records available filesystem identities and preservation scope. The receipt reports outcomes. The history records the verified primary stream hash and the output layout. |
| Sample plan | Filing list v3 plus an algorithm, seed and percentage record. The completed plan is published before copy begins. |

## Transfer boundary

Transfer pins directory handles and opens source files read-only. Component-aware containment and directory identity checks help detect paths outside an approved root and recursive copies. Drive-letter and UNC paths use the same validation. Junctions and symlinks are excluded from this copy workflow. Cloud files that require a recall must be downloaded separately.

A new file is written under a unique partial name, flushed, read back and compared by SHA-256 before it is renamed without replacement. Cancellation can leave a partial file in the job directory. A verified copy is recorded only after publication. Reuse of prior copies requires the requested output layout and matching source and output digests. The copy mode preserves the primary data stream and file creation and modification times. Alternate streams, ACLs, ownership, extended attributes and other file or directory metadata are outside its guarantee.

The current job files use exclusive creation, completion markers and append-only verified history per job. This preserves portability and allows audit and recovery output to enter the same pipeline. Persistent resume, per-file transactional state, multi-drive assignments and history indexing belong to the next transfer milestone. Evaluate a versioned append journal with atomic checkpoints before adopting SQLite. If recovery or indexed queries require a database, prefer a single portable store with crash-recovery tests.

## Safety surface

Upstream mutating cleanup routes and menu entries remain disconnected. Source checks prevent their reintroduction through common cleanup IDs and filesystem mutation APIs. Recovery writes copies to a separate output location. Neither a successful report nor a completed copy is a disposal decision.
