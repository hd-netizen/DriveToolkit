"""Guard DriveToolkit production code against reintroducing file deletion or replacement."""
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1] / "windirstat"
forbidden = re.compile(
    r"\b(?:DeleteFile[AW]?|RemoveDirectory[AW]?|SHEmptyRecycleBin[AW]?|"
    r"FileDispositionInfo(?:Ex)?|MOVEFILE_REPLACE_EXISTING|"
    r"TRUNCATE_EXISTING|CREATE_ALWAYS|FILE_FLAG_DELETE_ON_CLOSE|FO_DELETE|FO_MOVE|ReplaceIfExists)\b"
    r"|->(?:DeleteItems|MoveItems|RunUserDefinedCleanup)\s*\("
    r"|\b(?:std::filesystem|fs)::remove(?:_all)?\s*\(|\b__NR_unlinkat\b|\brm\s+-[rf]"
)
cleanup_command = re.compile(r"\b(?:ID_CLEANUP_|ID_USERDEFINEDCLEANUP)[A-Z0-9_]+\b")
failures = []
for path in root.rglob("*"):
    if path.suffix not in {".cpp", ".h", ".rc"}:
        continue
    for line_number, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
        # Only the identity-checked, exclusively created PDF scratch cleanup is permitted.
        if path.name == "PdfTools.h" and line.strip() == "SetFileInformationByHandle(file.value,FileDispositionInfo,&disposition,sizeof(disposition)); // PDF_OWNED_SCRATCH_ONLY":
            continue
        if path.name == "TransferFiles.cpp" and line.strip() == "return SetFileInformationByHandle(file,FileDispositionInfo,&disposition,sizeof(disposition))!=FALSE; // COPY_OWNED_STATE_ONLY":
            continue
        if path.name == "TransferFiles.cpp" and line.strip() == "rename->ReplaceIfExists = approvedReplacement ? TRUE : FALSE; // VERIFIED_DESTINATION_REPLACEMENT_ONLY":
            continue
        if path.name == "UtilityTools.h" and line.strip() == "rename->ReplaceIfExists = FALSE;":
            continue
        if match := forbidden.search(line) or (path.name != "resource.h" and cleanup_command.search(line)):
            failures.append(f"{path.relative_to(root)}:{line_number}: {match.group()}")

if failures:
    raise SystemExit("\n".join(failures))
print("No unapproved file deletion, shell move or overwrite primitives found in production source.")
