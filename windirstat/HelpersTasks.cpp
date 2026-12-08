// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "HelpersTasks.h"
#include "FinderBasic.h"
#include <ktmw32.h>

#pragma comment(lib,"ktmw32.lib")
#pragma comment(lib,"powrprof.lib")
#pragma comment(lib,"wbemuuid.lib")
#pragma comment(lib,"virtdisk.lib")
#pragma comment(lib,"mpr.lib")

static NTSTATUS(NTAPI* NtSetInformationProcess)(HANDLE ProcessHandle, ULONG ProcessInformationClass,
    PVOID ProcessInformation, ULONG ProcessInformationLength) = reinterpret_cast<decltype(NtSetInformationProcess)>(
        reinterpret_cast<LPVOID>(GetProcAddress(GetModuleHandle(L"ntdll.dll"), "NtSetInformationProcess")));

static void CloseAlgProvider(const BCRYPT_ALG_HANDLE h) noexcept { BCryptCloseAlgorithmProvider(h, 0); }
static void FreeXxHashState(XXH3_state_t* state) noexcept { XXH3_freeState(state); }

static HRESULT WmiConnect(CComPtr<IWbemServices>& pSvc)
{
    if (thread_local SmartPointer comInit([](PVOID) noexcept { CoUninitialize(); }, PVOID{});
        comInit == nullptr)
    {
        if (const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            FAILED(result) && result != RPC_E_CHANGED_MODE) return result;
        comInit = reinterpret_cast<PVOID>(1);
    }

    CComPtr<IWbemLocator> locObj;
    return SUCCEEDED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locObj))) &&
        SUCCEEDED(locObj->ConnectServer(CComBSTR(L"ROOT\\CIMV2"), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &pSvc)) &&
        SUCCEEDED(CoSetProxyBlanket(pSvc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
            RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE)) ? S_OK : E_FAIL;
}

// WMI helpers
static bool ForEachWmiObject(IWbemServices* service, const wchar_t* query, const auto& visit,
    CProgressDlg* progress = nullptr)
{
    CComPtr<IEnumWbemClassObject> rows;
    if (FAILED(service->ExecQuery(CComBSTR(L"WQL"), CComBSTR(query),
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &rows))) return false;
    while (!progress || !progress->IsCancelled())
    {
        CComPtr<IWbemClassObject> row;
        ULONG returned = 0;
        if (rows->Next(WBEM_INFINITE, 1, &row, &returned) != WBEM_S_NO_ERROR || returned == 0) break;
        visit(row);
        if (progress) progress->Increment();
    }
    return true;
}

void QueryShadowCopies(ULONGLONG& count, ULONGLONG& bytesUsed)
{
    count = bytesUsed = 0;
    CComPtr<IWbemServices> service;
    if (!IsElevationActive() || FAILED(WmiConnect(service))) return;

    // Sum storage and count snapshots on the same connection.
    if (!ForEachWmiObject(service, L"SELECT UsedSpace FROM Win32_ShadowStorage", [&](IWbemClassObject* row)
    {
        CComVariant used, bytes;
        if (SUCCEEDED(row->Get(L"UsedSpace", 0, &used, nullptr, nullptr)) &&
            SUCCEEDED(VariantChangeType(&bytes, &used, 0, VT_UI8))) bytesUsed += bytes.ullVal;
    })) return;
    ForEachWmiObject(service, L"SELECT ID FROM Win32_ShadowCopy", [&](IWbemClassObject*) { ++count; });
}

std::vector<std::wstring> QueryWmiStringProperty(const std::wstring& wmiClass, const std::wstring& property,
    const std::wstring& whereClause)
{
    std::vector<std::wstring> results;
    CComPtr<IWbemServices> service;
    if (FAILED(WmiConnect(service))) return results;
    const auto query = std::format(L"SELECT {} FROM {} WHERE {}", property, wmiClass, whereClause);
    ForEachWmiObject(service, query.c_str(), [&](IWbemClassObject* row)
    {
        CComVariant value;
        if (SUCCEEDED(row->Get(property.c_str(), 0, &value, nullptr, nullptr)) && value.vt == VT_BSTR)
            results.emplace_back(value.bstrVal);
    });
    return results;
}

