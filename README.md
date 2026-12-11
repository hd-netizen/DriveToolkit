# DriveToolkit

DriveToolkit is a portable Windows app for scanning drives and folders, choosing files to keep, and copying them with SHA-256 verification. It is based on WinDirStat.

## Download

Download **DriveToolkit-portable-x64.zip** from [GitHub Releases](https://github.com/hd-netizen/DriveToolkit/releases). Extract the ZIP to a writable folder and run `DriveToolkit-portable.exe`.

## Scan, select, and copy

1. **Scan** a drive or folder, or open a saved scan. Save the inventory if you want to review it later.
2. **Select** files and folders in Explorer. Click a row to see it in Folder Peek. Tick its checkbox to include it in the filing list, then export the list as a TSV.
3. **Copy** by importing the filing list and choosing the original source folder and a destination. DriveToolkit creates a copy job and records verification results in a receipt.

## Sample photos

Use the photo sampling view to preview thumbnails and choose a sample by folder layer. Export a filing list that keeps the original layout, retains a chosen number of folder layers, flattens the selection into one folder, or groups it using a pattern such as `Albums/{year}/{month}`. Use **Preview paths** to check the destination layout before exporting. Import that list when you are ready to copy.

See [Architecture](ARCHITECTURE.md) for file formats and [Testing](TESTING.md) for validation. DriveToolkit builds from `windirstat.sln` with Visual Studio. See [Upstream](UPSTREAM.md) for WinDirStat attribution and [License](LICENSE.md) for GPL terms.
