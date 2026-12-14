// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pch.h"
#include "ToolkitReports.h"
#include "TransferFiles.h"
#include "ReportSupport.h"
#include "Finder.h"
#include "Filtering.h"
#include "ProgressDlg.h"
#include "CsvLoader.h"

#include <map>
#include <queue>
#include <stdexcept>

namespace DriveToolkit
{
namespace
{
std::string Utf8(std::wstring_view value)
{
    if (value.empty()) return {};
    const auto length = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) throw std::runtime_error("Could not encode a name.");
    std::string buffer(size, '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, value.data(), length, buffer.data(), size, nullptr, nullptr) != size)
        throw std::runtime_error("Could not encode a name.");
    return buffer;
}

std::string Timestamp(const FILETIME time)
{
    SYSTEMTIME utc{};
    if ((time.dwLowDateTime == 0 && time.dwHighDateTime == 0) || !FileTimeToSystemTime(&time, &utc))
        return {};
    return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z", utc.wYear, utc.wMonth,
        utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds);
}

std::string Now()
{
    FILETIME time{};
    GetSystemTimeAsFileTime(&time);
    return Timestamp(time);
}

std::filesystem::path CreateOutputDirectory(const std::wstring& destination)
{
    const auto path = Finder::MakeLongPathCompatible(std::filesystem::absolute(destination).wstring());
    if (!CreateDirectoryW(path.c_str(), nullptr))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category());
    return path;
}

void WriteText(const std::filesystem::path& path, std::string_view text)
{
    std::ofstream stream;
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.open(path, std::ios::binary | std::ios::noreplace);
    stream << text;
    stream.close();
}

// A final manifest is the completion marker. Interrupted writes only leave the pending name.
void PublishManifest(const std::filesystem::path& directory, const wchar_t* name, std::string_view text)
{
    const auto pending = directory / L"Manifest.pending";
    WriteText(pending, text);
    if (!MoveFileW(pending.c_str(), (directory / name).c_str()))
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category());
}

bool Cancelled(const CProgressDlg* progress)
{
    return progress != nullptr && progress->IsCancelled();
}

bool IsDirectory(const CItem& item)
{
    return item.IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY);
}

bool IsInventoryEntry(const CItem& item)
{
    return item.IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY, IT_FILE);
}