std::vector<std::wstring> GetDriveList(const std::vector<UINT>& driveTypes, const bool checkLocal, const bool checkRemote)
{
    std::vector<std::wstring> drives;
    const DWORD driveMask = GetLogicalDrives();

    for (const auto [i, letter] : std::views::enumerate(wds::strAlpha))
    {
        if ((driveMask & (1 << i)) == 0) continue;

        // See if the drive type matches and the drive is accessible
        const std::array<WCHAR, 4> driveStr = { letter, L':', L'\\', L'\0' };
        const UINT driveType = GetDriveType(driveStr.data());
        if (std::ranges::contains(driveTypes, driveType))
        {
            // Check if the drive is actually accessible
            if ((checkLocal && driveType != DRIVE_REMOTE ||
                checkRemote && driveType == DRIVE_REMOTE) && !DriveExists(driveStr.data())) continue;

            // Passed checks - add to drive list
            drives.push_back(std::wstring{ letter, L':' });
        }
    }

    return drives;
}

// File system helpers
bool FolderExists(const std::wstring& path) noexcept
{
    const DWORD result = GetFileAttributes(FinderBasic::MakeLongPathCompatible(path).c_str());
    return result != INVALID_FILE_ATTRIBUTES && (result & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool DriveExists(const std::wstring& path, const bool checkAccess) noexcept
{
    if (path.size() < 2 || path[1] != wds::chrColon) return false;

    const int d = std::towupper(path[0]) - wds::strAlpha[0];
    return d >= 0 && d < 26 && (GetLogicalDrives() & (1UL << d)) != 0 &&
        (!checkAccess || GetVolumeInformation(path.c_str(), nullptr, 0, nullptr, nullptr, nullptr, nullptr, 0) != 0);
}

bool IsLocalDrive(const std::wstring& path) noexcept
{
    if (path.size() < 3 || path[1] != wds::chrColon || path[2] != wds::chrBackslash)
    {
        return false;
    }

    const auto driveType = GetDriveType(GetDrive(path).c_str());
    return driveType == DRIVE_REMOVABLE || driveType == DRIVE_FIXED;
}

std::wstring GetVolumeName(const std::wstring& rootPath)
{
    std::wstring volumeName(MAX_PATH, L'\0');
    std::wstring volumePath = rootPath;
    if (volumePath.back() != L'\\') volumePath += L'\\';
    GetVolumeInformation(volumePath.c_str(), volumeName.data(),
        static_cast<DWORD>(volumeName.size()), nullptr, nullptr, nullptr, nullptr, 0);
    volumeName.resize(wcslen(volumeName.data()));
    return volumeName;
}

// Path utilities
std::wstring QueryDosDevicePath(const std::wstring& drive)
{
    if (drive.size() < 2 || drive[1] != wds::chrColon) return {};

    std::array<WCHAR, 512> info;
    if (::QueryDosDevice(GetDrive(drive).c_str(), info.data(), std::ssize(info)) == 0)
    {
        VTRACE(L"QueryDosDevice({}) Failed: {}", GetDrive(drive), TranslateError());
        return {};
    }

    return info.data();
}

bool IsSUBSTedDrive(const std::wstring& drive)
{
    const std::wstring info = QueryDosDevicePath(drive);
    return info.starts_with(L"\\??\\");
}

// Hibernation
bool IsStorageSenseAvailable() noexcept
{
    static const bool result = []() noexcept -> bool {
        CRegKey key;
        return key.Open(HKEY_CLASSES_ROOT, L"ms-settings", KEY_READ) == ERROR_SUCCESS;
    }();
    return result;
}

bool IsHibernateEnabled() noexcept
{
    WCHAR drive[3];
    return GetEnvironmentVariable(L"SystemDrive", drive, std::size(drive)) == std::size(drive) - 1 &&
        FinderBasic::DoesFileExist(drive + std::wstring(L"\\"), L"hiberfil.sys");
}

// Elevation and privileges
template<typename T>
static T QueryCurrentProcessToken(const TOKEN_INFORMATION_CLASS infoClass) noexcept
{
    SmartPointer token(CloseHandle, HANDLE{});
    T info{};
    DWORD size = sizeof(info);
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) ||
        !GetTokenInformation(token, infoClass, &info, sizeof(info), &size)) return {};
    return info;
}

