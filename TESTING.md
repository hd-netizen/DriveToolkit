# Testing and release gates

The **DriveToolkit portable builds** workflow compiles native x64 and x86 packages and exercises the portable scan and export on synthetic fixtures, including CSV special characters and Unicode filenames. CI artifacts are for validation. It also checks that an existing report file and output directory survive a second export, and that the legacy uninstall argument is rejected. The source guard can be run with `python tests/Test-SafetySurface.py`. Before distributing a release, complete the manual gates below.

For a local build with Visual Studio 2026, Desktop development with C++, and the Windows SDK, run `msbuild windirstat.sln /m /t:windirstat /p:Configuration=Release /p:Platform=x64`. Use Win32 for x86. Copy the resulting executable to a writable directory as DriveToolkit-portable.exe and run `tests/Test-DriveToolkitInventory.ps1 -Executable <path>` in PowerShell.

Run the portable report and audit checks with `g++ -std=c++23 -Wall -Wextra -pedantic tests/ToolkitReportTests.cpp -o toolkit-report-tests && ./toolkit-report-tests`.

Before release, validate startup on clean offline Windows 10 and 11 without extra runtimes. Check normal and elevated scans, multiple roots, NTFS/FAT32/exFAT, Unicode, long paths, files over 4 GB, access-denied directories, junctions, symlinks, hard links and partial scans. Verify reopened snapshots, split exports, redaction, failed writes, cancelled reports, DPI and keyboard navigation. Verify cleanup shortcuts and context verbs are inaccessible.

Exercise repeatable audit seeds, empty and singleton folders, 1% and 100%, eligible counts and population completeness. Future extraction must report missing selected files without substitution. Future transfer tests must include disconnected drives, insufficient capacity, FAT32 size limits, conflicts, interruptions, failed verification and retries.