const char* Exclusion(const CItem& item)
{
    if (!item.SupportsFilesystemApis() || item.IsTypeOrFlag(ITF_WSL)) return "unsupported-source";
    if (item.GetAttributes() != INVALID_FILE_ATTRIBUTES &&
        (item.GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return "reparse-point";
    return nullptr;
}

bool IsVirtualEntry(const CItem& item)
{
    return !IsInventoryEntry(item) && !item.IsTypeOrFlag(IT_MYCOMPUTER);
}

// Depth-first walk over the settled scan tree, with one frame per depth. Prune virtual
// accounting nodes and links so their descendants cannot inflate the inventory.
bool Walk(const CItem& root, CProgressDlg* progress, const auto& visit)
{
    struct Frame
    {
        const CItem* item;
        size_t next = 0;
        bool visited = false;
    };
    std::vector<Frame> pending{ { &root } };
    while (!pending.empty())
    {
        if (Cancelled(progress)) return false;
        auto& frame = pending.back();
        const auto& item = *frame.item;
        if (!frame.visited)
        {
            frame.visited = true;
            if (IsVirtualEntry(item) || !visit(item, pending.size() - 1) || item.IsLeaf())
            {
                pending.pop_back();
                continue;
            }
        }
        const auto& children = item.GetChildren();
        if (frame.next == children.size()) pending.pop_back();
        else pending.push_back({ children[frame.next++] });
    }
    return !Cancelled(progress);
}

const char* Outcome(ScanOutcome outcome)
{
    switch (outcome)
    {
        case ScanOutcome::NotStarted: return "not-started";
        case ScanOutcome::Complete: return "enumerated";
        case ScanOutcome::Partial: return "partial";
        case ScanOutcome::Cancelled: return "cancelled";
        case ScanOutcome::Missing: return "missing";
        case ScanOutcome::ConnectionError: return "connection-error";
        case ScanOutcome::EnumerationError: return "enumeration-error";
    }
    return "unknown";
}

const char* Category(std::wstring_view ext)
{
    using namespace std::literals;
    static constexpr std::array photos{ L".jpg"sv, L".jpeg"sv, L".png"sv, L".heic"sv, L".tif"sv, L".tiff"sv, L".raw"sv, L".dng"sv, L".webp"sv };
    static constexpr std::array media{ L".mp4"sv, L".mov"sv, L".avi"sv, L".mkv"sv, L".wav"sv, L".flac"sv, L".mp3"sv };
    static constexpr std::array documents{ L".doc"sv, L".docx"sv, L".pdf"sv, L".txt"sv, L".rtf"sv, L".odt"sv, L".pptx"sv, L".md"sv };
    static constexpr std::array records{ L".xls"sv, L".xlsx"sv, L".csv"sv, L".ods"sv, L".qbw"sv, L".ofx"sv, L".vcf"sv };
    static constexpr std::array archives{ L".7z"sv, L".zip"sv, L".rar"sv, L".tar"sv, L".gz"sv, L".bak"sv, L".vhd"sv, L".vhdx"sv };
    static constexpr std::array data{ L".db"sv, L".sqlite"sv, L".mdb"sv, L".accdb"sv, L".pst"sv, L".ost"sv, L".mbox"sv, L".eml"sv };
    static constexpr std::array cad{ L".dwg"sv, L".dxf"sv, L".step"sv, L".stp"sv, L".sldprt"sv };
    static constexpr std::array source{ L".cpp"sv, L".c"sv, L".h"sv, L".py"sv, L".js"sv, L".ts"sv, L".cs"sv, L".java"sv, L".rs"sv, L".go"sv };
    if (std::ranges::contains(photos, ext)) return "photo";
    if (std::ranges::contains(media, ext)) return "media";
    if (std::ranges::contains(documents, ext)) return "document";
    if (std::ranges::contains(records, ext)) return "records";
    if (std::ranges::contains(archives, ext)) return "archive-or-backup";
    if (std::ranges::contains(data, ext)) return "database-or-mail";
    if (std::ranges::contains(cad, ext)) return "cad";
    if (std::ranges::contains(source, ext)) return "source-code";
    return "other";
}

struct ReviewRule
{
    enum class Field { Extension, Filename, Folder };
    Field field;
    std::wstring pattern;
    std::string reason;
};

std::vector<ReviewRule> ReadReviewRules()
{
    const auto& path = COptions::ReviewRulesPath.Obj();
    if (path.empty()) return {};
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("The configured recovery rules could not be opened.");
    std::string line;
    const auto read = [&]
    {
        if (!std::getline(input, line)) return false;
        if (line.ends_with('\r')) line.pop_back();
        if (line.size() > 4096) throw std::runtime_error("A recovery rule is longer than 4,096 bytes.");
        return true;
    };
    if (!read()) throw std::runtime_error("The recovery rules file is empty.");
    if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
    if (line != "DriveToolkit Recovery Rules v1") throw std::runtime_error("The recovery rules header is invalid.");
    std::vector<ReviewRule> rules;
    while (read())
    {
        if (line.empty() || line.starts_with('#')) continue;
        const auto first = line.find('\t');
        const auto second = first == line.npos ? line.npos : line.find('\t', first + 1);
        if (first == line.npos || second == line.npos || second == first + 1 || second + 1 == line.size() ||
            line.find('\t', second + 1) != line.npos || rules.size() == 128)
            throw std::runtime_error("Expected up to 128 recovery rules with a field, pattern and reason.");
        const auto fieldName = std::string_view(line).substr(0, first);
        ReviewRule::Field field;
        if (fieldName == "extension") field = ReviewRule::Field::Extension;
        else if (fieldName == "filename") field = ReviewRule::Field::Filename;
        else if (fieldName == "folder") field = ReviewRule::Field::Folder;
        else throw std::runtime_error("Unknown recovery rule field. Use extension, filename or folder.");
        auto pattern = MakeLower(Localization::ConvertToWideString(line.substr(first + 1, second - first - 1)));
        if (pattern.empty()) throw std::runtime_error("A recovery rule has an empty or invalid pattern.");
        if (field == ReviewRule::Field::Extension && !pattern.starts_with(L'.')) pattern.insert(pattern.begin(), L'.');
        rules.push_back({field, std::move(pattern), line.substr(second + 1)});
    }
    if (input.bad()) throw std::runtime_error("Could not read the recovery rules.");
    return rules;
}

std::string ReviewReasons(const CItem& item, std::string_view category, std::wstring_view relative,
    std::uint64_t now, std::span<const ReviewRule> rules, std::wstring_view extension)
{
    std::string reasons;
    const auto append = [&](std::string_view reason)
    {
        if (!reasons.empty()) reasons += " | ";
        reasons += reason;
    };
    const auto name = MakeLower(item.GetName());
    const auto context = MakeLower(std::wstring(relative));
    if (category != "other") append(std::string("extension category: ") + std::string(category));
    if (name.contains(L"invoice") || name.contains(L"contract") || name.contains(L"tax"))
        append("record-like filename");
    if (name.contains(L"backup") || name.contains(L"archive") || context.contains(L"\\backup\\"))
        append("backup or archive indicator");
    if (context.starts_with(L"users\\") || context.contains(L"\\users\\") ||
        context.starts_with(L"documents\\") || context.contains(L"\\documents\\") ||
        context.starts_with(L"desktop\\") || context.contains(L"\\desktop\\"))
        append("user or document folder");
    const auto folder = std::wstring_view(context).substr(0, context.find_last_of(L'\\') == context.npos ?
        0 : context.find_last_of(L'\\'));
    for (const auto& rule : rules)
    {
        const bool matches = rule.field == ReviewRule::Field::Extension ? extension == rule.pattern :
            rule.field == ReviewRule::Field::Filename ? name.contains(rule.pattern) : folder.contains(rule.pattern);
        if (matches) append("custom rule: " + rule.reason);
    }
    const auto modified = std::bit_cast<std::uint64_t>(item.GetLastChange());
    constexpr auto threeYears = 3ull * 365 * 24 * 60 * 60 * 10'000'000;
    if (!reasons.empty() && modified && modified <= now && now - modified <= threeYears)
        append("modified in the past three years");
    return reasons;
}

std::string Attributes(const CItem& item)
{
    return item.GetAttributes() == INVALID_FILE_ATTRIBUTES ? "" :
        std::format("0x{:08X}", item.GetAttributes());
}

std::string RelativePath(const CItem& item, const std::wstring& path)
{
    const auto root = item.GetEnumRoot()->GetPath();
    if (path == root) return ".";
    if (path.starts_with(root) && !root.empty() &&
        (root.back() == L'\\' || path[root.size()] == L'\\'))
    {
        return Utf8(path.substr(root.size() + (root.back() == L'\\' ? 0 : 1)));
    }
    return {};
}

std::string Volume(const CItem& item, const std::wstring& path)
{
    const auto* root = item.GetVolumeRoot();
    if (root->IsTypeOrFlag(ITRP_MOUNT)) return Utf8(root->GetPath());
    return Utf8(std::filesystem::path(path).root_path().wstring());
}

struct LargestFile
{
    std::uint64_t size;
    std::string id;
    std::string path;
    auto operator<=>(const LargestFile&) const = default;
};

std::string ReportsJson(std::span<ReportParts* const> reports)
{
    std::string list = "[";
    for (const auto* report : reports)
    {
        if (list.size() > 1) list += ',';
        list += std::format("\n    {{\"name\": {}, \"rows\": {}, \"parts\": {}}}",
            JsonString(report->Name()), report->Rows(), report->Parts());
    }
    return list + "\n  ]";
}

constexpr std::string_view AuditColumns = "folder_path,full_path,logical_bytes,modified_utc,eligible,decision";

bool IsPhoto(const CItem& item)
{
    return item.IsTypeOrFlag(IT_FILE) && Exclusion(item) == nullptr &&
        (item.HasExtension(L".jpg") || item.HasExtension(L".jpeg"));
}

bool WalkPhotoFolders(const CItem& root, CProgressDlg* progress, const auto& visit)
{
    return Walk(root, progress, [&](const CItem& item, size_t)
    {
        if (Exclusion(item) != nullptr) return false;
        if (!IsDirectory(item)) return true;
        visit(item, item.GetChildren());
        if (progress != nullptr) progress->Increment();
        return true;
    });
}
}

ReportResult ExportInventory(const CItem& root, const std::wstring& destination,
    const InventoryOptions& options, CProgressDlg* progress)
{
    if (options.aiReview && (options.redactPaths || !IsFilingListPath(root.GetPath())))
        throw std::invalid_argument("An AI Review Package needs one filesystem folder and its real paths.");
    if (options.rowsPerPart == 0) throw std::invalid_argument("Rows per part must be positive.");
    const auto reviewRules = options.aiReview ? ReadReviewRules() : std::vector<ReviewRule>{};
    const auto dir = CreateOutputDirectory(destination);
    const auto limit = options.rowsPerPart;
    constexpr auto fileColumns = "record_id,parent_id,drive_id,full_path,relative_path,parent_directory,name,extension,kind,logical_bytes,allocated_bytes,created_utc,modified_utc,attributes_hex,category,scan_status,hard_link_alias";
    ReportParts all(dir, "All_Files.csv", limit, fileColumns);
    ReportParts folders(dir, options.aiReview ? "Folder_Inventory.csv" : "Directory_Summary.csv", limit,
        "record_id,parent_id,drive_id,full_path,relative_path,parent_directory,name,kind,logical_bytes,accounted_allocated_bytes,created_utc,latest_scan_timestamp_utc,attributes_hex,scan_status,descendant_files,descendant_folders");
    ReportParts tree(dir, "Directory_Tree.txt", limit);
    ReportParts types(dir, "File_Types.csv", limit, "extension,category,files,logical_bytes");
    ReportParts largest(dir, "Largest_Files.csv", limit, "record_id,full_path,logical_bytes");
    ReportParts recovery(dir, options.aiReview ? "Important_Files.csv" : "Recovery_Candidates.csv", limit,
        std::string(fileColumns) + ",recovery_priority,recovery_reason");
    std::optional<ReportParts> topFolders, unclassified;
    if (options.aiReview)
    {
        topFolders.emplace(dir, "Top_Level_Folders.csv", limit, "relative_path,logical_bytes,files,folders,scan_status");
        unclassified.emplace(dir, "Unclassified_Files.csv", limit, fileColumns);
    }
    FILETIME reviewTime{};
    GetSystemTimeAsFileTime(&reviewTime);
    const auto reviewStart = std::bit_cast<std::uint64_t>(reviewTime);
    ReportParts errors(dir, "Scan_Errors.txt", limit);

    struct ExtensionStats { std::uint64_t files = 0; std::uint64_t bytes = 0; };
    std::map<std::wstring, ExtensionStats> extensions;
    std::priority_queue<LargestFile, std::vector<LargestFile>, std::greater<>> biggest;
    std::vector<std::string> ancestors;
    std::uint64_t sequence = 0;
    std::uint64_t logicalBytes = 0;
    std::uint64_t exclusions = 0;
    std::uint64_t scanErrors = 0;
    const bool redact = options.redactPaths;

    if (!Walk(root, progress, [&](const CItem& item, size_t depth)
    {
        if (!IsInventoryEntry(item)) return true;
        if (progress != nullptr) progress->Increment();
        const auto* excluded = Exclusion(item);
        if (options.aiReview && item.SupportsFilesystemApis() && item.IsTypeOrFlag(ITRP_CLOUD)) excluded = nullptr;
        const auto result = item.GetScanResult();
        const auto rawPath = !redact && item.SupportsFilesystemApis() && !item.IsTypeOrFlag(ITF_WSL) ?
            item.GetPath() : std::wstring{};
        const auto path = Utf8(rawPath);
        const auto id = path.empty() ? std::format("record:{}", sequence + 1) : path;
        ++sequence;
        const auto parentId = depth > 0 && depth <= ancestors.size() ? ancestors[depth - 1] : "";
        ancestors.resize(depth + 1);
        ancestors[depth] = id;
        const auto status = excluded != nullptr ? excluded : IsDirectory(item) ? Outcome(result.outcome) : "listed";
        if (excluded != nullptr || (IsDirectory(item) && result.outcome != ScanOutcome::Complete))
        {
            if (excluded != nullptr) ++exclusions;
            if (IsDirectory(item) && result.outcome != ScanOutcome::Complete) ++scanErrors;
            errors.Write(std::format("{}\t{}\t{}", status, JsonString(id), redact || !item.SupportsFilesystemApis() ?
                "\"\"" : JsonString(Utf8(result.error))));
        }

        const auto parentPath = path.empty() || item.IsScanRoot() || item.GetParent() == nullptr ?
            "" : Utf8(item.GetParent()->GetPath());
        const auto name = path.empty() ? "" : Utf8(item.GetName());
        const auto relative = options.aiReview && !rawPath.empty() ?
            std::filesystem::path(rawPath).lexically_relative(root.GetPath()).wstring() : std::wstring{};
        const auto leading = std::format("{},{},{},{},{},{},{}",
            CsvField(id), CsvField(parentId), CsvField(path.empty() ? "" : Volume(item, rawPath)),
            CsvField(path), CsvField(path.empty() ? "" : options.aiReview ? Utf8(relative) : RelativePath(item, rawPath)), CsvField(parentPath), CsvField(name));
        const auto bytes = item.GetSizeLogical();
        const auto modified = Timestamp(item.GetLastChange());
        const auto attributes = Attributes(item);
        if (IsDirectory(item))
        {
            if (topFolders && depth == 1)
                topFolders->Write(std::format("{},{},{},{},{}", CsvField(Utf8(relative)),
                    bytes, item.GetFilesCount(), item.GetFoldersCount(), status));
            folders.Write(std::format("{},{},{},{},,{},{},{},{},{}", leading,
                item.IsTypeOrFlag(IT_DRIVE) ? "drive" : "directory", bytes,
                item.HasSizePhysical() ? std::to_string(item.GetSizePhysical()) : "", modified, attributes,
                status, item.GetFilesCount(), item.GetFoldersCount()));
            tree.Write(std::format("{:>{}}{} [{}]", "", depth * 2, JsonString(path.empty() ? id : (item.IsScanRoot() ? path : name)), status));
        }
        else
        {
            const auto ext = excluded != nullptr && path.empty() ? std::wstring{} : item.GetExtension();
            const std::string_view category = Category(ext);
            const auto row = std::format("{},{},file,{},{},,{},{},{},{},{}", leading,
                CsvField(Utf8(ext)), bytes,
                item.HasSizePhysical() ? std::to_string(item.GetSizePhysicalRaw()) : "",
                modified, attributes, category, status, item.IsTypeOrFlag(ITF_HARDLINK) ? "true" : "false");
            all.Write(row);
            if (excluded == nullptr)
            {
                auto& stats = extensions[ext];
                ++stats.files;
                stats.bytes += bytes;
                logicalBytes += bytes;
                biggest.push({ bytes, id, path });
                if (biggest.size() > 1000) biggest.pop();
                if (options.aiReview)
                {
                    const auto reasons = ReviewReasons(item, category, relative, reviewStart, reviewRules, ext);
                    if (!reasons.empty()) recovery.Write(row + ",review," + CsvField(reasons));
                    else unclassified->Write(row);
                }
                else if (category != "other")
                    recovery.Write(row + ",review,extension-based classification");
            }
        }
        return excluded == nullptr;
    }))
        return ReportResult::Cancelled;

    for (const auto& [ext, stats] : extensions)
    {
        if (Cancelled(progress)) return ReportResult::Cancelled;
        types.Write(std::format("{},{},{},{}", CsvField(Utf8(ext)), Category(ext), stats.files, stats.bytes));
    }

    std::vector<LargestFile> top;
    while (!biggest.empty())
    {
        top.push_back(biggest.top());
        biggest.pop();
    }
    for (const auto& file : top | std::views::reverse)
        largest.Write(std::format("{},{},{}", CsvField(file.id), CsvField(file.path), file.size));

    std::vector reports{ &all, &folders, &tree, &types, &largest, &recovery, &errors };
    if (topFolders) reports.push_back(&*topFolders);
    if (unclassified) reports.push_back(&*unclassified);
    for (auto* report : reports) report->Finish();
    const bool filtered = CFiltering::IsFilterActive();
    const bool incomplete = scanErrors != 0 || exclusions != 0 || filtered || root.IsTypeOrFlag(ITF_SCANERROR);
    WriteText(dir / "Summary.txt", std::format(
        "DriveToolkit inventory\r\nExported UTC: {}\r\nScope status: {}\r\n"
        "File records: {}\r\nFolder and drive records: {}\r\nLogical bytes (non-excluded file paths): {}\r\n"
        "Directory scan issues: {}\r\nExplicit exclusions: {}\r\nActive scan filters: {}\r\n"
        "Recovery candidates: {} (extension-based suggestions)\r\n"
        "Scan settings and access can omit entries before export. File content was not verified.\r\n",
        Now(), incomplete ? "limited or incomplete" : "enumerated inventory", all.Rows(), folders.Rows(),
        logicalBytes, scanErrors, exclusions, filtered ? "yes" : "no", recovery.Rows()));
    if (Cancelled(progress)) return ReportResult::Cancelled;

    if (options.aiReview)
    {
        WriteText(dir / L"AI_Summary.md", std::format(
            "# DriveToolkit AI Review Package\n\n"
            "Inventory root: {}\n"
            "Exported UTC: {}\n"
            "Coverage: {}\n"
            "File records: {}\n"
            "Suggested files: {}\n"
            "Unclassified files: {}\n\n"
            "Suggestions use filenames, extensions, folder context and modification times. "
            "They are heuristics and file contents were not inspected.\n\n"
            "Review Top_Level_Folders.csv, Folder_Inventory.csv, Important_Files.csv and Unclassified_Files.csv. "
            "All_Files.csv and its numbered parts are the full recorded file inventory. "
            "Scan_Errors.txt lists limits and failures.\n\n"
            "To make a recovery selection, copy Recovery_Selection.template.tsv. Keep its header, root and completion line. "
            "Insert one row per requested file before the completion line. Each row is F, a tab, and an exact relative_path "
            "from the inventory, with Windows backslashes and no quotes. Use UTF-8.\n\n"
            "Review file paths for private information before sharing this package. "
            "Retain the original storage until the backup has been independently checked.\n",
            JsonString(Utf8(root.GetPath())), Now(), incomplete ? "limited or incomplete" : "enumerated inventory",
            all.Rows(), recovery.Rows(), unclassified->Rows()));
        ExportRecoveryTemplate(root.GetPath(), (dir / L"Recovery_Selection.template.tsv").native());
    }
    if (Cancelled(progress)) return ReportResult::Cancelled;

    PublishManifest(dir, L"Export_Manifest.json", std::format(
        "{{\n  \"schema\": {},\n  \"generated_utc\": {},\n  \"export_complete\": true,"
        "\n  \"scope_limited\": {},\n  \"active_scan_filters_at_export\": {},\n  \"paths_redacted\": {},"
        "\n  \"encoding\": \"UTF-8\",\n  \"rows_per_part\": {},\n  \"summary\": \"Summary.txt\",\n  \"reports\": {}\n}}\n",
        JsonString(options.aiReview ? "drivetoolkit-ai-review/1" : "drivetoolkit-inventory/1"),
        JsonString(Now()), incomplete, filtered, redact, limit, ReportsJson(reports)));
    return incomplete ? ReportResult::Partial : ReportResult::Complete;
}

void ExportRecoveryTemplate(const std::wstring& root, const std::wstring& destination)
{
    if (!IsFilingListPath(root)) throw std::invalid_argument("Choose a filesystem folder for the recovery selection.");
    WriteText(Finder::MakeLongPathCompatible(destination), std::format("{}\nroot\t{}\n{}\n",
        RecoverySelectionHeader, Utf8(root), RecoverySelectionFooter));
}

RecoveryPreview PreviewRecoverySelection(const CItem& root, const std::wstring& filename, CProgressDlg* progress)
{
    RecoveryPreview result;
    const auto scope = std::filesystem::path(root.GetPath());
    CItem::ChildNameIndex index;
    std::unordered_set<const CItem*> seen;
    std::vector<ExpectedSourceFile> expected;
    VisitRecoverySelection(filename, scope.native(), [&](std::wstring relative)
    {
        const auto path = (scope / relative).native();
        const auto* item = root.FindItemByPath(path, false, IT_FILE, &index);
        if (!item || !item->IsTypeOrFlag(IT_FILE) || item->GetPath() != path ||
            (Exclusion(*item) && !item->IsTypeOrFlag(ITRP_CLOUD)))
        {
            if (++result.unmatched <= 8) result.unmatchedExamples += L"\n" + relative;
            return;
        }
        if (!seen.insert(item).second) { ++result.duplicates; return; }
        if (result.matched.size() < 5) result.matchedExamples += L"\n" + relative;
        result.bytes += item->GetSizeLogical();
        result.matched.push_back({path, {}});
        expected.push_back({path, item->GetSizeLogical(), std::bit_cast<std::uint64_t>(item->GetLastChange())});
    }, [progress] { return Cancelled(progress); });
    result.live = CompareSourceMetadata(scope.native(), expected, [progress] { return Cancelled(progress); });
    return result;
}

ReportResult ExportFilingList(std::vector<CItem*> roots, const std::wstring& scope, const std::wstring& filePath, CProgressDlg* progress, bool snapshot)
{
    CItem::PruneNested(roots);
    std::vector<PlannedCopy> entries;
    bool limited = false;
    for (const auto* root : roots)
    {
        limited |= root->IsTypeOrFlag(ITF_SCANERROR);
        if (!Walk(*root, progress, [&](const CItem& item, size_t)
        {
            const auto exclusion = Exclusion(item);
            if (exclusion && (!item.SupportsFilesystemApis() || !item.IsTypeOrFlag(ITRP_CLOUD)))
            {
                limited = true;
                return false;
            }
            if (item.IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE))
            {
                const auto path = item.GetPath();
                if (path != scope && IsFilingListPath(path))
                    entries.push_back({path, {}, !item.IsTypeOrFlag(IT_FILE)});
            }
            return true;
        })) return ReportResult::Cancelled;
    }
    WriteRelativeFilingList(scope, filePath, entries, [progress] { return Cancelled(progress); }, snapshot);
    if (Cancelled(progress)) return ReportResult::Cancelled;
    return limited ? ReportResult::Partial : ReportResult::Complete;
}