bool IsElevationActive() noexcept
{
    static const bool active = QueryCurrentProcessToken<TOKEN_ELEVATION>(TokenElevation).TokenIsElevated != 0;
    return active;
}

bool IsElevationAvailable() noexcept
{
    static const bool available = !IsElevationActive() &&
        QueryCurrentProcessToken<TOKEN_ELEVATION_TYPE>(TokenElevationType) == TokenElevationTypeLimited;
    return available;
}

void RunElevated(const std::wstring& cmdLine, const bool waitForExit)
{
    PersistedSetting::WritePersistedProperties();
    SmartPointer process(CloseHandle, HANDLE{});
    if (!ShellExecuteWrapper(GetAppFileName(), cmdLine, L"runas",
        GetDialogOwner(), L"", SW_NORMAL, SEE_MASK_NOASYNC, &process)) return;

    // A caller waiting for an export needs the elevated writer's exit status.
    if (waitForExit)
    {
        DWORD code = 1;
        if (!CWinApp::WaitForHandleWithUiUpdates(process) || !GetExitCodeProcess(process, &code))
            ExitProcess(1);
        ExitProcess(code);
    }

    AllowSetForegroundWindow(GetProcessId(process));
    ExitProcess(0);
}

bool EnableReadPrivileges() noexcept
{
    // Open a connection to the currently running process token and request
    // we have the ability to look at and adjust our privileges
    SmartPointer token(CloseHandle, HANDLE{});
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token) == 0)
    {
        return false;
    }

    // Fetch a list of privileges we currently have
    std::vector<BYTE> privsBytes(64 * sizeof(LUID_AND_ATTRIBUTES) + sizeof(DWORD), 0);
    const PTOKEN_PRIVILEGES privsAvailable = reinterpret_cast<PTOKEN_PRIVILEGES>(privsBytes.data());
    DWORD privLength = 0;
    if (GetTokenInformation(token, TokenPrivileges, privsBytes.data(),
        static_cast<DWORD>(privsBytes.size()), &privLength) == 0)
    {
        return false;
    }

    bool ret = true;
    for (const auto priv : { SE_RESTORE_NAME, SE_BACKUP_NAME })
    {
        // Populate the privilege adjustment structure
        TOKEN_PRIVILEGES privEntry = {};
        privEntry.PrivilegeCount = 1;
        privEntry.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

        // Translate the privilege name into the binary representation
        if (LookupPrivilegeValue(nullptr, priv, &privEntry.Privileges[0].Luid) == 0)
        {
            ret = false;
            continue;
        }

        // Check if privilege is in the list of ones we have
        const std::span availablePrivileges(privsAvailable->Privileges, privsAvailable->PrivilegeCount);
        if (std::ranges::none_of(availablePrivileges, [&](const LUID_AND_ATTRIBUTES& element) {
            return element.Luid.HighPart == privEntry.Privileges[0].Luid.HighPart &&
                element.Luid.LowPart == privEntry.Privileges[0].Luid.LowPart; }))
        {
            ret = false;
            continue;
        }

        // Adjust the process to change the privilege
        if (AdjustTokenPrivileges(token, false, &privEntry,
            sizeof(TOKEN_PRIVILEGES), nullptr, nullptr) == 0)
        {
            ret = false;
            break;
        }

        // Error if not all items were assigned
        if (GetLastError() == ERROR_NOT_ALL_ASSIGNED)
        {
            ret = false;
            break;
        }
    }

    return ret;
}

