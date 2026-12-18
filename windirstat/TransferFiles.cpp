// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pch.h"
#include "TransferFiles.h"
#include <objbase.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#include <filesystem>
#include <fstream>
#include <random>
#include <map>
#include <set>

#pragma comment(lib, "ole32.lib")

namespace DriveToolkit
{
namespace
{
namespace fs = std::filesystem;
using Handle = SmartPointer<HANDLE, decltype(&CloseHandle)>;
constexpr std::wstring_view StateFolder = L".DriveToolkit-state";
constexpr std::wstring_view CopiedManifest = L"Copied-filing-list.tsv"; // legacy reader only
constexpr std::wstring_view NetManifest = L"Net-filing-list.tsv";
constexpr std::string_view CopiedManifestHeader = "DriveToolkit Copied Filing List v1";
constexpr std::wstring_view LongPrefix = L"\\\\?\\";

std::string FailureReason(DWORD code)
{
    switch (code)
    {
    case ERROR_FILE_NOT_FOUND: return "The file is missing or was renamed";
    case ERROR_PATH_NOT_FOUND: return "The folder is missing or its drive is disconnected";
    case ERROR_BAD_PATHNAME: return "The source folder does not match the filing list";
    case ERROR_INVALID_DATA: return "The filing list is corrupt, incomplete, or contains an invalid row";
    case ERROR_INVALID_NAME: return "The path is invalid or uses an unsupported format";
    case ERROR_ACCESS_DENIED: return "Access was denied";
    case ERROR_CANT_ACCESS_FILE: return "The path uses an unsupported link or reparse point";
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION: return "Another process has locked the file";
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL: return "The destination is out of space";
    case ERROR_FILE_TOO_LARGE: return "The file exceeds the destination filesystem's size limit";
    case ERROR_FILE_OFFLINE: return "The cloud file must be downloaded first";
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return "A file or folder already exists at the output path";
    case ERROR_WRITE_PROTECT: return "The destination is write protected";
    case ERROR_BAD_NETPATH:
    case ERROR_NETNAME_DELETED:
    case ERROR_BAD_NET_NAME: return "The network share is unavailable";
    case ERROR_NOT_READY:
    case ERROR_DEVICE_NOT_CONNECTED: return "The storage device is disconnected or not ready";
    case ERROR_CRC: return "The copied bytes failed verification";
    case ERROR_OPEN_FAILED: return "The file could not be opened";
    default: return std::format("Windows error {}", code);
    }
}

[[noreturn]] void Error(const DWORD error = GetLastError(), const char* reason = "")
{
    throw std::system_error(static_cast<int>(error), std::system_category(), *reason ? reason : FailureReason(error));
}

constexpr std::wstring_view LongUncPrefix = L"\\\\?\\UNC\\";

std::wstring PlainPath(std::wstring_view path)
{
    if (path.starts_with(LongUncPrefix)) return L"\\\\" + std::wstring(path.substr(LongUncPrefix.size()));
    if (path.starts_with(LongPrefix)) path.remove_prefix(LongPrefix.size());
    return std::wstring(path);
}

bool IsSafeComponent(std::wstring_view name)
{
    return !name.empty() && name != L"." && name != L".." &&
        name.find_first_of(L":/*?\"<>|\r\n\t") == std::wstring_view::npos &&
        name.find(L'\0') == std::wstring_view::npos && name.back() != L'.' && name.back() != L' ';
}

bool IsCloudPlaceholder(HANDLE handle)
{
    FILE_ATTRIBUTE_TAG_INFO info{};
    return GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info)) &&
        (info.ReparseTag & ~IO_REPARSE_TAG_CLOUD_MASK) == IO_REPARSE_TAG_CLOUD;
}

// Exclusive access against replacement while an operation descends into a directory.
Handle OpenDirectory(const fs::path& path)
{
    Handle handle(CloseHandle, CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!handle.IsValid()) Error();
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) Error();
    if (!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) Error(ERROR_DIRECTORY);
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !IsCloudPlaceholder(handle))
        Error(ERROR_CANT_ACCESS_FILE);
    return handle;
}

size_t RootLength(std::wstring_view path)
{
    if (path.size() >= 3 && path[1] == L':' && path[2] == L'\\' &&
        ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')))
        return 3;
    if (!path.starts_with(L"\\\\")) return 0;
    const auto serverEnd = path.find(L'\\', 2);
    if (serverEnd == path.npos || !IsSafeComponent(path.substr(2, serverEnd - 2))) return 0;
    const auto shareEnd = path.find(L'\\', serverEnd + 1);
    const auto share = path.substr(serverEnd + 1, shareEnd == path.npos ? path.npos : shareEnd - serverEnd - 1);
    if (!IsSafeComponent(share)) return 0;
    return shareEnd == path.npos ? path.size() : shareEnd + 1;
}

fs::path LongPath(std::wstring_view path)
{
    if (!IsFilingListPath(path)) Error(ERROR_INVALID_NAME);
    const auto plain = PlainPath(path);
    if (plain.starts_with(L"\\\\")) return fs::path(std::wstring(LongUncPrefix) + plain.substr(2));
    return fs::path(std::wstring(LongPrefix) + plain);
}

std::vector<Handle> PinDirectories(const fs::path& path)
{
    const auto plain = PlainPath(path.native());
    const auto root = RootLength(plain);
    if (!root) Error(ERROR_INVALID_NAME);
    auto current = LongPath(std::wstring_view(plain).substr(0, root));
    auto rest = std::wstring_view(plain).substr(root);
    std::vector<Handle> pins;
    pins.push_back(OpenDirectory(current));
    while (!rest.empty())
    {
        const auto separator = rest.find(L'\\');
        current /= rest.substr(0, separator);
        pins.push_back(OpenDirectory(current));
        if (separator == rest.npos) break;
        rest.remove_prefix(separator + 1);
    }
    return pins;
}

std::vector<Handle> OpenTransferFolder(const std::wstring& path, std::string_view role)
{
    try { return PinDirectories(LongPath(path)); }
    catch (const std::system_error& failure)
    {
        throw std::system_error(failure.code(), std::format("Opening {} folder {}. {}", role, EncodeFilingPath(path), FailureReason(failure.code().value())));
    }
}

std::wstring Canonical(HANDLE handle)
{
    DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_GUID;
    DWORD length = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
    const DWORD volumeError = length ? ERROR_SUCCESS : GetLastError();
    const bool useFallback = volumeError == ERROR_PATH_NOT_FOUND || volumeError == ERROR_NOT_SUPPORTED ||
        volumeError == ERROR_INVALID_FUNCTION;
    if (useFallback)
    {
        // Mapped shares have a normalized UNC name but no local volume GUID.
        flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
        length = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
    }
    if (!length) Error();
    std::wstring result(length, L'\0');
    const DWORD actual = GetFinalPathNameByHandleW(handle, result.data(), length, flags);
    if (!actual) Error();
    if (actual >= length) Error(ERROR_INSUFFICIENT_BUFFER);
    result.resize(actual);
    if (useFallback && !result.starts_with(LongUncPrefix))
    {
        // Some local filesystems have an NT device name without a volume GUID.
        flags = FILE_NAME_NORMALIZED | VOLUME_NAME_NT;
        const DWORD required = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
        if (!required) Error();
        result.resize(required);
        const auto written = GetFinalPathNameByHandleW(handle, result.data(), required, flags);
        if (!written) Error();
        if (written >= required) Error(ERROR_INSUFFICIENT_BUFFER);
        result.resize(written);
    }
    if (!result.ends_with(L'\\')) result += L'\\';
    return result;
}

// Compare complete path components, including the volume/share prefix.
bool WithinPath(std::wstring_view path, std::wstring_view root, bool ignoreCase)
{
    if (root.ends_with(L'\\')) root.remove_suffix(1);
    if (path.size() < root.size() || (path.size() > root.size() && path[root.size()] != L'\\')) return false;
    return CompareStringOrdinal(path.data(), static_cast<int>(root.size()), root.data(),
        static_cast<int>(root.size()), ignoreCase) == CSTR_EQUAL;
}

struct OrdinalIgnoreCase
{
    bool operator()(const std::wstring& left, const std::wstring& right) const
    {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

bool SameDirectory(const BY_HANDLE_FILE_INFORMATION& left, const BY_HANDLE_FILE_INFORMATION& right)
{
    return (left.nFileIndexHigh || left.nFileIndexLow) && left.dwVolumeSerialNumber == right.dwVolumeSerialNumber &&
        left.nFileIndexHigh == right.nFileIndexHigh && left.nFileIndexLow == right.nFileIndexLow;
}

bool IndependentFile(const BY_HANDLE_FILE_INFORMATION& source, const BY_HANDLE_FILE_INFORMATION& copy)
{
    return (source.nFileIndexHigh || source.nFileIndexLow) && (copy.nFileIndexHigh || copy.nFileIndexLow) &&
        !SameDirectory(source, copy);
}

std::uint64_t LogicalSize(const BY_HANDLE_FILE_INFORMATION& info)
{
    return (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
}

std::string DirectoryIdentity(const BY_HANDLE_FILE_INFORMATION& info)
{
    return std::format("{:08x}:{:08x}{:08x}", info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow);
}

std::string RootMetadata(const fs::path& root, HANDLE directory, bool identity = true)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(directory, &info)) Error();
    auto name = root.filename();
    if (name.empty()) name = root.parent_path().filename();
    if (name.empty()) name = fs::path(PlainPath(root.native())).root_name();
    auto record = std::format("root\t{}\t{}", EncodeFilingPath(name.native()), std::bit_cast<std::uint64_t>(info.ftCreationTime));
    if (identity) record += '\t' + DirectoryIdentity(info);
    return record;
}

bool IsRelativeEntry(std::wstring_view path)
{
    return !path.empty() && !path.ends_with(L'\\') &&
        IsFilingListPath(L"C:\\" + std::wstring(path));
}

std::wstring UniqueName()
{
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) Error(ERROR_GEN_FAILURE);
    std::array<wchar_t, 40> name{};
    if (!StringFromGUID2(id, name.data(), static_cast<int>(name.size()))) Error(ERROR_GEN_FAILURE);
    return std::wstring(name.data() + 1, 36);
}

Handle MakeDirectory(const fs::path& path)
{
    if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) Error();
    return OpenDirectory(path);
}

bool ReadListLine(std::istream& input, std::string& line)
{
    constexpr size_t maxLine = 131072;
    line.clear();
    for (int c; (c = input.get()) != EOF;)
    {
        if (c == '\n') break;
        if (line.size() >= maxLine) Error(ERROR_INVALID_DATA);
        line.push_back(static_cast<char>(c));
    }
    if (input.bad() || (input.fail() && !input.eof())) Error(ERROR_READ_FAULT);
    if (line.ends_with('\r')) line.pop_back();
    return !line.empty() || !input.eof();
}

std::wstring DecodeLine(std::string_view line)
{
    if (line.size() > 131072) Error(ERROR_FILENAME_EXCED_RANGE);
    const auto size = static_cast<int>(line.size());
    const auto count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), size, nullptr, 0);
    if (!count) Error();
    std::wstring path(count, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), size, path.data(), count)) Error();
    return path;
}

void CommitCopy(HANDLE output, const fs::path& finalName, bool approvedReplacement = false)
{
    const auto& name = finalName.native();
    std::vector<BYTE> data(offsetof(FILE_RENAME_INFO, FileName) + (name.size() + 1) * sizeof(wchar_t), 0);
    const auto rename = reinterpret_cast<FILE_RENAME_INFO*>(data.data());
    rename->ReplaceIfExists = approvedReplacement ? TRUE : FALSE; // VERIFIED_DESTINATION_REPLACEMENT_ONLY
    rename->FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::memcpy(rename->FileName, name.data(), rename->FileNameLength);
    if (!SetFileInformationByHandle(output, FileRenameInfo, rename, static_cast<DWORD>(data.size()))) Error();
}

class Sha256
{
public:
    explicit Sha256(BCRYPT_ALG_HANDLE algorithm)
    {
        if (BCryptCreateHash(algorithm, &handle, nullptr, 0, nullptr, 0, 0) < 0) Error(ERROR_GEN_FAILURE);
    }
    void Update(BYTE* data, DWORD length)
    {
        if (BCryptHashData(handle, data, length, 0) < 0) Error(ERROR_GEN_FAILURE);
    }
    std::array<BYTE, 32> Finish()
    {
        std::array<BYTE, 32> digest{};
        if (BCryptFinishHash(handle, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0)
            Error(ERROR_GEN_FAILURE);
        return digest;
    }
private:
    SmartPointer<BCRYPT_HASH_HANDLE, decltype(&BCryptDestroyHash)> handle{BCryptDestroyHash};
};

std::string ReceiptField(std::wstring_view value)
{
    if (value.empty()) return {};
    std::string field = "\"";
    for (char c : EncodeFilingPath(value))
    {
        if (c == '"') field += '"';
        field += c;
    }
    return field + '"';
}

bool InSample(std::string_view encoded, unsigned percent, std::uint64_t seed)
{
    // Stable per-path sampling is independent of directory enumeration order.
    std::uint64_t hash = 14695981039346656037ull ^ seed;
    for (const unsigned char byte : encoded) hash = (hash ^ byte) * 1099511628211ull;
    return hash % 100 < percent;
}

class Transfer
{
public:
    Transfer(TransferResult& result, std::function<bool()> cancelled, const TransferProgress& progress)
        : result(result), cancelled(std::move(cancelled)), progress(progress), buffer(1024 * 1024)
    {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
            Error(ERROR_GEN_FAILURE);
    }

