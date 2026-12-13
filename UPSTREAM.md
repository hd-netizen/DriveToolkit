# Upstream

DriveToolkit is based on WinDirStat 2.10.1, upstream commit `01186c90a19c39d842d0bc0a5e47697e6b38d451` and tag `beta/v2.10.1/2026-12-05`. The repository preserves the original history, licence terms and attribution. [Upstream source](https://github.com/windirstat/windirstat/tree/01186c90a19c39d842d0bc0a5e47697e6b38d451)

Set the tracking remote in a clone with `git remote add upstream https://github.com/windirstat/windirstat.git`. Review upstream changes on a feature branch and repeat inventory and safety checks after integrating them.

Downstream changes add portable packaging, isolated preferences, the inventory package and a native port of the provided Photo Cleaner sampling rules. Version 2.0 adds destination read-back verification, transfer receipts and per-file progress. The native scanner and upstream snapshot format remain in use. Destructive cleanup command routes are disabled in the app shell.

The simplified desktop workspace separates scanning, Explorer selection and verified copy. Photo samples can include custom destination folders in the exported plan.

Version 2.8 adds a connected-drive overview, timestamped scan snapshots, saved-inventory Explorer, scoped audit samples and verified copy with sparse-folder flattening.

- 2.9 adds a folder outline, header selection, checked-only review and paired sample previews. New installations use standard scanning and light mode.

- 2.9.1 restores the folder node diagram, adds contextual status summaries and keeps the transfer plan and progress in one window.

- 2.11.4 limits idle refreshes, builds preview trees directly from paths, aggregates folder counts once per folder, and refines launcher and tab colours.
- 2.11.5 freezes saved scan and snapshot filing list formats, decouples TXT headers from display settings and ships both templates.
- 2.11.6 supersedes the draft TXT layout with a seven-column scan TSV, restores counts from the tree and retains legacy input.
- 2.11.7 adds offline extension categories and direct and recursive inventory counts, retaining the compact scan reader.
- 2.11.8 limits the saved scan to factual metadata. Existing reports retain their independent classification logic.
- 2.11.9 streams ordinary filing lists, simplifies source selection, verifies PDF page counts and adds local page assembly with bundled QPDF.