// SID helpers
std::wstring GetNameFromSid(const PSID sid)
{
    // return immediately if sid is null or invalid
    if (sid == nullptr || !IsValidSid(sid)) return {};

    // attempt to look up sid in cache (guarded since callers may be on worker threads)
    const std::vector sidVec(ByteOffset<BYTE>(sid, 0), ByteOffset<BYTE>(sid, GetLengthSid(sid)));
    static std::mutex nameMapMutex;
    static std::map<std::vector<BYTE>, std::wstring> nameMap;
    {
        std::scoped_lock lock(nameMapMutex);
        if (const auto iter = nameMap.find(sidVec); iter != nameMap.end()) return iter->second;
    }

    // query required buffer sizes first so long domains (e.g. APPLICATION PACKAGE AUTHORITY) resolve
    SID_NAME_USE nameUse;
    DWORD accountSize = 0;
    DWORD domainSize = 0;
    LookupAccountSid(nullptr, sid, nullptr, &accountSize, nullptr, &domainSize, &nameUse);
    if (accountSize > 0)
    {
        std::wstring accountName(accountSize, L'\0');
        std::wstring domainName(domainSize, L'\0');
        if (LookupAccountSid(nullptr, sid, accountName.data(), &accountSize,
            domainName.data(), &domainSize, &nameUse) != 0)
        {
            accountName.resize(accountSize);
            domainName.resize(domainSize);

            // omit the domain prefix for well-known identities with none (e.g. Everyone)
            std::scoped_lock lock(nameMapMutex);
            return nameMap.try_emplace(sidVec, domainName.empty() ? accountName :
                std::format(L"{}\\{}", domainName, accountName)).first->second;
        }
    }

    // fallback: return sid string
    SmartPointer sidBuff(LocalFree, static_cast<LPWSTR>(nullptr));
    ConvertSidToStringSid(sid, &sidBuff);
    std::scoped_lock lock(nameMapMutex);
    return nameMap.try_emplace(sidVec, sidBuff != nullptr ?
        std::wstring(sidBuff) : std::wstring()).first->second;
}

// Compression
// File hashing
static std::mutex mtpStreamMutex;

HRESULT OpenMtpStream(const CItem* item, CComPtr<IStream>& stream)
{
    // Serialize shell binding while resolving the MTP item to a readable content stream
    const std::scoped_lock lock(mtpStreamMutex);
    const SmartPointer pidl(CoTaskMemFree, CreateShellPidl(item));
    CComPtr<IBindCtx> bindContext;
    CComPtr<IShellItem> shellItem;
    BIND_OPTS options{ sizeof(BIND_OPTS), 0, STGM_READ | STGM_SHARE_DENY_NONE };
    HRESULT result = pidl ? CreateBindCtx(0, &bindContext) : E_FAIL;
    if (FAILED(result) || FAILED(result = bindContext->SetBindOptions(&options)) ||
        FAILED(result = SHCreateItemFromIDList(pidl, IID_PPV_ARGS(&shellItem)))) return result;
    return shellItem->BindToHandler(bindContext, BHID_Stream, IID_PPV_ARGS(&stream));
}

