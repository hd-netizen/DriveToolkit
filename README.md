# DriveToolkit

DriveToolkit is a portable Windows app for scanning drives and folders, choosing files to keep, and copying them with SHA-256 verification. It is based on WinDirStat.

## Download

Download **DriveToolkit-portable-x64.zip** from [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases). Extract the ZIP to a writable folder and run `DriveToolkit-portable.exe`.

## Scan, select, and copy

1. **Start** shows connected drives, their capacity and free space. New installations use light mode and standard scanning. Choose a drive or folder to scan, or open an existing inventory.
2. **Analysis** opens every folder level and shows up to 100 subfolders per parent. Counts include files hidden from this view. A completed scan is saved in Downloads with a timestamp.
3. **Explorer** reviews the saved inventory. Click a row to peek inside. Tick a checkbox to include it in the filing list. Tick **Name** to check the current list. **Review checked** shows your selection in its original folders. Export the list as a TSV.
4. **Copy** opens the last filing list. Confirm the source and destination. Choose all listed files or a random percentage, then review the proposed paths. Keep the folders or flatten folders containing at most one or three selected files. Review the file count, known size and available space. Start copy creates a new job folder. The same window tracks SHA-256 verification, elapsed time and estimated finish.

**Audit** creates a filing list from a sample. Choose a folder in the inventory, select random or systematic sampling, and optionally filter by extension. Compare the file counts and sizes before and after sampling, then export the sample to Copy. **Photo sampling** opens the folder-layer sampler with thumbnail and destination previews, including custom year/month folders.

See [Architecture](ARCHITECTURE.md) for file formats and [Testing](TESTING.md) for validation. DriveToolkit builds from `windirstat.sln` with Visual Studio. See [Upstream](UPSTREAM.md) for WinDirStat attribution and [License](LICENSE.md) for GPL terms.
