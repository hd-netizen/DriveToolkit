// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "RecoveryShared.h"
#include "TransferFiles.h"
#include "UtilityTools.h"
#include "PdfTools.h"
#include <fstream>

using TestHandle = SmartPointer<HANDLE, decltype(&CloseHandle)>;
int failures = 0;
int checks = 0;

void Require(const bool condition, const std::string_view message)
{
    ++checks;
    if (!condition) throw std::runtime_error(std::string(message));
}

void WinCheck(const bool success, const std::string_view operation)
{
    if (!success) throw std::runtime_error(std::format("{}: Windows error {}", operation, GetLastError()));
}

bool RecoveryFails(const auto& action, const RecoveryShared::Failure expected = {})
{
    try { action(); }
    catch (const RecoveryShared::Failure& failure)
    {
        if ((expected.error && failure.error != expected.error) ||
            (!expected.message.empty() && failure.message != expected.message)) throw;
        return true;
    }
    return false;
}

void Test(const std::string_view name, const std::function<void()>& body)
{
    try
    {
        body();
        std::cout << "PASS " << name << std::endl;
    }
    catch (const RecoveryShared::Failure& failure)
    {
        ++failures;
        std::cout << "FAIL " << name << ": recovery error " << failure.error;
        std::wcout << L" " << failure.message << std::endl;
    }
    catch (const std::exception& failure)
    {
        ++failures;
        std::cout << "FAIL " << name << ": " << failure.what() << std::endl;
    }
}

void MakeDirectory(const std::wstring& path)
{
    WinCheck(CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS, "CreateDirectory");
}

std::vector<BYTE> Pattern(const size_t size, DWORD seed)
{
    // Distinct nonzero payloads expose misplaced, overwritten and zero-filled reads.
    std::vector<BYTE> bytes(size);
    for (auto& byte : bytes)
    {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        byte = static_cast<BYTE>(seed);
    }
    return bytes;
}

TestHandle OpenFixture(const std::wstring& path, const std::string_view operation, const DWORD access,
    const DWORD sharing = 0, const DWORD creation = OPEN_EXISTING, const DWORD flags = 0)
{
    TestHandle file(CloseHandle, CreateFileW(path.c_str(), access, sharing, nullptr, creation, flags, nullptr));
    WinCheck(file.IsValid(), operation);
    return file;
}

std::array<FILETIME, 2> ReadFileTimes(const HANDLE file)
{
    std::array<FILETIME, 2> times{};
    WinCheck(GetFileTime(file, &times[0], nullptr, &times[1]), "read fixture creation and modification times");
    return times;
}

void WriteBytes(const std::wstring& path, const std::span<const BYTE> bytes)
{
    const auto file = OpenFixture(path, "CreateFile", GENERIC_WRITE, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL);
    DWORD written = 0;
    WinCheck(WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr), "WriteFile");
    Require(written == bytes.size(), "complete fixture write");
    const FILETIME time{ 0xD09AC000, 0x01DA3C45 };
    WinCheck(SetFileTime(file, &time, nullptr, &time), "SetFileTime");
    WinCheck(FlushFileBuffers(file), "FlushFileBuffers");
}

std::vector<BYTE> ReadBytes(const std::wstring& path)
{
    const auto file = OpenFixture(path, "open recovered file", GENERIC_READ, FILE_SHARE_READ);
    LARGE_INTEGER size{};
    WinCheck(GetFileSizeEx(file, &size), "GetFileSizeEx");
    Require(size.QuadPart >= 0 && size.QuadPart < 1024 * 1024 * 1024, "bounded recovered length");
    std::vector<BYTE> bytes(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    WinCheck(ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr), "ReadFile");
    Require(read == bytes.size(), "complete verification read");
    return bytes;
}

TestHandle OpenVolume(const std::wstring& source)
{
    // Open the volume itself by removing the mount point's trailing separator.
    wchar_t volume[MAX_PATH]{};
    WinCheck(GetVolumeNameForVolumeMountPointW(source.c_str(), volume, MAX_PATH), "volume name");
    std::wstring name(volume);
    name.pop_back();
    return OpenFixture(name, "open volume", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE);
}

struct Fixture
{
    std::string label;
    std::wstring path;
    std::wstring name;
    std::wstring outputName;
    std::vector<BYTE> bytes;
    bool expected = true;
    std::array<FILETIME, 2> times{};
};

LONGLONG FirstCluster(const HANDLE file, DWORD& extentCount)
{
    // Ask the filesystem for the fixture's actual allocation instead of assuming fragmentation.
    STARTING_VCN_INPUT_BUFFER start{};
    std::vector<BYTE> bytes(64 * 1024);
    DWORD returned = 0;
    WinCheck(DeviceIoControl(file, FSCTL_GET_RETRIEVAL_POINTERS, &start, sizeof(start), bytes.data(),
        static_cast<DWORD>(bytes.size()), &returned, nullptr), "fixture retrieval pointers");
    const auto& mapping = *reinterpret_cast<const RETRIEVAL_POINTERS_BUFFER*>(bytes.data());
    extentCount = mapping.ExtentCount;
    Require(extentCount != 0, "fixture has allocated extents");
    return mapping.Extents[0].Lcn.QuadPart;
}

LONGLONG FreeCluster(const HANDLE volume, const DWORD totalClusters)
{
    // Large-cluster fixtures can occupy most of a small test volume; choose an actually free destination.
    STARTING_LCN_INPUT_BUFFER start{ .StartingLcn = { .QuadPart = totalClusters / 4 * 3 } };
    std::vector<BYTE> bytes(64 * 1024);
    DWORD returned = 0;
    const bool complete = DeviceIoControl(volume, FSCTL_GET_VOLUME_BITMAP, &start, sizeof(start), bytes.data(),
        static_cast<DWORD>(bytes.size()), &returned, nullptr) != 0;
    WinCheck(complete || GetLastError() == ERROR_MORE_DATA, "fixture allocation bitmap");
    const auto& bitmap = *reinterpret_cast<const VOLUME_BITMAP_BUFFER*>(bytes.data());
    const auto origin = bitmap.StartingLcn.QuadPart;
    const auto count = std::min<LONGLONG>(bitmap.BitmapSize.QuadPart,
        (returned - offsetof(VOLUME_BITMAP_BUFFER, Buffer)) * 8);
    for (auto bit = start.StartingLcn.QuadPart - origin; bit < count; ++bit)
        if ((bitmap.Buffer[bit / 8] & (1 << (bit % 8))) == 0) return origin + bit;
    throw std::runtime_error("no free cluster for fragmentation fixture");
}

class RecoveryOutputAccess : public RecoveryShared
{
public:
    using RecoveryShared::OutputFile;
};

int CheckRecoveryOutput(const std::wstring& destination)
{
    const auto folder = std::filesystem::path(destination);
    WinCheck(CreateDirectoryW(folder.c_str(), nullptr) != 0, "create disposable recovery test directory");
    const auto canonical = RecoveryShared::ValidateDestination(folder.wstring());
    const auto original = Pattern(64, 123);
    const auto recovered = Pattern(128, 456);
    const auto existing = folder / L"existing.bin";
    WriteBytes(existing.wstring(), original);
    RecoveryShared::Progress progress;
    RecoveryShared::Record record{};
    record.name = existing.filename().wstring();
    record.data.size = recovered.size();

    Test("recovery never replaces an existing destination", [&]
    {
        {
            RecoveryOutputAccess::OutputFile output(canonical, record);
            output.Write(recovered, progress);
            Require(RecoveryFails([&] { output.Commit([&] { progress.Check(); }); }),
                "commit must reject the existing name");
        }
        Require(ReadBytes(existing.wstring()) == original, "existing bytes survive the collision");
    });
    Test("cancelled output is retained", [&]
    {
        RecoveryShared::Progress cancel;
        record.name = L"cancelled.bin";
        {
            RecoveryOutputAccess::OutputFile output(canonical, record);
            output.Write(recovered, cancel);
            cancel.cancel = true;
            Require(RecoveryFails([&] { output.Commit([&] { cancel.Check(); }); },
                { .error = ERROR_CANCELLED }), "cancelled output is not committed");
        }
        Require(!std::filesystem::exists(folder / record.name), "no final filename on cancellation");
        size_t partials = 0;
        for (const auto& entry : std::filesystem::directory_iterator(folder))
            if (entry.path().extension() == L".partial")
            {
                Require(ReadBytes(entry.path().wstring()) == recovered, "partial output bytes are retained");
                ++partials;
            }
        Require(partials == 2, "both uncommitted outputs survive");
    });
    Test("recovery publishes a new output", [&]
    {
        record.name = L"recovered.bin";
        {
            RecoveryOutputAccess::OutputFile output(canonical, record);
            output.Write(recovered, progress);
            output.Commit([&] { progress.Check(); });
        }
        Require(ReadBytes((folder / record.name).wstring()) == recovered, "published output matches recovered bytes");
        Require(ReadBytes(existing.wstring()) == original, "existing bytes remain intact");
    });
    return failures == 0 ? 0 : 1;
}

