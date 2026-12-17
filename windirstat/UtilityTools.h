// SPDX-License-Identifier: GPL-3.0-or-later
// Explicit, local file utilities. No deletion or replacement of existing files.
#pragma once
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <vector>
#include <thread>

namespace DriveToolkit::Utilities
{
namespace fs = std::filesystem;
struct Handle
{
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE h = INVALID_HANDLE_VALUE) : value(h) {}
    ~Handle() { Close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool Valid() const { return value && value != INVALID_HANDLE_VALUE; }
    void Close() { if (Valid()) CloseHandle(value); value = INVALID_HANDLE_VALUE; }
};
inline std::wstring LocalStamp()
{
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return std::format(L"{:04}{:02}{:02}_{:02}{:02}{:02}_{:03}", now.wYear, now.wMonth,
        now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
}
inline std::wstring ErrorText(DWORD error)
{
    wchar_t buffer[512]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, buffer, 512, nullptr);
    std::wstring text(buffer);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n')) text.pop_back();
    return std::format(L"{} (Windows error {})", text.empty() ? L"Operation failed" : text, error);
}
inline std::wstring Lower(std::wstring value)
{
    std::ranges::transform(value, value.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}
inline bool ContainsPath(const fs::path& parent, const fs::path& child)
{
    if (parent.empty() || child.empty()) return false;
    auto a = Lower(parent.lexically_normal().wstring()), b = Lower(child.lexically_normal().wstring());
    if (a == b) return true;
    if (!a.ends_with(L'\\')) a += L'\\';
    return b.starts_with(a);
}
inline bool ArchiveName(const std::wstring& name)
{
    const auto n = Lower(name);
    if (!n.starts_with(L"downloads_") || n.size() != 29 || n[18] != L'_' || n[25] != L'_') return false;
    for (size_t i = 10; i < n.size(); ++i)
        if (i != 18 && i != 25 && (n[i] < L'0' || n[i] > L'9')) return false;
    return true;
}
inline bool SameIdentity(const BY_HANDLE_FILE_INFORMATION& a, const BY_HANDLE_FILE_INFORMATION& b)
{
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber && a.nFileIndexHigh == b.nFileIndexHigh &&
        a.nFileIndexLow == b.nFileIndexLow && a.nFileSizeHigh == b.nFileSizeHigh &&
        a.nFileSizeLow == b.nFileSizeLow && CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) == 0 &&
        a.dwFileAttributes == b.dwFileAttributes;
}
struct PackEntry { fs::path path; BY_HANDLE_FILE_INFORMATION identity{}; };
struct PackPlan { fs::path root, destination; std::vector<PackEntry> entries; std::vector<std::wstring> skipped; std::wstring error; };
inline PackPlan PlanDownloads(const fs::path& root, const std::vector<fs::path>& protectedPaths,
    const std::function<bool()>& cancelled)
{
    PackPlan plan; plan.root = root; plan.destination = root / (L"Downloads_" + LocalStamp());
    const auto attrs = GetFileAttributesW(root.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
    { plan.error = L"Downloads is unavailable or is a linked directory. Nothing will be moved."; return plan; }
    std::error_code ec;
    fs::directory_iterator it(root, ec), end;
    for (; !ec && it != end && !cancelled(); it.increment(ec))
    {
        const auto path = it->path();
        const auto name = path.filename().wstring(), ext = Lower(path.extension().wstring());
        const auto attr = GetFileAttributesW(path.c_str());
        const bool protect = std::ranges::any_of(protectedPaths, [&](const auto& p) { return ContainsPath(path, p); });
        std::wstring reason;
        if (attr == INVALID_FILE_ATTRIBUTES) reason = L"unavailable";
        else if (protect) reason = L"in use by DriveToolkit";
        else if (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_OFFLINE)) reason = L"linked, system or online-only item";
        else if ((attr & FILE_ATTRIBUTE_DIRECTORY) && ArchiveName(name)) reason = L"previous archive";
        else if (ext == L".crdownload" || ext == L".part" || ext == L".download" || ext == L".tmp" || ext == L".partial") reason = L"incomplete or temporary file";
        if (!reason.empty()) { plan.skipped.push_back(name + L" — " + reason); continue; }
        Handle file(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!file.Valid() || !GetFileInformationByHandle(file.value, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_OFFLINE)))
        { plan.skipped.push_back(name + L" — cannot safely inspect"); continue; }
        plan.entries.push_back({path, info});
    }
    if (ec) plan.error = L"Cannot enumerate all of Downloads: " + ErrorText(static_cast<DWORD>(ec.value()));
    if (cancelled()) plan.error = L"Preview cancelled.";
    std::ranges::sort(plan.entries, {}, [](const PackEntry& e) { return Lower(e.path.filename().wstring()); });
    return plan;
}
struct PackResult { size_t moved = 0; bool cancelled = false; std::vector<std::wstring> failed; std::wstring error; };
inline PackResult PackDownloads(const PackPlan& plan, const std::function<bool()>& cancelled, const std::function<void()>& advance)
{
    PackResult result;
    if (!plan.error.empty() || plan.entries.empty()) { result.error = L"No valid preview to pack."; return result; }
    if (cancelled()) { result.cancelled = true; return result; }
    // Hold both directories open without sharing deletion, so neither can be replaced during this operation.
    Handle root(CreateFileW(plan.root.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!root.Valid() || !GetFileInformationByHandle(root.value, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    { result.error = L"Downloads changed or is unavailable."; return result; }
    if (!CreateDirectoryW(plan.destination.c_str(), nullptr)) { result.error = ErrorText(GetLastError()); return result; }
    Handle folder(CreateFileW(plan.destination.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!folder.Valid() || !GetFileInformationByHandle(folder.value, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    { result.error = L"Archive folder could not be opened safely."; return result; }
    for (const auto& e : plan.entries)
    {
        if (cancelled()) { result.cancelled = true; break; }
        const auto target = plan.destination / e.path.filename();
        Handle source(CreateFileW(e.path.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION current{};
        if (!source.Valid() || !GetFileInformationByHandle(source.value, &current) || !SameIdentity(current, e.identity))
            result.failed.push_back(e.path.filename().wstring() + L" — changed, locked or unavailable since preview");
        else
        {
            // Rename the inspected object itself, on the same volume, with replacement explicitly disabled.
            const auto name = target.wstring();
            const auto bytes = static_cast<DWORD>(name.size() * sizeof(wchar_t));
            std::vector<unsigned char> storage(sizeof(FILE_RENAME_INFO) + bytes);
            auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
            rename->ReplaceIfExists = FALSE;
            rename->RootDirectory = nullptr;
            rename->FileNameLength = bytes;
            std::copy(name.begin(), name.end(), rename->FileName);
            if (SetFileInformationByHandle(source.value, FileRenameInfo, rename, static_cast<DWORD>(storage.size()))) ++result.moved;
            else result.failed.push_back(e.path.filename().wstring() + L" — " + ErrorText(GetLastError()));
        }
        advance();
    }
    return result;
}
inline fs::path ExecutablePath()
{
    std::wstring path(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return {};
    path.resize(n); return fs::path(path);
}
inline fs::path QpdfPath()
{
    const auto path = ExecutablePath();
    return path.empty() ? fs::path{} : path.parent_path() / L"tools" / L"qpdf" / L"bin" / L"qpdf.exe";
}
inline std::wstring Quote(const std::wstring& arg) { return L"\"" + arg + L"\""; }
inline DWORD RunQpdf(const fs::path& engine, const std::vector<std::wstring>& args, HANDLE output,
    const std::function<bool()>& cancelled, std::wstring* diagnostic = nullptr)
{
    if (cancelled()) return ERROR_CANCELLED;
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle nullDevice(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, 0, nullptr));
    if (!nullDevice.Valid()) return GetLastError();
    std::wstring command = Quote(engine.wstring());
    for (const auto& arg : args) command += L" " + Quote(arg);
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = startup.hStdError = nullDevice.value;
    Handle errorRead,errorWrite;
    if(diagnostic)
    {
        HANDLE reader=nullptr,writer=nullptr;
        if(CreatePipe(&reader,&writer,&security,0))
        {
            errorRead.value=reader;errorWrite.value=writer;
            SetHandleInformation(reader,HANDLE_FLAG_INHERIT,0);
            startup.hStdError=writer;
        }
        diagnostic->clear();
    }
    startup.hStdOutput = output == INVALID_HANDLE_VALUE ? nullDevice.value : output;
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(engine.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
        nullptr, engine.parent_path().c_str(), &startup, &child)) return GetLastError();
    Handle process(child.hProcess), thread(child.hThread);
    errorWrite.Close();
    std::jthread drain;
    if(errorRead.Valid()) drain=std::jthread([&]{
        char buffer[4096];DWORD got=0;
        while(ReadFile(errorRead.value,buffer,sizeof(buffer),&got,nullptr)&&got)
        {
            // Drain the entire stream to avoid blocking the engine; retain a
            // bounded diagnostic, not a potentially enormous output log.
            for(DWORD i=0;i<got&&diagnostic->size()<6000;++i)
            {
                const auto ch=static_cast<unsigned char>(buffer[i]);
                diagnostic->push_back(ch>=32&&ch<127?static_cast<wchar_t>(ch):ch=='\n'||ch=='\r'||ch=='\t'?static_cast<wchar_t>(ch):L'?');
            }
        }
    });
    for (;;)
    {
        const auto waited = WaitForSingleObject(process.value, 100);
        if (waited == WAIT_OBJECT_0) break;
        if (waited != WAIT_TIMEOUT || cancelled())
        {
            TerminateProcess(process.value, ERROR_CANCELLED);
            WaitForSingleObject(process.value, INFINITE);
            return ERROR_CANCELLED;
        }
    }
    DWORD code = 0;
    return GetExitCodeProcess(process.value, &code) ? code : GetLastError();
}
struct PdfResult { fs::path output, partial; ULONGLONG before = 0, after = 0; std::wstring error; };
inline PdfResult CompressPdfAdvanced(const fs::path& engine, const fs::path& input, const fs::path& optimizer,
    std::vector<std::wstring> args, const std::function<bool()>& cancelled, const fs::path& outputFolder = {},
    bool lockedSourceValidated = false, bool allowOutputWarnings = false)
{
    PdfResult result;
    const auto attrs = GetFileAttributesW(engine.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY))
    { result.error = L"QPDF is missing. Extract the full DriveToolkit portable ZIP, including its tools folder."; return result; }
    if (Lower(input.extension().wstring()) != L".pdf")
    { result.error = L"Choose a PDF file."; return result; }
    Handle source(CreateFileW(input.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER original{};
    if (!source.Valid() || !GetFileInformationByHandle(source.value, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)) ||
        !GetFileSizeEx(source.value, &original))
    { result.error = L"The source PDF is locked, linked, online-only or unavailable."; return result; }
    result.before = original.QuadPart;
    const auto run = [&](std::vector<std::wstring> args, HANDLE out = INVALID_HANDLE_VALUE)
        { return RunQpdf(engine, args, out, cancelled); };
    if (!lockedSourceValidated && run({L"--is-encrypted", input.wstring()}) != 2)
    { result.error = L"Encrypted PDFs are not supported, or the source could not be read."; return result; }
    if (!lockedSourceValidated && run({L"--check", input.wstring()}) != 0)
    { result.error = L"Source PDF failed validation or compression was cancelled."; return result; }
    const auto stem = input.stem().wstring() + L"_compressed_" + LocalStamp();
    const auto folder = outputFolder.empty() ? input.parent_path() : outputFolder;
    const auto final = folder / (stem + L".pdf");
    const auto partial = folder / (stem + L".partial");
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle output(CreateFileW(partial.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!output.Valid()) { result.error = ErrorText(GetLastError()); return result; }
    result.partial = partial;
    std::wstring diagnostic;
    const auto code = RunQpdf(optimizer, args, output.value, cancelled,&diagnostic);
    const bool flushed = FlushFileBuffers(output.value) != FALSE;
    output.Close();
    // QPDF exit 3 means warnings, not an execution failure. Still require a
    // strict check of the newly written file; Ghostscript must exit with 0.
    if ((code != 0 && !(optimizer==engine&&code==3)) || !flushed || cancelled())
    { result.error = std::format(L"Compression did not finish (engine exit {}). Original PDF is unchanged.",code);
      if(!diagnostic.empty()) result.error+=L"\n\n"+diagnostic; return result; }
    const auto checked=run({L"--check",partial.wstring()});
    if (checked != 0 && !(allowOutputWarnings && checked==3))
    { result.error = L"Compressed output failed validation. Original PDF is unchanged."; return result; }
    std::error_code ec;
    result.after = fs::file_size(partial, ec);
    if (ec || !result.after || cancelled())
    { result.error = L"Output is unavailable or compression was cancelled."; return result; }
    // Only publish a checked output, and never replace an existing destination.
    if (!MoveFileExW(partial.c_str(), final.c_str(), 0))
    { result.error = ErrorText(GetLastError()); return result; }
    result.output = final; result.partial.clear();
    return result;
}
inline PdfResult CompressPdf(const fs::path& engine, const fs::path& input, bool images, const std::function<bool()>& cancelled)
{
    std::vector<std::wstring> args{L"--object-streams=generate", L"--recompress-flate", L"--compression-level=9"};
    if(images) { args.push_back(L"--optimize-images"); args.push_back(L"--jpeg-quality=75"); }
    args.push_back(input.wstring()); args.push_back(L"-");
    return CompressPdfAdvanced(engine,input,engine,std::move(args),cancelled);
}
}