HRESULT ReadFileContent(HANDLE file, IStream* stream, void* buffer, const ULONG size, ULONG* bytesRead,
    const std::optional<ULONGLONG> offset)
{
    // Use native reads for filesystem handles and serialize reads from shell-backed streams
    const LARGE_INTEGER position{ .QuadPart = static_cast<LONGLONG>(offset.value_or(0)) };
    if (!stream)
    {
        if (offset && !SetFilePointerEx(file, position, nullptr, FILE_BEGIN))
            return HRESULT_FROM_WIN32(GetLastError());
        return ReadFile(file, buffer, size, bytesRead, nullptr) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    const std::scoped_lock lock(mtpStreamMutex);
    if (offset)
        if (const HRESULT result = stream->Seek(position, STREAM_SEEK_SET, nullptr); FAILED(result)) return result;
    return stream->Read(buffer, size, bytesRead);
}

std::wstring ComputeFileHashes(const CItem* item, CProgressDlg* pProgressDlg)
{
    // Open MTP content through the shell and filesystem content through a native handle
    const ComApartmentScope com;
    SmartPointer hFile(CloseHandle, HANDLE{});
    CComPtr<IStream> fileStream;
    if (item->IsTypeOrFlag(ITF_MTP))
    {
        if (!com) return TranslateError(CO_E_NOTINITIALIZED);
        if (const HRESULT result = OpenMtpStream(item, fileStream); FAILED(result)) return TranslateError(result);
    }
    else if ((hFile = CreateFile(item->GetPathLong().c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN, nullptr)) == INVALID_HANDLE_VALUE) return TranslateError();

    // Initialize all hash contexts
    using HashContext = struct HashContext {
        LPCWSTR name = nullptr;
        DWORD objectLen = 0;
        std::vector<BYTE> hashObject;
        std::vector<BYTE> hash;
        SmartPointer<XXH3_state_t*> xxHash = { FreeXxHashState, nullptr };
        SmartPointer<BCRYPT_ALG_HANDLE> hAlg = { CloseAlgProvider, BCRYPT_ALG_HANDLE{} };
        SmartPointer<BCRYPT_HASH_HANDLE, decltype(&BCryptDestroyHash)> hHash = { BCryptDestroyHash, BCRYPT_HASH_HANDLE{} };
    };

    // Set up all algorithms
    std::vector<HashContext> contexts;
    for (const auto& [algorithm, id, name] : HashAlgorithms)
    {
        HashContext ctx;

        // xxHash is not provided by BCrypt; use the bundled implementation
        if (algorithm == HASH_XXHASH)
        {
            ctx.xxHash = XXH3_createState();
            if (!ctx.xxHash.IsValid()) continue;
            ctx.name = name;
            XXH3_64bits_reset(ctx.xxHash);
            contexts.emplace_back(std::move(ctx));
            continue;
        }

        BCRYPT_ALG_HANDLE hAlg = nullptr;
        if (BCryptOpenAlgorithmProvider(&hAlg, id, nullptr, 0) != 0) continue;
        ctx.hAlg = SmartPointer(CloseAlgProvider, hAlg);

        DWORD bytesWritten = 0;
        DWORD hashLen = 0;
        if (BCryptGetProperty(ctx.hAlg, BCRYPT_OBJECT_LENGTH,
            reinterpret_cast<PBYTE>(&ctx.objectLen), sizeof(DWORD), &bytesWritten, 0) != ERROR_SUCCESS ||
            BCryptGetProperty(ctx.hAlg, BCRYPT_HASH_LENGTH,
            reinterpret_cast<PBYTE>(&hashLen), sizeof(DWORD), &bytesWritten, 0) != ERROR_SUCCESS)
        {
            continue;
        }

        ctx.name = name;
        ctx.hashObject.resize(ctx.objectLen);
        ctx.hash.resize(hashLen);

        BCRYPT_HASH_HANDLE hHash = nullptr;
        if (BCryptCreateHash(ctx.hAlg, &hHash, ctx.hashObject.data(),
            ctx.objectLen, nullptr, 0, 0) != 0) continue;

        ctx.hHash = SmartPointer(BCryptDestroyHash, hHash);

        contexts.emplace_back(std::move(ctx));
    }

    // Read file and update all hashes
    constexpr size_t BUFFER_SIZE = wds::Mi; // 1MB chunks
    std::vector<BYTE> buffer(BUFFER_SIZE);
    DWORD bytesRead;
    HRESULT readResult = S_OK;

    // Update all valid hashes with the same buffer in parallel
    while (SUCCEEDED(readResult = ReadFileContent(hFile, fileStream,
        buffer.data(), BUFFER_SIZE, &bytesRead)) && bytesRead > 0)
    {
        if (pProgressDlg->IsCancelled()) return wds::strEmpty;
        std::for_each(std::execution::par, contexts.begin(), contexts.end(),
            [&buffer, bytesRead](auto& ctx) {
                if (ctx.xxHash.IsValid()) XXH3_64bits_update(ctx.xxHash, buffer.data(), bytesRead);
                else (void)BCryptHashData(ctx.hHash, buffer.data(), bytesRead, 0);
            });
        pProgressDlg->Increment();
        // Some shell streams report the final successful partial read with S_FALSE
        if (readResult == S_FALSE) break;
    }
    if (FAILED(readResult)) return TranslateError(readResult);

    // Finalize all hashes and convert to hex strings
    std::wstring result = item->GetPath() + L"\n\n";
    for (auto& ctx : contexts)
    {
        if (ctx.xxHash.IsValid())
        {
            XXH64_canonical_t canonical;
            XXH64_canonicalFromHash(&canonical, XXH3_64bits_digest(ctx.xxHash));
            ctx.hash.assign(canonical.digest, canonical.digest + sizeof(canonical.digest));
        }
        else if (BCryptFinishHash(ctx.hHash, ctx.hash.data(),
            static_cast<ULONG>(ctx.hash.size()), 0) != 0) continue;

        // Add to result
        result += std::format(L"{:\u2007<7}\t{}\n",
            std::wstring(ctx.name) + L':', FormatHex(ctx.hash));
    }
    if (!result.empty() && result.back() == L'\n') result.pop_back();

    return result;
}

// Process priority and VHD optimization
void SetProcessPriority(const int level) noexcept
{
    constexpr std::array cpuPriorities = {
        IDLE_PRIORITY_CLASS,
        NORMAL_PRIORITY_CLASS,
        HIGH_PRIORITY_CLASS
    };
    constexpr ULONG ProcessIoPriority = 33;
    const auto priority = static_cast<size_t>(std::clamp<int>(level, LOW, HIGH));

    if (!SetPriorityClass(GetCurrentProcess(), cpuPriorities[priority]))
    {
        VTRACE(L"SetPriorityClass() Failed");
    }

    ULONG ioPriority = static_cast<ULONG>(priority + 1); // Low, Normal, High
    if (NtSetInformationProcess(GetCurrentProcess(),
        ProcessIoPriority, &ioPriority, sizeof(ioPriority)) != 0)
    {
        VTRACE(L"NtSetInformationProcess() Failed");
    }
}

// Drive mappings
void CopyAllDriveMappings() noexcept
{
    if (!IsElevationActive() || !COptions::AutoMapDrivesWhenElevated) return;

    // Open the registry key for network drives
    CRegKey keyNetwork;
    if (keyNetwork.Open(HKEY_CURRENT_USER, L"Network", KEY_READ) != ERROR_SUCCESS) return;

    // Enumerate all drive mappings and attempt to connect in parallel
    std::vector<std::future<void>> futures;
    std::array<WCHAR, MAX_PATH> driveLetter;
    ULONG driveLetterSize = static_cast<ULONG>(driveLetter.size());
    for (DWORD index = 0; keyNetwork.EnumKey(index, driveLetter.data(), &driveLetterSize) == ERROR_SUCCESS;
        ++index, driveLetterSize = static_cast<ULONG>(driveLetter.size()))
    {
        CRegKey keyDrive;
        std::array<WCHAR, MAX_PATH> remotePath{};
        ULONG remotePathSize = static_cast<ULONG>(remotePath.size());
        if (keyDrive.Open(keyNetwork, driveLetter.data(), KEY_READ) == ERROR_SUCCESS &&
            keyDrive.QueryStringValue(L"RemotePath", remotePath.data(), &remotePathSize) == ERROR_SUCCESS)
        {
            std::wstring withColon = driveLetter.data() + std::wstring(L":");
            // An assigned drive letter needs no mapping, even if its server is unresponsive.
            if (DriveExists(withColon, false)) continue;

            futures.emplace_back(std::async(std::launch::async, [withColon, remotePath]
            {
                NETRESOURCEW res{ .dwType = RESOURCETYPE_DISK,
                    .lpLocalName  = const_cast<LPWSTR>(withColon.data()),
                    .lpRemoteName = const_cast<LPWSTR>(remotePath.data()) };
                (void)WNetAddConnection2(&res, nullptr, nullptr, 0);
            }));
        }
    }

    // Wait for all mappings to complete with a busy cursor while keeping the window responsive.
    if (futures.empty()) return;
    CWaitCursor wc;
    CWinApp::RunTaskWithUiUpdates([&]
    {
        for (auto& f : futures) f.wait();
    });
}