void CheckTransfer(const std::wstring& fixture)
{
    namespace fs = std::filesystem;
    const auto base = fs::path(fixture) / L"transfer";
    const auto source = base / L"source";
    const auto target = base / L"destination";
    fs::create_directories(source / L"sub");
    fs::create_directories(source / L"empty");
    fs::create_directories(target);
    const auto chosen = source / L"sub" / L"照片.txt";
    const auto omitted = source / L"omitted.txt";
    const auto bytes = Pattern(1024 * 1024 + 123, 19);
    WriteBytes(chosen.wstring(), bytes);
    WriteBytes(omitted.wstring(), Pattern(2048, 7));
    unsigned jobNumber = 0;
    const auto run = [&](const auto& input, bool listed)
    {
        const auto separate = target / std::to_wstring(++jobNumber);
        fs::create_directory(separate);
        return DriveToolkit::CopySelection(input.wstring(), separate.wstring(), listed, [] { return false; });
    };
    Test("copy folder preserves files and empty directories", [&]
    {
        const auto result = run(source, false);
        Require(result.copied == 2 && result.failed == 0, "two files copied");
        if (!result.transferPlanPath.empty())
            Require(result.totals.plannedFiles == 2 && result.totals.bytes == bytes.size() + 2048 &&
                result.totals.unknownSizes == 0, "preflight reads the persisted plan totals");
        const auto output = fs::path(result.outputFolder) / L"source";
        Require(ReadBytes((output / L"sub" / chosen.filename()).wstring()) == bytes, "nested file preserved");
        Require(fs::is_directory(output / L"empty"), "empty directory preserved");
        const auto original = ReadFileTimes(OpenFixture(chosen.wstring(), "source timestamps", FILE_READ_ATTRIBUTES));
        const auto copy = ReadFileTimes(OpenFixture((output / L"sub" / chosen.filename()).wstring(),
            "destination timestamps", FILE_READ_ATTRIBUTES));
        Require(CompareFileTime(&original[1], &copy[1]) == 0, "last-write time preserved");
    });
    Test("filing list copies only listed files", [&]
    {
        const auto list = base / L"filing.txt";
        {
            std::ofstream file(list, std::ios::binary | std::ios::noreplace);
            file << DriveToolkit::FilingListHeader << '\n' << DriveToolkit::EncodeFilingPath(chosen.wstring()) << '\n'
                 << DriveToolkit::FilingListFooter << '\n';
        }
        const auto result = run(list, true);
        if (result.copied != 1 || result.failed != 0)
            std::wcout << L"Filing-list transfer copied " << result.copied << L" with "
                << result.failed << L" failures." << result.details << std::endl;
        Require(result.copied == 1 && result.failed == 0, "exactly one file copied");
        size_t copied = 0;
        for (const auto& entry : fs::recursive_directory_iterator(result.outputFolder))
            if (entry.is_regular_file() && entry.path() != fs::path(result.receiptPath) && entry.path().filename() != L"Verified-history.tsv" && entry.path().filename() != L"Job.tsv")
            {
                Require(entry.path().filename() == chosen.filename(), "only selected filename published");
                Require(ReadBytes(entry.path().wstring()) == bytes, "selected file contents preserved");
                ++copied;
            }
        Require(copied == 1, "no unexpected output");
        Require(ReadBytes(chosen.wstring()) == bytes && fs::exists(omitted), "source files remain intact");
    });
    Test("receipt verifies a known SHA-256 digest", [&]
    {
        const auto single = base / L"known-digest";
        fs::create_directory(single);
        { std::ofstream file(single / L"abc.txt", std::ios::binary); file << "abc"; }
        const auto result = run(single, false);
        Require(result.copied == 1 && result.receiptComplete, "verified file and completed receipt");
        std::ifstream report(fs::path(result.receiptPath), std::ios::binary);
        const std::string receipt{std::istreambuf_iterator<char>(report), {}};
        Require(receipt.find("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") != receipt.npos,
            "published digest matches SHA-256 of abc");
        Require(receipt.ends_with("completed,,,,,,\n"), "receipt has completion record");
        bool stop = false;
        const auto interrupted = DriveToolkit::CopySelection(single.wstring(), target.wstring(), false,
            [&] { return stop; }, [&](bool verifying, auto, auto) { stop = verifying; });
        Require(interrupted.cancelled && interrupted.copied == 0 && interrupted.receiptComplete, "cancel during verification");
        Require(!fs::exists(fs::path(interrupted.outputFolder) / single.filename() / L"abc.txt"), "partial copy unpublished");
        Require(fs::file_size(single / L"abc.txt") == 3, "original remains intact");
    });
    Test("retry list includes only failed files", [&]
    {
        const auto missing = source / L"later.txt";
        const auto list = base / L"mixed.txt";
        {
            std::ofstream file(list, std::ios::binary | std::ios::noreplace);
            file << DriveToolkit::FilingListHeader << '\n' << DriveToolkit::EncodeFilingPath(chosen.wstring()) << '\n'
                 << DriveToolkit::EncodeFilingPath(missing.wstring()) << '\n' << DriveToolkit::FilingListFooter << '\n';
        }
        const auto mixed = run(list, true);
        Require(mixed.copied == 1 && mixed.failed == 1 && mixed.retryListComplete, "failed file is retryable");
        { std::ofstream file(missing, std::ios::binary | std::ios::noreplace); }
        const auto retry = run(fs::path(mixed.retryListPath), true);
        Require(retry.copied == 1 && retry.failed == 0 && retry.retryListPath.empty(), "retry copies one empty file");
        for (const auto& entry : fs::recursive_directory_iterator(retry.outputFolder))
            Require(entry.path().filename() != chosen.filename(), "verified file excluded from retry");
    });
    Test("scoped filing lists and flattened copy plans stay within the chosen source", [&]
    {
        const auto outside = base / L"outside.jpg";
        WriteBytes(outside.wstring(), bytes);
        const auto list = base / L"scoped.txt";
        {
            std::ofstream file(list, std::ios::binary | std::ios::noreplace);
            file << DriveToolkit::FilingListHeader << '\n' << DriveToolkit::EncodeFilingPath(chosen.wstring()) << '\n'
                << DriveToolkit::EncodeFilingPath(outside.wstring()) << '\n' << DriveToolkit::FilingListFooter << '\n';
        }
        const auto scoped = DriveToolkit::CopySelection(list.wstring(), target.wstring(), true,
            [] { return false; }, {}, {source.wstring()});
        Require(scoped.copied == 1 && scoped.failed == 1, "out-of-scope filing list entry rejected");
        const std::vector<DriveToolkit::PlannedCopy> plan{
            {chosen.wstring(), L"flattened.txt"}, {outside.wstring(), L"foreign.txt"},
            {chosen.wstring(), L"..\\escape.txt"}
        };
        const auto result = DriveToolkit::CopySelection(source.wstring(), target.wstring(), false,
            [] { return false; }, {}, {source.wstring(), 0, &plan});
        Require(result.copied == 1 && result.failed == 2, "flattened plan rejects outside and invalid paths");
        Require(ReadBytes((fs::path(result.outputFolder) / L"flattened.txt").wstring()) == bytes, "flattened output verified");
        Require(ReadBytes(outside.wstring()) == bytes, "out-of-scope source remains intact");
    });
    Test("plan a snapshot selection before its source is available", [&]
    {
        const auto offline = base / L"disconnected-source";
        const auto photo = offline / L"photo.jpg";
        const auto list = base / L"snapshot.tsv";
        const auto destination = target / L"snapshot-output";
        DriveToolkit::WriteRelativeFilingList(offline.wstring(), list.wstring(),
            {{photo.wstring(), L"Albums\\2000\\01\\photo.jpg"}}, [] { return false; }, true);
        fs::create_directories(offline);
        fs::copy_file(chosen, photo);
        fs::create_directories(destination);
        const auto copied = DriveToolkit::CopySelection(list.wstring(), destination.wstring(), true,
            [] { return false; }, {}, {offline.wstring()});
        Require(copied.copied == 1 && copied.failed == 0, "snapshot plan copies after reconnecting");
        Require(ReadBytes((fs::path(copied.outputFolder) / L"Albums\\2000\\01\\photo.jpg").wstring()) == bytes,
            "snapshot photo lands at its planned path");
        for (const unsigned threshold : {1u, 3u})
        {
            const auto preview = DriveToolkit::PreviewFilingList(list.wstring(),threshold);
            Require(preview.root == offline.wstring() && preview.paths == std::vector<fs::path>{L"Albums_2000_01_photo.jpg"},
                "offline layout preview uses the recorded root and flattened filename");
            const auto flatDestination = destination / std::to_wstring(threshold);
            fs::create_directory(flatDestination);
            const auto flat = DriveToolkit::CopySelection(list.wstring(), flatDestination.wstring(), true,
                [] { return false; }, {}, {.sourceScope = offline.wstring(), .flattenThreshold = threshold});
            Require(flat.copied == 1 && flat.failed == 0 &&
                ReadBytes((fs::path(flat.outputFolder) / L"Albums_2000_01_photo.jpg").wstring()) == bytes,
                "verified output matches the flatten preview");
        }
        bool mismatch=false;
        try { (void)DriveToolkit::PreviewFilingList(list.wstring(),0,0,0,destination.wstring()); }
        catch(const std::system_error&) { mismatch=true; }
        Require(mismatch,"reject mismatched source before confirmation");
        const auto truncated=base / L"truncated-legacy.tsv";
        {
            std::ofstream bad(truncated,std::ios::binary|std::ios::noreplace);
            bad<<DriveToolkit::FilingListHeader<<'\n'<<DriveToolkit::EncodeFilingPath(chosen.wstring())<<'\n';
        }
        bool incomplete=false;
        try { (void)DriveToolkit::PreviewFilingList(truncated.wstring(),0); }
        catch(const std::system_error&) { incomplete=true; }
        Require(incomplete,"incomplete absolute lists must not appear ready");
        const auto other = offline / L"other.jpg";
        const auto sampledList = base / L"snapshot-sample.tsv";
        const auto sampledOutput = destination / L"sampled";
        fs::copy_file(photo, other);
        fs::create_directory(sampledOutput);
        DriveToolkit::WriteRelativeFilingList(offline.wstring(), sampledList.wstring(),
            {{photo.wstring(), L"Album\\photo.jpg"}, {other.wstring(), L"Album\\other.jpg"}}, [] { return false; }, true);
        const auto siblings=DriveToolkit::PreviewFilingList(sampledList.wstring(),0,0,0,offline.wstring());
        Require(siblings.totals.plannedFiles==2 && siblings.totals.bytes==2*fs::file_size(photo) &&
            !siblings.totals.unknownSizes && siblings.paths.size()==siblings.totals.plannedFiles,"streamed sibling measurement");
        const auto sample = DriveToolkit::PreviewFilingList(sampledList.wstring(), 1, 3, 42);
        Require(sample.paths == std::vector<fs::path>{L"Album_other.jpg"}, "sampling precedes the folder count");
        const auto measured = DriveToolkit::PreviewFilingList(sampledList.wstring(),1,3,42,offline.wstring());
        Require(measured.paths.size()==sample.paths.size() && measured.totals.plannedFiles == sample.paths.size() &&
            measured.totals.bytes == fs::file_size(other) && !measured.totals.unknownSizes,
            "measurement matches the sampled preview without a second destination tree");
        const auto output = DriveToolkit::CopySelection(sampledList.wstring(), sampledOutput.wstring(), true,
            [] { return false; }, {}, {.sourceScope = offline.wstring(), .randomPercent = 3, .flattenThreshold = 1, .sampleSeed = 42});
        Require(output.copied == 1 && output.failed == 0 &&
            ReadBytes((fs::path(output.outputFolder) / L"Album_other.jpg").wstring()) == bytes,
            "copy and preview use the same sample");
    });
    Test("relative filing list validates root and checks persisted copies", [&]
    {
        const auto destination = target / L"history";
        fs::create_directory(destination);
        const auto list = base / L"relative.tsv";
        DriveToolkit::WriteRelativeFilingList(source.wstring(), list.wstring(),
            {{chosen.wstring(), {}}, {(source / L"empty").wstring(), {}, true}}, [] { return false; });
        const auto copy = [&]
        {
            return DriveToolkit::CopySelection(list.wstring(), destination.wstring(), true,
                [] { return false; }, {}, {source.wstring()});
        };
        const auto first = copy();
        Require(first.copied == 1 && first.failed == 0 && first.historyComplete, "relative list copy");
        Require(fs::is_directory(fs::path(first.outputFolder) / L"empty"), "explicit empty directory copied");
        const auto checked = DriveToolkit::CopySelection(list.wstring(), destination.wstring(), true,
            [] { return false; }, {}, {source.wstring(), 0, nullptr, true});
        Require(checked.alreadyCopied == 1 && checked.outputFolder.empty(), "check verifies history without creating a job");
        const auto second = copy();
        Require(second.alreadyCopied == 1 && second.copied == 0, "repeat copy skips on verified history");
        const auto previous = fs::path(first.outputFolder) / L"sub" / chosen.filename();
        { std::ofstream file(previous, std::ios::binary | std::ios::trunc); file << "changed"; }
        Require(copy().copied == 1, "changed destination is copied into a new job");
        bool rejected = false;
        try
        {
            DriveToolkit::CopySelection(list.wstring(), destination.wstring(), true,
                [] { return false; }, {}, {(source / L"sub").wstring()});
        }
        catch (const std::system_error&) { rejected = true; }
        Require(rejected, "another root is rejected");
    });
    Test("reconciliation verifies an unmanaged backup and preserves both sides", [&]
    {
        const auto destination = target / L"reconcile";
        fs::create_directories(destination / L"sub");
        fs::copy_file(chosen, destination / L"sub" / chosen.filename());
        WriteBytes((destination / L"changed.txt").wstring(), Pattern(2048, 8));
        const auto list = base / L"reconcile.tsv";
        const auto report = base / L"reconciliation.csv";
        DriveToolkit::WriteRelativeFilingList(source.wstring(), list.wstring(),
            {{chosen.wstring(), {}}, {omitted.wstring(), L"changed.txt"}, {omitted.wstring(), L"missing.txt"},
             {(source / L"missing-original.txt").wstring(), L"another.txt"}}, [] { return false; });
        const auto result = DriveToolkit::CopySelection(list.wstring(), destination.wstring(), true,
            [] { return false; }, {}, {.sourceScope = source.wstring(), .verifyOnly = true, .reconciliationReport = report.wstring()});
        Require(result.alreadyCopied == 1 && result.changed == 1 && result.missing == 1 && result.failed == 1,
            "every requested output has the correct status");
        Require(result.copied == 0 && result.outputFolder.empty() && result.receiptComplete, "check writes only a report");
        Require(!fs::exists(destination / L"missing.txt") &&
            ReadBytes((destination / L"changed.txt").wstring()) == Pattern(2048, 8) &&
            ReadBytes(omitted.wstring()) == Pattern(2048, 7), "both original and backup stay untouched");
        std::ifstream input(report, std::ios::binary);
        const std::string csv{std::istreambuf_iterator<char>(input), {}};
        Require(csv.find("verified,") != csv.npos && csv.find("changed,") != csv.npos &&
            csv.find("missing,") != csv.npos && csv.find("failed,") != csv.npos &&
            csv.ends_with("completed_with_errors,,,,,,\n"), "report records all results and completion");
    });
    Test("a hard link to the original is not an independent verified backup", [&]
    {
        const auto destination = target / L"linked-backup";
        fs::create_directory(destination);
        const auto linked = destination / L"fake-backup.txt";
        if (!CreateHardLinkW(linked.c_str(), chosen.c_str(), nullptr))
        {
            std::wcout << L"Hard links unavailable on this fixture volume. Independent-backup link check skipped.\n";
            return;
        }
        const auto list = base / L"linked-backup.tsv";
        DriveToolkit::WriteRelativeFilingList(source.wstring(), list.wstring(), {{chosen.wstring(), linked.filename().wstring()}},
            [] { return false; });
        const auto checked = DriveToolkit::CopySelection(list.wstring(), destination.wstring(), true,
            [] { return false; }, {}, {.sourceScope = source.wstring(), .verifyOnly = true});
        Require(checked.alreadyCopied == 0 && checked.failed == 1 && fs::exists(linked),
            "reconciliation refuses the same underlying file");
    });
    Test("history respects output layout and files can be requested at two paths", [&]
    {
        const auto destination = target / L"layout-history";
        fs::create_directory(destination);
        const auto list = base / L"layout.tsv";
        DriveToolkit::WriteRelativeFilingList(source.wstring(), list.wstring(),
            {{chosen.wstring(), L"first.txt"}, {chosen.wstring(), L"other\\second.txt"}}, [] { return false; });
        const auto copy = [&](const auto& input)
        {
            return DriveToolkit::CopySelection(input.wstring(), destination.wstring(), true,
                [] { return false; }, {}, {source.wstring()});
        };
        Require(copy(list).copied == 2, "one source can be copied to two requested layouts");
        Require(copy(list).alreadyCopied == 2, "both matching layouts are recognized");
        const auto renamed = base / L"layout-renamed.tsv";
        DriveToolkit::WriteRelativeFilingList(source.wstring(), renamed.wstring(),
            {{chosen.wstring(), L"third.txt"}}, [] { return false; });
        const auto changed = copy(renamed);
        Require(changed.copied == 1 && changed.alreadyCopied == 0, "different layout needs its own verified copy");
        const auto conflict = base / L"layout-conflict.tsv";
        DriveToolkit::WriteRelativeFilingList(source.wstring(), conflict.wstring(),
            {{chosen.wstring(), L"clash.txt"}, {omitted.wstring(), L"CLASH.TXT"}}, [] { return false; });
        const auto conflicted = copy(conflict);
        Require(conflicted.copied == 1 && conflicted.failed == 1, "case-insensitive destination collision reported");
    });
    Test("clean copy publishes one manifest and honors optional layout choice", [&]
    {
        const auto destination=target/L"clean-layout";
        fs::create_directory(destination);
        const auto list=base/L"optional-layout.tsv", tpl=base/L"template.tsv";
        {
            std::ofstream file(tpl,std::ios::binary|std::ios::noreplace);
            file<<DriveToolkit::SnapshotFilingListHeader<<'\n'<<"root\t"<<DriveToolkit::EncodeFilingPath(source.wstring())<<'\n'
                <<"# F\tReports\\Report.pdf\tArchive\\2026\\Report.pdf\n"
                <<"# F\tPhotos\\Photo.jpg\n"
                <<DriveToolkit::FilingListFooter<<'\n';
        }
        Require(DriveToolkit::PreviewFilingList(tpl.wstring(),0).totals.plannedFiles==0,"template examples are comments");
        DriveToolkit::WriteRelativeFilingList(source.wstring(),list.wstring(),
            {{chosen.wstring(),L"Archive\\renamed.txt"},{(source/L"empty").wstring(),L"Archive\\empty",true}},[]{return false;});
        auto preview=DriveToolkit::PreviewFilingList(list.wstring(),0,0,0,{},[]{return false;},false);
        Require(preview.paths.size()==2 &&
            std::ranges::none_of(preview.paths,[](const auto& path){ return path.native().starts_with(L"Archive"); }) &&
            std::ranges::any_of(preview.paths,[](const auto& path){ return path.native().starts_with(L"sub\\"); }) &&
            std::ranges::any_of(preview.paths,[](const auto& path){ return !path.has_filename(); }),"ignore custom layout in preview");
        const auto copied=DriveToolkit::CopySelection(list.wstring(),destination.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=true,.cleanCompletedJob=true});
        const auto job=fs::path(copied.outputFolder);
        Require(copied.copied==1&&copied.finalized&&copied.cleanupComplete&&fs::exists(job/L"Net-filing-list.tsv")&&!fs::exists(job/L"Copied-filing-list.tsv"),"completed copy publishes only the net list");
        Require(!fs::exists(job/L".DriveToolkit-state")&&fs::is_directory(job/L"Archive"/L"empty")&&
            ReadBytes((job/L"Archive"/L"renamed.txt").wstring())==bytes,"clean output preserves custom layout and bytes");
        size_t top=0;for(const auto& entry:fs::directory_iterator(job)) { (void)entry;++top; }
        Require(top==2,"only copied folder and manifest at job root");
        const auto repeated=DriveToolkit::CopySelection(list.wstring(),destination.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=true,.cleanCompletedJob=true});
        Require(repeated.alreadyCopied==1&&repeated.copied==0&&repeated.finalized,"consolidated manifest supports verified deduplication");
        const auto original=DriveToolkit::CopySelection(list.wstring(),destination.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=false,.cleanCompletedJob=true});
        Require(original.copied==1&&original.finalized&&fs::exists(fs::path(original.outputFolder)/L"sub"/chosen.filename()),"ignore list layout in execution");
        Require(ReadBytes(chosen.wstring())==bytes,"source remains unchanged");
    });
    Test("precheck existing destination files before copy", [&]
    {
        const auto destination=target/L"precheck-output", list=base/L"precheck.tsv";
        fs::create_directories(destination/L"Archive");
        WriteBytes((destination/L"Archive"/L"chosen.txt").wstring(),bytes);
        WriteBytes((destination/L"Archive"/L"other.txt").wstring(),Pattern(2048,3));
        DriveToolkit::WriteRelativeFilingList(source.wstring(),list.wstring(),
            {{chosen.wstring(),L"Archive\\chosen.txt"},{omitted.wstring(),L"Archive\\other.txt"}},[]{return false;},true);
        const auto check=DriveToolkit::CheckFilingListDestination(list.wstring(),source.wstring(),destination.wstring(),
            0,0,0,true,[]{return false;});
        Require(check.identical==1&&check.different==1&&check.checked==2,"precheck distinguishes identical and changed files");
        const auto result=DriveToolkit::CopySelection(list.wstring(),destination.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=true,.cleanCompletedJob=true});
        const auto job=fs::path(result.outputFolder);
        Require(result.copied==1&&result.alreadyCopied==1&&result.finalized,"skip verified duplicate and copy changed file separately");
        Require(ReadBytes((destination/L"Archive"/L"other.txt").wstring())==Pattern(2048,3),"existing different file preserved");
        Require(!fs::exists(job/L"Archive"/L"chosen.txt")&&fs::exists(job/L"Archive"/L"other.txt"),"only net files copied");
        const auto net=DriveToolkit::PreviewFilingList((job/L"Net-filing-list.tsv").wstring(),0);
        Require(net.totals.plannedFiles==1&&!fs::exists(job/L"Copied-filing-list.tsv"),"net list contains just the newly verified copy");
        const auto again=DriveToolkit::CheckFilingListDestination(list.wstring(),source.wstring(),destination.wstring(),
            0,0,0,true,[]{return false;});
        Require(again.identical==1&&again.different==1,"direct changed destination takes precedence over earlier job");
        fs::remove(destination/L"Archive"/L"other.txt");
        const auto history=DriveToolkit::CheckFilingListDestination(list.wstring(),source.wstring(),destination.wstring(),
            0,0,0,true,[]{return false;});
        Require(history.identical==2,"net list from earlier job is rechecked when direct path is absent");
    });
    Test("explicit destination policies ignore or replace changed files", [&]
    {
        const auto destination=target/L"replace-output", list=base/L"replace.tsv";
        fs::create_directories(destination/L"Archive");
        const auto existing=destination/L"Archive"/L"chosen.txt";
        const auto old=Pattern(2048,4);
        WriteBytes(existing.wstring(),old);
        DriveToolkit::WriteRelativeFilingList(source.wstring(),list.wstring(),
            {{chosen.wstring(),L"Archive\\chosen.txt"}},[]{return false;},true);
        const auto ignored=DriveToolkit::CopySelection(list.wstring(),destination.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=true,.cleanCompletedJob=true,
            .existingPolicy=DriveToolkit::ExistingFilePolicy::Ignore});
        Require(ignored.ignoredExisting==1&&ignored.copied==0&&ReadBytes(existing.wstring())==old,"ignore keeps existing destination");
        const auto replaced=DriveToolkit::CopySelection(list.wstring(),destination.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=true,.cleanCompletedJob=true,
            .existingPolicy=DriveToolkit::ExistingFilePolicy::Replace});
        Require(replaced.replacedExisting==1&&replaced.failed==0&&ReadBytes(existing.wstring())==bytes,"explicit replacement verifies before publishing");
        Require(ReadBytes(chosen.wstring())==bytes,"source remains untouched");
    });
    Test("merge filing lists and export the verified net selection", [&]
    {
        const auto a=base/L"merge-a.tsv", b=base/L"merge-b.tsv", net=base/L"merge-net.tsv";
        const auto conflict=base/L"merge-conflict.tsv", otherRoot=base/L"merge-other-root.tsv";
        const auto destination=target/L"merge-output";
        fs::create_directory(destination);
        DriveToolkit::WriteRelativeFilingList(source.wstring(),a.wstring(),
            {{chosen.wstring(),L"Archive\\chosen.txt"}},[]{return false;},true);
        DriveToolkit::WriteRelativeFilingList(source.wstring(),b.wstring(),
            {{chosen.wstring(),L"Archive\\chosen.txt"},{omitted.wstring(),L"Archive\\other.txt"}},[]{return false;},true);
        Require(DriveToolkit::MergeFilingLists({a.wstring(),b.wstring()},net.wstring(),[]{return false;})==1,
            "one overlapping source is removed");
        auto preview=DriveToolkit::PreviewFilingList(net.wstring(),0);
        Require(preview.totals.plannedFiles==2 && preview.paths.size()==2,"net preview contains two distinct files");
        const auto result=DriveToolkit::CopySelection(net.wstring(),destination.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=true,.cleanCompletedJob=true});
        Require(result.copied==2 && result.finalized && result.cleanupComplete,"merged copy verifies both unique files");
        Require(!fs::exists(fs::path(result.outputFolder)/L"Copied-filing-list.tsv"),"no redundant copied receipt");
        auto saved=DriveToolkit::PreviewFilingList((fs::path(result.outputFolder)/L"Net-filing-list.tsv").wstring(),0);
        std::ranges::sort(saved.paths);
        std::ranges::sort(preview.paths);
        Require(saved.totals.plannedFiles==2 && saved.paths==preview.paths,"net list retains the actual verified layout");
        DriveToolkit::WriteRelativeFilingList(source.wstring(),conflict.wstring(),
            {{chosen.wstring(),L"Different\\chosen.txt"}},[]{return false;},true);
        DriveToolkit::WriteRelativeFilingList(target.wstring(),otherRoot.wstring(),{},[]{return false;},true);
        for (const auto& invalid : {conflict,otherRoot})
        {
            bool rejected=false;
            try { DriveToolkit::MergeFilingLists({a.wstring(),invalid.wstring()},(base/L"merge-invalid.tsv").wstring(),[]{return false;}); }
            catch (const std::exception&) { rejected=true; }
            Require(rejected && !fs::exists(base/L"merge-invalid.tsv"),"conflicting mappings and roots are rejected before output");
        }
    });
    Test("reviewed replacements are individual and new conflicts stay untouched", [&]
    {
        const auto dest=target/L"reviewed-replace", list=base/L"reviewed-replace.tsv";
        fs::create_directories(dest/L"Archive");
        const auto a=dest/L"Archive"/L"chosen.txt", b=dest/L"Archive"/L"other.txt";
        const auto old=Pattern(2048,4);
        WriteBytes(a.wstring(),old);WriteBytes(b.wstring(),old);
        DriveToolkit::WriteRelativeFilingList(source.wstring(),list.wstring(),
            {{chosen.wstring(),L"Archive\\chosen.txt"},{omitted.wstring(),L"Archive\\other.txt"}},[]{return false;},true);
        auto check=DriveToolkit::CheckFilingListDestination(list.wstring(),source.wstring(),dest.wstring(),
            0,0,0,true,[]{return false;});
        Require(check.conflicts.size()==2,"individual conflicts listed");
        for(auto& row:check.conflicts)
            row.replace=fs::path(row.destination).filename()==a.filename()&&row.replaceable;
        const auto result=DriveToolkit::CopySelection(list.wstring(),dest.wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.adoptLayout=true,.cleanCompletedJob=true,
            .existingPolicy=DriveToolkit::ExistingFilePolicy::Ignore,.reviewedConflicts=&check.conflicts});
        Require(result.replacedExisting==1&&result.ignoredExisting==1&&ReadBytes(a.wstring())==bytes&&ReadBytes(b.wstring())==old,
            "only approved destination replaced");
        Require(ReadBytes(chosen.wstring())==bytes,"source unchanged");
    });
    Test("matching paused filing list is detected without writes and source is protected", [&]
    {
        const auto dest=target/L"auto-resume", list=base/L"auto-resume.tsv";
        fs::create_directory(dest);
        DriveToolkit::WriteRelativeFilingList(source.wstring(),list.wstring(),
            {{chosen.wstring(),L"Archive\\chosen.txt"},{omitted.wstring(),L"Archive\\other.txt"}},[]{return false;},true);
        const auto preview=DriveToolkit::PreviewFilingList(list.wstring(),0,0,0,source.wstring());
        Require(preview.paths.size()==2&&preview.sourcePaths.size()==2&&preview.sizes.size()==2&&
            preview.totals.unknownSizes==0,"paired measured previews");
        bool stop=false;
        const auto initial=DriveToolkit::CopySelection(list.wstring(),dest.wstring(),true,[&]{return stop;},
            [&](bool,auto,auto){stop=true;},{.sourceScope=source.wstring(),.cleanCompletedJob=true});
        Require(initial.cancelled&&!initial.finalized,"interrupted filing-list job");
        const auto matches=DriveToolkit::FindMatchingCopyJobs(source.wstring(),dest.wstring(),preview,[]{return false;});
        Require(matches.size()==1&&fs::equivalent(matches.front(),initial.outputFolder),"only matching paused plan offered");
        auto other=preview;other.paths.front()=L"Different.txt";
        Require(DriveToolkit::FindMatchingCopyJobs(source.wstring(),dest.wstring(),other,[]{return false;}).empty(),
            "changed layout does not resume");
        const auto done=DriveToolkit::CopySelection(source.wstring(),dest.wstring(),false,[]{return false;},{},
            {.resumeJob=initial.outputFolder,.cleanCompletedJob=true});
        Require(done.finalized&&done.cleanupComplete&&ReadBytes(chosen.wstring())==bytes,"resume preserves source");
        bool rejected=false;
        try {DriveToolkit::CopySelection(list.wstring(),source.parent_path().wstring(),true,[]{return false;},{},
            {.sourceScope=source.wstring(),.existingPolicy=DriveToolkit::ExistingFilePolicy::Replace});}
        catch(const std::system_error&) {rejected=true;}
        Require(rejected&&ReadBytes(chosen.wstring())==bytes,"ancestor destination rejected before replacement");
        const auto original=DriveToolkit::PreviewFilingList(list.wstring(),0,0,0,source.wstring(),[]{return false;},false);
        Require(original.paths==original.sourcePaths&&original.sourcePaths==preview.sourcePaths,
            "flatten off preserves either selected destination layout");
        for (const auto threshold : {1u,3u})
        {
            const auto filed=DriveToolkit::PreviewFilingList(list.wstring(),threshold,0,0,source.wstring(),[]{return false;},true);
            const auto kept=DriveToolkit::PreviewFilingList(list.wstring(),threshold,0,0,source.wstring(),[]{return false;},false);
            Require(filed.paths.size()==2&&kept.paths.size()==2&&filed.sourcePaths==preview.sourcePaths&&kept.sourcePaths==preview.sourcePaths,
                "flatten thresholds never change source paths or selected files");
            Require((filed.paths!=preview.paths)==(threshold==3)&&kept.paths!=original.paths&&filed.paths!=kept.paths,
                "flatten counts folders in the chosen layout and changes only destination paths");
        }
    });
    Test("interrupted clean job retains state and successful resume finalizes", [&]
    {
        const auto destination=target/L"clean-resume";fs::create_directory(destination);
        bool stop=false;
        const auto first=DriveToolkit::CopySelection(source.wstring(),destination.wstring(),false,[&]{return stop;},
            [&](bool,auto,auto){stop=true;},{.cleanCompletedJob=true});
        const auto job=fs::path(first.outputFolder);
        Require(first.cancelled&&!first.finalized&&fs::exists(job/L".DriveToolkit-state"/L"Job.tsv"),"cancel retains recovery state");
        const auto done=DriveToolkit::CopySelection(source.wstring(),destination.wstring(),false,[]{return false;},{},
            {.resumeJob=first.outputFolder,.cleanCompletedJob=true});
        Require(done.failed==0&&done.finalized&&done.cleanupComplete&&!fs::exists(job/L".DriveToolkit-state"),"resume finalizes and removes interrupted scratch");
    });
    Test("cleanup retains unknown files in a job state directory", [&]
    {
        const auto destination=target/L"clean-unknown";fs::create_directory(destination);
        bool stop=false;
        const auto first=DriveToolkit::CopySelection(source.wstring(),destination.wstring(),false,[&]{return stop;},
            [&](bool,auto,auto){stop=true;},{.cleanCompletedJob=true});
        const auto state=fs::path(first.outputFolder)/L".DriveToolkit-state";
        const auto unknown=state/L"user-notes.txt";
        WriteBytes(unknown.wstring(),bytes);
        const auto done=DriveToolkit::CopySelection(source.wstring(),destination.wstring(),false,[]{return false;},{},
            {.resumeJob=first.outputFolder,.cleanCompletedJob=true});
        Require(done.finalized&&!done.cleanupComplete&&ReadBytes(unknown.wstring())==bytes,"unrecognized state content is preserved");
    });
    Test("sample plan survives cancellation and can be imported", [&]
    {
        const auto destination = target / L"sample-plan";
        fs::create_directory(destination);
        bool stop = false;
        const auto interrupted = DriveToolkit::CopySelection(source.wstring(), destination.wstring(), false,
            [&] { return stop; }, [&](bool, auto, auto) { stop = true; }, {{}, 100});
        const auto manifest = fs::path(interrupted.outputFolder) / L"Sample-plan.tsv";
        Require(interrupted.cancelled && interrupted.copied == 0 && fs::exists(manifest), "plan exists before copying bytes");
        const auto replay = DriveToolkit::CopySelection(manifest.wstring(), destination.wstring(), true,
            [] { return false; }, {}, {source.wstring()});
        Require(replay.copied == 3 && replay.failed == 0, "replay copies the fixed sample without resampling");
    });
    Test("resume reuses the same immutable plan and never replaces changed output", [&]
    {
        const auto input = base / L"resume-source";
        const auto destination = target / L"resume-destination";
        fs::create_directory(input);
        fs::create_directory(destination);
        const auto first = input / L"first.txt";
        const auto second = input / L"second.txt";
        WriteBytes(first.wstring(), Pattern(1024, 17));
        WriteBytes(second.wstring(), Pattern(2048, 18));
        bool stop = false;
        int copying = 0;
        const auto initial = DriveToolkit::CopySelection(input.wstring(), destination.wstring(), false,
            [&] { return stop; }, [&](bool verifying, auto done, auto)
            { if (!verifying && done == 0 && ++copying == 2) stop = true; });
        Require(initial.copied == 1 && initial.cancelled && fs::exists(initial.transferPlanPath),
            "a cancelled job preserves its complete plan and first published file");
        const auto late = input / L"late.txt";
        WriteBytes(late.wstring(), Pattern(80, 22));
        const auto resume = [&](const fs::path& original)
        {
            return DriveToolkit::CopySelection(original.wstring(), destination.wstring(), false,
                [] { return false; }, {}, {.resumeJob = initial.outputFolder});
        };
        bool wrongSource = false;
        try { resume(source); }
        catch (const std::system_error&) { wrongSource = true; }
        Require(wrongSource, "an unrelated source is refused");
        const auto continued = resume(input);
        const auto output = fs::path(initial.outputFolder) / input.filename();
        Require(continued.outputFolder == initial.outputFolder && continued.alreadyCopied == 1 && continued.copied == 1 &&
            continued.failed == 0 && continued.historyPath != initial.historyPath, "same job and exclusive attempt history");
        Require(!fs::exists(output / late.filename()) &&
            ReadBytes((output / first.filename()).wstring()) == Pattern(1024, 17) &&
            ReadBytes((output / second.filename()).wstring()) == Pattern(2048, 18), "resumed files match the original plan");
        {
            const auto different = Pattern(1024, 23);
            std::ofstream changed(output / first.filename(), std::ios::binary | std::ios::trunc);
            changed.write(reinterpret_cast<const char*>(different.data()), static_cast<std::streamsize>(different.size()));
        }
        const auto conflict = resume(input);
        Require(conflict.copied == 0 && conflict.alreadyCopied == 1 && conflict.failed == 1 &&
            ReadBytes((output / first.filename()).wstring()) == Pattern(1024, 23), "existing conflicting output remains untouched");
        { std::ofstream edit(fs::path(initial.transferPlanPath), std::ios::app); edit << "edited"; }
        bool edited = false;
        try { resume(input); }
        catch (const std::system_error&) { edited = true; }
        Require(edited, "an edited plan is refused");
    });
    Test("multiple destinations get independent verified jobs for the same list", [&]
    {
        const auto one = target / L"multi-first";
        const auto two = target / L"multi-second";
        fs::create_directory(one);
        fs::create_directory(two);
        const auto list = base / L"multi.tsv";
        DriveToolkit::WriteRelativeFilingList(source.wstring(), list.wstring(),
            {{chosen.wstring(), L"output.txt"}}, [] { return false; });
        const auto runs = DriveToolkit::CopyFilingListToDestinations(list.wstring(), source.wstring(),
            {one.wstring(), (target / L"missing-destination").wstring(), two.wstring(), two.wstring()}, [] { return false; });
        Require(runs.size() == 4 && runs[0].transfer.copied == 1 && !runs[1].error.empty() &&
            runs[2].transfer.copied == 1 && !runs[3].error.empty(), "unavailable and duplicate targets cannot affect other jobs");
        for (const auto i : {0, 2})
            Require(ReadBytes((fs::path(runs[i].transfer.outputFolder) / L"output.txt").wstring()) == bytes &&
                runs[i].transfer.receiptComplete, "each reachable destination has an independently verified job");
    });
    Test("text previews are bounded and preserve the original", [&]
    {
        const auto path = source / L"preview.txt";
        const std::string text = "\xef\xbb\xbf" "UTF-8 sample\n" + std::string(70'000, 'a');
        { std::ofstream output(path, std::ios::binary | std::ios::noreplace); output << text; }
        const auto preview = DriveToolkit::ReadTextPreview(path.wstring());
        Require(preview.truncated && preview.text.size() == 65533 && preview.text.starts_with(L"UTF-8 sample\n"),
            "UTF-8 preview reads at most 64 KiB");
        Require(fs::file_size(path) == text.size(), "preview leaves input unchanged");
    });
    Test("recovery preview separates changed, missing and unreachable live entries", [&]
    {
        const auto original = ReadFileTimes(OpenFixture(chosen.wstring(), "fixture metadata", FILE_READ_ATTRIBUTES));
        const auto checked = DriveToolkit::CompareSourceMetadata(source.wstring(),
            {{chosen.wstring(), bytes.size(), std::bit_cast<std::uint64_t>(original[1])}, {omitted.wstring(), 1, 0},
             {(source / L"not-present.txt").wstring(), 1, 0}, {(base / L"outside.jpg").wstring(), bytes.size(), 0}},
            [] { return false; });
        Require(checked.unchanged == 1 && checked.changed == 1 && checked.missing == 1 && checked.unavailable == 1,
            "live preflight respects source containment and compares metadata");
    });
    Test("measure copy with read-back, reconciliation and history lookup", [&]
    {
        const auto root = base / L"benchmark-source";
        const auto destination = target / L"benchmark-output";
        fs::create_directory(root);
        fs::create_directory(destination);
        constexpr size_t chunk = 8 * 1024 * 1024;
        const auto pattern = Pattern(chunk, 24);
        std::vector<DriveToolkit::PlannedCopy> plan;
        for (int i = 0; i < 8; ++i)
        {
            auto path = (root / (L"chunk-" + std::to_wstring(i))).wstring();
            WriteBytes(path, pattern);
            plan.push_back({std::move(path), {}});
        }
        const auto list = base / L"benchmark-files.tsv";
        DriveToolkit::WriteRelativeFilingList(root.wstring(), list.wstring(), plan, [] { return false; });
        const auto copy = [&](bool verify)
        {
            return DriveToolkit::CopySelection(list.wstring(), destination.wstring(), true, [] { return false; },
                {}, {.sourceScope = root.wstring(), .verifyOnly = verify});
        };
        const auto started = std::chrono::steady_clock::now();
        const auto written = copy(false);
        const auto verifying = std::chrono::steady_clock::now();
        const auto checked = copy(true);
        const auto finished = std::chrono::steady_clock::now();
        Require(written.copied == 8 && written.totals.verifiedBytes == 8 * chunk && checked.alreadyCopied == 8,
            "all 64 MiB are independently verified");
        const auto seconds = [](auto duration) { return std::chrono::duration<double>(duration).count(); };
        std::wcout << L"TRANSFER_BASELINE 64 MiB, copy and read-back seconds: " << seconds(verifying - started)
            << L", destination reconciliation seconds: " << seconds(finished - verifying)
            << L", history loading ms: " << checked.historyLoadMilliseconds << std::endl;
    });
    Test("external recovery selection accepts relative files and rejects traversal", [&]
    {
        const auto input = base / L"external-selection.tsv";
        const auto write = [&](const fs::path& name, const std::wstring& relative)
        {
            std::ofstream stream(name, std::ios::binary | std::ios::noreplace);
            stream << DriveToolkit::RecoverySelectionHeader << '\n' << "root\t"
                << DriveToolkit::EncodeFilingPath(source.wstring()) << "\nF\t"
                << DriveToolkit::EncodeFilingPath(relative) << '\n' << DriveToolkit::RecoverySelectionFooter << '\n';
        };
        const auto expected = (fs::path(L"sub") / chosen.filename()).wstring();
        write(input, expected);
        std::vector<std::wstring> rows;
        DriveToolkit::VisitRecoverySelection(input.wstring(), source.wstring(),
            [&](auto path) { rows.push_back(std::move(path)); }, [] { return false; });
        Require(rows.size() == 1 && rows.front() == expected, "external Unicode path parsed exactly");
        const auto bad = base / L"external-traversal.tsv";
        write(bad, LR"(..\outside.txt)");
        bool refused = false;
        try { DriveToolkit::VisitRecoverySelection(bad.wstring(), source.wstring(),
            [](const auto&) { throw std::logic_error("unsafe entry reached the importer"); }, [] { return false; }); }
        catch (const std::system_error&) { refused = true; }
        Require(refused, "external path cannot escape the selected root");
    });
    Test("accept filesystem share paths and reject device paths and traversal", [&]
    {
        Require(DriveToolkit::IsFilingListPath(LR"(\\server\share)"), "UNC share root accepted");
        Require(DriveToolkit::IsFilingListPath(LR"(\\?\UNC\server\share\folder\file.txt)"), "extended UNC path accepted");
        Require(!DriveToolkit::IsFilingListPath(LR"(\\server\share\..\outside.txt)"), "UNC traversal rejected");
        Require(!DriveToolkit::IsFilingListPath(LR"(\\.\pipe\name)"), "device paths rejected");
    });
    Test("reject recursive destination and incomplete filing list", [&]
    {
        bool rejected = false;
        try { DriveToolkit::CopySelection(source.wstring(), (source / L"sub").wstring(), false, [] { return false; }); }
        catch (const std::system_error&) { rejected = true; }
        Require(rejected, "destination inside source is rejected");
        const auto incomplete = base / L"incomplete.txt";
        {
            std::ofstream file(incomplete, std::ios::binary | std::ios::noreplace);
            file << DriveToolkit::FilingListHeader << '\n' << DriveToolkit::EncodeFilingPath(chosen.wstring()) << '\n';
        }
        rejected = false;
        try { run(incomplete, true); }
        catch (const std::system_error&) { rejected = true; }
        Require(rejected, "filing list without completion marker is rejected");
        Require(!DriveToolkit::IsFilingListPath(L"C:\\root\\..\\file.txt"), "parent traversal rejected");
        Require(!DriveToolkit::IsFilingListPath(L"C:\\file.txt:stream"), "alternate stream rejected");
    });
}