BackupStatuses ReadBackupStatuses(const std::wstring& report, CProgressDlg* progress)
{
    std::ifstream input(report, std::ios::binary);
    std::string row;
    if (!std::getline(input, row) || row != "status,source,destination,bytes,sha256,windows_error,reason")
        throw std::runtime_error("Choose a DriveToolkit reconciliation or transfer CSV report.");
    BackupStatuses result;
    bool completed = false;
    while (!Cancelled(progress) && std::getline(input, row))
    {
        if (row.size() > 262144 || completed) throw std::runtime_error("The backup report contains invalid rows.");
        if (row == "completed,,,,,," || row == "completed_with_errors,,,,,,") { completed = true; continue; }
        const auto comma = row.find(',');
        if (comma == row.npos) throw std::runtime_error("The backup report contains an incomplete row.");
        const auto status = std::string_view(row).substr(0, comma);
        BackupStatus value;
        if (status == "verified" || status == "already_verified") value = BackupStatus::Verified;
        else if (status == "changed") value = BackupStatus::Changed;
        else if (status == "missing") value = BackupStatus::Missing;
        else if (status == "failed") value = BackupStatus::Failed;
        else continue;
        if (comma + 1 >= row.size() || row[comma + 1] != '"')
            throw std::runtime_error("The backup report has an invalid source field.");
        // Windows filesystem paths cannot contain quotation marks, so the next quote ends a path field.
        const auto end = row.find('"', comma + 2);
        if (end == row.npos || end + 1 == row.size() || row[end + 1] != ',')
            throw std::runtime_error("The backup report has an invalid source field.");
        const auto path = Localization::ConvertToWideString(row.substr(comma + 2, end - comma - 2));
        if (!IsFilingListPath(path)) continue;
        auto [entry, inserted] = result.try_emplace(Finder::MakeLongPathCompatible(path), value);
        if (!inserted && entry->second != value) entry->second = BackupStatus::Mixed;
    }
    if (Cancelled(progress)) return {};
    if (input.bad() || !completed) throw std::runtime_error("The backup report is incomplete or was cancelled.");
    return result;
}

