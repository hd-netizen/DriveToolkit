# Testing and release gates

## Automated Windows checks

The portable workflow builds native x64 and tests reconciliation, resumption with the same sealed plan, changed output, edited plans, independent multi-destination jobs, bounded text previews, local filesystem copies, UNC transfers when the runner can provide SMB, traversal rejection, recursive destinations, case-insensitive output conflicts, layout-aware history, changed backups, cancellation during read-back, saved sample replay and recovery selection validation. The inventory and workspace smoke checks exercise synthetic Unicode data, empty and reopened inventories, AI Review export with custom rules, Photo Audit settings and previews, snapshot comparison, standalone recovery template export from a reopened inventory, and navigation. The Explorer smoke test checks the default Details layout, independent pane visibility, pinned keyboard browsing, exact filing-list exports, list search across 2,048 synthetic entries, deep Unicode paths, explicit text and image previews, Graph and Gallery. It captures the full and compact app in light and dark modes. The workspace artifact includes the previous Graph-first build for comparison when its baseline artifact is available.

Use Visual Studio 2026 with Desktop development with C++ and the Windows SDK.

```powershell
msbuild windirstat.sln /m /t:windirstat /p:Configuration=Release /p:Platform=x64
./tests/Test-Recovery.ps1 -BuildOnly -Platform x64
./intermediate/recovery-tests/x64/RecoveryTests.exe --output-safety <new-disposable-folder>
./tests/Test-DriveToolkitInventory.ps1 -Executable <portable-executable>
./tests/Test-WorkspaceLayout.ps1 -Executable <portable-executable> -PreviewDirectory <directory>
```

Run the production source guard with `python tests/Test-SafetySurface.py`. The portable report helper tests can be run with `g++ -std=c++23 -Wall -Wextra -pedantic tests/ToolkitReportTests.cpp -o toolkit-report-tests`.

## Performance baseline

The Windows workflow by default uses 100,000 empty files in folders of 1,000 entries. It publishes the total wall time and observed peak working set for scanning and saving a TXT snapshot and for scanning and exporting an AI Review Package. The second run can benefit from the filesystem cache. Use the workflow dispatch size input for one million or five million records where the runner permits. These measurements do not isolate scanner time from report generation. The workspace artifact adds a small fixture measurement for opening a saved inventory, search, switching to Graph with capture, and process memory. The safety test logs a 64 MiB fixture for copy with read-back, reconciliation, and history loading. The SMB fixture is loopback on the hosted runner.

## Remaining manual gates

Keep publishing passing builds as prereleases. Before declaring a stable release, validate on clean Windows 10 and 11 systems and physical USB and SD media. Test disconnect and reconnection, NTFS, FAT32, exFAT, OneDrive hydrated and online-only files, restricted SMB shares, long paths, Unicode, access-denied directories, junctions, symlinks and hard links. Exercise keyboard navigation and verify controls at 100%, 125%, 150% and 200% DPI, in light and dark, and in small and large windows. The runner's screenshot check does not substitute for those visual checks.

Use synthetic data to measure scan, load, export, graph, search, memory, transfer and history throughput before major optimization. Run at 100,000 and 1,000,000 records, then 5,000,000 where the environment permits. Record fixture size, hardware and enabled options with results. Physical media throughput, large interactive inventories and an end-to-end backup reconciliation test remain open.


## 2.7 first-use gate

Exercise the empty Analyzer, native drive chooser, direct AI review menu, clipboard prompt, Random files action, Recent job action and Explorer Back/Forward. Confirm that no operation starts without the intended source and that the selection basket remains unchanged when navigating. Validate the actual screenshots at compact and regular widths. No Explorer tabs are required. CI-only builds are prereleases until the manual Windows 10/11 and physical removable-storage gates pass.

Validate live browsing with no inventory, a connected drive, empty folder, permission error, rapid focus changes, independent Peek, explicit scoped scanning, and switching to and from an open saved inventory. Folder sizes are unknown until scanning. No live navigation may modify the saved extraction selection or read file contents automatically.


## 2.7.1 simplification

Check that the four workspace buttons are aligned in a single top row; no permanent sidebar, duplicated heading, or Explorer file tabs. Verify empty and populated Analyzer actions, From/To/Files copy form, direct random sampling, compact Explorer footer with hidden secondary buttons, and both light and dark mode. Review screenshots for actual readability before stable promotion.


