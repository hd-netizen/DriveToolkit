# DriveToolkit

DriveToolkit is a portable Windows app for scanning drives and folders, choosing files to keep, and copying them with SHA-256 verification. It is based on WinDirStat.

## Download

Download **DriveToolkit-portable-x64.zip** from [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases). Extract the ZIP to a writable folder and run `DriveToolkit-portable.exe`.

## Scan, select, and copy

1. **Start** shows connected drives, their capacity and free space. Choose a drive or folder to scan, or open an existing inventory.
2. **Analysis** shows the scanned root. A completed scan is saved in Downloads with a timestamp.
3. **Explorer** reviews the saved inventory. Click a row to peek inside. Tick a checkbox to include it in the filing list. You can check several highlighted rows together, review the checked files, and export a TSV.
4. **Copy** opens the last filing list. Confirm the source and destination. Choose all listed files or a random percentage, then review the proposed paths. Keep the folders or flatten folders containing at most one or three selected files. DriveToolkit copies into a new job folder and verifies the files with SHA-256.

**Audit** creates a filing list from a sample. Choose a folder in the inventory, select random or systematic sampling, and optionally filter by extension. Open the exported list in Copy. **Photo sampling** opens the folder-layer sampler with thumbnail and destination previews, including custom year/month folders.

See [Architecture](ARCHITECTURE.md) for file formats and [Testing](TESTING.md) for validation. DriveToolkit builds from `windirstat.sln` with Visual Studio. See [Upstream](UPSTREAM.md) for WinDirStat attribution and [License](LICENSE.md) for GPL terms.