bool ExportSnapshotComparison(const CItem& current, const std::wstring& baseline, const std::wstring& destination,
    CProgressDlg* progress)
{
    const std::unique_ptr<CItem> saved(LoadResults(baseline));
    if (!saved) throw std::runtime_error("The baseline snapshot is invalid or incomplete.");
    if (Cancelled(progress)) return false;
    const auto source = current.GetPath();
    const auto* previous = saved->FindItemByPath(source, false, IT_DRIVE | IT_DIRECTORY);
    if (!previous) throw std::runtime_error("The baseline snapshot does not cover the current folder.");
    const auto dir = CreateOutputDirectory(destination);
    ReportParts changes(dir, "Snapshot_Changes.csv", 250000,
        "status,relative_path,kind,before_bytes,after_bytes,before_modified_utc,after_modified_utc");
    std::uint64_t added = 0, notListed = 0, changed = 0;
    CItem::ChildNameIndex oldNames, newNames;
    const auto write = [&](const char* status, const CItem* before, const CItem* after)
    {
        const auto* item = after ? after : before;
        const auto path = std::filesystem::path(item->GetPath()).lexically_relative(source);
        changes.Write(std::format("{},{},{},{},{},{},{}", status, CsvField(Utf8(path.native())),
            IsDirectory(*item) ? "folder" : "file", before ? std::to_string(before->GetSizeLogical()) : "",
            after ? std::to_string(after->GetSizeLogical()) : "",
            before ? Timestamp(before->GetLastChange()) : "", after ? Timestamp(after->GetLastChange()) : ""));
    };
    if (!Walk(current, progress, [&](const CItem& item, size_t depth)
    {
        if (depth == 0 || !IsInventoryEntry(item)) return true;
        const auto mask = IsDirectory(item) ? IT_DRIVE | IT_DIRECTORY : IT_FILE;
        const auto* old = previous->FindItemByPath(item.GetPath(), false, mask, &oldNames);
        if (!old) { ++added; write("newly-listed", nullptr, &item); }
        else if (old->GetSizeLogical() != item.GetSizeLogical() || old->GetAttributes() != item.GetAttributes() ||
            std::bit_cast<std::uint64_t>(old->GetLastChange()) != std::bit_cast<std::uint64_t>(item.GetLastChange()))
        {
            ++changed;
            write("metadata-changed", old, &item);
        }
        return true;
    })) return false;
    if (!Walk(*previous, progress, [&](const CItem& item, size_t depth)
    {
        if (depth == 0 || !IsInventoryEntry(item)) return true;
        const auto mask = IsDirectory(item) ? IT_DRIVE | IT_DIRECTORY : IT_FILE;
        if (!current.FindItemByPath(item.GetPath(), false, mask, &newNames))
        {
            ++notListed;
            write("not-listed-in-current", &item, nullptr);
        }
        return true;
    })) return false;
    changes.Finish();
    const std::array reports{&changes};
    PublishManifest(dir, L"Export_Manifest.json", std::format(
        "{{\n  \"schema\": \"drivetoolkit-snapshot-comparison/1\",\n  \"scope\": {},"
        "\n  \"newly_listed\": {},\n  \"not_listed_in_current\": {},\n  \"metadata_changed\": {},"
        "\n  \"scope_limited\": {},\n  \"basis\": \"inventory metadata; content and deletion were not verified\","
        "\n  \"export_complete\": true,\n  \"reports\": {}\n}}\n",
        JsonString(Utf8(source)), added, notListed, changed,
        current.IsTypeOrFlag(ITF_SCANERROR) || previous->IsTypeOrFlag(ITF_SCANERROR) || CFiltering::IsFilterActive(),
        ReportsJson(reports)));
    return true;
}