    void LoadHistory(const fs::path& destination)
    {
        std::error_code error;
        for (auto it = fs::directory_iterator(destination, error); !error && it != fs::directory_iterator{} && !cancelled();
            it.increment(error))
        {
            const auto& path = it->path();
            if (!path.filename().native().starts_with(L"DriveToolkit-Copy-")) continue;
            try
            {
                const auto pin = OpenDirectory(path);
                const auto net = path / NetManifest;
                if (GetFileAttributesW(net.c_str()) != INVALID_FILE_ATTRIBUTES)
                {
                    ReadNetHistory(net,path);
                    continue;
                }
                const auto manifest = path / CopiedManifest;
                if (GetFileAttributesW(manifest.c_str()) != INVALID_FILE_ATTRIBUTES)
                {
                    ReadHistory(manifest,path,true);
                    continue;
                }
                const auto readRecords = [&](const fs::path& directory) {
                    for (const auto& entry : fs::directory_iterator(directory))
                    {
                        if (cancelled()) break;
                        const auto& filename = entry.path();
                        const auto name = filename.filename().native();
                        if (name != L"Verified-history.tsv" && !(name.starts_with(L"Verified-history-") && name.ends_with(L".tsv"))) continue;
                        ReadHistory(filename,path);
                    }
                };
                readRecords(path);
                const auto state=path/StateFolder;
                if (GetFileAttributesW(state.c_str()) != INVALID_FILE_ATTRIBUTES)
                {
                    const auto statePin=OpenDirectory(state);
                    readRecords(state);
                }
            }
            catch (const std::system_error&) { continue; }
        }
    }