int wmain(const int argc, wchar_t** argv)
{
    if (argc != 3 && argc != 4)
    {
        std::cout << "Usage: RecoveryTests.exe <disposable-volume-root> <new-output-folder> [disk-full-folder]\n";
        return 2;
    }
    try
    {
        if (argc == 4 && std::wstring_view(argv[1]) == L"--pdf-layer-repair")
        {
            namespace pdf=DriveToolkit::PdfTools;
            namespace fs=std::filesystem;
            const fs::path input(argv[2]),gs(argv[3]);
            const auto q=gs.parent_path().parent_path().parent_path()/L"qpdf"/L"bin"/L"qpdf.exe";
            const auto never=[] {return false;};
            const auto original=ReadBytes(input.wstring());
            pdf::Scratch scratch;
            auto normalized=DriveToolkit::Utilities::CompressPdfAdvanced(q,input,pdf::ImageWorkerPath(q),
                {L"--repair-layer-references",input.wstring()},never,scratch.folder,true,true);
            scratch.Track(normalized.partial);scratch.Track(normalized.output);
            if(!normalized.error.empty()) std::wcerr<<normalized.error<<std::endl;
            Require(normalized.error.empty()&&!normalized.output.empty(),"unresolved page layer repair succeeds");
            pdf::Settings s;s.mode=5;
            auto rewritten=pdf::CompressWithEngines(q,gs,normalized.output,s,never,scratch.folder,true);
            scratch.Track(rewritten.partial);scratch.Track(rewritten.output);
            if(!rewritten.error.empty()) std::wcerr<<rewritten.error<<std::endl;
            Require(rewritten.error.empty()&&!rewritten.output.empty()&&pdf::PageCountWithEngine(q,rewritten.output,never)==2,
                "original Ghostscript pipeline completes on repaired PDF");
            Require(ReadBytes(input.wstring())==original,"original PDF unchanged by layer repair");
            std::cout<<"PASS original Ghostscript workflow with malformed layer fixture\n";
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--pdf-raster-target")
        {
            namespace pdf=DriveToolkit::PdfTools;
            namespace fs=std::filesystem;
            const fs::path input(argv[2]),gs(argv[3]);
            const auto q=gs.parent_path().parent_path().parent_path()/L"qpdf"/L"bin"/L"qpdf.exe";
            const auto never=[] {return false;};
            const auto size=fs::file_size(input);
            const auto images=pdf::RenderPreviewPagesWithEngine(pdf::ImageWorkerPath(q),input,10,never);
            Require(images.size()==10,"first ten pages returned for continuous preview");
            for(const auto& png:images) Require(png.size()>8&&png[0]==137&&png[1]==80&&png[2]==78&&png[3]==71,"each preview is a PNG");
            pdf::Settings s;s.mode=2;s.dpi=120;s.quality=65;
            pdf::Scratch scratch;
            const auto result=pdf::Optimize(q,gs,input,s,3000000,scratch,never,[]{});
            if(!result.pdf.error.empty()) std::wcerr<<result.pdf.error<<std::endl;
            Require(result.actual.mode==6&&result.met&&!result.pdf.output.empty()&&result.pdf.after<=3000000,
                "explicit raster mode meets 3 MB target for synthetic 50-page colour scan");
            Require(pdf::PageCountWithEngine(q,result.pdf.output,never)==50&&fs::file_size(input)==size,"all raster pages retained and source unchanged");
            std::cout<<"PASS continuous ten-page preview and 50-page raster target: "<<result.pdf.after<<" bytes\n";
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--pdf-large")
        {
            namespace pdf=DriveToolkit::PdfTools;
            namespace fs=std::filesystem;
            const fs::path input(argv[2]),gs(argv[3]);
            const auto q=gs.parent_path().parent_path().parent_path()/L"qpdf"/L"bin"/L"qpdf.exe";
            const auto never=[] {return false;};
            const auto size=fs::file_size(input);
            Require(size>=200ull*1024*1024,"large PDF fixture at least 200 MiB");
            pdf::Scratch scratch;
            const auto result=pdf::Optimize(q,gs,input,pdf::Settings{},0,scratch,never,[]{});
            if(!result.pdf.error.empty()) std::wcerr<<result.pdf.error<<std::endl;
            Require(result.actual.mode==4&&result.pdf.error.empty()&&!result.pdf.output.empty(),"large PDF uses image-only worker");
            Require(result.pdf.after<result.pdf.before&&fs::file_size(input)==size,"large PDF shrinks and original is untouched");
            Require(pdf::PageCountWithEngine(q,result.pdf.output,never)==pdf::PageCountWithEngine(q,input,never),"all pages retained");
            std::cout<<"PASS 200 MiB image-only PDF: "<<result.pdf.before<<" -> "<<result.pdf.after<<" bytes\n";
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--pdf-advanced")
        {
            namespace pdf = DriveToolkit::PdfTools;
            namespace fs = std::filesystem;
            const fs::path input(argv[2]), gs(argv[3]);
            const auto q=gs.parent_path().parent_path().parent_path()/L"qpdf"/L"bin"/L"qpdf.exe";
            const auto size=fs::file_size(input);
            const auto never=[] {return false;};
            Require(pdf::PageCountWithEngine(q,input,never)==1,"read source page count");
            auto png=pdf::RenderWithEngine(gs,input,1,never);
            Require(png.size()>8 && png[0]==137 && png[1]==80 && png[2]==78 && png[3]==71,"real page preview is PNG");
            const auto merged=input.parent_path()/L"merged documents.pdf";
            const auto extracted=input.parent_path()/L"selected pages.pdf";
            const auto mergeError=pdf::AssemblePages(q,{input,input},L"",merged,never);
            if (!mergeError.empty()) std::wcerr<<mergeError<<std::endl;
            Require(mergeError.empty() && pdf::PageCountWithEngine(q,merged,never)==2,"merge local PDFs");
            Require(pdf::AssemblePages(q,{merged},L"2",extracted,never).empty() &&
                pdf::PageCountWithEngine(q,extracted,never)==1,"extract selected page");
            Require(!pdf::AssemblePages(q,{merged},L"1-2",extracted,never).empty() &&
                pdf::PageCountWithEngine(q,extracted,never)==1,"never overwrite extracted pages");
            std::wstring range;
            unsigned selected=0;
            Require(pdf::NormalizePages(L" 1-3, 5 ",5,range,selected)&&selected==4&&range==L"1-3,5","normalize page ranges");
            for (auto invalid : {L"0",L"4-1",L"6",L"1,",L"1, -3",L"--check"})
                Require(!pdf::NormalizePages(invalid,5,range,selected),"reject invalid page ranges");
            pdf::Settings settings;
            for(int mode:{1,2})
            {
                settings.mode=mode; settings.dpi=200; settings.quality=90;
                const auto out=pdf::CompressWithEngines(q,gs,input,settings,never);
                if(!out.error.empty()) std::wcerr<<out.error<<std::endl;
                Require(out.error.empty() && !out.output.empty() && fs::file_size(input)==size,"advanced PDF mode preserves source");
                Require(pdf::PageCountWithEngine(q,out.output,never)==1,"output retains page count");
                Require(!pdf::RenderWithEngine(gs,out.output,1,never).empty(),"output renders successfully");
            }
            {
                pdf::Scratch scratch;
                Require(!scratch.folder.empty(),"private preview folder");
                settings.mode=1;settings.dpi=200;
                const auto result=pdf::Optimize(q,gs,input,settings,1000000,scratch,never,[]{});
                Require(result.met&&!result.pdf.output.empty()&&result.pdf.after<=1000000,"target preview reaches feasible size");
                Require(result.pdf.output.parent_path()==scratch.folder,"preview stays in scratch folder");
                std::wstring error;const auto saved=pdf::SavePreview(result.pdf.output,input,error);
                Require(!saved.empty()&&ReadBytes(saved.wstring())==ReadBytes(result.pdf.output.wstring()),"saved PDF exactly matches preview");
                const auto impossible=pdf::Optimize(q,gs,input,settings,1,scratch,never,[]{});
                Require(!impossible.met&&!impossible.pdf.output.empty()&&impossible.attempts<=15,"unreachable target reports smallest successful trial");
                Require(fs::file_size(input)==size,"target search preserves source");
                const auto fallback=pdf::Optimize(q,gs.parent_path()/L"nonexistent-ghostscript.exe",input,settings,0,scratch,never,[]{});
                Require((fallback.actual.mode==3||fallback.actual.mode==4)&&fallback.pdf.error.empty()&&!fallback.pdf.output.empty()&&
                    pdf::PageCountWithEngine(q,fallback.pdf.output,never)==1,"image or QPDF fallback works if Ghostscript fails");
                Require(fs::file_size(input)==size,"fallback preserves original");
            }
            std::cout<<"PASS vector, raster, target optimization, save and page preview\n"; return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--utilities")
        {
            namespace util = DriveToolkit::Utilities;
            namespace fs = std::filesystem;
            const fs::path root(argv[2]), engine(argv[3]);
            const auto input = root / L"fixture.pdf";
            const auto original = fs::file_size(input);
            const auto pdf = util::CompressPdf(engine, input, false, [] { return false; });
            Require(pdf.error.empty() && !pdf.output.empty() && pdf.before == original && pdf.after < original &&
                fs::file_size(input) == original, "lossless PDF compression succeeds without changing source");
            const auto downloads = root / L"downloads";
            fs::create_directories(downloads / L"folder");
            fs::create_directories(downloads / L"Downloads_20261201_120000_000");
            fs::create_directories(downloads / L"app");
            std::ofstream(downloads / L"file.txt") << "original";
            std::ofstream(downloads / L"folder" / L"nested.txt") << "nested";
            std::ofstream(downloads / L"active.crdownload") << "incomplete";
            std::ofstream(downloads / L"app" / L"app.exe") << "protected";
            std::ofstream(downloads / L"changed.txt") << "old";
            const auto plan = util::PlanDownloads(downloads, {downloads / L"app" / L"app.exe"}, [] { return false; });
            Require(plan.error.empty() && plan.entries.size() == 3 && plan.skipped.size() == 3, "preview excludes prior archives, active downloads and portable app");
            std::ofstream(downloads / L"changed.txt", std::ios::app) << "changed";
            std::ofstream(downloads / L"late.txt") << "arrived after preview";
            const auto packed = util::PackDownloads(plan, [] { return false; }, [] {});
            Require(packed.error.empty() && packed.moved == 2 && packed.failed.size() == 1, "pack only unchanged preview entries");
            Require(fs::exists(plan.destination / L"file.txt") && fs::exists(plan.destination / L"folder" / L"nested.txt") &&
                !fs::exists(downloads / L"file.txt") && fs::exists(downloads / L"changed.txt") &&
                fs::exists(downloads / L"late.txt") && fs::exists(downloads / L"active.crdownload"), "moves preserve hierarchy and leave skipped/new files");
            const auto repeat = util::PackDownloads(plan, [] { return false; }, [] {});
            Require(!repeat.error.empty() && repeat.moved == 0, "existing archive is never reused or overwritten");
            std::cout << "PASS local PDF and Downloads utilities\n";
            return 0;
        }
        if (argc == 3 && std::wstring_view(argv[1]) == L"--output-safety")
        {
            CheckRecoveryOutput(argv[2]);
            CheckTransfer(argv[2]);
            return failures == 0 ? 0 : 1;
        }

        if (argc == 3 && std::wstring_view(argv[1]) == L"--transfer-only")
        {
            CheckTransfer(argv[2]);
            return failures == 0 ? 0 : 1;
        }

        // Moving NTFS allocations requires the administrator token's volume-management privilege to be enabled.
        TestHandle token(CloseHandle);
        WinCheck(OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token), "open token");
        TOKEN_PRIVILEGES privileges{ .PrivilegeCount = 1 };
        WinCheck(LookupPrivilegeValueW(nullptr, SE_MANAGE_VOLUME_NAME, &privileges.Privileges[0].Luid),
            "lookup volume-management privilege");
        privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        WinCheck(AdjustTokenPrivileges(token, false, &privileges, sizeof(privileges), nullptr, nullptr) &&
            GetLastError() != ERROR_NOT_ALL_ASSIGNED, "enable volume-management privilege");
        const std::wstring source = argv[1];
        const std::wstring outputRoot = argv[2];
        Require(source.ends_with(L"\\"), "source is a volume root or mount point");
        Require(GetFileAttributesW(outputRoot.c_str()) == INVALID_FILE_ATTRIBUTES, "output folder must be new");
        MakeDirectory(outputRoot);
        wchar_t fs[MAX_PATH]{};
        DWORD sectors = 0, sectorSize = 0, freeClusters = 0, totalClusters = 0;
        WinCheck(GetVolumeInformationW(source.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fs, MAX_PATH),
            "GetVolumeInformation");
        WinCheck(GetDiskFreeSpaceW(source.c_str(), &sectors, &sectorSize, &freeClusters, &totalClusters),
            "GetDiskFreeSpace");
        const size_t cluster = size_t(sectors) * sectorSize;
        const bool ntfs = _wcsicmp(fs, L"NTFS") == 0;
        const bool exfat = _wcsicmp(fs, L"exFAT") == 0;
        const bool fat = !ntfs && !exfat;
        std::wcout << L"Filesystem " << fs << L", cluster bytes " << cluster << std::endl;

        // Construct every fixture before deletion so test setup does not reuse saved records or data clusters.
        const auto base = source.starts_with(L"\\\\?\\") ? source + L"RecoveryAudit" :
            L"\\\\?\\" + source + L"RecoveryAudit";
        Require(GetFileAttributesW(base.c_str()) == INVALID_FILE_ATTRIBUTES, "fixture folder must be new");
        MakeDirectory(base);
        std::vector<Fixture> fixtures;
        const auto add = [&](const std::string& label, const std::wstring& directory, const std::wstring& name,
            const size_t size, const bool expected = true, const std::wstring& outputName = L"")
        {
            Fixture fixture{ label, directory + L"\\" + name, name, outputName.empty() ? name : outputName,
                Pattern(size, 0x71AABC23 + static_cast<DWORD>(fixtures.size())), expected };
            WriteBytes(fixture.path, fixture.bytes);
            fixtures.push_back(std::move(fixture));
        };
        add("empty", base, L"empty recovery.bin", 0);
        add("small", base, L"small recovery.bin", 123);
        add("one-cluster", base, L"one cluster recovery.bin", cluster);
        add("cluster-plus-one", base, L"cluster plus one.bin", cluster + 1);
        add("multi-cluster", base, L"multiple clusters.bin", cluster * 17 + 137);
        const auto copySize = std::min<size_t>(3 * 1024 * 1024 + 13, size_t(freeClusters) * cluster / 8);
        add("copy-boundary", base, L"copy buffer boundary.bin", copySize);
        add("unicode", base, L"日本語 العربية Кириллица e\u0301 é \U0001F680 \U0001F9D1\u200D\U0001F4BB.bin", 319);
        std::wstring longest;
        while (longest.size() < 249) longest += L"界é\u0301\U0001F680";
        longest.resize(249);
        if (IS_HIGH_SURROGATE(longest.back())) longest.back() = L'界';
        longest += L"界界.bin";
        Require(longest.size() == 255, "maximum filename has 255 UTF-16 code units");
        add("max-unicode-name", base, longest, 71);
        const auto maxDirectory = base + L"\\" + std::wstring(255, L'界');
        MakeDirectory(maxDirectory);
        add("max-directory-name", maxDirectory, L"maximum directory child.bin", 97);
        add("trailing-dot-space", base, L"trailing filename. ", 57, true, L"trailing filename");
        if (ntfs) add("reserved-device", base, L"NUL.txt", 91, true, L"_NUL.txt");

        // Keep the reuse source live while the rest of the scan fixtures are exercised.
        const auto reuseDirectory = base + L"\\cluster reuse";
        MakeDirectory(reuseDirectory);
        const std::wstring reuseName = L"deleted cluster reuse source.bin";
        const auto reuseSource = reuseDirectory + L"\\" + reuseName;
        SYSTEM_INFO systemInfo{};
        GetSystemInfo(&systemInfo);
        const size_t moveBytes = std::max<size_t>(cluster, systemInfo.dwPageSize);
        const DWORD moveClusters = static_cast<DWORD>(moveBytes / cluster);
        const auto reuseBytes = Pattern(2 * moveBytes, 0x71AABC23);
        WriteBytes(reuseSource, reuseBytes);

        // Deep ancestry uses iterative filesystem operations and approaches the extended path limit.
        auto deep = base;
        size_t depth = 0;
        const size_t maximumDepth = freeClusters > 48 ? freeClusters - 48 : 0;
        while (deep.size() < 30000 && depth < maximumDepth)
        {
            deep += std::format(L"\\层{:04}-é\u0301-\U0001F680-deep-directory-component", depth++);
            MakeDirectory(deep);
        }
        add("deep-source", deep, L"very deep recovered file.bin", 119);
        add("deep-max-name", deep, longest, 83);
        std::cout << "Deep fixture levels " << depth << ", path code units " << deep.size() << std::endl;

        // Separate the replacement and its parent from the source's NTFS record so moves cannot rewrite its MFT page.
        const auto replacementDirectory = reuseDirectory + L"\\replacement";
        MakeDirectory(replacementDirectory);
        const auto replacement = replacementDirectory + L"\\allocated replacement.bin";
        WriteBytes(replacement, Pattern(moveBytes, 0x198735));

        // Recycle Bin metadata must restore the original basename and path after both companions are deleted.
        const auto recycle = (source.starts_with(L"\\\\?\\") ? source : L"\\\\?\\" + source) + L"$Recycle.Bin";
        MakeDirectory(recycle);
        const auto sid = recycle + L"\\S-1-5-21-111-222-333-1001";
        MakeDirectory(sid);
        const std::wstring original = L"C:\\Original folder\\回収 \U0001F680 original name.bin";
        std::vector<BYTE> info(28 + (original.size() + 1) * sizeof(wchar_t), 0);
        const ULONGLONG version = 2, originalSize = 187;
        const DWORD nameLength = static_cast<DWORD>(original.size() + 1);
        std::memcpy(info.data(), &version, sizeof(version));
        std::memcpy(info.data() + 8, &originalSize, sizeof(originalSize));
        std::memcpy(info.data() + 24, &nameLength, sizeof(nameLength));
        std::memcpy(info.data() + 28, original.c_str(), nameLength * sizeof(wchar_t));
        WriteBytes(sid + L"\\$IABC123.bin", info);
        add("recycle-original-name", sid, L"$RABC123.bin", static_cast<size_t>(originalSize), true,
            L"回収 \U0001F680 original name.bin");

        if (ntfs)
        {
            add("uninitialized-tail", base, L"uninitialized tail.bin", cluster * 3 + 11);
            auto& fixture = fixtures.back();
            const auto file = OpenFixture(fixture.path, "open tail fixture", GENERIC_WRITE);
            LARGE_INTEGER end{ .QuadPart = static_cast<LONGLONG>(cluster * 7 + 19) };
            WinCheck(SetFilePointerEx(file, end, nullptr, FILE_BEGIN) && SetEndOfFile(file), "extend logical EOF");
            fixture.bytes.resize(static_cast<size_t>(end.QuadPart), 0);
            WinCheck(FlushFileBuffers(file), "flush extended file");

            // Sparse holes preserve logical zeros without borrowing data from adjacent physical allocations.
            const auto hole = std::max<size_t>(cluster, 64 * 1024);
            add("sparse", base, L"sparse recovery.bin", hole * 3);
            auto& sparse = fixtures.back();
            const auto sparseFile = OpenFixture(sparse.path, "open sparse fixture", GENERIC_READ | GENERIC_WRITE);
            DWORD returned = 0;
            FILE_ZERO_DATA_INFORMATION zero{ .FileOffset = { .QuadPart = static_cast<LONGLONG>(hole) },
                .BeyondFinalZero = { .QuadPart = static_cast<LONGLONG>(hole * 2) } };
            WinCheck(DeviceIoControl(sparseFile, FSCTL_SET_SPARSE, nullptr, 0,
                nullptr, 0, &returned, nullptr) && DeviceIoControl(sparseFile, FSCTL_SET_ZERO_DATA, &zero,
                    sizeof(zero), nullptr, 0, &returned, nullptr), "create sparse hole");
            std::fill(sparse.bytes.begin() + hole, sparse.bytes.begin() + hole * 2, BYTE{});
            DWORD extents = 0;
            FirstCluster(sparseFile, extents);
            Require(extents >= 3, "sparse fixture has data on both sides of a physical hole");
            WinCheck(FlushFileBuffers(sparseFile), "flush sparse file");

            // Compressed data and reparse objects must not be presented as ordinary recoverable byte streams.
            if (cluster <= 4096)
            {
                add("compressed-excluded", base, L"compressed recovery.bin", 256 * 1024, false);
                auto& compressed = fixtures.back();
                std::fill(compressed.bytes.begin(), compressed.bytes.end(), BYTE{});
                const auto compressedFile = OpenFixture(compressed.path, "open compressed fixture",
                    GENERIC_READ | GENERIC_WRITE);
                WORD format = COMPRESSION_FORMAT_DEFAULT;
                DWORD written = 0;
                WinCheck(DeviceIoControl(compressedFile, FSCTL_SET_COMPRESSION,
                    &format, sizeof(format), nullptr, 0, &returned, nullptr) &&
                    WriteFile(compressedFile, compressed.bytes.data(), static_cast<DWORD>(compressed.bytes.size()),
                        &written, nullptr) && FlushFileBuffers(compressedFile), "create compressed fixture");
                Require(written == compressed.bytes.size(), "complete compressed fixture write");
            }
            const std::wstring linkName = L"reparse recovery.bin";
            const auto link = base + L"\\" + linkName;
            WinCheck(CreateSymbolicLinkW(link.c_str(), fixtures[2].path.c_str(), 0), "create reparse fixture");
            fixtures.push_back({ "reparse-excluded", link, linkName, linkName, {}, false });
        }

        // Force a fragmented allocation and overwrite its vacated cluster with an unrelated, later-deleted file.
        add("fragmented", base, L"fragmented recovery.bin", cluster * 4, ntfs);
        const auto fragmented = fixtures.back().path;
        const auto decoyPath = base + L"\\fragmentation decoy.bin";
        WriteBytes(decoyPath, Pattern(cluster, 0x83DA17));
        {
            const auto file = OpenFixture(fragmented, "open fragmentation fixture", GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE);
            const auto decoy = OpenFixture(decoyPath, "open fragmentation decoy", GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE);
            const auto volume = OpenVolume(source);
            DWORD count = 0, returned = 0;
            const auto first = FirstCluster(file, count);
            Require(count == 1, "fragmentation fixture initially contiguous");
            MOVE_FILE_DATA move{ .FileHandle = file, .StartingVcn = { .QuadPart = 1 },
                .StartingLcn = { .QuadPart = FreeCluster(volume, totalClusters) }, .ClusterCount = 1 };
            WinCheck(DeviceIoControl(volume, FSCTL_MOVE_FILE, &move, sizeof(move), nullptr, 0, &returned, nullptr),
                "fragment fixture");
            FirstCluster(file, count);
            Require(count > 1, "fixture is physically fragmented");
            move.FileHandle = decoy;
            move.StartingVcn.QuadPart = 0;
            move.StartingLcn.QuadPart = first + 1;
            WinCheck(DeviceIoControl(volume, FSCTL_MOVE_FILE, &move, sizeof(move), nullptr, 0, &returned, nullptr),
                "overwrite vacated fixture cluster");
        }
        WinCheck(DeleteFileW(decoyPath.c_str()), "delete fragmentation decoy");
        for (auto& fixture : fixtures)
        {
            fixture.times = ReadFileTimes(OpenFixture(fixture.path, "read original timestamps",
                FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT));
            WinCheck(DeleteFileW(fixture.path.c_str()), "delete fixture");
        }
        WinCheck(DeleteFileW((sid + L"\\$IABC123.bin").c_str()), "delete recycle companion");

        // NTFS retains deleted directory records, including the sequence needed to reconstruct deep ancestry.
        if (ntfs)
        {
            Require(deep.starts_with(base + L"\\"), "deleted directory tree stays within the owned fixture folder");
            for (auto directory = deep; directory.size() > base.size(); directory.resize(directory.rfind(L'\\')))
                WinCheck(RemoveDirectoryW(directory.c_str()), "delete deep fixture directory");
        }
        // Flush filesystem metadata before the readers inspect the raw volume.
        WinCheck(FlushFileBuffers(OpenVolume(source)), "flush volume");

        // Exercise the exact production readers, then verify complete file bytes and reconstructed ancestry.
        RecoveryShared::Progress progress;
        auto reader = RecoveryShared::Open(source, &progress);
        RecoveryShared::ScanResult scan;
        Test("scan", [&] { reader->Scan(progress, scan); });
        std::cout << "Candidates " << scan.records.size() << ", invalid records " << scan.invalidRecords << std::endl;
        const auto find = [&](const Fixture& fixture) -> const RecoveryShared::Record*
        {
            for (const auto& record : scan.records)
                if ((record.name == fixture.name || record.name == fixture.outputName) &&
                    record.data.size == fixture.bytes.size()) return &record;
            return nullptr;
        };
        for (const auto& fixture : fixtures)
        {
            Test(fixture.label, [&]
            {
                const auto record = find(fixture);
                if (!fixture.expected)
                {
                    // FAT can only infer a freed chain, so the fragmented file is offered with low confidence.
                    if (fat && fixture.label == "fragmented") Require(record != nullptr &&
                        record->confidence == RecoveryShared::Confidence::Low,
                        "an inferred FAT extent is offered with low confidence");
                    else Require(record == nullptr, "ambiguous allocation must not be offered as recoverable");
                    return;
                }
                Require(record != nullptr, "deleted fixture is discoverable with its original name");
                Require(!fat || (fixture.bytes.size() > cluster) ==
                    (record->confidence == RecoveryShared::Confidence::Low),
                    "only FAT files beyond their first cluster have low confidence");
                if (fixture.label.starts_with("deep-"))
                {
                    const auto relative = fixture.path.substr(base.size() - std::wstring(L"RecoveryAudit").size());
                    Require(record->path.ends_with(relative), "complete deep source path is reconstructed");
                }
                const auto destination = outputRoot + L"\\" + std::wstring(fixture.label.begin(), fixture.label.end());
                MakeDirectory(destination);
                const auto recovered = reader->Recover(*record, destination, progress);
                Require(std::filesystem::path(recovered).filename() == fixture.outputName, "original output filename");
                Require(ReadBytes(recovered) == fixture.bytes, "recovered data matches the complete original payload");
                const auto times = ReadFileTimes(OpenFixture(recovered, "recovered file times",
                    FILE_READ_ATTRIBUTES, FILE_SHARE_READ));
                Require(CompareFileTime(&times[0], &fixture.times[0]) == 0, "original creation timestamp is preserved");
                Require(CompareFileTime(&times[1], &fixture.times[1]) == 0,
                    "original modification timestamp is preserved");

                // Retry the verified copy on the caller's space-constrained disposable volume.
                if (argc == 4 && fixture.label == "copy-boundary")
                {
                    WinCheck(CreateDirectoryW(argv[3], nullptr) != 0, "create new disk-full destination");
                    ULARGE_INTEGER available{};
                    WinCheck(GetDiskFreeSpaceExW(argv[3], &available, nullptr, nullptr), "destination free space");
                    Require(available.QuadPart < record->data.size, "the fixture must exceed the destination space");
                    Require(RecoveryFails([&] { reader->Recover(*record, argv[3], progress); },
                        { .error = ERROR_DISK_FULL }), "insufficient destination space is reported");
                    Require(std::filesystem::is_empty(argv[3]), "disk-full recovery leaves no output");
                }
            });
        }

        Test("canceled-scan-retains-candidates", [&]
        {
            RecoveryShared::Progress stopped;
            RecoveryShared::ScanResult partial;
            const bool canceled = RecoveryFails([&]
            {
                reader->Scan(stopped, partial, [&](const RecoveryShared::Record& record)
                {
                    if (record.name == fixtures[0].name) stopped.cancel = true;
                });
            }, { .error = ERROR_CANCELLED });
            Require(canceled && !partial.records.empty(), "canceled scan retains validated discoveries");
            const auto empty = std::ranges::find(partial.records, fixtures[0].name, &RecoveryShared::Record::name);
            Require(empty != partial.records.end(), "published candidate remains available after stopping");
            const auto folder = outputRoot + L"\\stopped scan";
            MakeDirectory(folder);
            stopped.cancel = false;
            Require(ReadBytes(reader->Recover(*empty, folder, stopped)).empty(), "stopped scan candidate can recover");
        });

        // Restore full directory metadata after the deliberately interrupted scan.
        reader->Scan(progress, scan);

        const auto candidate = find(fixtures[1]);
        if (candidate)
        {
            Test("deep-destination", [&]
            {
                auto folder = L"\\\\?\\" + outputRoot + L"\\deep destination";
                MakeDirectory(folder);
                size_t depth = 0;
                while (folder.size() < 30000)
                {
                    folder += std::format(L"\\destination-界-\U0001F680-{:04}-component", depth++);
                    MakeDirectory(folder);
                }
                const auto maximum = find(fixtures[7]);
                Require(maximum != nullptr, "maximum filename candidate for deep output");
                const auto recovered = reader->Recover(*maximum, folder, progress);
                Require(ReadBytes(recovered) == fixtures[7].bytes, "maximum filename recovers into deep destination");
            });
            Test("destination-file-rejected", [&]
            {
                const auto file = outputRoot + L"\\destination file";
                WriteBytes(file, Pattern(1, 123));
                Require(RecoveryFails([&] { reader->Recover(*candidate, file, progress); }),
                    "a file cannot be used as a recovery directory");
            });
            Test("destination-alias-resolves-volume", [&]
            {
                const auto alias = outputRoot + L"\\source alias";
                WinCheck(CreateSymbolicLinkW(alias.c_str(), base.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY),
                    "create destination alias");
                const auto canonical = RecoveryShared::ValidateDestination(alias);
                Require(canonical.starts_with(reader->Name()), "destination alias identifies its actual source volume");
                Require(RecoveryFails([&] { reader->Recover(*candidate, alias, progress); },
                    { .error = ERROR_NOT_SAME_DEVICE }), "recovery rejects an alias to the source volume");
                WinCheck(RemoveDirectoryW(alias.c_str()), "remove destination alias");
            });
            Test("existing-output-preserved", [&]
            {
                const auto folder = outputRoot + L"\\collision";
                MakeDirectory(folder);
                const auto file = folder + L"\\" + candidate->name;
                const auto bytes = Pattern(321, 234);
                WriteBytes(file, bytes);
                Require(RecoveryFails([&] { reader->Recover(*candidate, folder, progress); }),
                    "existing output must not be overwritten");
                Require(ReadBytes(file) == bytes, "existing file bytes are preserved");
                Require(std::ranges::any_of(std::filesystem::directory_iterator(folder), [](const auto& entry)
                    { return entry.path().extension() == L".partial"; }),
                    "a failed recovery retains the newly created partial file");
            });
            Test("pause-cancel", [&]
            {
                const auto folder = outputRoot + L"\\cancel";
                MakeDirectory(folder);
                RecoveryShared::Progress stopped;
                stopped.paused = true;
                std::jthread cancel([&]
                {
                    Sleep(75);
                    stopped.cancel = true;
                });
                Require(RecoveryFails([&] { reader->Recover(*candidate, folder, stopped); },
                    { .error = ERROR_CANCELLED }), "paused recovery cancels promptly");
                Require(std::filesystem::is_empty(folder), "canceled recovery leaves no output");
            });
            Test("recreated-source-name", [&]
            {
                WriteBytes(fixtures[1].path, Pattern(777, 345));
                bool retained = false;
                if (ntfs)
                {
                    // A recreated name can use a different MFT record while the deleted version remains intact.
                    const auto file = OpenFixture(fixtures[1].path, "open replacement fixture",
                        FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
                    BY_HANDLE_FILE_INFORMATION information{};
                    WinCheck(GetFileInformationByHandle(file, &information), "replacement identity");
                    retained = ((ULONGLONG(information.nFileIndexHigh) << 32 | information.nFileIndexLow) &
                        0x0000FFFFFFFFFFFFull) != candidate->number;
                }
                WinCheck(FlushFileBuffers(OpenVolume(source)), "flush volume");
                const auto folder = outputRoot + L"\\stale";
                MakeDirectory(folder);
                const bool rejected = RecoveryFails([&]
                {
                    const auto recovered = reader->Recover(*candidate, folder, progress);
                    Require(retained && ReadBytes(recovered) == fixtures[1].bytes,
                        "an intact earlier version recovers its original data after the name is reused");
                });
                Require(retained || rejected, "reallocated file records invalidate the saved candidate");
                if (rejected) Require(std::filesystem::is_empty(folder), "stale candidate leaves no output");
            });
        }

        Test("reallocated-source-cluster-rejected", [&]
        {
            auto file = OpenFixture(replacement, "open reallocation fixture", GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE);
            const auto volume = OpenVolume(source);

            WinCheck(DeleteFileW(reuseSource.c_str()) && FlushFileBuffers(volume), "delete and flush reuse source");
            const auto reuseReader = RecoveryShared::Open(source, &progress);
            RecoveryShared::ScanResult saved;
            reuseReader->Scan(progress, saved);
            const auto record = std::ranges::find(saved.records, reuseName, &RecoveryShared::Record::name);
            Require(record != saved.records.end() && !record->data.runs.empty(),
                "the deleted reuse source has a saved physical extent");

            // Move a whole, aligned page on volumes with clusters smaller than a memory page.
            const auto run = std::ranges::max(record->data.runs, {}, &RecoveryShared::Run::count);
            const auto target = (run.lcn + moveClusters - 1) / moveClusters * moveClusters;
            Require(run.lcn >= 0 && static_cast<ULONGLONG>(target - run.lcn) + moveClusters <= run.count,
                "the deleted extent contains the entire replacement allocation");

            // Recover first to prove the saved metadata and bytes are intact immediately before reuse.
            const auto folder = outputRoot + L"\\reallocated source";
            MakeDirectory(folder);
            const auto original = reuseReader->Recover(*record, folder, progress);
            Require(ReadBytes(original) == reuseBytes, "the candidate recovers before its cluster is reused");
            WinCheck(DeleteFileW(original.c_str()), "remove control recovery");

            MOVE_FILE_DATA move{ .FileHandle = file, .StartingVcn = {},
                .StartingLcn = { .QuadPart = target }, .ClusterCount = moveClusters };
            DWORD returned = 0, extentCount = 0;
            WinCheck(DeviceIoControl(volume, FSCTL_MOVE_FILE, &move, sizeof(move), nullptr, 0, &returned, nullptr),
                "reuse deleted fixture allocation");
            WinCheck(FlushFileBuffers(volume), "flush reused source allocation");
            Require(FirstCluster(file, extentCount) == target, "the live replacement owns the saved source cluster");
            Require(RecoveryFails([&] { reuseReader->Recover(*record, folder, progress); },
                { .message = L"IDS_RECOVERY_CHANGED" }), "a newly allocated source cluster cannot be copied");
            Require(std::filesystem::is_empty(folder), "reused source allocation leaves no output");

            // Releasing the cluster must make the same saved record recoverable again, even if its bytes changed.
            file.Release();
            WinCheck(DeleteFileW(replacement.c_str()) && FlushFileBuffers(volume), "release replacement allocation");
            const auto released = reuseReader->Recover(*record, folder, progress);
            Require(std::filesystem::file_size(released) == reuseBytes.size(),
                "the saved record remains valid after the replacement releases its cluster");
            WinCheck(DeleteFileW(released.c_str()), "remove released control recovery");
        });
        std::cout << "RESULT " << checks << " checks, " << failures << " failures" << std::endl;
        return failures == 0 ? 0 : 1;
    }
    catch (const std::exception& failure)
    {
        std::cout << "SETUP FAIL " << failure.what() << std::endl;
        return 2;
    }
    catch (const RecoveryShared::Failure& failure)
    {
        std::cout << "SETUP FAIL recovery error " << failure.error << std::endl;
        return 2;
    }
}