GeneralAuditPlan PlanGeneralAudit(const CItem& root, const GeneralAuditOptions& options,
    const std::function<bool(const CItem&)>& selected, CProgressDlg* progress)
{
    const bool percentage = options.method == AuditMethod::RandomPercentage || options.method == AuditMethod::SystematicPercentage;
    const bool systematic = options.method == AuditMethod::SystematicPercentage || options.method == AuditMethod::SystematicCount;
    if (!options.amount || (percentage && options.amount > 100))
        throw std::invalid_argument("Choose a valid sample size.");
    if (options.grouping == AuditGrouping::CustomFolders && options.folders.empty())
        throw std::invalid_argument("Enter at least one folder for custom strata.");
    for (const auto& folder : options.folders)
        if (folder.empty() || !IsFilingListPath(L"C:\\" + folder) || folder.ends_with(L'\\'))
            throw std::invalid_argument("Custom strata must be valid relative folder paths.");

    GeneralAuditPlan plan;
    if (progress) progress->SetWorkProgress(L"Reading eligible files",0,root.GetFilesCount());
    const std::filesystem::path source(root.GetPath());
    Walk(root, progress, [&](const CItem& item, size_t)
    {
        const bool eligible = !Exclusion(item) || (item.SupportsFilesystemApis() && item.IsTypeOrFlag(ITRP_CLOUD));
        if (!item.IsTypeOrFlag(IT_FILE)) return eligible;
        if (!selected(item)) return true;
        if (!eligible) { ++plan.excluded; return true; }

        const auto relative = std::filesystem::path(item.GetPath()).lexically_relative(source);
        if (relative.empty() || !IsFilingListPath(L"C:\\" + relative.native()))
        {
            ++plan.excluded;
            return true;
        }
        std::wstring group = L"All files";
        switch (options.grouping)
        {
            case AuditGrouping::Folder:
                group = relative.has_parent_path() ? relative.parent_path().native() : L"(root)";
                break;
            case AuditGrouping::ModifiedYear:
            {
                SYSTEMTIME modified{};
                const auto time = item.GetLastChange();
                group = FileTimeToSystemTime(&time, &modified) && modified.wYear > 1601 ?
                    std::to_wstring(modified.wYear) : L"(unknown)";
                break;
            }
            case AuditGrouping::Extension:
                group = item.GetExtension();
                if (group.empty()) group = L"(no extension)";
                break;
            case AuditGrouping::CustomFolders:
                group = L"(other folders)";
                for (const auto& folder : options.folders)
                {
                    const auto& path = relative.native();
                    if (path.size() > folder.size() && path[folder.size()] == L'\\' &&
                        CompareStringOrdinal(path.c_str(), static_cast<int>(folder.size()), folder.c_str(),
                            static_cast<int>(folder.size()), TRUE) == CSTR_EQUAL)
                    {
                        group = folder;
                        break;
                    }
                }
                break;
            case AuditGrouping::None: break;
        }
        plan.groups[std::move(group)].push_back({relative.native(), item.GetSizeLogical()});
        ++plan.population;
        return true;
    });
    if (Cancelled(progress)) return {};
    if (progress) progress->SetWorkProgress(L"Selecting sample",0,plan.groups.size());
    for (auto& [group, rows] : plan.groups)
    {
        if (Cancelled(progress)) return {};
        std::ranges::sort(rows, {}, &GeneralAuditPlan::Row::relative);
        const auto amount = percentage ? AuditPercentage(rows.size(), options.amount) :
            std::min(rows.size(), static_cast<size_t>(options.amount));
        const auto indices = systematic ? SystematicSample(rows.size(), amount, options.seed) :
            RandomSample(rows.size(), amount, options.seed, Utf8(group));
        for (const auto index : indices)
        {
            if (plan.selected < 6) plan.examples += L"\n" + rows[index].relative;
            rows[index].selected = true;
            ++plan.selected;
        }
        if (progress) progress->Increment();
    }
    return plan;
}