    void ReadNetHistory(const fs::path& filename, const fs::path& path)
    {
        const Handle pin(CloseHandle,CreateFileW(filename.c_str(),GENERIC_READ,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!pin.IsValid() || !GetFileInformationByHandle(pin,&info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return;
        std::ifstream list(filename,std::ios::binary);
        std::string line;
        if (!ReadListLine(list,line) || line!=SnapshotFilingListHeader ||
            !ReadListLine(list,line) || !line.starts_with("root\t")) return;
        const auto root=DecodeLine(std::string_view(line).substr(5));
        if (!IsFilingListPath(root)) return;
        std::vector<std::pair<std::wstring,PriorCopy>> rows;
        while (!cancelled() && ReadListLine(list,line))
        {
            if (line==FilingListFooter)
            {
                if (!ReadListLine(list,line)) for (auto& [original,copy] : rows)
                    previous[original].push_back(std::move(copy));
                return;
            }
            if (!line.starts_with("F\t")) continue;
            const auto tab=line.find('\t',2);
            if (tab==line.npos) return;
            const auto relative=DecodeLine(std::string_view(line).substr(2,tab-2));
            const auto layout=DecodeLine(std::string_view(line).substr(tab+1));
            if (!IsRelativeEntry(relative)||!IsRelativeEntry(layout)) return;
            rows.emplace_back((LongPath(root)/relative).native(),PriorCopy{path/layout,layout,{}});
        }
    }

    void ReadHistory(const fs::path& filename, const fs::path& path, bool manifest = false)
    {
        const Handle readPin(CloseHandle, CreateFileW(filename.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!readPin.IsValid() || !GetFileInformationByHandle(readPin, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return;
        std::ifstream records(filename, std::ios::binary);
        if (!records) return;
        std::string line;
        if(manifest && (!ReadListLine(records,line)||line!=CopiedManifestHeader)) return;
        while (!cancelled() && ReadListLine(records, line))
        {
            if(manifest)
            {
                if(!line.starts_with("F\t")) continue;
                line.erase(0,2);
            }
            const auto first = line.find('\t');
            const auto second = first == line.npos ? line.npos : line.find('\t', first + 1);
            if (second == line.npos || line.size() - second - 1 != 64) continue;
            const auto output = DecodeLine(std::string_view(line).substr(first + 1, second - first - 1));
            if (!IsRelativeEntry(output)) continue;
            auto original=DecodeLine(std::string_view(line).substr(0, first));
            if(manifest) original=LongPath(original).native();
            previous[original].push_back(
                {path / output, output, line.substr(second + 1)});
        }
    }

    std::string HashFile(HANDLE file)
    {
        Sha256 hash(algorithm);
        while (!cancelled())
        {
            DWORD read = 0;
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) Error();
            if (!read) return DigestText(hash.Finish());
            hash.Update(buffer.data(), read);
        }
        return {};
    }

    bool CheckPrevious(const fs::path& source, HANDLE current, const BY_HANDLE_FILE_INFORMATION& sourceInfo,
        const std::wstring& layout)
    {
        fs::path directCandidate;
        if (!directDestination.empty())
        {
            const auto candidate=directDestination/layout;
            if (GetFileAttributesW(candidate.c_str())!=INVALID_FILE_ATTRIBUTES)
            {
                directCandidate=candidate;
                previous[source.native()].push_back({candidate,layout,{}});
            }
        }
        const auto entry = previous.find(source.native());
        if (entry == previous.end() || std::ranges::none_of(entry->second, [&](const auto& copy)
            { return CompareStringOrdinal(copy.layout.c_str(),-1,layout.c_str(),-1,TRUE)==CSTR_EQUAL; })) return false;
        const auto digest = HashFile(current);
        if (digest.empty()) return false;
        if (!SetFilePointerEx(current, {}, nullptr, FILE_BEGIN)) Error();
        for (const auto& [path, priorLayout, expected] : entry->second)
        {
            if (cancelled()) return false;
            if (CompareStringOrdinal(layout.c_str(),-1,priorLayout.c_str(),-1,TRUE)!=CSTR_EQUAL) continue;
            (void)expected; // Recheck both live files; historical digests are not authoritative.
            if(!directCandidate.empty()&&existingPolicy!=ExistingFilePolicy::Separate&&
                CompareStringOrdinal(path.native().c_str(),-1,directCandidate.native().c_str(),-1,TRUE)!=CSTR_EQUAL) continue;
            try
            {
                const auto pins = PinDirectories(path.parent_path());
                const Handle oldCopy(CloseHandle, CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
                BY_HANDLE_FILE_INFORMATION info{};
                if (!oldCopy.IsValid() || !GetFileInformationByHandle(oldCopy, &info) ||
                    (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                    GetFileType(oldCopy) != FILE_TYPE_DISK || !IndependentFile(sourceInfo, info) || LogicalSize(info)!=LogicalSize(sourceInfo) || HashFile(oldCopy) != digest) continue;
                ++result.alreadyCopied;
                result.totals.verifiedBytes += LogicalSize(sourceInfo);
                receipt << "already_verified," << ReceiptField(source.native()) << ',' << ReceiptField(path.native()) <<
                    ",," << digest << ",,\n";
                return true;
            }
            catch (const std::system_error&) { continue; }
        }
        return false;
    }

    void Reconcile(const fs::path& source, HANDLE input, const BY_HANDLE_FILE_INFORMATION& sourceInfo,
        const fs::path& target, const fs::path& layout)
    {
        std::string digest;
        enum class Status { Missing, Changed, Failed, Verified };
        auto best = Status::Missing;
        fs::path candidate = target;
        DWORD error = ERROR_SUCCESS;
        const auto compare = [&](const fs::path& path)
        {
            if (cancelled()) return false;
            try
            {
                const auto pins = PinDirectories(path.parent_path());
                const Handle copy(CloseHandle, CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL |
                    FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
                if (!copy.IsValid()) Error();
                BY_HANDLE_FILE_INFORMATION info{};
                if (!GetFileInformationByHandle(copy, &info)) Error();
                if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                    GetFileType(copy) != FILE_TYPE_DISK || !IndependentFile(sourceInfo, info))
                    Error(ERROR_CANT_ACCESS_FILE);
                if (info.nFileSizeHigh == sourceInfo.nFileSizeHigh && info.nFileSizeLow == sourceInfo.nFileSizeLow)
                {
                    if (digest.empty()) digest = HashFile(input);
                    if (!digest.empty() && HashFile(copy) == digest)
                    {
                        candidate = path;
                        best = Status::Verified;
                        return true;
                    }
                }
                if (best == Status::Missing) { best = Status::Changed; candidate = path; }
            }
            catch (const std::system_error& failure)
            {
                const DWORD code = failure.code().value();
                if (code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND && best != Status::Failed)
                {
                    best = Status::Failed;
                    error = code;
                    candidate = path;
                }
            }
            return false;
        };
        if (!compare(target) && (existingPolicy==ExistingFilePolicy::Separate||
                GetFileAttributesW(target.c_str())==INVALID_FILE_ATTRIBUTES))
            if (const auto found = previous.find(source.native()); found != previous.end())
                for (const auto& copy : found->second)
                    if (CompareStringOrdinal(copy.layout.c_str(),-1,layout.native().c_str(),-1,TRUE)==CSTR_EQUAL && compare(copy.path)) break;
        if (cancelled()) return;

        const auto record = [&](const char* status, const std::string& hash)
        {
            if (receipt.is_open())
                receipt << status << ',' << ReceiptField(source.native()) << ',' << ReceiptField(candidate.native()) <<
                    ",," << hash << ",,\n";
        };
        if(precheckConflicts&&best!=Status::Missing)
        {
            CopyConflict row;
            row.source=source.native();row.destination=candidate.native();row.layout=layout.native();
            row.identical=best==Status::Verified;row.size=LogicalSize(sourceInfo);
            try
            {
                const auto pins=PinDirectories(candidate.parent_path());
                const Handle file(CloseHandle,CreateFileW(candidate.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
                    nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_OPEN_NO_RECALL,nullptr));
                BY_HANDLE_FILE_INFORMATION data{};
                if(file.IsValid()&&GetFileInformationByHandle(file,&data)&&
                    !(data.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE))&&
                    data.nNumberOfLinks==1&&IndependentFile(sourceInfo,data)&&GetFileType(file)==FILE_TYPE_DISK)
                {
                    row.identity=(static_cast<std::uint64_t>(data.nFileIndexHigh)<<32)|data.nFileIndexLow;
                    row.modified=(static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime)<<32)|data.ftLastWriteTime.dwLowDateTime;
                    row.volume=data.dwVolumeSerialNumber;
                    row.replaceable=best==Status::Changed&&row.identity!=0;
                }
            }
            catch(const std::system_error&) {}
            precheckConflicts->push_back(std::move(row));
        }
        switch (best)
        {
            case Status::Verified: ++result.alreadyCopied; record("verified", digest); break;
            case Status::Changed: ++result.changed; ++result.unverified; record("changed", {}); break;
            case Status::Missing: ++result.missing; ++result.unverified; record("missing", {}); break;
            case Status::Failed: Failure(source.native(), error, candidate.native()); break;
        }
    }

    static std::string DigestText(const std::array<BYTE, 32>& digest)
    {
        std::string text;
        text.reserve(64);
        for (BYTE byte : digest) text += std::format("{:02x}", byte);
        return text;
    }

    void VerifyResumedOutput(const fs::path& source, HANDLE input, const BY_HANDLE_FILE_INFORMATION& sourceInfo,
        const fs::path& output)
    {
        const Handle existing(CloseHandle, CreateFileW(output.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!existing.IsValid() || !GetFileInformationByHandle(existing, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            GetFileType(existing) != FILE_TYPE_DISK || !IndependentFile(sourceInfo, info))
            Error(ERROR_FILE_EXISTS);
        const auto digest = HashFile(input);
        if (cancelled()) return;
        if (digest.empty() || HashFile(existing) != digest)
        {
            if (cancelled()) return;
            Error(ERROR_FILE_EXISTS, "The existing output differs from the source. It was left untouched");
        }
        ++result.alreadyCopied;
        result.totals.verifiedBytes += LogicalSize(sourceInfo);
        receipt << "already_verified," << ReceiptField(source.native()) << ',' << ReceiptField(output.native()) <<
            ",," << digest << ",,\n";
        history << EncodeFilingPath(source.native()) << '\t' << EncodeFilingPath(output.lexically_relative(jobRoot).native()) <<
            '\t' << digest << '\n';
        history.flush();
    }

    void CopyFile(const fs::path& source, const fs::path& parent, const fs::path& name,
        const fs::path& layout, bool verifyOnly = false)
    {
        Handle input(CloseHandle, CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL, nullptr));
        if (!input.IsValid()) Error();
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(input, &info)) Error();
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || GetFileType(input) != FILE_TYPE_DISK)
            Error(ERROR_ACCESS_DENIED);
        if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        {
            if (!IsCloudPlaceholder(input)) Error(ERROR_CANT_ACCESS_FILE);
            constexpr DWORD unavailable = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
            if (info.dwFileAttributes & unavailable) Error(ERROR_FILE_OFFLINE);
        }

        auto finalName = parent / name;
        if (verifyOnly) { Reconcile(source, input, info, finalName, layout); return; }
        if (CheckPrevious(source, input, info, layout.native()) || cancelled()) return;

        // Only explicitly selected filing-list jobs may ignore or replace a
        // conflicting destination. Never act on unrelated same-name files.
        fs::path replacement;
        std::vector<Handle> replacementPins;
        Handle existing(CloseHandle,INVALID_HANDLE_VALUE);
        BY_HANDLE_FILE_INFORMATION existingInfo{};
        if (existingPolicy != ExistingFilePolicy::Separate && !directDestination.empty())
        {
            const auto direct=directDestination/layout;
            auto present=[](const fs::path& p) {
                const auto a=GetFileAttributesW(p.c_str());
                if(a!=INVALID_FILE_ATTRIBUTES) return true;
                const auto error=GetLastError();
                if(error!=ERROR_FILE_NOT_FOUND&&error!=ERROR_PATH_NOT_FOUND) Error(error);
                return false;
            };
            if(present(direct)) replacement=direct;
            else if(const auto prior=previous.find(source.native());prior!=previous.end())
            {
                std::set<std::wstring,OrdinalIgnoreCase> candidates;
                for(const auto& row:prior->second)
                    if(CompareStringOrdinal(row.layout.c_str(),-1,layout.native().c_str(),-1,TRUE)==CSTR_EQUAL&&
                        WithinPath(row.path.native(),directDestination.native(),true)&&present(row.path))
                        candidates.insert(row.path.native());
                if(candidates.size()>1&&existingPolicy==ExistingFilePolicy::Replace&&!reviewedOnly)
                    Error(ERROR_ALREADY_EXISTS,"Several earlier destination copies match; replacement is ambiguous");
                if(!candidates.empty()) replacement=*candidates.begin();
            }
            if(!replacement.empty())
            {
                const CopyConflict* approved=nullptr;
                if(reviewedOnly)
                    if(const auto found=reviewed.find(source.native());found!=reviewed.end())
                        for(const auto& row:found->second)
                            if(row.replace&&row.replaceable&&
                                CompareStringOrdinal(row.destination.c_str(),-1,replacement.native().c_str(),-1,TRUE)==CSTR_EQUAL&&
                                CompareStringOrdinal(row.layout.c_str(),-1,layout.native().c_str(),-1,TRUE)==CSTR_EQUAL)
                                {approved=&row;break;}
                if((reviewedOnly&&!approved)||(!reviewedOnly&&existingPolicy==ExistingFilePolicy::Ignore))
                {
                    ++result.ignoredExisting;
                    receipt<<"ignored_existing,"<<ReceiptField(source.native())<<','<<ReceiptField(replacement.native())<<",,,,\n";
                    return;
                }
                replacementPins=PinDirectories(replacement.parent_path());
                const auto destPins=PinDirectories(directDestination);
                if(!WithinPath(Canonical(replacementPins.back()),Canonical(destPins.back()),true))
                    Error(ERROR_BAD_PATHNAME,"Replacement is outside the selected destination");
                existing=Handle(CloseHandle,CreateFileW(replacement.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                    nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_OPEN_NO_RECALL,nullptr));
                if(!existing.IsValid()||!GetFileInformationByHandle(existing,&existingInfo)||
                    (existingInfo.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE))||
                    existingInfo.nNumberOfLinks!=1||GetFileType(existing)!=FILE_TYPE_DISK||!IndependentFile(info,existingInfo))
                    Error(ERROR_ACCESS_DENIED,"Existing destination is not a safely replaceable independent file");
                if(approved)
                {
                    const auto id=(static_cast<std::uint64_t>(existingInfo.nFileIndexHigh)<<32)|existingInfo.nFileIndexLow;
                    const auto modified=(static_cast<std::uint64_t>(existingInfo.ftLastWriteTime.dwHighDateTime)<<32)|existingInfo.ftLastWriteTime.dwLowDateTime;
                    if(id!=approved->identity||modified!=approved->modified||existingInfo.dwVolumeSerialNumber!=approved->volume)
                        Error(ERROR_FILE_EXISTS,"Destination changed after review; file not replaced");
                }
                finalName=replacement;
            }
        }
        if (replacement.empty() && GetFileAttributesW(finalName.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            if (!resuming) Error(ERROR_FILE_EXISTS);
            VerifyResumedOutput(source, input, info, finalName);
            return;
        }
        const auto size = LogicalSize(info);
        ULARGE_INTEGER available{};
        if (!GetDiskFreeSpaceExW(parent.c_str(), &available, nullptr, nullptr)) Error();
        if (size > maximumFileBytes) Error(ERROR_FILE_TOO_LARGE);
        if (size > available.QuadPart) Error(ERROR_DISK_FULL);
        Sha256 original(algorithm), copy(algorithm);
        const auto partial = (stateRoot.empty() ? parent : stateRoot) / (UniqueName() + L".partial");
        Handle output(CloseHandle, CreateFileW(partial.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!output.IsValid()) Error();
        std::uint64_t done = 0;
        if (progress) progress(false, 0, size);
        for (;;)
        {
            if (cancelled()) return;
            DWORD read = 0, written = 0;
            if (!ReadFile(input, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) Error();
            if (!read) break;
            if (!WriteFile(output, buffer.data(), read, &written, nullptr)) Error();
            if (written != read) Error(ERROR_WRITE_FAULT);
            original.Update(buffer.data(), read);
            done += read;
            if (progress) progress(false, done, size);
        }

        LARGE_INTEGER written{};
        if (!SetFileTime(output, &info.ftCreationTime, nullptr, &info.ftLastWriteTime) ||
            !FlushFileBuffers(output) || !GetFileSizeEx(output, &written)) Error();
        if (written.QuadPart != (static_cast<LONGLONG>(info.nFileSizeHigh) << 32 | info.nFileSizeLow))
            Error(ERROR_WRITE_FAULT);
        if (!SetFilePointerEx(output, {}, nullptr, FILE_BEGIN)) Error();
        done = 0;
        if (progress) progress(true, 0, size);
        for (;;)
        {
            if (cancelled()) return;
            DWORD read = 0;
            if (!ReadFile(output, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) Error();
            if (!read) break;
            copy.Update(buffer.data(), read);
            done += read;
            if (progress) progress(true, done, size);
        }
        const auto digest = original.Finish();
        if (done != size || digest != copy.Finish()) Error(ERROR_CRC);
        if (cancelled()) return;
        if(!replacement.empty())
        {
            // Keep the old file readable until the new bytes have passed SHA-256.
            // Reopen its path and compare identity immediately before publishing.
            Handle current(CloseHandle,CreateFileW(replacement.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            BY_HANDLE_FILE_INFORMATION now{};
            if(!current.IsValid()||!GetFileInformationByHandle(current,&now)||!SameDirectory(existingInfo,now)||
                CompareFileTime(&existingInfo.ftLastWriteTime,&now.ftLastWriteTime)!=0||
                LogicalSize(existingInfo)!=LogicalSize(now)||now.nNumberOfLinks!=1||
                (now.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
                Error(ERROR_FILE_EXISTS,"Destination changed during copying; original left untouched");
            if(cancelled()) return;
            current.Release(); existing.Release();
            CommitCopy(output,finalName,true); // VERIFIED_DESTINATION_REPLACEMENT_ONLY
            ++result.replacedExisting;
            // The replacement is outside the new job. Its existing location
            // remains valid; it must not appear as a new job-relative file.
            if(result.replacedExisting<=6) result.details+=L"\nReplaced: "+PlainPath(finalName.native());
        }
        else
        {
            CommitCopy(output,finalName);
            ++result.copied;
            history<<EncodeFilingPath(source.native())<<'\t'<<EncodeFilingPath(layout.native())<<'\t'<<DigestText(digest)<<'\n';
            history.flush();
        }
        result.totals.verifiedBytes += size;
        receipt<<(replacement.empty()?"verified,":"replaced,")<<ReceiptField(source.native())<<','<<ReceiptField(finalName.native())<<','<<size<<','<<DigestText(digest)<<",,\n";
    }

    void QueueRetry(std::wstring_view path, std::wstring_view layout = {})
    {
        if (result.retryListPath.empty())
        {
            const auto name = L"Retry-files-" + UniqueName() + L".txt";
            result.retryListPath = ((stateRoot.empty() ? fs::path(result.outputFolder) : stateRoot) / name).native();
            retryList.open(fs::path(result.retryListPath), std::ios::binary | std::ios::noreplace);
            if (retryRoot.empty()) retryList << FilingListHeader << '\n';
            else retryList << retryHeader << '\n' << retryMetadata << '\n';
        }
        if (retryRoot.empty()) retryList << EncodeFilingPath(PlainPath(path)) << '\n';
        else
        {
            const auto relative = fs::path(PlainPath(path)).lexically_relative(retryRoot).native();
            if (!IsRelativeEntry(relative)) return;
            retryList << "F\t" << EncodeFilingPath(relative);
            if (!layout.empty() && layout != relative) retryList << '\t' << EncodeFilingPath(layout);
            retryList << '\n';
        }
    }

    void CheckReservedLayout(const fs::path& relative) const
    {
        if(stateRoot.empty()||relative.empty()) return;
        const auto first=relative.begin()->native();
        if(CompareStringOrdinal(first.c_str(),-1,StateFolder.data(),-1,TRUE)==CSTR_EQUAL||
            CompareStringOrdinal(first.c_str(),-1,CopiedManifest.data(),-1,TRUE)==CSTR_EQUAL ||
            CompareStringOrdinal(first.c_str(),-1,NetManifest.data(),-1,TRUE)==CSTR_EQUAL)
            Error(ERROR_INVALID_NAME,"Destination path is reserved for DriveToolkit records");
    }

    void CopyListedFile(std::wstring_view path, const fs::path& destination,
        std::wstring_view scope, std::wstring_view layout = {}, bool directory = false, bool verifyOnly = false)
    {
        const auto source = LongPath(path);
        const auto sourcePins = PinDirectories(directory ? source : source.parent_path());
        if (!scope.empty())
        {
            const auto canonical = Canonical(sourcePins.back());
            if (!WithinPath(canonical, scope, false)) Error(ERROR_BAD_PATHNAME);
        }
        const auto plain = PlainPath(source.native());
        if (!layout.empty() && !IsRelativeEntry(layout)) Error(ERROR_INVALID_NAME);
        const auto fallback = plain.starts_with(L"\\\\") ? fs::path(plain.substr(2)) :
            fs::path(std::wstring(1, static_cast<wchar_t>(towupper(plain.front())))) / plain.substr(3);
        const auto relative = layout.empty() ? fallback : fs::path(layout);
        if(!verifyOnly) CheckReservedLayout(relative);
        auto [request, inserted] = outputs.try_emplace(relative.native(), source.native(), directory);
        if (!inserted)
        {
            if (request->second.first == source.native() && request->second.second == directory) return;
            Error(ERROR_FILE_EXISTS, "Multiple entries request the same destination name");
        }
        if (verifyOnly)
        {
            if (!directory) CopyFile(source, destination / relative.parent_path(), relative.filename(), relative, true);
            return;
        }
        auto parent = destination;
        std::vector<Handle> outputPins;
        for (const auto& component : relative.parent_path())
        {
            parent /= component;
            outputPins.push_back(MakeDirectory(parent));
        }
        if (directory) MakeDirectory(parent / relative.filename());
        else CopyFile(source, parent, relative.filename(), relative);
    }

    // Keep each directory handle open while its children are enumerated. The job
    // identity catches share aliases that can bypass a normalized path comparison.
    void WalkSource(const fs::path& source, HANDLE job, const auto& visit)
    {
        BY_HANDLE_FILE_INFORMATION jobInfo{};
        if (!GetFileInformationByHandle(job, &jobInfo)) Error();
        struct Frame { fs::directory_iterator it; Handle input; };
        std::vector<Frame> pending;
        pending.push_back({fs::directory_iterator(source), OpenDirectory(source)});
        while (!pending.empty() && !cancelled())
        {
            auto& frame = pending.back();
            if (frame.it == fs::directory_iterator{}) { pending.pop_back(); continue; }
            const auto path = frame.it->path();
            std::error_code nextError;
            frame.it.increment(nextError);
            if (nextError) Failure(path.parent_path().native(), nextError.value());
            try
            {
                if (!IsSafeComponent(path.filename().native())) Error(ERROR_INVALID_NAME);
                const DWORD attributes = GetFileAttributesW(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES) Error();
                const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (directory)
                {
                    auto input = OpenDirectory(path);
                    BY_HANDLE_FILE_INFORMATION info{};
                    if (!GetFileInformationByHandle(input, &info)) Error();
                    if (SameDirectory(jobInfo, info))
                        Error(ERROR_INVALID_PARAMETER, "The copy job folder appeared inside the source");
                    visit(path, true);
                    pending.push_back({fs::directory_iterator(path), std::move(input)});
                }
                else visit(path, false);
            }
            catch (const std::system_error& failure) { Failure(path.native(), failure.code().value()); }
        }
    }

    void CopyFolder(const fs::path& source, const fs::path& jobPath, const fs::path& name, HANDLE job)
    {
        CheckReservedLayout(name);
        MakeDirectory(jobPath / name);
        WalkSource(source, job, [&](const fs::path& path, bool directory)
        {
            const auto layout = (name / path.lexically_relative(source)).native();
            try { CopyListedFile(path.native(), jobPath, {}, layout, directory); }
            catch (const std::system_error&) { if (!directory) QueueRetry(path.native(), layout); throw; }
        });
    }

    void PrepareSample(const fs::path& source, const fs::path& jobPath, const fs::path& name,
        HANDLE sourceHandle, HANDLE job, unsigned percent)
    {
        std::random_device entropy;
        const auto seed = (static_cast<std::uint64_t>(entropy()) << 32) | entropy();
        const auto pending = jobPath / L"Sample-plan.pending";
        const auto published = jobPath / L"Sample-plan.tsv";
        std::ofstream manifest;
        manifest.exceptions(std::ios::badbit | std::ios::failbit);
        manifest.open(pending, std::ios::binary | std::ios::noreplace);
        retryHeader = IdentityFilingListHeader;
        retryMetadata = RootMetadata(source, sourceHandle);
        retryRoot = PlainPath(source.native());
        manifest << retryHeader << '\n' << retryMetadata << '\n'
                 << "sample\tfnv1a-path-v1\t" << seed << '\t' << percent << '\n';
        WalkSource(source, job, [&](const fs::path& path, bool directory)
        {
            if (directory) return;
            const auto relative = path.lexically_relative(source);
            const auto encoded = EncodeFilingPath(relative.native());
            if (InSample(encoded, percent, seed))
                manifest << "F\t" << encoded << '\t' << EncodeFilingPath((name / relative).native()) << '\n';
        });
        if (cancelled()) return;
        manifest << FilingListFooter << '\n';
        manifest.close();
        if (!MoveFileW(pending.c_str(), published.c_str())) Error();
        result.samplePlanPath = published.native();
    }

    void Failure(std::wstring_view path, int error, std::wstring_view output = {})
    {
        ++result.failed;
        const auto reason = FailureReason(static_cast<DWORD>(error));
        const std::wstring description(reason.begin(), reason.end());
        if (receipt.is_open()) receipt << "failed," << ReceiptField(path) << ',' << ReceiptField(output) << ",,," << error << ',' << ReceiptField(description) << '\n';
        if (result.failed <= 6) result.details += std::format(L"\n{} — {} (Windows error {})", path, description, error);
    }

    TransferResult& result;
    std::function<bool()> cancelled;
    const TransferProgress& progress;
    std::ofstream receipt;
    std::ofstream history;
    struct PriorCopy { fs::path path; std::wstring layout; std::string digest; };
    std::map<std::wstring, std::vector<PriorCopy>, OrdinalIgnoreCase> previous;
    fs::path directDestination;
    ExistingFilePolicy existingPolicy = ExistingFilePolicy::Separate;
    std::vector<CopyConflict>* precheckConflicts=nullptr;
    std::map<std::wstring,std::vector<CopyConflict>,OrdinalIgnoreCase> reviewed;
    bool reviewedOnly=false;
    std::map<std::wstring, std::pair<std::wstring, bool>, OrdinalIgnoreCase> outputs;
    std::ofstream retryList;
    fs::path retryRoot;
    std::string retryHeader, retryMetadata;
    std::uint64_t maximumFileBytes = UINT64_MAX;
    bool resuming = false;
    fs::path jobRoot, stateRoot;
    SmartPointer<BCRYPT_ALG_HANDLE> algorithm{[](BCRYPT_ALG_HANDLE handle) noexcept { BCryptCloseAlgorithmProvider(handle, 0); }};
    std::vector<BYTE> buffer;
};
}

bool IsFilingListPath(std::wstring_view path)
{
    const auto plain = PlainPath(path);
    const auto root = RootLength(plain);
    if (!root || plain.size() >= 32760) return false;
    path = std::wstring_view(plain).substr(root);
    while (!path.empty())
    {
        const auto end = path.find(L'\\');
        if (!IsSafeComponent(path.substr(0, end))) return false;
        if (end == path.npos) break;
        path.remove_prefix(end + 1);
    }
    return true;
}

std::string EncodeFilingPath(std::wstring_view path)
{
    const auto size = static_cast<int>(path.size());
    const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), size, nullptr, 0, nullptr, nullptr);
    if (!count) Error();
    std::string result(count, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), size, result.data(), count, nullptr, nullptr)) Error();
    return result;
}

void WriteRelativeFilingList(const std::wstring& root, const std::wstring& output,
    const std::vector<PlannedCopy>& entries, const std::function<bool()>& cancelled, bool snapshot)
{
    const auto source = LongPath(root);
    const auto pins = snapshot ? std::vector<Handle>{} : OpenTransferFolder(root, "filing list source");
    const auto metadata = snapshot ? "root\t" + EncodeFilingPath(PlainPath(source.native())) : RootMetadata(source, pins.back());
    auto destination = LongPath(output);
    const auto outputPins = OpenTransferFolder(destination.parent_path().native(), "filing list output");
    std::ofstream list;
    list.exceptions(std::ios::badbit | std::ios::failbit);
    try { list.open(destination, std::ios::binary | std::ios::noreplace); }
    catch (const std::ios_base::failure&)
    {
        const auto code = GetLastError();
        throw std::system_error(code ? static_cast<int>(code) : ERROR_OPEN_FAILED, std::system_category(),
            "Creating filing list " + EncodeFilingPath(output));
    }
    list << (snapshot ? SnapshotFilingListHeader : IdentityFilingListHeader) << '\n' << metadata << '\n';
    for (const auto& entry : entries)
    {
        if (cancelled()) return;
        const auto relative = fs::path(PlainPath(entry.source)).lexically_relative(PlainPath(source.native())).native();
        if (!IsRelativeEntry(relative) || (!entry.relativePath.empty() && !IsRelativeEntry(entry.relativePath)))
            Error(ERROR_INVALID_NAME);
        list << (entry.directory ? "D\t" : "F\t") << EncodeFilingPath(relative);
        if (!entry.relativePath.empty()) list << '\t' << EncodeFilingPath(entry.relativePath);
        list << '\n';
    }
    if (!cancelled()) list << FilingListFooter << '\n';
    list.close();
}

void VisitRecoverySelection(const std::wstring& filename, const std::wstring& root,
    const std::function<void(std::wstring)>& visit, const std::function<bool()>& cancelled)
{
    const auto path = LongPath(filename);
    const auto pins = PinDirectories(path.parent_path());
    const Handle handle(CloseHandle, CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL, nullptr));
    if (!handle.IsValid()) Error();
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) Error();
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        GetFileType(handle) != FILE_TYPE_DISK) Error(ERROR_INVALID_DATA);
    std::ifstream input(path, std::ios::binary);
    if (!input) Error(ERROR_OPEN_FAILED);
    std::string line;
    if (!ReadListLine(input, line)) Error(ERROR_INVALID_DATA);
    if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
    if (line != RecoverySelectionHeader || !ReadListLine(input, line) || !line.starts_with("root\t"))
        Error(ERROR_INVALID_DATA, "The recovery selection header or root is missing");
    const auto listedRoot = DecodeLine(std::string_view(line).substr(5));
    if (PlainPath(listedRoot) != PlainPath(root))
        Error(ERROR_BAD_PATHNAME, "The recovery selection does not match the open inventory folder");
    while (!cancelled() && ReadListLine(input, line))
    {
        if (line == RecoverySelectionFooter)
        {
            if (ReadListLine(input, line)) Error(ERROR_INVALID_DATA);
            return;
        }
        if (!line.starts_with("F\t")) Error(ERROR_INVALID_DATA, "Recovery rows must start with F and a tab");
        auto relative = DecodeLine(std::string_view(line).substr(2));
        if (!IsRelativeEntry(relative)) Error(ERROR_INVALID_NAME, "A recovery path is invalid or leaves the selected root");
        visit(std::move(relative));
    }
    if (!cancelled()) Error(ERROR_INVALID_DATA, "The recovery selection is missing its completion line");
}

namespace
{
constexpr std::string_view TransferJobHeader = "DriveToolkit Transfer Job v2";

Handle OpenJobRecord(const fs::path& path)
{
    Handle file(CloseHandle, CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file.IsValid() || !GetFileInformationByHandle(file, &info)) Error();
    if (GetFileType(file) != FILE_TYPE_DISK || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        Error(ERROR_INVALID_DATA);
    return file;
}

std::string GetJobIdentity(HANDLE directory)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(directory, &info)) Error();
    if (!info.nFileIndexHigh && !info.nFileIndexLow) return {};
    return DirectoryIdentity(info);
}

void WritePlanRow(std::ostream& plan, std::wstring_view source, std::wstring_view layout, bool directory)
{
    if (!IsRelativeEntry(source) || !IsRelativeEntry(layout)) Error(ERROR_INVALID_NAME);
    plan << (directory ? "D\t" : "F\t") << EncodeFilingPath(source) << '\t' << EncodeFilingPath(layout) << '\n';
}

struct RelativePlanEntry
{
    std::wstring source, layout;
    bool directory;
};

RelativePlanEntry ParsePlanEntry(std::string_view line)
{
    if (!line.starts_with("F\t") && !line.starts_with("D\t")) Error(ERROR_INVALID_DATA);
    const auto split = line.find('\t', 2);
    auto relative = DecodeLine(line.substr(2, split == line.npos ? line.npos : split - 2));
    auto layout = split == line.npos || split + 1 == line.size() ? relative : DecodeLine(line.substr(split + 1));
    if (!IsRelativeEntry(relative) || !IsRelativeEntry(layout)) Error(ERROR_INVALID_NAME);
    return {std::move(relative), std::move(layout), line.front() == 'D'};
}

bool SampleMetadata(std::string_view line)
{
    return line.starts_with("sample\tfnv1a-path-v1\t") || line.starts_with('#');
}

void VisitLayoutEntries(std::istream& list, unsigned threshold,
    unsigned percent, std::uint64_t seed, const std::function<bool()>& cancelled, bool adoptLayout, const auto& visit)
{
    std::vector<RelativePlanEntry> entries;
    std::map<std::wstring, size_t> counts;
    auto key = [](const fs::path& path) {
        auto name = path.native();
        for (auto& c : name) c = static_cast<wchar_t>(towlower(c));
        return name;
    };
    std::string line;
    bool complete = false;
    while (!cancelled() && ReadListLine(list, line))
    {
        if (line == FilingListFooter) { complete = true; break; }
        if (line.empty() || SampleMetadata(line)) continue;
        auto entry = ParsePlanEntry(line);
        if (!adoptLayout) entry.layout = entry.source;
        if (percent && (entry.directory || !InSample(EncodeFilingPath(entry.source), percent, seed))) continue;
        // Only flattening needs a second pass over the selected rows.
        if (!threshold) { visit(std::move(entry)); continue; }
        if (!entry.directory)
            for (auto dir = fs::path(entry.layout).parent_path(); !dir.empty(); dir = dir.parent_path()) ++counts[key(dir)];
        entries.push_back(std::move(entry));
    }
    if (cancelled()) return;
    if (!complete || ReadListLine(list,line)) Error(ERROR_INVALID_DATA);
    if (!threshold) return;
    const auto countIn = [&](const fs::path& folder) -> size_t {
        const auto found = counts.find(key(folder));
        return found == counts.end() ? 0 : found->second;
    };
    std::set<std::wstring> occupied;
    for (const auto& [folder, count] : counts)
        if (count > threshold) occupied.insert(folder);
    for (const auto& entry : entries)
    {
        if (cancelled()) return;
        const fs::path layout(entry.layout);
        if (entry.directory || layout.parent_path().empty() || countIn(layout.parent_path()) > threshold)
            occupied.insert(key(layout));
    }
    std::erase_if(entries, [&](const auto& entry) {
        if (!entry.directory) return false;
        const auto n = countIn(entry.layout);
        return n && n <= threshold;
    });
    for (auto& entry : entries)
    {
        if (cancelled()) return;
        if (entry.directory) continue;
        const fs::path original(entry.layout);
        auto dir = original.parent_path();
        std::wstring prefix;
        while (!dir.empty() && countIn(dir) <= threshold)
        {
            prefix = dir.filename().native() + L"_" + prefix;
            dir = dir.parent_path();
        }
        if (prefix.empty()) continue;
        const auto stem = prefix + original.stem().native();
        auto dest = dir / (stem + original.extension().native());
        unsigned suffix = 2;
        while (!occupied.insert(key(dest)).second)
            dest = dir / (stem + L"_" + std::to_wstring(suffix++) + original.extension().native());
        entry.layout = dest.native();
    }
    for (auto& entry : entries)
    {
        if (cancelled()) return;
        visit(std::move(entry));
    }
}

TransferTotals MeasurePlan(std::istream& plan, const fs::path& root, const fs::path& destination,
    std::wstring_view scope, const std::function<bool()>& cancelled)
{
    TransferTotals totals;
    ULARGE_INTEGER free{};
    if (GetDiskFreeSpaceExW(destination.c_str(), &free, nullptr, nullptr)) totals.available = free.QuadPart;
    const auto start = plan.tellg();
    std::string line;
    while (!cancelled() && ReadListLine(plan, line) && line != FilingListFooter)
    {
        if (line.empty() || SampleMetadata(line)) continue;
        try
        {
            const auto entry = ParsePlanEntry(line);
            if (entry.directory) continue;
            ++totals.plannedFiles;
            const auto input = root / entry.source;
            const auto pins = PinDirectories(input.parent_path());
            if (!WithinPath(Canonical(pins.back()), scope, false)) Error(ERROR_BAD_PATHNAME);
            WIN32_FILE_ATTRIBUTE_DATA metadata{};
            if (!GetFileAttributesExW(input.c_str(), GetFileExInfoStandard, &metadata)) Error();
            if (metadata.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) Error(ERROR_DIRECTORY);
            const auto bytes = (static_cast<std::uint64_t>(metadata.nFileSizeHigh) << 32) | metadata.nFileSizeLow;
            totals.bytes += std::min(bytes, UINT64_MAX - totals.bytes);
        }
        catch (const std::system_error&) { ++totals.unknownSizes; }
    }
    plan.clear();
    plan.seekg(start);
    if (!plan) Error(ERROR_READ_FAULT);
    return totals;
}


bool StateArtifact(std::wstring_view name)
{
    if(name==L"Job.lock"||name==L"Job.tsv"||name==L"Job.pending"||name==L"Transfer-plan.tsv"||
       name==L"Transfer-plan.pending"||name==L"Sample-plan.tsv"||name==L"Sample-plan.pending"||
       name==L"Verified-history.tsv"||name==L"Copied-filing-list.pending"||name==L"Net-filing-list.pending") return true;
    const auto guid=[](std::wstring_view id){
        if(id.size()!=36) return false;
        for(size_t i=0;i<id.size();++i)
        {
            if(i==8||i==13||i==18||i==23) {if(id[i]!=L'-') return false;}
            else if(!((id[i]>=L'0'&&id[i]<=L'9')||(id[i]>=L'a'&&id[i]<=L'f')||(id[i]>=L'A'&&id[i]<=L'F'))) return false;
        }
        return true;
    };
    const auto match=[&](std::wstring_view prefix,std::wstring_view suffix){
        return name.starts_with(prefix)&&name.ends_with(suffix)&&name.size()==prefix.size()+36+suffix.size()&&
            guid(name.substr(prefix.size(),36));
    };
    return match(L"Transfer-receipt-",L".csv")||match(L"Verified-history-",L".tsv")||
        match(L"Retry-files-",L".txt")||match(L"",L".partial");
}

bool DisposeOwnedState(const fs::path& path,const BY_HANDLE_FILE_INFORMATION& expected,bool directory)
{
    const Handle file(CloseHandle,CreateFileW(path.c_str(),DELETE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION actual{};
    if(!file.IsValid()||!GetFileInformationByHandle(file,&actual)||
       (actual.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||!SameDirectory(actual,expected)||
       CompareFileTime(&actual.ftCreationTime,&expected.ftCreationTime)!=0||
       static_cast<bool>(actual.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=directory||
       (!directory&&actual.nNumberOfLinks!=1)) return false;
    FILE_DISPOSITION_INFO disposition{TRUE};
    return SetFileInformationByHandle(file,FileDispositionInfo,&disposition,sizeof(disposition))!=FALSE; // COPY_OWNED_STATE_ONLY
}

bool CleanState(const fs::path& state,const BY_HANDLE_FILE_INFORMATION& identity)
{
    if(state.filename()!=StateFolder||!state.parent_path().filename().native().starts_with(L"DriveToolkit-Copy-")) return false;
    bool complete=true;
    try
    {
        const auto pin=OpenDirectory(state);
        BY_HANDLE_FILE_INFORMATION actual{};
        if(!GetFileInformationByHandle(pin,&actual)||!SameDirectory(actual,identity)||
           (actual.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        for(const auto& item:fs::directory_iterator(state))
        {
            const auto path=item.path();
            if(!StateArtifact(path.filename().native())) {complete=false;continue;}
            BY_HANDLE_FILE_INFORMATION record{};
            {
                const Handle file(CloseHandle,CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                if(!file.IsValid()||!GetFileInformationByHandle(file,&record)||
                    (record.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||record.nNumberOfLinks!=1)
                {complete=false;continue;}
            }
            if(!DisposeOwnedState(path,record,false)) complete=false;
        }
    }
    catch(...) {return false;}
    return complete&&DisposeOwnedState(state,identity,true);
}

void FinalizeNetList(Transfer& transfer, const fs::path& job, const fs::path& root)
{
    auto& result=transfer.result;
    if (root.empty()) Error(ERROR_BAD_PATHNAME,"A source root is required for a reusable net list");
    const auto pending=transfer.stateRoot/L"Net-filing-list.pending", final=job/NetManifest;
    const auto plainRoot=fs::path(PlainPath(root.native()));
    const auto relativeToRoot=[&](const std::wstring& original) {
        std::wstring_view base=plainRoot.native();
        if(base.ends_with(L'\\')) base.remove_suffix(1);
        if(!WithinPath(original,base,true)||original.size()<=base.size()+1) return std::wstring{};
        return original.substr(base.size()+1);
    };
    std::ofstream out(pending,std::ios::binary|std::ios::noreplace);
    if(!out) Error(ERROR_OPEN_FAILED,"Creating final net filing list");
    out<<SnapshotFilingListHeader<<'\n'<<"root\t"<<EncodeFilingPath(plainRoot.native())<<'\n';
    std::ifstream history(fs::path(result.historyPath),std::ios::binary);
    if(!history) Error(ERROR_OPEN_FAILED,"Reading verified history");
    std::string row;
    while(ReadListLine(history,row))
    {
        const auto first=row.find('\t'), second=first==row.npos?row.npos:row.find('\t',first+1);
        if(second==row.npos||row.size()-second-1!=64) Error(ERROR_INVALID_DATA,"Invalid verified history");
        const auto original=PlainPath(DecodeLine(std::string_view(row).substr(0,first)));
        const auto layout=DecodeLine(std::string_view(row).substr(first+1,second-first-1));
        if(!IsFilingListPath(original)||!IsRelativeEntry(layout)) Error(ERROR_INVALID_DATA);
        // Paths came from the verified copy operation. Derive relative paths without
        // depending on the case of the original spelling of the selected root.
        const auto relative=relativeToRoot(original);
        if (!IsRelativeEntry(relative)) Error(ERROR_BAD_PATHNAME,"Verified source is outside the net-list root");
        WritePlanRow(out,relative,layout,false);
    }
    for(const auto& [layout,entry]:transfer.outputs)
    {
        if(!entry.second) continue;
        const auto attributes=GetFileAttributesW((job/layout).c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES||!(attributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes&FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const auto relative=relativeToRoot(PlainPath(entry.first));
        if(IsRelativeEntry(relative)) WritePlanRow(out,relative,layout,true);
    }
    out<<FilingListFooter<<'\n';
    out.close();
    if(!out) Error(ERROR_WRITE_FAULT,"Writing final net filing list");
    Handle flush(CloseHandle,CreateFileW(pending.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!flush.IsValid()||!FlushFileBuffers(flush)) Error(ERROR_WRITE_FAULT,"Flushing net filing list");
    flush.Release();
    if(!MoveFileW(pending.c_str(),final.c_str())) Error();
    result.copiedFilingListPath=final.native();
    result.finalized=true;
}

void ReadJobLine(std::istream& file, std::string& line, std::string_view name)
{
    if (!ReadListLine(file, line) || !line.starts_with(name)) Error(ERROR_INVALID_DATA, "The saved transfer job is incomplete");
    line.erase(0, name.size());
}
}

std::uint64_t MergeFilingLists(const std::vector<std::wstring>& lists, const std::wstring& output,
    const std::function<bool()>& cancelled)
{
    struct OrdinalLess
    {
        bool operator()(const std::wstring& a, const std::wstring& b) const
        { return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN; }
    };
    std::map<std::wstring,RelativePlanEntry,OrdinalLess> unique;
    std::map<std::wstring,bool,OrdinalLess> destinations;
    std::string expectedHeader, expectedRoot;
    std::uint64_t duplicates=0;
    for (const auto& file : lists)
    {
        if (cancelled()) return 0;
        std::ifstream input(fs::path(file),std::ios::binary);
        std::string header,root,line;
        if (!input || !ReadListLine(input,header)) Error(ERROR_INVALID_DATA,"Cannot read filing list");
        if (header.starts_with("\xef\xbb\xbf")) header.erase(0,3);
        if (header!=SnapshotFilingListHeader && header!=IdentityFilingListHeader && header!=RelativeFilingListHeader)
            Error(ERROR_INVALID_DATA,"Multiple lists require relative filing lists with matching root metadata");
        if (!ReadListLine(input,root)||!root.starts_with("root\t")) Error(ERROR_INVALID_DATA,"Missing filing-list root");
        if (header==SnapshotFilingListHeader && !IsFilingListPath(DecodeLine(std::string_view(root).substr(5))))
            Error(ERROR_INVALID_NAME,"Invalid filing-list source root");
        if (expectedHeader.empty()) { expectedHeader=header; expectedRoot=root; }
        else if (expectedHeader!=header || (header==SnapshotFilingListHeader ?
            CompareStringOrdinal(DecodeLine(std::string_view(expectedRoot).substr(5)).c_str(),-1,
                DecodeLine(std::string_view(root).substr(5)).c_str(),-1,TRUE)!=CSTR_EQUAL : expectedRoot!=root))
            Error(ERROR_BAD_PATHNAME,"Lists must use the same source root and identity format");
        bool complete=false;
        while (ReadListLine(input,line))
        {
            if (cancelled()) return 0;
            if (line==FilingListFooter) { complete=true; break; }
            if (line.empty() || SampleMetadata(line)) continue;
            auto entry=ParsePlanEntry(line);
            const auto found=unique.find(entry.source);
            if (found!=unique.end())
            {
                if (found->second.directory!=entry.directory ||
                    CompareStringOrdinal(found->second.layout.c_str(),-1,entry.layout.c_str(),-1,TRUE)!=CSTR_EQUAL)
                    Error(ERROR_INVALID_DATA,"The same source has conflicting destination paths");
                ++duplicates;
                continue;
            }
            if (!destinations.emplace(entry.layout,entry.directory).second)
                Error(ERROR_INVALID_DATA,"Different sources have the same destination path");
            auto key=entry.source;
            unique.emplace(std::move(key),std::move(entry));
        }
        if (!complete || ReadListLine(input,line)) Error(ERROR_INVALID_DATA,"Incomplete filing list");
    }
    for (const auto& [layout,directory] : destinations)
        for (auto parent=fs::path(layout).parent_path(); !parent.empty(); parent=parent.parent_path())
            if (const auto it=destinations.find(parent.native()); it!=destinations.end() && !it->second)
                Error(ERROR_INVALID_DATA,"A destination file conflicts with a folder");
    if (cancelled()) return 0;
    const auto path=LongPath(output);
    const auto pins=OpenTransferFolder(path.parent_path().native(),"merged filing list output");
    std::ofstream out(path,std::ios::binary|std::ios::noreplace);
    if (!out) Error(ERROR_OPEN_FAILED,"Creating merged filing list");
    out<<expectedHeader<<'\n'<<expectedRoot<<'\n';
    for (const auto& [key,entry] : unique)
    {
        if (cancelled()) return 0;
        WritePlanRow(out,entry.source,entry.layout,entry.directory);
    }
    out<<FilingListFooter<<'\n';
    out.close();
    if (!out) Error(ERROR_WRITE_FAULT,"Writing merged filing list");
    return duplicates;
}

DestinationPrecheck CheckFilingListDestination(const std::wstring& list, const std::wstring& sourceRoot,
    const std::wstring& destination, unsigned threshold, unsigned percent, std::uint64_t seed, bool adoptLayout,
    const std::function<bool()>& cancelled, const std::function<void(std::uint64_t)>& progress)
{
    DestinationPrecheck result;
    TransferResult counts;
    const TransferProgress noProgress{};
    Transfer check(counts,cancelled,noProgress);
    check.existingPolicy=ExistingFilePolicy::Ignore;
    check.precheckConflicts=&result.conflicts;
    const auto root=LongPath(sourceRoot), target=LongPath(destination);
    const auto rootPins=OpenTransferFolder(sourceRoot,"source"), targetPins=OpenTransferFolder(destination,"destination");
    const auto scope=Canonical(rootPins.back());
    const auto destScope=Canonical(targetPins.back());
    if(WithinPath(destScope,scope,true)||WithinPath(scope,destScope,true))
        Error(ERROR_INVALID_PARAMETER,"Source and destination trees must be separate");
    const auto listPath=LongPath(list);
    const auto listParents=OpenTransferFolder(listPath.parent_path().native(),"filing list parent");
    const auto listPin=OpenJobRecord(listPath);
    std::ifstream in(listPath,std::ios::binary);
    std::string header,line;
    if (!in || !ReadListLine(in,header)) Error(ERROR_INVALID_DATA);
    if (header.starts_with("\xef\xbb\xbf")) header.erase(0,3);
    const bool absolute=header==FilingListHeader;
    if (!absolute)
    {
        if (header!=SnapshotFilingListHeader && header!=IdentityFilingListHeader && header!=RelativeFilingListHeader) Error(ERROR_INVALID_DATA);
        if (!ReadListLine(in,line)||!line.starts_with("root\t")) Error(ERROR_INVALID_DATA);
        if (header==SnapshotFilingListHeader)
        {
            const auto recorded=DecodeLine(std::string_view(line).substr(5));
            if (CompareStringOrdinal(recorded.c_str(),-1,PlainPath(root.native()).c_str(),-1,TRUE)!=CSTR_EQUAL) Error(ERROR_BAD_PATHNAME);
        }
        else if (line!=RootMetadata(root,rootPins.back(),header==IdentityFilingListHeader)) Error(ERROR_BAD_PATHNAME);
    }
    check.LoadHistory(target);
    const auto inspect=[&](const fs::path& source,const fs::path& layout)
    {
        if(cancelled()) return;
        try
        {
            const auto parents=PinDirectories(source.parent_path());
            if(!WithinPath(Canonical(parents.back()),scope,false)) Error(ERROR_BAD_PATHNAME);
            check.CopyFile(source,target/layout.parent_path(),layout.filename(),layout,true);
        }
        catch(const std::system_error&) { ++counts.failed; }
        ++result.checked;
        if(progress) progress(result.checked);
    };
    if(absolute)
    {
        if(threshold||percent) Error(ERROR_NOT_SUPPORTED);
        bool complete=false;
        while(!cancelled()&&ReadListLine(in,line))
        {
            if(line==FilingListFooter) {complete=true;break;}
            if(line.empty()) continue;
            const auto path=DecodeLine(line);
            if(!IsFilingListPath(path)) Error(ERROR_INVALID_NAME);
            const auto source=LongPath(path);
            const auto plain=PlainPath(source.native());
            const auto layout=plain.starts_with(L"\\\\")?fs::path(plain.substr(2)):
                fs::path(std::wstring(1,static_cast<wchar_t>(towupper(plain.front()))))/plain.substr(3);
            inspect(source,layout);
        }
        if(!cancelled()&&(!complete||ReadListLine(in,line))) Error(ERROR_INVALID_DATA);
    }
    else VisitLayoutEntries(in,threshold,percent,seed,cancelled,adoptLayout,[&](const RelativePlanEntry& entry) {
        if(!entry.directory) inspect(root/entry.source,fs::path(entry.layout));
    });
    result.identical=counts.alreadyCopied;
    result.different=counts.changed;
    result.unavailable=counts.failed;
    return result;
}

FilingPreview PreviewFilingList(const std::wstring& file, unsigned threshold, unsigned percent, std::uint64_t seed,
    const std::wstring& measureRoot, const std::function<bool()>& cancelled, bool adoptLayout)
{
    FilingPreview result;
    std::ifstream stream(fs::path(file), std::ios::binary);
    if (!stream.is_open()) throw std::runtime_error("The filing list is unavailable. Choose a saved filing list.");
    std::string header, line;
    if (!ReadListLine(stream,header)) Error(ERROR_INVALID_DATA);
    if (header.starts_with("\xef\xbb\xbf")) header.erase(0,3);
    if (header == FilingListHeader)
    {
        if (threshold || percent) Error(ERROR_NOT_SUPPORTED, "Sampling and flattening require a relative filing list");
        while (ReadListLine(stream,line) && line != FilingListFooter)
        {
            if (cancelled()) return {};
            if (line.empty()) continue;
            const auto path = DecodeLine(line);
            if (!IsFilingListPath(path) || path.ends_with(L'\\')) Error(ERROR_INVALID_NAME);
            result.paths.emplace_back(path);
            result.sourcePaths.emplace_back(path);
            result.sizes.push_back(UINT64_MAX);
            ++result.totals.plannedFiles;
            ++result.totals.unknownSizes;
        }
        if (line != FilingListFooter || ReadListLine(stream,line))
            Error(ERROR_INVALID_DATA, "Incomplete filing list. Export the list again.");
        return result;
    }
    if (header.starts_with("Type\tPath\tBytes\t"))
        throw std::runtime_error("This is a saved scan. Open it in Start, then export a filing list from Explorer.");
    if (header != SnapshotFilingListHeader && header != IdentityFilingListHeader && header != RelativeFilingListHeader)
        throw std::runtime_error("Choose a filing list exported from Explorer or Audit.");
    if (!ReadListLine(stream,line) || !line.starts_with("root\t")) Error(ERROR_INVALID_DATA);
    if (header == SnapshotFilingListHeader)
    {
        result.root = DecodeLine(std::string_view(line).substr(5));
        if (!IsFilingListPath(result.root)) Error(ERROR_INVALID_NAME, "Invalid source folder in filing list");
        if (!measureRoot.empty() && CompareStringOrdinal(result.root.c_str(), -1,
            PlainPath(LongPath(measureRoot).native()).c_str(), -1, TRUE) != CSTR_EQUAL)
            Error(ERROR_BAD_PATHNAME, "The source folder must match the filing list");
    }
    if (measureRoot.empty())
    {
        VisitLayoutEntries(stream, threshold, percent, seed, cancelled, adoptLayout, [&](RelativePlanEntry&& entry) {
            if (entry.directory) {entry.layout += L"\\";entry.source += L"\\";}
            else {++result.totals.plannedFiles;++result.totals.unknownSizes;}
            result.paths.emplace_back(std::move(entry.layout));
            result.sourcePaths.emplace_back(std::move(entry.source));
            result.sizes.push_back(entry.directory?0:UINT64_MAX);
        });
    }
    else
    {
        const auto root = LongPath(measureRoot);
        const auto rootPins = OpenTransferFolder(measureRoot,"source");
        const auto scope = Canonical(rootPins.back());
        // Keep the validated parent open across adjacent siblings during measurement.
        fs::path current;
        std::vector<Handle> pins;
        VisitLayoutEntries(stream, threshold, percent, seed, cancelled, adoptLayout, [&](const RelativePlanEntry& entry) {
            result.paths.emplace_back(entry.directory?entry.layout+L"\\":entry.layout);
            result.sourcePaths.emplace_back(entry.directory?entry.source+L"\\":entry.source);
            result.sizes.push_back(entry.directory?0:UINT64_MAX);
            if (entry.directory) return;
            ++result.totals.plannedFiles;
            try
            {
                const auto input = root / entry.source;
                const auto parent = input.parent_path();
                if (parent != current)
                {
                    auto next = PinDirectories(parent);
                    if (!WithinPath(Canonical(next.back()),scope,false)) Error(ERROR_BAD_PATHNAME);
                    current = parent;
                    pins = std::move(next);
                }
                WIN32_FILE_ATTRIBUTE_DATA data{};
                if (!GetFileAttributesExW(input.c_str(),GetFileExInfoStandard,&data) ||
                    (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) Error(ERROR_INVALID_DATA);
                const auto bytes = (static_cast<std::uint64_t>(data.nFileSizeHigh)<<32) | data.nFileSizeLow;
                result.sizes.back()=bytes;
                result.totals.bytes += std::min(bytes,UINT64_MAX-result.totals.bytes);
            }
            catch (const std::system_error&) { ++result.totals.unknownSizes; }
        });
    }
    if (cancelled()) return {};
    return result;
}

std::vector<std::wstring> FindMatchingCopyJobs(const std::wstring& sourceRoot, const std::wstring& destination,
    const FilingPreview& selection, const std::function<bool()>& cancelled)
{
    std::vector<std::wstring> matches;
    if(selection.paths.empty()||selection.paths.size()!=selection.sourcePaths.size()) return matches;
    const auto src=OpenTransferFolder(sourceRoot,"source"), dst=OpenTransferFolder(destination,"destination");
    const auto original=Canonical(src.back()), target=Canonical(dst.back());
    if(WithinPath(original,target,true)||WithinPath(target,original,true))
        Error(ERROR_INVALID_PARAMETER,"Source and destination trees must be separate");
    const auto srcId=GetJobIdentity(src.back()), dstId=GetJobIdentity(dst.back());
    if(srcId.empty()||dstId.empty()) return matches;
    TransferResult result;
    const TransferProgress noProgress{};
    Transfer reader(result,cancelled,noProgress);
    std::error_code ec;
    for(fs::directory_iterator it(LongPath(destination),ec),end;!ec&&it!=end&&!cancelled();it.increment(ec))
    {
        const auto job=it->path();
        if(!job.filename().native().starts_with(L"DriveToolkit-Copy-")) continue;
        try
        {
            const auto jobPin=OpenDirectory(job);
            if(GetFileAttributesW((job/NetManifest).c_str())!=INVALID_FILE_ATTRIBUTES||
                GetFileAttributesW((job/CopiedManifest).c_str())!=INVALID_FILE_ATTRIBUTES) continue;
            const auto records=job/StateFolder;
            const auto statePin=OpenDirectory(records);
            // A live job's exclusive lock is not readable. Never offer it.
            const auto lock=OpenJobRecord(records/L"Job.lock");
            const auto metaPin=OpenJobRecord(records/L"Job.tsv");
            std::ifstream meta(records/L"Job.tsv",std::ios::binary);
            std::string line;
            ReadJobLine(meta,line,TransferJobHeader);if(!line.empty()) continue;
            ReadJobLine(meta,line,"job_identity\t");if(line!=GetJobIdentity(jobPin)) continue;
            ReadJobLine(meta,line,"destination_identity\t");if(line!=dstId) continue;
            ReadJobLine(meta,line,"source_identity\t");if(line!=srcId) continue;
            ReadJobLine(meta,line,"container\t");if(!line.empty()) continue;
            ReadJobLine(meta,line,"plan\t");if(line!="Transfer-plan.tsv"&&line!="Sample-plan.tsv") continue;
            const auto plan=records/DecodeLine(line);
            ReadJobLine(meta,line,"plan_sha256\t");
            const auto pin=OpenJobRecord(plan);
            if(line.size()!=64||reader.HashFile(pin)!=line||cancelled()) continue;
            std::ifstream rows(plan,std::ios::binary);
            ReadJobLine(rows,line,IdentityFilingListHeader);if(!line.empty()) continue;
            ReadJobLine(rows,line,"root\t");if(line.empty()) continue;
            size_t index=0;bool equal=true,complete=false;
            while(!cancelled()&&ReadListLine(rows,line))
            {
                if(line==FilingListFooter){complete=true;break;}
                if(line.empty()||SampleMetadata(line)) continue;
                const auto entry=ParsePlanEntry(line);
                if(index>=selection.paths.size()){equal=false;break;}
                const auto tail=entry.directory?L"\\":L"";
                if(selection.sourcePaths[index].native()!=entry.source+tail||
                    selection.paths[index].native()!=entry.layout+tail){equal=false;break;}
                ++index;
            }
            if(equal&&complete&&index==selection.paths.size()&&!ReadListLine(rows,line))
                matches.push_back(PlainPath(job.native()));
        }
        catch(const std::system_error&) { /* malformed, busy or unrelated job */ }
    }
    std::ranges::sort(matches,std::greater<>{});
    return matches;
}

TransferResult CopySelection(const std::wstring& sourcePath, const std::wstring& destinationPath,
    bool fromFilingList, const std::function<bool()>& cancelled, const TransferProgress& progress, const TransferOptions& options)
{
    TransferResult result;
    Transfer transfer(result, cancelled, progress);
    transfer.resuming = !options.resumeJob.empty();
    if (transfer.resuming && (fromFilingList || options.plan || options.randomPercent || options.verifyOnly))
        Error(ERROR_INVALID_PARAMETER);
    const auto destinationPins = OpenTransferFolder(destinationPath, "destination");
    const auto destination = LongPath(destinationPath);
    std::array<wchar_t, 32> filesystem{};
    if (GetVolumeInformationByHandleW(destinationPins.back(), nullptr, 0, nullptr, nullptr, nullptr,
        filesystem.data(), static_cast<DWORD>(filesystem.size())) && std::wstring_view(filesystem.data()) == L"FAT32")
        transfer.maximumFileBytes = UINT32_MAX;
    const auto source = LongPath(sourcePath);
    std::vector<Handle> sourcePins;
    std::ifstream list;
    Handle listPin(CloseHandle, INVALID_HANDLE_VALUE);
    std::string line;
    std::vector<Handle> scopePins;
    std::wstring scope;
    if (!options.sourceScope.empty())
    {
        scopePins = OpenTransferFolder(options.sourceScope, "source");
        try { scope = Canonical(scopePins.back()); }
        catch (const std::system_error& failure)
        {
            throw std::system_error(failure.code(), "Resolving the source folder's volume");
        }
    }
    bool relativeList = false;
    if (fromFilingList)
    {
        sourcePins = OpenTransferFolder(source.parent_path().native(), "filing list parent");
        listPin = Handle(CloseHandle, CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!listPin.IsValid() || !GetFileInformationByHandle(listPin, &info))
        {
            const auto code = GetLastError();
            throw std::system_error(static_cast<int>(code), std::system_category(),
                "Opening filing list " + EncodeFilingPath(sourcePath));
        }
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || GetFileType(listPin) != FILE_TYPE_DISK)
            Error(ERROR_INVALID_DATA, "The filing list must be a regular file");
        if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        {
            if (!IsCloudPlaceholder(listPin)) Error(ERROR_CANT_ACCESS_FILE);
            constexpr DWORD unavailable = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
            if (info.dwFileAttributes & unavailable) Error(ERROR_FILE_OFFLINE);
        }
        list.open(source, std::ios::binary);
        if (!list) Error(ERROR_OPEN_FAILED);
        if (!ReadListLine(list, line)) Error(ERROR_INVALID_DATA);
        if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
        const bool identity = line == IdentityFilingListHeader;
        const bool snapshot = line == SnapshotFilingListHeader;
        relativeList = snapshot || identity || line == RelativeFilingListHeader;
        transfer.retryHeader = line;
        if (!relativeList && line != FilingListHeader) Error(ERROR_INVALID_DATA);
        if (relativeList)
        {
            if (!ReadListLine(list, line) || !line.starts_with("root\t"))
                Error(ERROR_INVALID_DATA, "The filing list has missing or invalid source-folder metadata");
            if (scopePins.empty()) Error(ERROR_BAD_PATHNAME);
            const auto selectedRoot = LongPath(options.sourceScope);
            bool matches;
            if (snapshot)
            {
                const auto recorded = DecodeLine(std::string_view(line).substr(5));
                const auto chosen = PlainPath(selectedRoot.native());
                matches = IsFilingListPath(recorded) && CompareStringOrdinal(
                    recorded.c_str(), static_cast<int>(recorded.size()),
                    chosen.c_str(), static_cast<int>(chosen.size()), TRUE) == CSTR_EQUAL;
            }
            else matches = line == RootMetadata(selectedRoot, scopePins.back(), identity);
            if (!matches)
                Error(ERROR_BAD_PATHNAME);
            transfer.retryRoot = PlainPath(LongPath(options.sourceScope).native());
            transfer.retryMetadata = line;
        }
        const auto entries = list.tellg();
        bool finished = false;
        while (!cancelled() && ReadListLine(list, line))
        {
            if (line == FilingListFooter) { finished = true; break; }
        }
        if (cancelled()) { result.cancelled = true; return result; }
        if (!finished || ReadListLine(list, line)) Error(ERROR_INVALID_DATA);
        list.clear();
        list.seekg(entries);
        if (!list) Error(ERROR_READ_FAULT);
    }
    else
    {
        sourcePins = OpenTransferFolder(sourcePath, "source");
        transfer.retryRoot = PlainPath(source.native());
        transfer.retryMetadata = RootMetadata(source, sourcePins.back());
        transfer.retryHeader = IdentityFilingListHeader;
        if (options.plan && scope.empty()) scope = Canonical(sourcePins.back());
    }

    const auto& rootPins = fromFilingList ? scopePins : sourcePins;
    if (!rootPins.empty())
    {
        const auto original = Canonical(rootPins.back());
        const auto target = Canonical(destinationPins.back());
        BY_HANDLE_FILE_INFORMATION sourceInfo{};
        if (!GetFileInformationByHandle(rootPins.back(), &sourceInfo)) Error();
        for (const auto& ancestor : destinationPins)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(ancestor, &info)) Error();
            if (SameDirectory(sourceInfo, info))
                Error(ERROR_INVALID_PARAMETER, "The destination is inside the source folder");
        }
        if (WithinPath(target, original, true) || WithinPath(original,target,true))
            Error(ERROR_INVALID_PARAMETER, "Source and destination trees must be separate");
    }

    if (fromFilingList)
    {
        if((options.existingPolicy==ExistingFilePolicy::Replace||options.reviewedConflicts)&&scopePins.empty())
            Error(ERROR_INVALID_PARAMETER,"Replacement requires a validated separate source root");
        const auto started = GetTickCount64();
        transfer.LoadHistory(destination);
        if (!options.verifyOnly) {
            transfer.directDestination=destination; transfer.existingPolicy=options.existingPolicy;
            transfer.reviewedOnly=options.reviewedConflicts!=nullptr;
            if(options.reviewedConflicts) for(const auto& row:*options.reviewedConflicts)
                transfer.reviewed[row.source].push_back(row);
        }
        result.historyLoadMilliseconds = GetTickCount64() - started;
    }
    if (cancelled()) { result.cancelled = true; return result; }
    if (options.verifyOnly && !fromFilingList) Error(ERROR_INVALID_PARAMETER);
    std::vector<Handle> reportPins;
    if (options.verifyOnly && !options.reconciliationReport.empty())
    {
        const auto path = LongPath(options.reconciliationReport);
        reportPins = OpenTransferFolder(path.parent_path().native(), "reconciliation report parent");
        if(!scope.empty()&&WithinPath(Canonical(reportPins.back()),scope,true))
            Error(ERROR_INVALID_PARAMETER,"Report output must be outside the source folder");
        transfer.receipt.open(path, std::ios::binary | std::ios::noreplace);
        if (!transfer.receipt) Error(ERROR_OPEN_FAILED, "Creating the reconciliation report");
        result.receiptPath = path.native();
        transfer.receipt << "status,source,destination,bytes,sha256,windows_error,reason\n";
    }
    const auto job = transfer.resuming ? LongPath(options.resumeJob) : destination / (L"DriveToolkit-Copy-" + UniqueName());
    transfer.jobRoot = job;
    std::optional<Handle> jobPin, jobLock, statePin;
    BY_HANDLE_FILE_INFORMATION stateIdentity{};
    fs::path records=job;
    std::vector<Handle> resumedParent;
    std::string sourceIdentity, destinationIdentity, jobIdentity;
    std::wstring container;
    const bool sample = !fromFilingList && !options.plan && options.randomPercent != 0;
    const auto folderName = [&]
    {
        const auto plain = PlainPath(source.native());
        auto name = fs::path(plain).filename();
        if (name.empty() && plain.size() > 3) name = fs::path(plain.substr(0, plain.size() - 1)).filename();
        return name.empty() ? fs::path(std::wstring(1, plain.front())) : name;
    };
    fs::path listRoot = fromFilingList && relativeList ? LongPath(options.sourceScope) : fs::path{};
    if (!options.verifyOnly)
    {
        if (transfer.resuming)
        {
            if (!job.filename().native().starts_with(L"DriveToolkit-Copy-")) Error(ERROR_INVALID_NAME);
            resumedParent = OpenTransferFolder(job.parent_path().native(), "saved job parent");
            const auto parentIdentity = GetJobIdentity(resumedParent.back());
            if (parentIdentity.empty() || parentIdentity != GetJobIdentity(destinationPins.back()))
                Error(ERROR_BAD_PATHNAME, "The saved job is not inside the selected destination");
        }
        else if (!CreateDirectoryW(job.c_str(), nullptr)) Error(GetLastError(), "Creating the job folder at the destination");

        jobPin.emplace(OpenDirectory(job));
        const auto state=job/StateFolder;
        if(transfer.resuming && (GetFileAttributesW((job/NetManifest).c_str())!=INVALID_FILE_ATTRIBUTES || GetFileAttributesW((job/CopiedManifest).c_str())!=INVALID_FILE_ATTRIBUTES))
            Error(ERROR_ALREADY_EXISTS,"This job has already completed. Open its copied filing list instead of resuming");
        if((!transfer.resuming&&options.cleanCompletedJob)||
            (transfer.resuming&&GetFileAttributesW(state.c_str())!=INVALID_FILE_ATTRIBUTES))
        {
            if(!transfer.resuming&&!CreateDirectoryW(state.c_str(),nullptr)) Error();
            statePin.emplace(OpenDirectory(state));
            if(!GetFileInformationByHandle(*statePin,&stateIdentity)||
                (stateIdentity.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)) Error(ERROR_CANT_ACCESS_FILE);
            transfer.stateRoot=state; records=state;
        }
        if (!rootPins.empty()) sourceIdentity = GetJobIdentity(rootPins.back());
        destinationIdentity = GetJobIdentity(destinationPins.back());
        jobIdentity = GetJobIdentity(*jobPin);
        const bool persistent = !sourceIdentity.empty() && !destinationIdentity.empty() && !jobIdentity.empty() &&
            (!fromFilingList || relativeList);
        if (fromFilingList && (options.flattenThreshold || options.randomPercent) && (!persistent || !relativeList))
            Error(ERROR_NOT_SUPPORTED, "Sampling and flattening require a relative list and a destination with stable file identities");
        if (persistent)
        {
            jobLock.emplace(CloseHandle, CreateFileW((records / L"Job.lock").c_str(), GENERIC_READ, 0, nullptr,
                OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (!jobLock->IsValid()) Error(GetLastError(), "The transfer job is open in another process");
            if(transfer.resuming&&(GetFileAttributesW((job/NetManifest).c_str())!=INVALID_FILE_ATTRIBUTES || GetFileAttributesW((job/CopiedManifest).c_str())!=INVALID_FILE_ATTRIBUTES)) Error(ERROR_ALREADY_EXISTS,"This job is already finalized");
        }
        if (transfer.resuming)
        {
            if (!persistent) Error(ERROR_BAD_PATHNAME, "The source or destination has no stable directory identity");
            const auto path = records / L"Job.tsv";
            const auto metadataPin = OpenJobRecord(path);
            std::ifstream metadata(path, std::ios::binary);
            ReadJobLine(metadata, line, TransferJobHeader);
            if (!line.empty()) Error(ERROR_INVALID_DATA);
            ReadJobLine(metadata, line, "job_identity\t");
            if (line != jobIdentity) Error(ERROR_BAD_PATHNAME, "The saved job folder was moved or replaced");
            ReadJobLine(metadata, line, "destination_identity\t");
            if (line != destinationIdentity) Error(ERROR_BAD_PATHNAME, "The destination does not match the saved job");
            ReadJobLine(metadata, line, "source_identity\t");
            if (line != sourceIdentity) Error(ERROR_BAD_PATHNAME, "The source does not match the saved job");
            ReadJobLine(metadata, line, "container\t");
            if (!line.empty())
            {
                container = DecodeLine(line);
                if (!IsSafeComponent(container) || container.contains(L'\\')) Error(ERROR_INVALID_DATA);
            }
            ReadJobLine(metadata, line, "plan\t");
            if (line != "Transfer-plan.tsv" && line != "Sample-plan.tsv") Error(ERROR_INVALID_DATA);
            const auto planPath = records / DecodeLine(line);
            ReadJobLine(metadata, line, "plan_sha256\t");
            listPin = OpenJobRecord(planPath);
            if (transfer.HashFile(listPin) != line || line.size() != 64)
            {
                if (cancelled()) { result.cancelled = true; return result; }
                Error(ERROR_INVALID_DATA, "The saved transfer plan has changed");
            }
            list.open(planPath, std::ios::binary);
            ReadJobLine(list, line, IdentityFilingListHeader);
            if (!line.empty()) Error(ERROR_INVALID_DATA);
            ReadJobLine(list, line, "root\t");
            if (line.empty()) Error(ERROR_INVALID_DATA);
            result.transferPlanPath = planPath.native();
            listRoot = source;
            relativeList = true;
            scope = Canonical(sourcePins.back());
        }
        result.outputFolder = job.native();
        result.receiptPath = (records / (L"Transfer-receipt-" + UniqueName() + L".csv")).native();
        result.historyPath = (records / (transfer.resuming ? L"Verified-history-" + UniqueName() + L".tsv" :
            std::wstring(L"Verified-history.tsv"))).native();
        transfer.receipt.open(fs::path(result.receiptPath), std::ios::binary | std::ios::noreplace);
        transfer.history.open(fs::path(result.historyPath), std::ios::binary | std::ios::noreplace);
        if (!transfer.receipt || !transfer.history) Error(ERROR_OPEN_FAILED, "Creating transfer records");
        transfer.receipt << "status,source,destination,bytes,sha256,windows_error,reason\n";

        if (!transfer.resuming)
        {
            if (sample) transfer.PrepareSample(source, records, folderName(), sourcePins.back(), *jobPin, options.randomPercent);
            fs::path planPath;
            if (persistent && !cancelled())
            {
                if (sample) planPath = result.samplePlanPath;
                else
                {
                    const auto pending = records / L"Transfer-plan.pending";
                    planPath = records / L"Transfer-plan.tsv";
                    std::ofstream plan;
                    plan.exceptions(std::ios::badbit | std::ios::failbit);
                    plan.open(pending, std::ios::binary | std::ios::noreplace);
                    const auto root = fromFilingList ? listRoot : source;
                    scope = Canonical(rootPins.back());
                    plan << IdentityFilingListHeader << '\n' << RootMetadata(root, rootPins.back()) << '\n';
                    if (fromFilingList)
                    {
                        if (options.flattenThreshold || options.randomPercent || !options.adoptLayout)
                        {
                            if (options.randomPercent)
                                plan << "sample\tfnv1a-path-v1\t" << options.sampleSeed << '\t' << options.randomPercent << '\n';
                            VisitLayoutEntries(list, options.flattenThreshold, options.randomPercent, options.sampleSeed,
                                cancelled, options.adoptLayout, [&](const RelativePlanEntry& entry) {
                                    WritePlanRow(plan, entry.source, entry.layout, entry.directory);
                                });
                        }
                        else while (!cancelled() && ReadListLine(list, line) && line != FilingListFooter)
                            plan << line << '\n';
                    }
                    else if (options.plan)
                    {
                        for (const auto& entry : *options.plan)
                        {
                            if (cancelled()) break;
                            try
                            {
                                const auto relative = LongPath(entry.source).lexically_relative(source).native();
                                WritePlanRow(plan, relative, entry.relativePath.empty() ? relative : entry.relativePath, entry.directory);
                            }
                            catch (const std::system_error& failure) { transfer.Failure(entry.source, failure.code().value()); }
                        }
                    }
                    else
                    {
                        container = folderName().native();
                        transfer.WalkSource(source, *jobPin, [&](const fs::path& path, bool directory)
                        {
                            const auto relative = path.lexically_relative(source);
                            WritePlanRow(plan, relative.native(), (fs::path(container) / relative).native(), directory);
                        });
                    }
                    if (!cancelled()) plan << FilingListFooter << '\n';
                    plan.close();
                    if (!cancelled() && !MoveFileW(pending.c_str(), planPath.c_str())) Error();
                }
                if (!cancelled())
                {
                    const auto planPin = OpenJobRecord(planPath);
                    const auto digest = transfer.HashFile(planPin);
                    if (!digest.empty())
                    {
                        const auto metadata = records / L"Job.pending";
                        std::ofstream jobInfo;
                        jobInfo.exceptions(std::ios::badbit | std::ios::failbit);
                        jobInfo.open(metadata, std::ios::binary | std::ios::noreplace);
                        jobInfo << TransferJobHeader << "\njob_identity\t" << jobIdentity
                            << "\ndestination_identity\t" << destinationIdentity << "\nsource_identity\t" << sourceIdentity
                            << "\ncontainer\t" << (container.empty() ? "" : EncodeFilingPath(container))
                            << "\nplan\t" << EncodeFilingPath(planPath.filename().native()) << "\nplan_sha256\t" << digest
                            << "\npreservation\tprimary data stream and file creation and modification times only\n";
                        jobInfo.close();
                        if (!MoveFileW(metadata.c_str(), (records / L"Job.tsv").c_str())) Error();
                        result.transferPlanPath = planPath.native();
                    }
                }
            }
            if (!persistent)
            {
                std::ofstream jobInfo(records / L"Job.tsv", std::ios::binary | std::ios::noreplace);
                jobInfo << "DriveToolkit Transfer Job v1\njob\t" << EncodeFilingPath(job.filename().native())
                    << "\ndestination_identity\t" << destinationIdentity << "\nsource_identity\t" << sourceIdentity
                    << "\npreservation\tprimary data stream and file creation and modification times only\n";
                jobInfo.close();
                if (!jobInfo) Error(ERROR_WRITE_FAULT, "Could not save the copy job metadata");
            }

            const auto executionPlan = !result.transferPlanPath.empty() ? result.transferPlanPath : result.samplePlanPath;
            if (!executionPlan.empty() && !cancelled())
            {
                if (list.is_open()) list.close();
                list.clear();
                listPin = OpenJobRecord(executionPlan);
                list.open(fs::path(executionPlan), std::ios::binary);
                ReadJobLine(list, line, IdentityFilingListHeader);
                if (!line.empty()) Error(ERROR_INVALID_DATA);
                ReadJobLine(list, line, "root\t");
                if (line.empty()) Error(ERROR_INVALID_DATA);
                if (!fromFilingList) listRoot = source;
                relativeList = true;
                scope = Canonical(rootPins.back());
            }
        }
        if (relativeList && !cancelled())
        {
            result.totals = MeasurePlan(list, listRoot, destination, scope, cancelled);
            if (options.overall) options.overall(result.totals);
            if (!cancelled() && !fromFilingList && !transfer.resuming && result.totals.bytes > result.totals.available)
            {
                result.capacityBlocked = true;
                transfer.Failure(destination.native(), ERROR_DISK_FULL);
            }
        }
        if (!result.capacityBlocked && !container.empty() && !cancelled()) { transfer.CheckReservedLayout(fs::path(container)); MakeDirectory(job / container); }
    }
    if (!result.capacityBlocked && (fromFilingList || !result.transferPlanPath.empty() || sample) && !cancelled())
    {
        bool reachedEnd = false;
        while (!cancelled() && ReadListLine(list, line))
        {
            if (line == FilingListFooter)
            {
                reachedEnd = true;
                break;
            }
            if (line.empty() || (relativeList && SampleMetadata(line))) continue;
            std::wstring path;
            try
            {
                std::wstring layout;
                bool directory = false;
                if (relativeList)
                {
                    auto entry = ParsePlanEntry(line);
                    directory = entry.directory;
                    path = (listRoot / entry.source).native();
                    layout = !options.adoptLayout && !transfer.resuming && result.transferPlanPath.empty() && result.samplePlanPath.empty() ? std::move(entry.source) : std::move(entry.layout);
                }
                else path = DecodeLine(line);
                if (!IsFilingListPath(path) || path.ends_with(L'\\')) Error(ERROR_INVALID_NAME);
                try { transfer.CopyListedFile(path, options.verifyOnly ? destination : job, scope, layout, directory, options.verifyOnly); }
                catch (const std::system_error& failure)
                {
                    if (!directory && !options.verifyOnly && failure.code().value() != ERROR_FILE_EXISTS)
                        transfer.QueueRetry(path, layout);
                    throw;
                }
            }
            catch (const std::system_error& failure)
            {
                transfer.Failure(path.empty() ? L"Invalid filing list row" : path, failure.code().value());
            }
            if (!options.verifyOnly && options.overall && !line.starts_with("D\t"))
            {
                ++result.totals.scannedFiles;
                options.overall(result.totals);
            }
        }
        if (!reachedEnd && !cancelled()) transfer.Failure(source.native(), ERROR_READ_FAULT);
    }
    else if (!result.capacityBlocked && options.plan)
    {
        for (const auto& entry : *options.plan)
        {
            if (cancelled()) break;
            try { transfer.CopyListedFile(entry.source, job, scope, entry.relativePath); }
            catch (const std::system_error& failure)
            {
                transfer.Failure(entry.source, failure.code().value());
                transfer.QueueRetry(entry.source, entry.relativePath);
            }
        }
    }
    else if (!result.capacityBlocked && !cancelled())
    {
        try { transfer.CopyFolder(source, job, folderName(), *jobPin); }
        catch (const std::system_error& failure) { transfer.Failure(source.native(), failure.code().value()); }
    }
    result.cancelled = cancelled();
    if (options.verifyOnly && !transfer.receipt.is_open()) return result;
    transfer.receipt << (result.cancelled ? "cancelled" : result.failed ? "completed_with_errors" : "completed") << ",,,,,,\n";
    if (!result.retryListPath.empty())
    {
        transfer.retryList << FilingListFooter << '\n';
        transfer.retryList.close();
        result.retryListComplete = !transfer.retryList.fail();
    }
    if (!options.verifyOnly)
    {
        transfer.history.close();
        result.historyComplete = !transfer.history.fail();
    }
    transfer.receipt.close();
    result.receiptComplete = !transfer.receipt.fail();
    if(!options.verifyOnly&&!transfer.stateRoot.empty()&&!result.cancelled&&!result.capacityBlocked&&
       !result.failed&&!result.unverified&&result.historyComplete&&result.receiptComplete)
    {
        try
        {
            FinalizeNetList(transfer,job,fromFilingList ? (options.sourceScope.empty() ? fs::path{} : LongPath(options.sourceScope)) : source);
            if(list.is_open()) list.close();
            listPin.Release();
            // The published manifest prevents another resume before the job lock is released.
            jobLock.reset();statePin.reset();
            result.cleanupComplete=CleanState(transfer.stateRoot,stateIdentity);
            if(result.cleanupComplete)
            {
                result.receiptPath.clear();result.historyPath.clear();result.transferPlanPath.clear();
                result.samplePlanPath.clear();result.retryListPath.clear();
            }
            else result.details+=L"\nNet filing list saved; some internal job records could not be removed safely.";
        }
        catch(const std::exception&) {result.details+=L"\nCould not finalize the net filing list. Job records were retained.";}
    }
    else if(!options.verifyOnly&&options.cleanCompletedJob&&transfer.resuming&&transfer.stateRoot.empty()&&!result.failed&&!result.cancelled)
        result.details+=L"\nLegacy job records were retained because they are mixed with copied data.";
    return result;
}

SourceMetadataCheck CompareSourceMetadata(const std::wstring& root, const std::vector<ExpectedSourceFile>& files,
    const std::function<bool()>& cancelled)
{
    SourceMetadataCheck result;
    if (files.empty() || cancelled()) return result;
    std::vector<Handle> rootPins;
    std::wstring scope;
    try
    {
        rootPins = OpenTransferFolder(root, "source");
        scope = Canonical(rootPins.back());
    }
    catch (const std::system_error&)
    {
        result.unavailable = files.size();
        return result;
    }
    for (const auto& expected : files)
    {
        if (cancelled()) break;
        try
        {
            const auto path = LongPath(expected.path);
            const auto pins = PinDirectories(path.parent_path());
            if (!WithinPath(Canonical(pins.back()), scope, false)) Error(ERROR_BAD_PATHNAME);
            WIN32_FILE_ATTRIBUTE_DATA current{};
            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &current)) Error();
            constexpr DWORD deferred = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
            if (current.dwFileAttributes & (deferred | FILE_ATTRIBUTE_REPARSE_POINT))
            {
                ++result.unavailable;
                continue;
            }
            const auto size = (static_cast<std::uint64_t>(current.nFileSizeHigh) << 32) | current.nFileSizeLow;
            const auto time = std::bit_cast<std::uint64_t>(current.ftLastWriteTime);
            if ((current.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || size != expected.logicalBytes ||
                (expected.modifiedTicks && time / 10'000'000 != expected.modifiedTicks / 10'000'000))
                ++result.changed;
            else ++result.unchanged;
        }
        catch (const std::system_error& failure)
        {
            if (failure.code().value() == ERROR_FILE_NOT_FOUND || failure.code().value() == ERROR_PATH_NOT_FOUND)
                ++result.missing;
            else ++result.unavailable;
        }
    }
    return result;
}

TextPreview ReadTextPreview(const std::wstring& filename)
{
    const auto path = LongPath(filename);
    const auto pins = PinDirectories(path.parent_path());
    const auto file = OpenJobRecord(path);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info)) Error();
    constexpr DWORD deferred = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    if (info.dwFileAttributes & deferred) Error(ERROR_FILE_OFFLINE);
    constexpr DWORD limit = 64 * 1024;
    const auto size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    std::string bytes(static_cast<size_t>(std::min<std::uint64_t>(limit, size)), '\0');
    DWORD got = 0;
    if (!bytes.empty() && !ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr)) Error();
    bytes.resize(got);
    TextPreview preview{.truncated = size > got};
    if (bytes.starts_with("\xff\xfe"))
    {
        for (size_t i = 2; i + 1 < bytes.size(); i += 2)
            preview.text.push_back(static_cast<unsigned char>(bytes[i]) |
                (static_cast<unsigned char>(bytes[i + 1]) << 8));
    }
    else
    {
        if (bytes.starts_with("\xef\xbb\xbf")) bytes.erase(0, 3);
        for (int removed = 0; !bytes.empty(); ++removed)
        {
            const auto count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
                static_cast<int>(bytes.size()), nullptr, 0);
            if (count > 0)
            {
                preview.text.resize(count);
                if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()),
                    preview.text.data(), count) != count) Error();
                break;
            }
            if (!preview.truncated || removed == 3) Error(ERROR_NO_UNICODE_TRANSLATION, "This preview supports UTF-8 or UTF-16 LE text");
            bytes.pop_back();
        }
    }
    if (preview.text.contains(L'\0')) Error(ERROR_INVALID_DATA, "This file contains binary data");
    return preview;
}

std::vector<TransferDestinationResult> CopyFilingListToDestinations(const std::wstring& list, const std::wstring& sourceRoot,
    const std::vector<std::wstring>& destinations, const std::function<bool()>& cancelled,
    const TransferProgress& progress, const std::function<void(const TransferTotals&)>& overall,
    bool adoptLayout, bool cleanCompletedJob, unsigned flattenThreshold, unsigned randomPercent, std::uint64_t seed,
    ExistingFilePolicy existingPolicy)
{
    if (sourceRoot.empty()) Error(ERROR_BAD_PATHNAME, "Choose the source before starting a multi-destination transfer");
    const auto path = LongPath(list);
    const auto listParent = OpenTransferFolder(path.parent_path().native(), "filing list parent");
    const auto immutable = OpenJobRecord(path);
    const auto sourcePins = OpenTransferFolder(sourceRoot, "source");
    std::unordered_set<std::string> identities;
    std::vector<TransferDestinationResult> results;
    results.reserve(destinations.size());
    for (const auto& destination : destinations)
    {
        if (cancelled()) break;
        auto& run = results.emplace_back(TransferDestinationResult{.destination = destination});
        try
        {
            const auto pins = OpenTransferFolder(destination, "destination");
            const auto identity = GetJobIdentity(pins.back());
            if (!identity.empty() && !identities.insert(identity).second)
                Error(ERROR_ALREADY_EXISTS, "This folder was already selected as a destination");
            run.transfer = CopySelection(list, destination, true, cancelled, progress, {.sourceScope = sourceRoot, .randomPercent = randomPercent, .overall = overall, .flattenThreshold = flattenThreshold, .sampleSeed = seed, .adoptLayout = adoptLayout, .cleanCompletedJob = cleanCompletedJob, .existingPolicy = existingPolicy});
        }
        catch (const std::exception& failure) { run.error = failure.what(); }
    }
    return results;
}

}
