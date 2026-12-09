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

[[noreturn]] void Error(const DWORD error = GetLastError())
{
    throw std::system_error(static_cast<int>(error), std::system_category());
}

std::wstring_view DosPath(std::wstring_view path)
{
    if (path.starts_with(LongPrefix)) path.remove_prefix(LongPrefix.size());
    return path;
}

bool IsSafeComponent(std::wstring_view name)
{
    return !name.empty() && name != L"." && name != L".." &&
        name.find_first_of(L":/*?\"<>|\r\n\t") == std::wstring_view::npos &&
        name.find(L'\0') == std::wstring_view::npos && name.back() != L'.' && name.back() != L' ';
}

// Exclusive access against replacement while an operation descends into a directory.
Handle OpenDirectory(const fs::path& path)
{
    Handle handle(CloseHandle, CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!handle.IsValid()) Error();
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) Error();
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) Error(ERROR_ACCESS_DENIED);
    return handle;
}

fs::path LongPath(std::wstring_view path)
{
    if (!IsFilingListPath(path)) Error(ERROR_INVALID_NAME);
    return fs::path(std::wstring(LongPrefix) + std::wstring(DosPath(path)));
}

std::vector<Handle> PinDirectories(const fs::path& path)
{
    // Split the original drive path explicitly so extended and ordinary DOS paths behave alike.
    auto rest = DosPath(path.native());
    fs::path current(std::wstring(LongPrefix) + std::wstring(rest.substr(0, 3)));
    rest.remove_prefix(3);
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

std::wstring Canonical(HANDLE handle)
{
    constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_GUID;
    const DWORD length = GetFinalPathNameByHandleW(handle, nullptr, 0, flags);
    if (!length) Error();
    std::wstring result(length, L'\0');
    const DWORD actual = GetFinalPathNameByHandleW(handle, result.data(), length, flags);
    if (!actual || actual >= length) Error();
    result.resize(actual);
    if (!result.ends_with(L'\\')) result += L'\\';
    return result;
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
    if (input.bad()) Error(ERROR_READ_FAULT);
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

    void CopyFile(const fs::path& source, const fs::path& parent, const fs::path& name)
    {
        Handle input(CloseHandle, CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!input.IsValid()) Error();
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(input, &info)) Error();
        if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
            GetFileType(input) != FILE_TYPE_DISK) Error(ERROR_ACCESS_DENIED);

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
        for (BYTE byte : digest) receipt << std::format("{:02x}", byte);
        receipt << ",\n";
    }

    void QueueRetry(std::wstring_view path)
    {
        if (result.retryListPath.empty())
        {
            const auto name = L"Retry-files-" + UniqueName() + L".txt";
            result.retryListPath = (fs::path(result.outputFolder) / name).native();
            retryList.open(fs::path(result.retryListPath), std::ios::binary | std::ios::noreplace);
            retryList << FilingListHeader << '\n';
        }
        retryList << EncodeFilingPath(DosPath(path)) << '\n';
    }

    void CopyListedFile(std::wstring_view path, const fs::path& destination,
        std::wstring_view scope, std::wstring_view layout = {})
    {
        const auto source = LongPath(path);
        const auto sourcePins = PinDirectories(source.parent_path());
        if (!scope.empty())
        {
            const auto canonical = Canonical(sourcePins.back());
            if (!canonical.starts_with(scope)) Error(ERROR_ACCESS_DENIED);
        }
        const auto plain = DosPath(source.native());
        if (!layout.empty() && !IsFilingListPath(std::wstring(L"C:\\") + std::wstring(layout))) Error(ERROR_INVALID_NAME);
        const fs::path relative = layout.empty()
            ? fs::path(std::wstring(1, static_cast<wchar_t>(towupper(plain.front())))) / plain.substr(3)
            : fs::path(layout);
        auto parent = destination;
        std::vector<Handle> outputPins;
        for (const auto& component : relative.parent_path())
        {
            parent /= component;
            outputPins.push_back(MakeDirectory(parent));
        }
        CopyFile(source, parent, relative.filename());
    }

    void CopyFolder(const fs::path& source, const fs::path& destination, unsigned randomPercent)
    {
        std::mt19937 random(randomPercent ? std::random_device{}() : 0);
        std::uniform_int_distribution<unsigned> chance(1, 100);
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
                if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) Error(ERROR_ACCESS_DENIED);
                if (attributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    auto input = OpenDirectory(path);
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
        receipt << "failed," << ReceiptField(path) << ",,,," << error << '\n';
        if (result.failed <= 6) result.details += std::format(L"\n{} (Windows error {})", path, error);
    }

    TransferResult& result;
    std::function<bool()> cancelled;
    const TransferProgress& progress;
    std::ofstream receipt;
    std::ofstream retryList;
    SmartPointer<BCRYPT_ALG_HANDLE> algorithm{[](BCRYPT_ALG_HANDLE handle) noexcept { BCryptCloseAlgorithmProvider(handle, 0); }};
    std::vector<BYTE> buffer;
};
}