bool ExportGeneralAudit(const CItem& root, const std::wstring& destination, const GeneralAuditOptions& options,
    const GeneralAuditPlan& audit, CProgressDlg* progress, bool snapshot)
{
    const auto dir = CreateOutputDirectory(destination);
    ReportParts population(dir, "Population_Register.csv", 250000, "stratum,relative_path,logical_bytes,selected");
    ReportParts sample(dir, "Selected_Sample.csv", 250000, "stratum,relative_path,logical_bytes,selected");
    ReportParts strata(dir, "Strata.csv", 250000, "stratum,population,selected");
    std::vector<PlannedCopy> plan;
    plan.reserve(audit.selected);
    if (progress) progress->SetWorkProgress(L"Exporting audit records",0,audit.population);
    const std::filesystem::path source(root.GetPath());
    for (const auto& [group, rows] : audit.groups)
    {
        const auto stratum = CsvField(Utf8(group));
        size_t count = 0;
        for (const auto& item : rows)
        {
            if (Cancelled(progress)) return false;
            const auto record = std::format("{},{},{},{}", stratum, CsvField(Utf8(item.relative)), item.bytes, item.selected);
            population.Write(record);
            if (progress) progress->Increment();
            if (!item.selected) continue;
            sample.Write(record);
            plan.push_back({(source / item.relative).native(), {}});
            ++count;
        }
        strata.Write(std::format("{},{},{}", stratum, rows.size(), count));
    }
    population.Finish();
    sample.Finish();
    strata.Finish();
    if (progress) progress->SetWorkProgress(L"Writing sample filing list",0,0);
    WriteRelativeFilingList(source.native(), (dir / L"Sample_Filing_List.tsv").native(), plan,
        [progress] { return Cancelled(progress); }, snapshot);
    if (Cancelled(progress)) return false;
    const std::array methods{"random-percentage", "random-count", "systematic-percentage", "systematic-count"};
    const std::array groups{"none", "parent-folder", "modification-year", "extension", "custom-folders"};
    std::string custom;
    for (const auto& folder : options.folders)
        custom += (custom.empty() ? "" : ", ") + JsonString(Utf8(folder));
    const std::array reports{&population, &sample, &strata};
    PublishManifest(dir, L"Export_Manifest.json", std::format(
        "{{\n  \"schema\": \"drivetoolkit-general-audit/1\",\n  \"source\": {},"
        "\n  \"method\": {},\n  \"grouping\": {},\n  \"custom_folders\": [{}],"
        "\n  \"algorithm\": \"mt19937-64-fisher-yates-or-systematic-v1\","
        "\n  \"ordering\": \"ordinal relative paths within strata\","
        "\n  \"rounding\": \"nearest, halves up within each stratum; counts capped at population\","
        "\n  \"amount_per_stratum\": {},\n  \"seed\": {},\n  \"population\": {},"
        "\n  \"sample\": {},\n  \"unsupported_selected_entries\": {},"
        "\n  \"extraction\": \"pending; see the Transfer job receipt after copying\","
        "\n  \"export_complete\": true,\n  \"reports\": {}\n}}\n",
        JsonString(Utf8(source.native())), JsonString(methods[static_cast<size_t>(options.method)]),
        JsonString(groups[static_cast<size_t>(options.grouping)]), custom, options.amount, options.seed,
        audit.population, audit.selected, audit.excluded, ReportsJson(reports)));
    return true;
}

