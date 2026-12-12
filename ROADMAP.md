# DriveToolkit roadmap

The 2.6 prerelease series ships earlier Explorer work alongside the staged recovery, transfer, audit, and snapshot improvements. The version stays on the 2.6 line while these workflows are verified together. The stable release remains gated by TESTING.md.

| Proposal stage | Capability delivered | Work still open |
| --- | --- | --- |
| 2.4 technical consolidation | Component-aware containment, root validation, layout-aware verification history, retained partials, fixed sampling plans, saved inventory labels, and safety tests. | Physical media, OneDrive and restricted-share coverage. |
| 2.5 PC Retirement | AI Review Package, configurable metadata rules, relative recovery selection preview, per-entry read-only live metadata checks and Transfer handoff. | Physical offline-drive coverage and a preview of stored permissions and alternate streams. |
| 2.6 Transfer | Sealed plans, same-job restart, reconnect by identity, pause/cancel, estimates, per-attempt receipts and retries, reconciliation, and the same filing list copied to several destinations. | Physical reconnect validation, automatic partitioning across destinations, and indexed history at very large scale. |
| 2.7 General Audit | All-file random and systematic samples, count and percentage, folder/date/extension/custom strata, singleton and 100% support, and published population, sample and transfer handoff. | The audit package references the separate Transfer receipt. Automatic receipt collection and larger audit benchmarks remain open. |
| 2.8 Explorer | Details, Graph, Gallery, Folder Peek, shared extraction, column and pane settings, scoped filters, recorded backup states and on-demand text and image previews. | PDF previews, creation-date filtering when the inventory stores those timestamps, and higher DPI and hardware validation. |
| 2.9 Comparison and discovery | Offline TXT snapshot comparison, backup reconciliation and reporting, backup filters and configurable recovery discovery. | Hash-aware rename detection and broader discovery. |
| 3.0 stable release | Automated Windows x64 prereleases and screenshot artifacts. | Manual Windows 10/11, DPI and physical-media gates, plus larger performance baselines in TESTING.md. |

Explorer was delivered early in 2.5.1. Phase 1 covers Details, the folder tree, pinning, and extraction. Phase 2 covers filters, configurable columns, Summary, and keyboard browsing. Phase 3 covers Structure, Gallery, Graph and the first content preview. TESTING.md records which checks are exercised automatically.


## 2.7 usability consolidation (no Explorer tabs)

First pass: direct drive selection, workflow shortcuts, Explorer forward navigation, terminology and last-job access. Remaining work: direct extraction selection in live mode; safe multi-root transfer, complete job registry beyond recent single-destination jobs, richer preflight dashboard and retry controls; inline audit workspace rather than the current revisable dialog; global tasks and non-blocking notifications. Keep existing formats and safety checks. Promote a formal stable release only after validation gates are evidenced.


## v2.7.3 first-use polish
Ten targeted UI passes completed in source. Preserve four workspaces, no Explorer tabs, checked-only export, conventional details and Folder Peek. Pending combined CI and manual runtime review.


## 2.10.0 Utilities
Initial local PDF compression and Downloads packing implemented; batch PDFs, visual PDF fidelity testing, and configurable organization/undo are potential later extensions. Windows CI and physical validation remain release gates.