## Checked-list invariant (2.7.2)

Single click and Ctrl/Shift row highlighting must never change check state. Click a checkbox, then uncheck it, and verify both Export list and Copy checked enable/disable accordingly. Check folders with Space, highlight a different row, and verify exact exported file membership. Test partial folder checks, direct export and copy handoff, Graph and Peek checkboxes, and unchanged selections during view switching. The dark Audit preview uses Yes/No/Cancel (left button 1064 for Yes), unlike the two-button Yes/No dialog.


## v2.7.3 ten-pass first-use review
Validate fresh Analyze and Audit, toolbar visibility and spacing, fitted columns and manual overrides, search clear and count, Peek changes, checked-only export, live sort and F5, missing copy inputs, Audit source and preview, and default actions in both themes. Existing exact-output, network, non-destructive transfer and compact-layout tests remain mandatory. Review captured screenshots at actual DPI. Do not label manual or visual tests passed merely because a build succeeds.


### 2.7.4 visual follow-up
Review new light/dark screenshots against v2.7.3. Check compact Explorer pane widths, restoration when enlarged, connector visibility, fresh treemap default and Copy field boundaries. Existing checked-only export regression tests remain required. Manual visual approval is separate from automated CI.


## v2.10.0 Utilities gates
Windows CI downloads and verifies the official QPDF archive hash, runs its executable, compresses a synthetic PDF through the production helper, and tests Downloads packing using a disposable folder (never the actual user Downloads). Verify unchanged original, smaller output, previous archives, locked/changed and late-arriving items, existing target refusal, hierarchy, and both theme screenshots. Manually review representative signed, form-heavy, annotated, scanned, already-compressed and malformed PDFs; structural check is not a visual fidelity guarantee. Test on physical Windows 10 and redirected Downloads configurations. No stable promotion until validation.


## v2.11.0 PDF gates
The CI gate runs QPDF lossless plus Ghostscript vector/raster compression of a synthetic PDF and renders original and output pages. Validate both themes of Home, compact PDF controls and navigation. Structural/page-count checks are not visual equivalence tests; manually compare photo-heavy reports, CAD drawings, mixed-page-size PDFs, annotations/layers, forms and colour. Verify Windows 10 x64 and large files. Verify bundled upstream license and source availability prior to stable release.


## 2.11.1
Check target mode for achievable and impossible sizes, bounded trial count, exact preview/save bytes, cancellation, no original mutation, scratch cleanup and identity checks, and light/dark compact target control. Test wheel anchor and comparison at 50%, fit, 200% and 600%. Verify the corrected Ghostscript JPEG spelling and real raster output. Manual large-photo report quality review remains required.


## 2.11.2 copy layout/finalization
Test empty commented template, optional destination path, ignore/adopt preview and execution, case conflicts, traversal, source preservation, final manifest and verified deduplication, cancellation and successful resume. Confirm only data and manifest remain after clean completion. Verify no cleanup of legacy mixed records, unknown/linked state files or source files; manual Windows 10 and USB gates remain.


## 2.11.3
Verify Copy no longer exposes Export template, the release ZIP includes `tool/Filing_List_Template.tsv`, and examples are commented. Edit the root and rows in a copy of the template, then import with either layout choice. Existing copy finalization tests remain required.

## Photo Audit, Copy layout and Analysis refinements

- Open Photo Audit and confirm that selection percentage is the only sampling setting shown before opening Advanced settings. Use synthetic matching photo pairs and sidecars; verify singleton inclusion and all-or-none companion membership in the exported filing list.
- For both Copy layouts, compare the destination preview with flattening off, at most one selected file and at most three. Switching layouts must retain the threshold. The source preview must not change.
- On Analysis, verify that directories appear but individual files do not, file counts still include hidden files, and folder names only draw within the available space. Check a small window, a large window and high DPI. Review the native app, not just successful compilation.
- In saved-inventory Explorer, click a photo, a PDF, and a Word DOCX in turn. Check the image, first PDF page, and bounded Word text in Peek. Quickly change files during loading; stale results must not replace the current selection. Previewing must not change checkboxes or source files.