PhotoAuditCounts PreviewPhotoAudit(const CItem& root, const PhotoAuditOptions& options, CProgressDlg* progress)
{
    PhotoAuditCounts counts;
    WalkPhotoFolders(root, progress, [&](const CItem&, const auto& children)
    {
        const auto count = static_cast<size_t>(std::ranges::count_if(children,
            [](const CItem* item) { return IsPhoto(*item); }));
        if (count > 1) counts.eligible += count;
        counts.selected += PhotoSampleSize(count, options.percentage);
        if (count == 1) ++counts.singletonFolders;
    });
    return counts;
}

ReportResult ExportPhotoAudit(const CItem& root, const std::wstring& destination,
    const PhotoAuditOptions& options, CProgressDlg* progress)
{
    if (options.percentage < 1 || options.percentage > 100)
        throw std::invalid_argument("Percentage must be between 1 and 100.");
    const auto dir = CreateOutputDirectory(destination);
    const auto time = Now();
    ReportParts population(dir, "Population_Register.csv", 250000, std::string(AuditColumns));
    ReportParts samples(dir, "Selected_Sample.csv", 250000, std::string(AuditColumns));
    ReportParts strata(dir, "Stratum_Statistics.csv", 250000, "folder_path,jpeg_count,selected_count");
    std::vector<PlannedCopy> filing;
    std::uint64_t eligible = 0;
    if (!WalkPhotoFolders(root, progress, [&](const CItem& folder, const auto& children)
    {
        std::vector<const CItem*> photos;
        for (const auto* item : children)
        {
            if (Cancelled(progress)) return;
            if (IsPhoto(*item)) photos.push_back(item);
        }
        if (photos.empty()) return;
        if (photos.size() > 1) eligible += photos.size();
        const auto folderPath = Utf8(folder.GetPath());
        std::ranges::sort(photos, {}, [](const CItem* item) { return item->GetNameView(); });
        const auto selected = PhotoSample(photos.size(), options.percentage, options.seed, folderPath);
        strata.Write(std::format("{},{},{}", CsvField(folderPath), photos.size(), selected.size()));
        size_t next = 0;
        for (size_t i = 0; i < photos.size(); ++i)
        {
            if (Cancelled(progress)) return;
            const auto* item = photos[i];
            const bool chosen = next < selected.size() && selected[next] == i;
            const auto row = std::format("{},{},{},{},{},{}", CsvField(folderPath), CsvField(Utf8(item->GetPath())),
                item->GetSizeLogical(), Timestamp(item->GetLastChange()), photos.size() > 1,
                chosen ? "selected" : photos.size() == 1 ? "singleton-folder" : "not-selected");
            population.Write(row);
            if (chosen)
            {
                samples.Write(row);
                const auto path = item->GetPath();
                if (IsFilingListPath(path)) filing.push_back({path, {}});
                ++next;
            }
        }
    }))
        return ReportResult::Cancelled;

    if (IsFilingListPath(root.GetPath()))
    {
        SYSTEMTIME utc{};
        GetSystemTime(&utc);
        const auto name = std::format(L"Filing_List_{:04}{:02}{:02}_{:02}{:02}{:02}_{:03}Z.tsv",
            utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds);
        WriteRelativeFilingList(root.GetPath(), (dir / name).wstring(), filing, [progress] { return Cancelled(progress); });
        if (Cancelled(progress)) return ReportResult::Cancelled;
    }
    std::array reports{ &population, &samples, &strata };
    for (auto* report : reports) report->Finish();
    PublishManifest(dir, L"Sampling_Methodology.json", std::format(
        "{{\n  \"algorithm\": \"photo-cleaner-per-folder/1\",\n  \"sampling_utc\": {},"
        "\n  \"seed\": \"{}\",\n  \"percentage\": {},\n  \"listed_jpeg_count\": {},\n  \"eligible_population_size\": {},"
        "\n  \"sample_size\": {},\n  \"extraction_status\": \"register-only\","
        "\n  \"eligibility\": \"Listed JPEGs in local filesystem folders with at least two JPEGs. Reparse-point entries excluded.\","
        "\n  \"method\": \"Ordinal filename order per folder. Round ties to even and clamp to 1 through N-1. "
        "Sample without replacement using MT19937-64 with a fold of the full folder path into the seed.\","
        "\n  \"reports\": {}\n}}\n", JsonString(time), options.seed, options.percentage,
        population.Rows(), eligible, samples.Rows(), ReportsJson(reports)));
    return ReportResult::Complete;
}
}
