Saved_Scan_Template.tsv

Open this fictional inventory in Start. Keep the header and DriveToolkit Scan End.
Use UTF-8 and actual tabs. Put the root first, then parents before their children.
D = directory, F = file. Bytes is file length. DiskBytes is allocated space.
ModifiedUTC records UTC time. Flags identify Windows attributes and special
storage types. Check Status for missing data. Edit the filing list to choose files.

Direct counts cover immediate children. Total counts include all descendants.
Sum only F rows for file totals. Category is inferred from the extension.
The scan includes no document text or image content.

Filing_List_Template.tsv

1. Make a copy of the template and edit it as UTF-8 tab-separated text.
2. Replace the source-root placeholder with the actual absolute source folder.
3. Add file (F) or directory (D) rows. Optional third column specifies the desired destination-relative path, including the filename for F rows.
4. Preserve the header and end marker. Commented examples do not select files.
5. In Drive Analysis > Copy, import the edited TSV and choose Use filing list layout or Keep source folders.