bool IsFilingListPath(std::wstring_view path)
{
    path = DosPath(path);
    if (path.size() < 3 || path.size() >= 32760 || path[1] != L':' || path[2] != L'\\' ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'))) return false;
    path.remove_prefix(3);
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

TransferResult CopySelection(const std::wstring& sourcePath, const std::wstring& destinationPath,
    bool fromFilingList, const std::function<bool()>& cancelled, const TransferProgress& progress, const TransferOptions& options)
{
    TransferResult result;
    Transfer transfer(result, cancelled, progress);
    const auto destination = LongPath(destinationPath);
    const auto destinationPins = PinDirectories(destination);
    const auto source = LongPath(sourcePath);
    std::vector<Handle> sourcePins;
    std::ifstream list;
    Handle listPin(CloseHandle, INVALID_HANDLE_VALUE);
    std::string line;
    std::vector<Handle> scopePins;
    std::wstring scope;
    if (!options.sourceScope.empty())
    {
        scopePins = PinDirectories(LongPath(options.sourceScope));
        scope = Canonical(scopePins.back());
    }
    if (fromFilingList)
    {
        sourcePins = PinDirectories(source.parent_path());
        listPin = Handle(CloseHandle, CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!listPin.IsValid() || !GetFileInformationByHandle(listPin, &info)) Error();
        if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
            GetFileType(listPin) != FILE_TYPE_DISK) Error(ERROR_ACCESS_DENIED);
        list.open(source, std::ios::binary);
        if (!list) Error(ERROR_OPEN_FAILED);
        if (!ReadListLine(list, line)) Error(ERROR_INVALID_DATA);
        if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
        if (line != FilingListHeader) Error(ERROR_INVALID_DATA);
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
        sourcePins = PinDirectories(source);
        const auto original = Canonical(sourcePins.back());
        const auto target = Canonical(destinationPins.back());
        if (target.size() >= original.size() && _wcsnicmp(target.c_str(), original.c_str(), original.size()) == 0)
            Error(ERROR_INVALID_PARAMETER);
    }

    const auto job = destination / (L"DriveToolkit-Copy-" + UniqueName());
    if (!CreateDirectoryW(job.c_str(), nullptr)) Error();
    result.outputFolder = job.native();
    const auto jobPin = OpenDirectory(job);
    result.receiptPath = (job / (L"Transfer-receipt-" + UniqueName() + L".csv")).native();
    transfer.receipt.open(fs::path(result.receiptPath), std::ios::binary | std::ios::noreplace);
    if (!transfer.receipt) Error(ERROR_OPEN_FAILED);
    transfer.receipt << "status,source,destination,bytes,sha256,windows_error\n";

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
                path = DecodeLine(line);
                if (!IsFilingListPath(path) || path.ends_with(L'\\')) Error(ERROR_INVALID_NAME);
                if (seen.emplace(DosPath(path)).second)
                {
                    try { transfer.CopyListedFile(path, job, scope); }
                    catch (const std::system_error&) { transfer.QueueRetry(path); throw; }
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
        const auto plain = DosPath(source.native());
        fs::path name = fs::path(plain).filename();
        if (name.empty() && plain.size() > 3) name = fs::path(plain.substr(0, plain.size() - 1)).filename();
        if (name.empty()) name = std::wstring(1, plain.front());
        try { transfer.CopyFolder(source, job / name, options.randomPercent); }
        catch (const std::system_error& failure) { transfer.Failure(source.native(), failure.code().value()); }
    }
    result.cancelled = cancelled();
    transfer.receipt << (result.cancelled ? "cancelled" : result.failed ? "completed_with_errors" : "completed") << ",,,,,\n";
    if (!result.retryListPath.empty())
    {
        transfer.retryList << FilingListFooter << '\n';
        transfer.retryList.close();
        result.retryListComplete = !transfer.retryList.fail();
    }
    transfer.receipt.close();
    result.receiptComplete = !transfer.receipt.fail();
    return result;
}
}
