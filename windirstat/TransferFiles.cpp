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

#pragma comment(lib, "ole32.lib")

namespace DriveToolkit
{
namespace
{
namespace fs = std::filesystem;
using Handle = SmartPointer<HANDLE, decltype(&CloseHandle)>;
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

std::string RootMetadata(const fs::path& root, HANDLE directory)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(directory, &info)) Error();
    auto name = root.filename();
    if (name.empty()) name = root.parent_path().filename();
    if (name.empty()) name = fs::path(PlainPath(root.native())).root_name();
    return std::format("root\t{}\t{}", EncodeFilingPath(name.native()), std::bit_cast<std::uint64_t>(info.ftCreationTime));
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

void CommitCopy(HANDLE output, const fs::path& finalName)
{
    const auto& name = finalName.native();
    std::vector<BYTE> data(offsetof(FILE_RENAME_INFO, FileName) + (name.size() + 1) * sizeof(wchar_t), 0);
    const auto rename = reinterpret_cast<FILE_RENAME_INFO*>(data.data());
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
    std::string field = "\"";
    for (char c : EncodeFilingPath(value))
    {
        if (c == '"') field += '"';
        field += c;
    }
    return field + '"';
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
                const auto filename = path / L"Verified-history.tsv";
                const Handle readPin(CloseHandle, CreateFileW(filename.c_str(), GENERIC_READ, FILE_SHARE_READ,
                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                BY_HANDLE_FILE_INFORMATION info{};
                if (!readPin.IsValid() || !GetFileInformationByHandle(readPin, &info) ||
                    (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
                std::ifstream records(filename, std::ios::binary);
                if (!records) continue;
                std::string line;
                while (!cancelled() && ReadListLine(records, line))
                {
                    const auto first = line.find('\t');
                    const auto second = first == line.npos ? line.npos : line.find('\t', first + 1);
                    if (second == line.npos || line.size() - second - 1 != 64) continue;
                    const auto output = DecodeLine(std::string_view(line).substr(first + 1, second - first - 1));
                    if (!IsRelativeEntry(output)) continue;
                    previous[DecodeLine(std::string_view(line).substr(0, first))].emplace_back(path / output, line.substr(second + 1));
                }
            }
            catch (const std::system_error&) { continue; }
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

    bool CheckPrevious(const fs::path& source, HANDLE current)
    {
        const auto entry = previous.find(source.native());
        if (entry == previous.end()) return false;
        const auto digest = HashFile(current);
        if (digest.empty()) return false;
        if (!SetFilePointerEx(current, {}, nullptr, FILE_BEGIN)) Error();
        for (const auto& [path, expected] : entry->second)
        {
            if (cancelled()) return false;
            if (digest != expected) continue;
            try
            {
                const auto pins = PinDirectories(path.parent_path());
                const Handle oldCopy(CloseHandle, CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
                BY_HANDLE_FILE_INFORMATION info{};
                if (!oldCopy.IsValid() || !GetFileInformationByHandle(oldCopy, &info) ||
                    (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                    GetFileType(oldCopy) != FILE_TYPE_DISK || HashFile(oldCopy) != digest) continue;
                ++result.alreadyCopied;
                receipt << "already_verified," << ReceiptField(source.native()) << ',' << ReceiptField(path.native()) <<
                    ",," << digest << ",,\n";
                return true;
            }
            catch (const std::system_error&) { continue; }
        }
        return false;
    }

    static std::string DigestText(const std::array<BYTE, 32>& digest)
    {
        std::string text;
        text.reserve(64);
        for (BYTE byte : digest) text += std::format("{:02x}", byte);
        return text;
    }

    void CopyFile(const fs::path& source, const fs::path& parent, const fs::path& name, bool verifyOnly = false)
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

        if (CheckPrevious(source, input) || cancelled()) return;
        if (verifyOnly) { ++result.unverified; return; }
        const auto finalName = parent / name;
        if (GetFileAttributesW(finalName.c_str()) != INVALID_FILE_ATTRIBUTES) Error(ERROR_FILE_EXISTS);
        const auto size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        ULARGE_INTEGER available{};
        if (!GetDiskFreeSpaceExW(parent.c_str(), &available, nullptr, nullptr)) Error();
        if (size > available.QuadPart) Error(ERROR_DISK_FULL);
        Sha256 original(algorithm), copy(algorithm);
        const auto partial = parent / (UniqueName() + L".partial");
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
        CommitCopy(output, finalName);
        ++result.copied;
        receipt << "verified," << ReceiptField(source.native()) << ',' << ReceiptField(finalName.native()) << ',' << size << ',';
        const auto text = DigestText(digest);
        receipt << text << ",,\n";
        const auto relative = finalName.lexically_relative(result.outputFolder);
        history << EncodeFilingPath(source.native()) << '\t' << EncodeFilingPath(relative.native()) << '\t' << text << '\n';
        history.flush();
    }

    void QueueRetry(std::wstring_view path, std::wstring_view layout = {})
    {
        if (result.retryListPath.empty())
        {
            const auto name = L"Retry-files-" + UniqueName() + L".txt";
            result.retryListPath = (fs::path(result.outputFolder) / name).native();
            retryList.open(fs::path(result.retryListPath), std::ios::binary | std::ios::noreplace);
            if (retryRoot.empty()) retryList << FilingListHeader << '\n';
            else retryList << RelativeFilingListHeader << '\n' << retryMetadata << '\n';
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

    void CopyListedFile(std::wstring_view path, const fs::path& destination,
        std::wstring_view scope, std::wstring_view layout = {}, bool directory = false, bool verifyOnly = false)
    {
        const auto source = LongPath(path);
        const auto sourcePins = PinDirectories(directory ? source : source.parent_path());
        if (!scope.empty())
        {
            const auto canonical = Canonical(sourcePins.back());
            if (!canonical.starts_with(scope)) Error(ERROR_BAD_PATHNAME);
        }
        if (verifyOnly)
        {
            if (!directory) CopyFile(source, {}, {}, true);
            return;
        }
        const auto plain = PlainPath(source.native());
        if (!layout.empty() && !IsFilingListPath(std::wstring(L"C:\\") + std::wstring(layout))) Error(ERROR_INVALID_NAME);
        const auto fallback = plain.starts_with(L"\\\\") ? fs::path(plain.substr(2)) :
            fs::path(std::wstring(1, static_cast<wchar_t>(towupper(plain.front())))) / plain.substr(3);
        const auto relative = layout.empty() ? fallback : fs::path(layout);
        auto parent = destination;
        std::vector<Handle> outputPins;
        for (const auto& component : relative.parent_path())
        {
            parent /= component;
            outputPins.push_back(MakeDirectory(parent));
        }
        if (directory) MakeDirectory(parent / relative.filename());
        else CopyFile(source, parent, relative.filename());
    }

    void CopyFolder(const fs::path& source, const fs::path& destination, unsigned randomPercent, HANDLE job)
    {
        std::mt19937 random(randomPercent ? std::random_device{}() : 0);
        std::uniform_int_distribution<unsigned> chance(1, 100);
        BY_HANDLE_FILE_INFORMATION jobInfo{};
        if (!GetFileInformationByHandle(job, &jobInfo)) Error();
        struct Frame { fs::directory_iterator it; fs::path destination; Handle input; Handle output; };
        std::vector<Frame> pending;
        pending.push_back({ fs::directory_iterator(source), destination, OpenDirectory(source), MakeDirectory(destination) });
        while (!pending.empty() && !cancelled())
        {
            auto& frame = pending.back();
            if (frame.it == fs::directory_iterator{})
            {
                pending.pop_back();
                continue;
            }
            const auto path = frame.it->path();
            std::error_code nextError;
            frame.it.increment(nextError);
            if (nextError) Failure(path.parent_path().native(), nextError.value());
            try
            {
                if (!IsSafeComponent(path.filename().native())) Error(ERROR_INVALID_NAME);
                const DWORD attributes = GetFileAttributesW(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES) Error();
                if (attributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    auto input = OpenDirectory(path);
                    BY_HANDLE_FILE_INFORMATION info{};
                    if (!GetFileInformationByHandle(input, &info)) Error();
                    if ((jobInfo.nFileIndexHigh || jobInfo.nFileIndexLow) &&
                        jobInfo.dwVolumeSerialNumber == info.dwVolumeSerialNumber &&
                        jobInfo.nFileIndexHigh == info.nFileIndexHigh && jobInfo.nFileIndexLow == info.nFileIndexLow)
                        Error(ERROR_INVALID_PARAMETER, "The copy job folder appeared inside the source");
                    auto child = frame.destination / path.filename();
                    auto output = MakeDirectory(child);
                    pending.push_back({ fs::directory_iterator(path), std::move(child), std::move(input), std::move(output) });
                }
                else
                {
                    if (randomPercent && chance(random) > randomPercent) continue;
                    try { CopyFile(path, frame.destination, path.filename()); }
                    catch (const std::system_error&) { QueueRetry(path.native()); throw; }
                }
            }
            catch (const std::system_error& failure) { Failure(path.native(), failure.code().value()); }
        }
    }

    void Failure(std::wstring_view path, int error)
    {
        ++result.failed;
        const auto reason = FailureReason(static_cast<DWORD>(error));
        const std::wstring description(reason.begin(), reason.end());
        receipt << "failed," << ReceiptField(path) << ",,,," << error << ',' << ReceiptField(description) << '\n';
        if (result.failed <= 6) result.details += std::format(L"\n{} — {} (Windows error {})", path, description, error);
    }

    TransferResult& result;
    std::function<bool()> cancelled;
    const TransferProgress& progress;
    std::ofstream receipt;
    std::ofstream history;
    std::unordered_map<std::wstring, std::vector<std::pair<fs::path, std::string>>> previous;
    std::ofstream retryList;
    fs::path retryRoot;
    std::string retryMetadata;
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
    const std::vector<PlannedCopy>& entries, const std::function<bool()>& cancelled)
{
    const auto source = LongPath(root);
    const auto pins = OpenTransferFolder(root, "filing list source");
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
    list << RelativeFilingListHeader << '\n' << RootMetadata(source, pins.back()) << '\n';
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

TransferResult CopySelection(const std::wstring& sourcePath, const std::wstring& destinationPath,
    bool fromFilingList, const std::function<bool()>& cancelled, const TransferProgress& progress, const TransferOptions& options)
{
    TransferResult result;
    Transfer transfer(result, cancelled, progress);
    const auto destinationPins = OpenTransferFolder(destinationPath, "destination");
    const auto destination = LongPath(destinationPath);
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
        relativeList = line == RelativeFilingListHeader;
        if (!relativeList && line != FilingListHeader) Error(ERROR_INVALID_DATA);
        if (relativeList)
        {
            if (!ReadListLine(list, line) || !line.starts_with("root\t"))
                Error(ERROR_INVALID_DATA, "The filing list has missing or invalid source-folder metadata");
            if (scopePins.empty() || line != RootMetadata(LongPath(options.sourceScope), scopePins.back()))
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
        const auto original = Canonical(sourcePins.back());
        const auto target = Canonical(destinationPins.back());
        BY_HANDLE_FILE_INFORMATION sourceInfo{};
        if (!GetFileInformationByHandle(sourcePins.back(), &sourceInfo)) Error();
        for (const auto& ancestor : destinationPins)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(ancestor, &info)) Error();
            if ((sourceInfo.nFileIndexHigh || sourceInfo.nFileIndexLow) &&
                sourceInfo.dwVolumeSerialNumber == info.dwVolumeSerialNumber &&
                sourceInfo.nFileIndexHigh == info.nFileIndexHigh && sourceInfo.nFileIndexLow == info.nFileIndexLow)
                Error(ERROR_INVALID_PARAMETER, "The destination is inside the source folder");
        }
        if (target.size() >= original.size() && _wcsnicmp(target.c_str(), original.c_str(), original.size()) == 0)
            Error(ERROR_INVALID_PARAMETER, "The destination is inside the source folder");
    }

    if (fromFilingList) transfer.LoadHistory(destination);
    if (cancelled()) { result.cancelled = true; return result; }
    if (options.verifyOnly && !fromFilingList) Error(ERROR_INVALID_PARAMETER);
    const auto job = destination / (L"DriveToolkit-Copy-" + UniqueName());
    std::optional<Handle> jobPin;
    if (!options.verifyOnly)
    {
        if (!CreateDirectoryW(job.c_str(), nullptr)) Error(GetLastError(), "Creating the job folder at the destination");
        result.outputFolder = job.native();
        jobPin.emplace(OpenDirectory(job));
        result.receiptPath = (job / (L"Transfer-receipt-" + UniqueName() + L".csv")).native();
        transfer.receipt.open(fs::path(result.receiptPath), std::ios::binary | std::ios::noreplace);
        if (!transfer.receipt) Error(ERROR_OPEN_FAILED);
        transfer.history.open(job / L"Verified-history.tsv", std::ios::binary | std::ios::noreplace);
        if (!transfer.history) Error(ERROR_OPEN_FAILED);
        transfer.receipt << "status,source,destination,bytes,sha256,windows_error,reason\n";
    }

    if (fromFilingList)
    {
        std::unordered_set<std::wstring> seen;
        bool reachedEnd = false;
        while (!cancelled() && ReadListLine(list, line))
        {
            if (line == FilingListFooter)
            {
                reachedEnd = true;
                break;
            }
            if (line.empty()) continue;
            std::wstring path;
            try
            {
                std::wstring layout;
                bool directory = false;
                if (relativeList)
                {
                    if (!line.starts_with("F\t") && !line.starts_with("D\t")) Error(ERROR_INVALID_DATA);
                    directory = line.front() == 'D';
                    const auto layoutAt = line.find('\t', 2);
                    const auto relative = DecodeLine(std::string_view(line).substr(2, layoutAt == line.npos ? line.npos : layoutAt - 2));
                    layout = layoutAt == line.npos ? relative : DecodeLine(std::string_view(line).substr(layoutAt + 1));
                    if (!IsRelativeEntry(relative) || !IsRelativeEntry(layout)) Error(ERROR_INVALID_NAME);
                    path = (LongPath(options.sourceScope) / relative).native();
                }
                else path = DecodeLine(line);
                if (!IsFilingListPath(path) || path.ends_with(L'\\')) Error(ERROR_INVALID_NAME);
                if (seen.emplace(PlainPath(path)).second)
                {
                    try { transfer.CopyListedFile(path, job, scope, layout, directory, options.verifyOnly); }
                    catch (const std::system_error&) { if (!directory && !options.verifyOnly) transfer.QueueRetry(path, layout); throw; }
                }
            }
            catch (const std::system_error& failure)
            {
                transfer.Failure(path.empty() ? L"Invalid filing list row" : path, failure.code().value());
            }
        }
        if (!reachedEnd && !cancelled()) transfer.Failure(source.native(), ERROR_READ_FAULT);
    }
    else if (options.plan)
    {
        for (const auto& entry : *options.plan)
        {
            if (cancelled()) break;
            try { transfer.CopyListedFile(entry.source, job, scope, entry.relativePath); }
            catch (const std::system_error& failure)
            {
                transfer.Failure(entry.source, failure.code().value());
                transfer.QueueRetry(entry.source);
            }
        }
    }
    else
    {
        const auto plain = PlainPath(source.native());
        fs::path name = fs::path(plain).filename();
        if (name.empty() && plain.size() > 3) name = fs::path(plain.substr(0, plain.size() - 1)).filename();
        if (name.empty()) name = std::wstring(1, plain.front());
        try { transfer.CopyFolder(source, job / name, options.randomPercent, *jobPin); }
        catch (const std::system_error& failure) { transfer.Failure(source.native(), failure.code().value()); }
    }
    result.cancelled = cancelled();
    if (options.verifyOnly) return result;
    transfer.receipt << (result.cancelled ? "cancelled" : result.failed ? "completed_with_errors" : "completed") << ",,,,,,\n";
    if (!result.retryListPath.empty())
    {
        transfer.retryList << FilingListFooter << '\n';
        transfer.retryList.close();
        result.retryListComplete = !transfer.retryList.fail();
    }
    transfer.history.close();
    result.historyComplete = !transfer.history.fail();
    transfer.receipt.close();
    result.receiptComplete = !transfer.receipt.fail();
    return result;
}
}
