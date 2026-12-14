// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "CsvLoader.h"
#include "Dialogs/ProgressDlg.h"
#include "FinderMtp.h"
#include "FinderWsl.h"
#include "StorageSource.h"
#include <fcntl.h>
#include <io.h>

static bool IsJsonPath(const std::wstring& path)
{
    return path.size() >= 5 && _wcsicmp(path.c_str() + path.size() - 5, L".json") == 0;
}

// Wide string → UTF-8; Localization has no reverse equivalent so we keep this here
static std::string WideToUtf8(const std::wstring_view wv)
{
    if (wv.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wv.data(), static_cast<int>(wv.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wv.data(), static_cast<int>(wv.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

// JSON-escape a UTF-8 string and wrap it in double quotes
static std::string JsonQuote(const std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size() + 2);
    out.push_back('"');
    for (const unsigned char c : utf8)
    {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else out.push_back(static_cast<char>(c));
    }
    out.push_back('"');
    return out;
}

static std::string JsonQuoteW(const std::wstring_view wv)
{
    return JsonQuote(WideToUtf8(wv));
}

// Unescape a JSON string value
static std::string JsonUnescape(const std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (size_t i = 0; i < sv.size(); ++i)
    {
        if (sv[i] == '"') break;   // closing quote
        if (sv[i] == '\\' && i + 1 < sv.size())
        {
            ++i;
            out.push_back(sv[i]);
        }
        else out.push_back(sv[i]);
    }
    return out;
}

// Parse one JSON object {…} from the stream into a key→wstring map; returns false at ']'/EOF
static bool JsonReadObject(std::istream& in, std::unordered_map<std::wstring, std::wstring>& obj)
{
    obj.clear();
    std::string linebuf;
    while (std::getline(in, linebuf))
    {
        // Trim leading whitespace
        const char* p = linebuf.c_str();
        while (*p == ' ' || *p == '\t') ++p;

        if (*p == '}') return true;   // end of this object
        if (*p == ']') return false;  // end of array
        if (*p != '"') continue;      // skip blank lines, '[', etc.

        // Parse key then locate ':'
        const char* keyStart = p + 1;
        const char* colon = strchr(keyStart, ':');
        if (!colon) continue;
        std::wstring key = Localization::ConvertToWideString(JsonUnescape(
            std::string_view(keyStart, colon)));

        // Parse value (string or bare numeric)
        const char* valp = colon + 1;
        while (*valp == ' ' || *valp == '\t') ++valp;

        std::wstring value;
        if (*valp == '"')
        {
            // Quoted string — unescape inner content
            ++valp;
            value = Localization::ConvertToWideString(JsonUnescape(
                std::string_view(valp, linebuf.data() + linebuf.size())));
        }
        else
        {
            // Bare numeric — strip trailing comma if present
            std::string_view raw(valp);
            if (raw.ends_with(',')) raw.remove_suffix(1);
            value = Localization::ConvertToWideString(raw);
        }
        obj.emplace(std::move(key), std::move(value));
    }
    return false;
}

enum : std::uint8_t
{
    FIELD_NAME,
    FIELD_FILES,
    FIELD_FOLDERS,
    FIELD_SIZE_LOGICAL,
    FIELD_SIZE_PHYSICAL,
    FIELD_ATTRIBUTES,
    FIELD_LAST_CHANGE,
    FIELD_ATTRIBUTES_WDS,
    FIELD_INDEX,
    FIELD_OWNER,
    FIELD_SCAN_OUTCOME,
    FIELD_SCAN_ERROR,
    FIELD_COUNT
};

// Legacy TXT field names. Owner is a legacy input slot only.
static const std::vector<std::wstring>& SnapshotColumns()
{
    static const std::vector<std::wstring> columns{
        L"Name", L"Files", L"Folders", L"Logical Size", L"Physical Size",
        L"Attributes", L"Last Change", L"WinDirStat Attributes", L"Index",
        L"Owner", L"ScanOutcome", L"ScanError"
    };
    return columns;
}

static std::vector<std::wstring> GetScanColumns()
{
    // Keep localized field names and their order identical across import and export formats.
    return
    {
        Localization::Lookup(IDS_COL_NAME),
        Localization::Lookup(IDS_COL_FILES),
        Localization::Lookup(IDS_COL_FOLDERS),
        Localization::Lookup(IDS_COL_SIZE_LOGICAL),
        Localization::Lookup(IDS_COL_SIZE_PHYSICAL),
        Localization::Lookup(IDS_COL_ATTRIBUTES),
        Localization::Lookup(IDS_COL_LAST_CHANGE),
        L"WinDirStat " + Localization::Lookup(IDS_COL_ATTRIBUTES),
        Localization::Lookup(IDS_COL_INDEX),
        Localization::Lookup(IDS_COL_OWNER),
        L"ScanOutcome",
        L"ScanError"
    };
}

static std::array<size_t, FIELD_COUNT> ParseHeaderLine(const std::vector<std::wstring_view>& header)
{
    std::array<size_t, FIELD_COUNT> orderMap;
    orderMap.fill(std::wstring::npos);
    // Older reports used the current UI language and optionally included Owner.
    const auto columns = std::ranges::all_of(std::views::take(SnapshotColumns(), FIELD_OWNER),
        [&](const auto& name) { return std::ranges::find(header, name) != header.end(); })
        ? SnapshotColumns() : GetScanColumns();
    for (const auto [c, name] : std::views::enumerate(header))
    {
        if (const auto it = std::ranges::find(columns, name); it != columns.end())
            orderMap[it - columns.begin()] = static_cast<size_t>(c);
    }
    return orderMap;
}

static std::string ToTimePoint(const FILETIME& fileTime)
{
    SYSTEMTIME sysTime;
    if (!FileTimeToSystemTime(&fileTime, &sysTime)) return {};
    return std::format("{}-{:02}-{:02}T{:02}:{:02}:{:02}Z",
        sysTime.wYear, sysTime.wMonth, sysTime.wDay,
        sysTime.wHour, sysTime.wMinute, sysTime.wSecond);
}

static FILETIME FromTimeString(const std::wstring_view time)
{
    // Expected format: YYYY-MM-DDTHH:MM:SSZ
    SYSTEMTIME utc = {};
    if (time.size() < (std::size("YYYY-MM-DDTHH:MM:SS") - 1) || time[10] != 'T' ||
        swscanf_s(time.data(), L"%4hu-%2hu-%2huT%2hu:%2hu:%2hu",
        &utc.wYear, &utc.wMonth, &utc.wDay,
        &utc.wHour, &utc.wMinute, &utc.wSecond) != 6) return {};

    FILETIME ft = {};
    SystemTimeToFileTime(&utc, &ft);
    return ft;
}

// CSV quoting: wrap UTF-8 bytes in double quotes (CSV values contain no embedded quotes)
static std::string QuoteAndConvert(const std::wstring_view inc)
{
    return std::format("\"{}\"", WideToUtf8(inc));
}

// ── shared item-construction helper ─────────────────────────────────────────

static constexpr std::array<std::wstring_view, 7> scanOutcomes =
    { L"not-started", L"complete", L"partial", L"cancelled", L"missing", L"connection-error", L"enumeration-error" };

static void FinalizeImportedResults(CItem* root, bool recount = false)
{
    if (root == nullptr) return;
    std::vector<CItem*> items{ root };
    for (size_t i = 0; i < items.size(); ++i)
        if (!items[i]->IsLeaf()) for (auto* child : items[i]->GetChildren())
            if (!child->IsLeaf()) items.push_back(child);

    // Reconstruct known local bytes under mixed containers whose exported physical total is unknown.
    for (auto* item : items | std::views::reverse)
    {
        if (recount && !item->IsLeaf()) item->RecountInventoryChildren();
        if (!item->HasSizePhysical() && !item->IsLeaf())
        {
            ULONGLONG physical = 0;
            for (const auto* child : item->GetChildren()) physical += child->GetSizePhysicalRaw();
            item->SetSizePhysical(physical);
        }
        if (!item->IsLeaf())
            item->SortItemsBySize(COptions::TreeMapUseLogical);
    }
    CItem::ReconcileScanResults(root);
}

// Build a CItem from decoded field values, attach to tree, and register in parentMap
static CItem* BuildAndAttachItem(const std::wstring& namePath, const std::wstring_view wdsAttr,
    const std::wstring_view lastChange, const std::wstring_view sizePhysical, const std::wstring_view sizeLogical,
    const std::wstring_view index, const std::wstring_view attributes, const std::wstring_view files,
    const std::wstring_view folders, CItem*& newroot,
    std::unordered_map<std::wstring, CItem*, string_hash, std::equal_to<>>& parentMap,
    const std::wstring_view scanOutcome = {}, const std::wstring_view scanError = {})
{
    const auto type = static_cast<ITEMTYPE>(wcstoull(wdsAttr.data(), nullptr, 16));
    const bool isMtp = (type & ITF_MTP) != 0;
    const bool isRemote = (type & ITF_REMOTE) != 0;
    const std::wstring mtpPath = FinderMtp::IsPath(namePath) ? namePath : std::wstring{};

    const auto itType = IT_MASK & type;
    if (isRemote && (isMtp || (itType != IT_DIRECTORY && itType != IT_FILE) ||
        !StorageSource::Parse(namePath))) return nullptr;
    if (itType != IT_MYCOMPUTER && itType != IT_DRIVE && itType != IT_DIRECTORY &&
        itType != IT_FILE && itType != IT_FREESPACE && itType != IT_UNKNOWN) return nullptr;
    const bool isRoot = (type & ITF_ROOTITEM) != 0;
    if (isRoot && (newroot != nullptr || (itType & IT_CONTAINER) == 0) ||
        !isRoot && itType == IT_MYCOMPUTER) return nullptr;

    std::wstring_view displayName = namePath;
    CItem* parent = nullptr;
    if (isRemote && !isRoot)
    {
        // Directory URIs include their delimiter; marker objects can share that exact URI.
        const auto [address, suffix] = StorageSource::SplitOptions(namePath);
        auto leaf = address;
        if (itType == IT_DIRECTORY && leaf.ends_with(L'/')) leaf.remove_suffix(1);
        const auto slash = leaf.rfind(L'/');
        if (slash != leaf.npos)
        {
            const auto found = parentMap.find(std::wstring(leaf.substr(0, slash + 1)).append(suffix));
            if (found != parentMap.end()) { parent = found->second; displayName = leaf.substr(slash + 1); }
        }
        if (parent == nullptr && newroot != nullptr)
        {
            const auto roots = newroot->IsTypeOrFlag(IT_MYCOMPUTER) ?
                std::span(newroot->GetChildren()) : std::span<CItem* const>(&newroot, 1);
            for (auto* root : roots)
            {
                if (!root->IsTypeOrFlag(ITF_REMOTE)) continue;
                const std::wstring rootPath = root->GetPath();
                const auto [rootAddress, rootSuffix] = StorageSource::SplitOptions(rootPath);
                if (rootSuffix != suffix ||
                    !leaf.starts_with(rootAddress) || leaf.substr(rootAddress.size()).contains(L'/')) continue;
                parent = root; displayName = leaf.substr(rootAddress.size()); break;
            }
        }
    }
    else if (!isRoot && itType != IT_DRIVE)
    {
        if (const auto separator = namePath.rfind(L'\\'); separator != std::wstring_view::npos)
        {
            if (const auto found = parentMap.find(std::wstring_view(namePath).substr(0, separator)); found != parentMap.end())
            {
                parent = found->second;
                displayName = std::wstring_view(namePath).substr(separator + 1);
            }
        }

        // A WSL tree's path omits the folder that held its virtual disk, so reports write the tree right after
        // that folder; attaching it needs no distribution registered on the loading computer
        if (parent == nullptr && (type & ITF_WSL) != 0 && itType == IT_DIRECTORY &&
            _wcsicmp(FinderWsl::GetRootPath(FinderWsl::GetDistroName(namePath)).c_str(), namePath.c_str()) == 0)
        {
            if (const auto found = parentMap.find(std::wstring_view{}); found != parentMap.end())
                parent = found->second;
        }
    }

    // Rows are written parent-before-child, so a row under a multi-root container whose parent
    // cannot be resolved is one of the scan roots and keeps its full path as its name
    const bool isMultiRoot = parent == nullptr && newroot != nullptr &&
        newroot->IsTypeOrFlag(IT_MYCOMPUTER);
    const bool isMtpRoot = isMtp && (isRoot || isMultiRoot);
    const bool isInRoot = isMultiRoot && (itType == IT_DRIVE || itType == IT_DIRECTORY);
    if (!isRoot && !isInRoot && parent == nullptr) return nullptr;
    if (parent != nullptr && parent->IsLeaf()) return nullptr;

    DWORD attrs = ParseAttributes(attributes);
    if (attributes.contains(L'@')) attrs |= FILE_ATTRIBUTE_REPARSE_POINT;
    if (type & IT_DIRECTORY) attrs |= FILE_ATTRIBUTE_DIRECTORY;

    // Refresh the device name and register its live shell path for later MTP operations
    std::wstring mtpName;
    if (isMtpRoot) mtpName = FinderMtp::GetDisplayName(mtpPath);
    CItem* newitem = CItem::Create(type, mtpName.empty() ? displayName : std::wstring_view(mtpName),
        FromTimeString(lastChange),
        wcstoull((isRemote ? sizeLogical : sizePhysical).data(), nullptr, 10),
        wcstoull(sizeLogical.data(), nullptr, 10),
        wcstoull(index.data(), nullptr, 16), attrs, wcstoul(files.data(),   nullptr, 10),
        wcstoul(folders.data(), nullptr, 10));
    const auto outcome = std::ranges::find(scanOutcomes, scanOutcome);
    newitem->SetScanResult({ outcome != scanOutcomes.end() ?
        static_cast<ScanOutcome>(outcome - scanOutcomes.begin()) :
        (type & ITF_SCANERROR) != 0 ? ScanOutcome::Partial : ScanOutcome::Complete,
        StorageSource::DisplayName(scanError) });
    if (isMtpRoot)
        newitem->SetIndex(FinderMtp::RegisterPath(mtpPath, !mtpName.empty() ? mtpPath : std::wstring{}));

    if (isRoot)
    {
        newroot = newitem;
    }
    else if (isInRoot)
    {
        if (!newroot) { delete newitem; return nullptr; }
        newroot->AddChild(newitem, true);
    }
    else parent->AddChild(newitem, true);

    assert(newitem->IsMtpRoot() == isMtpRoot);

    if (!newitem->IsLeaf())
    {
        parentMap[namePath] = newitem;

        // Also map drive letter without trailing backslash
        if (newitem->IsTypeOrFlag(IT_DRIVE)) parentMap[namePath.substr(0, 2)] = newitem;

        // Remember the last folder outside WSL, which holds any WSL tree written next
        if (!newitem->IsTypeOrFlag(ITF_WSL)) parentMap[std::wstring{}] = newitem;
    }

    return newitem;
}

static constexpr std::string_view SnapshotEnd = "# DriveToolkit snapshot complete";

static bool IsTextSnapshot(const std::wstring& path)
{
    return _wcsicmp(std::filesystem::path(path).extension().c_str(), L".txt") == 0;
}

static CItem* LoadResultsCsv(std::ifstream& reader, bool requireCompletion)
{
    CItem* newroot = nullptr;
    std::string linebuf;
    std::wstring line;
    std::unordered_map<std::wstring, CItem*, string_hash, std::equal_to<>> parentMap;

    bool headerProcessed = false;
    bool complete = false;
    std::array<size_t, FIELD_COUNT> orderMap{};
    size_t maxRequiredField = 0;
    for (std::vector<std::wstring_view> fields; std::getline(reader, linebuf); fields.clear())
    {
        if (linebuf.ends_with('\r')) linebuf.pop_back();
        if (!headerProcessed && linebuf.starts_with("\xef\xbb\xbf")) linebuf.erase(0, 3);
        if (linebuf.empty()) continue;
        if (requireCompletion && linebuf == SnapshotEnd && headerProcessed && !complete)
        {
            complete = true;
            continue;
        }
        if (complete) { delete newroot; return nullptr; }

        // Convert to wide string
        line.resize(linebuf.size() + 1);
        const int size = MultiByteToWideChar(CP_UTF8, 0, linebuf.c_str(), -1,
            line.data(), static_cast<int>(line.size()));
        if (size == 0) continue;
        line.resize(size - static_cast<size_t>(1));

        // Parse all fields
        for (size_t pos = 0; pos < line.length(); pos++) [[msvc::forceinline_calls]]
        {
            const size_t comma = line.find(L',', pos);
            size_t end = comma == std::wstring::npos ? line.length() : comma;

            // Adjust for quoted fields
            const bool quoted = line.at(pos) == L'"';
            if (quoted)
            {
                pos = pos + 1;
                end = line.find(L'"', pos);
                if (end == std::wstring::npos)
                {
                    delete newroot;
                    return nullptr;
                }
            }

            line[end] = L'\0';
            fields.emplace_back(line.data() + pos, end - pos);
            pos = end + (quoted ? 1 : 0);
        }

        // Process the header if not done already
        if (!headerProcessed)
        {
            orderMap = ParseHeaderLine(fields);
            headerProcessed = true;

            // Validate all necessary fields are present
            for (const auto [i, order] : std::views::enumerate(orderMap))
            {
                if (i >= FIELD_OWNER) continue;
                if (order == std::wstring::npos)
                {
                    delete newroot;
                    return nullptr;
                }
                maxRequiredField = std::max<size_t>(maxRequiredField, order);
            }
            continue;
        }

        // Reject incomplete rows instead of publishing a partial imported tree.
        if (fields.size() <= maxRequiredField) { delete newroot; return nullptr; }

        std::wstring namePath(fields[orderMap[FIELD_NAME]]);
        if (!BuildAndAttachItem(namePath, fields[orderMap[FIELD_ATTRIBUTES_WDS]],
            fields[orderMap[FIELD_LAST_CHANGE]], fields[orderMap[FIELD_SIZE_PHYSICAL]],
            fields[orderMap[FIELD_SIZE_LOGICAL]], fields[orderMap[FIELD_INDEX]],
            fields[orderMap[FIELD_ATTRIBUTES]], fields[orderMap[FIELD_FILES]],
            fields[orderMap[FIELD_FOLDERS]], newroot, parentMap,
            orderMap[FIELD_SCAN_OUTCOME] < fields.size() ? fields[orderMap[FIELD_SCAN_OUTCOME]] : std::wstring_view{},
            orderMap[FIELD_SCAN_ERROR] < fields.size() ? fields[orderMap[FIELD_SCAN_ERROR]] : std::wstring_view{}))
        {
            delete newroot;
            return nullptr;
        }
    }

    if (reader.bad() || (requireCompletion && !complete)) { delete newroot; return nullptr; }
    FinalizeImportedResults(newroot);

    return newroot;
}

// ── JSON load ─────────────────────────────────────────────────────────────────

static CItem* LoadResultsJson(std::ifstream& reader)
{
    // Build the same column-name → field-index mapping reused from CSV
    std::unordered_map<std::wstring, size_t> keyToField;
    for (auto [index, name] : std::views::enumerate(GetScanColumns()))
        keyToField.emplace(std::move(name), static_cast<size_t>(index));

    CItem* newroot = nullptr;
    std::unordered_map<std::wstring, CItem*, string_hash, std::equal_to<>> parentMap;
    std::unordered_map<std::wstring, std::wstring> obj;

    // Skip lines until '[' (start of JSON array)
    std::string linebuf;
    while (std::getline(reader, linebuf))
    {
        const char* p = linebuf.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '[') break;
    }

    // Read each object in the array
    while (JsonReadObject(reader, obj))
    {
        std::wstring fieldValues[FIELD_COUNT];
        for (auto& [key, val] : obj)
        {
            if (const auto it = keyToField.find(key); it != keyToField.end())
                fieldValues[it->second] = std::move(val);
        }

        // Validate minimum required fields
        if (fieldValues[FIELD_NAME].empty()) { delete newroot; return nullptr; }

        if (!BuildAndAttachItem(fieldValues[FIELD_NAME], fieldValues[FIELD_ATTRIBUTES_WDS],
            fieldValues[FIELD_LAST_CHANGE], fieldValues[FIELD_SIZE_PHYSICAL],
            fieldValues[FIELD_SIZE_LOGICAL], fieldValues[FIELD_INDEX],
            fieldValues[FIELD_ATTRIBUTES], fieldValues[FIELD_FILES],
            fieldValues[FIELD_FOLDERS], newroot, parentMap,
            fieldValues[FIELD_SCAN_OUTCOME], fieldValues[FIELD_SCAN_ERROR]))
        {
            delete newroot;
            return nullptr;
        }
    }

    FinalizeImportedResults(newroot);

    return newroot;
}

static constexpr std::string_view ScanHeader = "Type\tPath\tBytes\tDiskBytes\tModifiedUTC\tFlags\tExtension\tDirectFiles\tDirectFolders\tTotalFiles\tTotalFolders\tStatus";
static constexpr std::string_view PreviewScanHeader = "Type\tPath\tBytes\tDiskBytes\tModifiedUTC\tFlags\tExtension\tCategory\tDirectFiles\tDirectFolders\tTotalFiles\tTotalFolders\tStatus";
static constexpr std::string_view CompactScanHeader = "Type\tPath\tBytes\tDiskBytes\tModifiedUTC\tFlags\tStatus";
static constexpr std::string_view ScanEnd = "DriveToolkit Scan End";
static bool IsScanTsv(const std::wstring& path)
{
    return _wcsicmp(std::filesystem::path(path).extension().c_str(), L".tsv") == 0;
}

// Stable on-disk labels, independent of the native enum bit positions.
struct ScanLabel { ITEMTYPE value; std::wstring_view label; };
static constexpr ScanLabel scanTypes[] = {
    { IT_DIRECTORY, L"D" }, { IT_FILE, L"F" }, { IT_DRIVE, L"Drive" },
    { IT_MYCOMPUTER, L"Computer" }, { IT_FREESPACE, L"Free" }, { IT_UNKNOWN, L"Unknown" }
};
static constexpr ScanLabel scanFlags[] = {
    { ITF_REMOTE, L"remote" }, { ITF_MTP, L"mtp" }, { ITF_WSL, L"wsl" },
    { ITRP_SYMLINK, L"symlink" }, { ITRP_MOUNT, L"mount" }, { ITRP_JUNCTION, L"junction" },
    { ITRP_CLOUD, L"cloud" }, { ITF_RESERVED, L"reserved" }
};

static CItem* LoadScanTsv(std::ifstream& reader, CProgressDlg* progress, ULONGLONG bytes)
{
    CItem* root = nullptr;
    std::unordered_map<std::wstring, CItem*, string_hash, std::equal_to<>> parents;
    std::string line;
    if (!std::getline(reader, line)) return nullptr;
    const size_t width = line == ScanHeader ? 12 : line == CompactScanHeader ? 7 : line == PreviewScanHeader ? 13 : 0;
    if (!width) return nullptr;
    ULONGLONG readBytes = line.size()+1;
    size_t records = 0;
    while (std::getline(reader, line))
    {
        // tellg includes actual newline bytes and encoding; update in batches.
        if (progress && (++records % 256 == 0))
        {
            const auto position = reader.tellg();
            if (position >= 0) readBytes = static_cast<ULONGLONG>(position);
            progress->SetWorkProgress(L"Reading scan (bytes)",readBytes,bytes);
        }
        if (line == ScanEnd && root && reader.peek() == EOF && !reader.bad())
        {
            if (progress) progress->SetWorkProgress(L"Rebuilding inventory",0,0);
            FinalizeImportedResults(root, true);
            return root;
        }
        if (line.empty() || line.size() > INT_MAX || line.contains('\0')) break;
        std::wstring row(line.size(), L'\0');
        const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(),
            static_cast<int>(line.size()), row.data(), static_cast<int>(row.size()));
        if (!n) break;
        row.resize(n);
        std::array<std::wstring_view, 13> fields{};
        size_t count = 0;
        for (auto part : row | std::views::split(L'\t'))
        {
            if (count == fields.size()) { count = 0; break; }
            fields[count++] = std::wstring_view(part.begin(), part.end());
        }
        if (count != width) break;
        // Analysis columns are derived. Rebuild counts from the actual tree on import.
        const auto kind = fields[0], path = fields[1], bytes = fields[2], disk = fields[3];
        const auto modified = fields[4], flags = fields[5], status = fields[width - 1];
        const auto type = std::ranges::find(scanTypes, kind, &ScanLabel::label);
        if (type == std::end(scanTypes) || path.empty() ||
            std::ranges::find(scanOutcomes, status) == scanOutcomes.end()) break;
        ITEMTYPE raw = type->value | ITF_DONE;
        if (!root) raw = raw | ITF_ROOTITEM;
        auto attrs = flags.substr(0, flags.find(L'|'));
        for (auto part : flags | std::views::split(L'|') | std::views::drop(1))
        {
            const auto flag = std::ranges::find(scanFlags, std::wstring_view(part.begin(), part.end()), &ScanLabel::label);
            if (flag == std::end(scanFlags)) { delete root; return nullptr; }
            raw = raw | flag->value;
        }
        const auto decimal = [](std::wstring_view value) {
            return !value.empty() && value.find_first_not_of(L"0123456789") == value.npos &&
                (value.size() < 20 || (value.size() == 20 && value <= L"18446744073709551615"));
        };
        if (!decimal(bytes) || (!disk.empty() && !decimal(disk)) ||
            modified.size() != 20 || ToTimePoint(FromTimeString(modified)) != WideToUtf8(modified)) break;
        std::wstring name(path);
        if (!BuildAndAttachItem(name, std::format(L"{:X}", std::to_underlying(raw)), modified,
            disk.empty() ? L"0" : disk, bytes, L"0", attrs, L"0", L"0", root, parents, status)) break;
    }
    delete root;
    return nullptr;
}

CItem* LoadResults(const std::wstring& path, CProgressDlg* progress)
{
    std::ifstream reader(path);
    std::vector<char> buffer(1ul * wds::Mi);
    reader.rdbuf()->pubsetbuf(buffer.data(), buffer.size());
    if (!reader.is_open()) return nullptr;

    char bom[3] = {};
    if (reader.read(bom, 3); std::string_view(bom, 3) != "\xEF\xBB\xBF")
    {
        reader.clear();
        reader.seekg(0);
    }

    if (IsScanTsv(path))
    {
        std::error_code error;
        const auto bytes = std::filesystem::file_size(path,error);
        if (progress) progress->SetWorkProgress(L"Reading scan (bytes)",0,error ? 0 : bytes);
        return LoadScanTsv(reader,progress,error ? 0 : bytes);
    }
    if (progress) progress->SetWorkProgress(L"Reading legacy inventory",0,0);
    return IsJsonPath(path) ? LoadResultsJson(reader) : LoadResultsCsv(reader, IsTextSnapshot(path));
}

// Walk the item tree depth-first, parents before children, and return a flat ordered list
static std::vector<const CItem*> CollectItems(CItem* rootItem)
{
    std::vector<const CItem*> items;
    items.reserve(static_cast<size_t>(rootItem->GetItemsCount()) + 1);

    std::vector queue({ rootItem });
    while (!queue.empty()) [[msvc::forceinline_calls]]
    {
        const CItem* qitem = queue.back();
        queue.pop_back();

        if (qitem->IsTypeOrFlag(IT_HLINKS)) continue;

        items.push_back(qitem);
        if (qitem->IsLeaf()) continue;

        // Children are taken from the back, so WSL trees sort last to follow their folder directly
        std::vector<CItem*> children = qitem->GetChildren();
        std::ranges::sort(children, [](auto a, auto b)
        {
            if (a->IsWslRoot() != b->IsWslRoot()) return b->IsWslRoot();
            return _wcsicmp(a->GetNameView().data(), b->GetNameView().data()) > 0;
        });

        queue.append_range(children);
    }
    return items;
}

// Compute adjusted physical sizes (undoes hardlink accounting)
static std::unordered_map<const CItem*, LONGLONG>
    ComputeAdjustedSizes(const std::vector<const CItem*>& items)
{
    std::unordered_map<const CItem*, LONGLONG> adjustedSizes;
    for (const auto* item : items) [[msvc::forceinline_calls]]
    {
        if (item->IsTypeOrFlag(IT_DRIVE))
            if (const auto hlinks = item->FindHardlinksItem(); hlinks != nullptr)
            {
                adjustedSizes[item] -= hlinks->GetSizePhysicalRaw();
                if (const auto root = item->GetParent(); root != nullptr)
                    adjustedSizes[root] -= hlinks->GetSizePhysicalRaw();
            }

        if (!item->IsTypeOrFlag(ITF_HARDLINK)) continue;
        for (const CItem* p = item->GetParent(); p != nullptr; p = p->GetParent())
        {
            adjustedSizes[p] += item->GetSizePhysicalRaw();
        }
    }
    return adjustedSizes;
}

static constexpr size_t ReportBufferSize = 64 * 1024;

// Open the report file, or standard output when the path is a dash.
static std::ofstream OpenReport(const std::wstring& path)
{
    if (path != L"-")
    {
        const std::filesystem::path destination(path);
        // An alternate data stream can modify an existing file even with exclusive creation.
        if (destination.filename().native().contains(L':')) return {};
        return std::ofstream(destination, std::ios::binary | std::ios::noreplace);
    }
    const int fd = _fileno(stdout);
    if (fd < 0 || _setmode(fd, _O_BINARY) == -1) return {};
    return std::ofstream(stdout);
}

// Write complete rows in chunks while retaining the buffer for the next rows.
static bool FlushReportBuffer(std::ofstream& outf, std::string& buffer, const bool finish = false)
{
    if (buffer.size() < ReportBufferSize && !finish) return true;
    outf.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    buffer.clear();
    if (finish) outf.flush();
    return outf.good();
}

static bool SaveCsv(std::ofstream& outf, const std::vector<std::wstring>& cols, const auto& items,
    const bool trailingNewline, const auto& writeItem)
{
    std::string buffer;
    buffer.reserve(ReportBufferSize);
    for (const auto& col : cols)
    {
        if (!buffer.empty()) buffer += ',';
        buffer += QuoteAndConvert(col);
    }

    // Separate records with CRLF and retain each report's final-line convention.
    for (const auto& item : items)
    {
        buffer += "\r\n";
        writeItem(item, buffer);
        if (!FlushReportBuffer(outf, buffer)) return false;
    }
    if (trailingNewline) buffer += "\r\n";
    return FlushReportBuffer(outf, buffer, true);
}

static bool SaveResultsCsv(std::ofstream& outf, const std::vector<const CItem*>& items,
    const std::vector<std::wstring>& cols, const std::unordered_map<const CItem*, LONGLONG>& adjustedSizes,
    const bool includeOwner)
{
    return SaveCsv(outf, cols, items, false, [&](const CItem* item, std::string& buffer)
    {
        const bool nonPathItem = item->IsTypeOrFlag(IT_MYCOMPUTER);
        const ITEMTYPE itemType = item->GetRawType() & ~ITF_HARDLINK & ~ITHASH_MASK & ~ITF_EXTDATA;
        const auto adjIt = adjustedSizes.find(item);
        const auto adjustedSize = adjIt != adjustedSizes.end() ? adjIt->second : 0;
        // MTP indices are process-local path registrations and must not be serialized
        const ULONGLONG index = item->IsTypeOrFlag(ITF_MTP) ? 0 : item->GetIndex();
        std::format_to(std::back_inserter(buffer), "{},{},{},{},{},{},{},0x{:08X},0x{:016X}",
            QuoteAndConvert(nonPathItem ? item->GetName() : item->GetPath()),
            item->GetFilesCount(),
            item->GetFoldersCount(),
            item->GetSizeLogical(),
            item->HasSizePhysical() ? std::to_string(item->GetSizePhysicalRaw() + adjustedSize) : std::string{},
            QuoteAndConvert(FormatAttributes(item->GetAttributes())),
            ToTimePoint(item->GetLastChange()),
            std::to_underlying(itemType),
            index);
        if (includeOwner) std::format_to(std::back_inserter(buffer), ",{}", QuoteAndConvert(item->GetOwner(true)));
        const auto& result = item->GetScanResult();
        std::format_to(std::back_inserter(buffer), ",{},{}",
            QuoteAndConvert(scanOutcomes[static_cast<size_t>(result.outcome)]),
            QuoteAndConvert(StorageSource::EscapeName(result.error, true)));
    });
}

// ── JSON save ─────────────────────────────────────────────────────────────────

static bool SaveJson(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const auto& items, const auto& writeItem)
{
    // Pre-quote all column key strings once.
    std::vector<std::string> keys;
    for (const auto& col : cols) keys.push_back(JsonQuoteW(col));

    std::string buffer = "[\r\n";
    buffer.reserve(ReportBufferSize);
    bool first = true;
    for (const auto& item : items)
    {
        if (!first) buffer += ",\r\n";
        first = false;
        writeItem(item, keys, buffer);
        if (!FlushReportBuffer(outf, buffer)) return false;
    }
    buffer += "\r\n]\r\n";
    return FlushReportBuffer(outf, buffer, true);
}

static bool SaveResultsJson(std::ofstream& outf,
    const std::vector<const CItem*>& items,
    const std::vector<std::wstring>& cols,
    const std::unordered_map<const CItem*, LONGLONG>& adjustedSizes,
    const bool includeOwner)
{
    return SaveJson(outf, cols, items, [&](const CItem* item, const auto& keys, std::string& buffer)
    {
        const bool nonPathItem = item->IsTypeOrFlag(IT_MYCOMPUTER);
        const ITEMTYPE itemType = item->GetRawType() & ~ITF_HARDLINK & ~ITHASH_MASK & ~ITF_EXTDATA;
        const auto adjIt = adjustedSizes.find(item);
        const auto adjustedSize = adjIt != adjustedSizes.end() ? adjIt->second : 0;
        // MTP indices are process-local path registrations and must not be serialized
        const ULONGLONG index = item->IsTypeOrFlag(ITF_MTP) ? 0 : item->GetIndex();

        // Write one JSON object per item
        const auto physical = item->HasSizePhysical() ?
            std::to_string(item->GetSizePhysicalRaw() + adjustedSize) : "null";
        std::format_to(std::back_inserter(buffer),
            "{{\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n"
            "  {}: {},\r\n  {}: {},\r\n  {}: \"0x{:08X}\",\r\n  {}: \"0x{:016X}\"",
            keys[FIELD_NAME], JsonQuoteW(nonPathItem ? item->GetName() : item->GetPath()),
            keys[FIELD_FILES], item->GetFilesCount(),
            keys[FIELD_FOLDERS], item->GetFoldersCount(),
            keys[FIELD_SIZE_LOGICAL], item->GetSizeLogical(),
            keys[FIELD_SIZE_PHYSICAL], physical,
            keys[FIELD_ATTRIBUTES], JsonQuoteW(FormatAttributes(item->GetAttributes())),
            keys[FIELD_LAST_CHANGE], JsonQuote(ToTimePoint(item->GetLastChange())),
            keys[FIELD_ATTRIBUTES_WDS], std::to_underlying(itemType),
            keys[FIELD_INDEX], index);
        if (includeOwner)
            std::format_to(std::back_inserter(buffer), ",\r\n  {}: {}",
                keys[FIELD_OWNER], JsonQuoteW(item->GetOwner(true)));
        const auto& result = item->GetScanResult();
        std::format_to(std::back_inserter(buffer), ",\r\n  {}: {},\r\n  {}: {}\r\n}}",
            keys[keys.size() - 2], JsonQuoteW(scanOutcomes[static_cast<size_t>(result.outcome)]),
            keys.back(), JsonQuoteW(StorageSource::EscapeName(result.error, true)));
    });
}

static bool SaveScanTsv(std::ofstream& out, const std::vector<const CItem*>& items,
    const std::unordered_map<const CItem*, LONGLONG>& adjusted, CProgressDlg* progress)
{
    std::string buffer(ScanHeader);
    if (progress) progress->SetWorkProgress(L"Writing scan records",0,items.size());
    for (const auto* item : items)
    {
        const auto type = std::ranges::find(scanTypes, item->GetRawType() & IT_MASK, &ScanLabel::value);
        if (type == std::end(scanTypes)) return false;
        const auto path = type->value == IT_MYCOMPUTER ? item->GetName() : item->GetPath();
        if (path.empty() || path.find_first_of(L"\t\r\n") != std::wstring::npos) return false;
        auto flags = FormatAttributes(item->GetAttributes());
        if (item->GetAttributes() != INVALID_FILE_ATTRIBUTES && (item->GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT))
            flags += L'@';
        for (const auto& flag : scanFlags)
            if (item->IsTypeOrFlag(flag.value)) { flags += L'|'; flags += flag.label; }
        const auto adjustment = adjusted.find(item);
        const auto disk = item->GetSizePhysicalRaw() + (adjustment == adjusted.end() ? 0 : adjustment->second);
        const bool file = type->value == IT_FILE;
        const auto ext = file ? item->GetExtension() : std::wstring{};
        if (ext.find_first_of(L"\t\r\n") != std::wstring::npos) return false;
        std::format_to(std::back_inserter(buffer), "\r\n{}\t{}\t{}\t{}\t{}\t{}\t{}\t",
            WideToUtf8(type->label), WideToUtf8(path), item->GetSizeLogical(),
            item->HasSizePhysical() ? std::to_string(disk) : std::string{},
            ToTimePoint(item->GetLastChange()), WideToUtf8(flags), WideToUtf8(ext));
        if (item->IsLeaf()) buffer += "\t\t\t\t";
        else
        {
            size_t files = 0, folders = 0;
            for (const auto* child : item->GetChildren())
            {
                if (child->IsTypeOrFlag(IT_FILE)) ++files;
                if (child->IsTypeOrFlag(IT_DIRECTORY)) ++folders;
            }
            std::format_to(std::back_inserter(buffer), "{}\t{}\t{}\t{}\t", files, folders,
                item->GetFilesCount(), item->GetFoldersCount());
        }
        buffer += WideToUtf8(scanOutcomes[static_cast<size_t>(item->GetScanResult().outcome)]);
        if (!FlushReportBuffer(out, buffer)) return false;
        if (progress) progress->Increment();
    }
    buffer += "\r\n";
    if (progress) progress->SetWorkProgress(L"Finalizing scan",0,0);
    buffer += ScanEnd;
    buffer += "\r\n";
    return FlushReportBuffer(out, buffer, true);
}

bool SaveResults(const std::wstring& path, CItem* rootItem, CProgressDlg* progress)
{
    if (progress) progress->SetWorkProgress(L"Preparing inventory",0,0);
    const std::vector<const CItem*> items       = CollectItems(rootItem);
    const auto                      adjustedSizes = ComputeAdjustedSizes(items);
    const bool includeOwner = !IsTextSnapshot(path) && COptions::IsColumnVisible(COptions::FileTreeColumnVisibility.Obj(), COL_OWNER);

    auto cols = IsTextSnapshot(path) ? SnapshotColumns() : GetScanColumns();
    if (!includeOwner) cols.erase(cols.begin() + FIELD_OWNER);

    std::ofstream outf = OpenReport(path);
    if (!outf.is_open()) return false;

    const bool saved = IsScanTsv(path) ? SaveScanTsv(outf, items, adjustedSizes,progress) : IsJsonPath(path)
        ? SaveResultsJson(outf, items, cols, adjustedSizes, includeOwner)
        : SaveResultsCsv(outf, items, cols, adjustedSizes, includeOwner);
    if (saved && IsTextSnapshot(path)) outf << "\r\n" << SnapshotEnd << "\r\n";
    if (path != L"-") outf.close();
    return saved && !outf.fail();
}

static std::vector<std::tuple<std::wstring, const CItem*, bool>>
    CollectAndSortDupes(const CItemDupe* rootDupe)
{
    std::vector<std::tuple<std::wstring, const CItem*, bool>> dupeItems;
    for (const auto& dupeGroup : rootDupe->GetChildren())
        for (const auto& dupeFile : dupeGroup->GetChildren())
            if (const auto* dupeItem = dupeFile->GetLinkedItem(); dupeItem != nullptr)
                dupeItems.emplace_back(dupeGroup->GetHash(), dupeItem, dupeGroup->IsSampled());

    std::ranges::sort(dupeItems, [](const auto& a, const auto& b)
    {
        const auto& [hashA, itemA, sampledA] = a;
        const auto& [hashB, itemB, sampledB] = b;
        const auto sizeA = itemA->GetSizeLogical();
        const auto sizeB = itemB->GetSizeLogical();
        if (sizeA != sizeB) return sizeA > sizeB;
        if (const int hashCmp = hashA.compare(hashB); hashCmp != 0) return hashCmp < 0;
        return itemA->ComparePath(itemB) < 0;
    });
    return dupeItems;
}

static bool SaveDuplicatesCsv(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const std::vector<std::tuple<std::wstring, const CItem*, bool>>& dupeItems)
{
    return SaveCsv(outf, cols, dupeItems, true, [](const auto& dupe, std::string& buffer)
    {
        const auto& [hash, linkedItem, sampled] = dupe;
        std::format_to(std::back_inserter(buffer), "{},{},{},{},{},{},{}",
            QuoteAndConvert(hash),
            QuoteAndConvert(linkedItem->GetPath()),
            linkedItem->GetSizeLogical(),
            linkedItem->GetSizePhysicalRaw(),
            ToTimePoint(linkedItem->GetLastChange()),
            QuoteAndConvert(FormatAttributes(linkedItem->GetAttributes())),
            sampled);
    });
}

// ── JSON dupe save ─────────────────────────────────────────────────────────────

static bool SaveDuplicatesJson(std::ofstream& outf,
    const std::vector<std::wstring>& cols,
    const std::vector<std::tuple<std::wstring, const CItem*, bool>>& dupeItems)
{
    // cols order: HASH, NAME, SIZE_LOGICAL, SIZE_PHYSICAL, LAST_CHANGE, ATTRIBUTES, SAMPLED_HASH
    return SaveJson(outf, cols, dupeItems, [&](const auto& dupe, const auto& keys, std::string& buffer)
    {
        const auto& [hash, item, sampled] = dupe;
        std::format_to(std::back_inserter(buffer),
            "{{\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n"
            "  {}: {},\r\n  {}: {},\r\n  {}: {}\r\n}}",
            keys[0], JsonQuoteW(hash),
            keys[1], JsonQuoteW(item->GetPath()),
            keys[2], item->GetSizeLogical(),
            keys[3], item->GetSizePhysicalRaw(),
            keys[4], JsonQuote(ToTimePoint(item->GetLastChange())),
            keys[5], JsonQuoteW(FormatAttributes(item->GetAttributes())),
            keys[6], sampled);
    });
}

// ── public dispatcher ─────────────────────────────────────────────────────────

bool SaveDuplicates(const std::wstring& path, const CItemDupe* rootDupe)
{
    std::ofstream outf = OpenReport(path);
    if (!outf.is_open()) return false;

    const std::vector cols =
    {
        Localization::Lookup(IDS_COL_HASH),
        Localization::Lookup(IDS_COL_NAME),
        Localization::Lookup(IDS_COL_SIZE_LOGICAL),
        Localization::Lookup(IDS_COL_SIZE_PHYSICAL),
        Localization::Lookup(IDS_COL_LAST_CHANGE),
        Localization::Lookup(IDS_COL_ATTRIBUTES),
        Localization::Lookup(IDS_COL_SAMPLED_HASH)
    };

    const auto dupeItems = CollectAndSortDupes(rootDupe);

    return IsJsonPath(path)
        ? SaveDuplicatesJson(outf, cols, dupeItems)
        : SaveDuplicatesCsv (outf, cols, dupeItems);
}

// ── permissions save ──────────────────────────────────────────────────────────

static bool SavePermissionsCsv(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const std::vector<const CItemPerm*>& items)
{
    return SaveCsv(outf, cols, items, true, [](const CItemPerm* item, std::string& buffer)
    {
        std::format_to(std::back_inserter(buffer), "{},{},{},{},{},0x{:08X},{}",
            QuoteAndConvert(item->GetPath()),
            QuoteAndConvert(item->GetAccount()),
            QuoteAndConvert(CItemPerm::GetAccessTypeName(item->IsDeny())),
            QuoteAndConvert(CItemPerm::GetRightsLevelName(CItemPerm::ComputeRightsLevel(item->GetAccessMask()))),
            QuoteAndConvert(item->GetAppliesText()),
            item->GetAccessMask(),
            QuoteAndConvert(CItemPerm::GetInheritedName(item->IsInheritanceDisabled())));
    });
}

static bool SavePermissionsJson(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const std::vector<const CItemPerm*>& items)
{
    // cols order: NAME, ACCOUNT, ACCESS, RIGHTS, APPLIES_TO, MASK, INHERITED
    return SaveJson(outf, cols, items, [&](const CItemPerm* item, const auto& keys, std::string& buffer)
    {
        std::format_to(std::back_inserter(buffer),
            "{{\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n"
            "  {}: {},\r\n  {}: \"0x{:08X}\",\r\n  {}: {}\r\n}}",
            keys[0], JsonQuoteW(item->GetPath()),
            keys[1], JsonQuoteW(item->GetAccount()),
            keys[2], JsonQuoteW(CItemPerm::GetAccessTypeName(item->IsDeny())),
            keys[3], JsonQuoteW(CItemPerm::GetRightsLevelName(CItemPerm::ComputeRightsLevel(item->GetAccessMask()))),
            keys[4], JsonQuoteW(item->GetAppliesText()),
            keys[5], item->GetAccessMask(),
            keys[6], JsonQuoteW(CItemPerm::GetInheritedName(item->IsInheritanceDisabled())));
    });
}

bool SavePermissions(const std::wstring& path, const std::vector<const CItemPerm*>& items)
{
    std::ofstream outf = OpenReport(path);
    if (!outf.is_open()) return false;

    const std::vector cols =
    {
        Localization::Lookup(IDS_COL_NAME),
        Localization::Lookup(IDS_COL_ACCOUNT),
        Localization::Lookup(IDS_COL_ACCESS),
        Localization::Lookup(IDS_COL_RIGHTS),
        Localization::Lookup(IDS_COL_APPLIES_TO),
        Localization::Lookup(IDS_COL_MASK),
        Localization::Lookup(IDS_COL_INHERITANCE)
    };

    return IsJsonPath(path)
        ? SavePermissionsJson(outf, cols, items)
        : SavePermissionsCsv (outf, cols, items);
}
