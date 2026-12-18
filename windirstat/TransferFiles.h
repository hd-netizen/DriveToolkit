// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace DriveToolkit
{
inline constexpr std::string_view FilingListHeader = "DriveToolkit Filing List v1";

inline constexpr std::string_view RelativeFilingListHeader = "DriveToolkit Filing List v2";

inline constexpr std::string_view SnapshotFilingListHeader = "DriveToolkit Snapshot Filing List v1";
inline constexpr std::string_view IdentityFilingListHeader = "DriveToolkit Filing List v3";

inline constexpr std::string_view FilingListFooter = "DriveToolkit Filing List End";

inline constexpr std::string_view RecoverySelectionHeader = "DriveToolkit Recovery Selection v1";
inline constexpr std::string_view RecoverySelectionFooter = "DriveToolkit Recovery Selection End";

void VisitRecoverySelection(const std::wstring& filename, const std::wstring& root,
    const std::function<void(std::wstring)>& visit, const std::function<bool()>& cancelled);

using TransferProgress = std::function<void(bool verifying, std::uint64_t done, std::uint64_t size)>;

struct TransferTotals
{
    std::uint64_t plannedFiles = 0, bytes = 0, unknownSizes = 0;
    std::uint64_t scannedFiles = 0, verifiedBytes = 0, available = UINT64_MAX;
};

enum class ExistingFilePolicy { Separate, Ignore, Replace };

struct TransferResult
{
    std::wstring outputFolder;
    std::wstring details;
    std::uint64_t copied = 0;
    std::uint64_t failed = 0;
    std::uint64_t alreadyCopied = 0;
    std::uint64_t ignoredExisting = 0, replacedExisting = 0;
    bool historyComplete = true;
    std::uint64_t unverified = 0;
    std::uint64_t changed = 0, missing = 0;
    bool receiptComplete = false;
    std::wstring receiptPath;
    std::wstring retryListPath;
    std::wstring historyPath;
    std::wstring transferPlanPath;
    std::wstring samplePlanPath;
    bool retryListComplete = false;
    bool cancelled = false;
    bool capacityBlocked = false;
    TransferTotals totals;
    std::uint64_t historyLoadMilliseconds = 0;
    std::wstring copiedFilingListPath;
    bool finalized = false, cleanupComplete = false;
};

struct PlannedCopy
{
    std::wstring source;
    std::wstring relativePath;
    bool directory = false;
};
struct CopyConflict
{
    std::wstring source, destination, layout;
    bool identical=false, replaceable=false, replace=false;
    std::uint64_t size=0;
    std::uint64_t identity=0, modified=0, volume=0;
};
struct TransferOptions
{
    std::wstring sourceScope;
    unsigned randomPercent = 0;
    const std::vector<PlannedCopy>* plan = nullptr;
    bool verifyOnly = false;
    std::wstring reconciliationReport;
    std::wstring resumeJob;
    std::function<void(const TransferTotals&)> overall;
    unsigned flattenThreshold = 0;
    std::uint64_t sampleSeed = 0;
    bool adoptLayout = true;
    bool cleanCompletedJob = false;
    ExistingFilePolicy existingPolicy = ExistingFilePolicy::Separate;
    const std::vector<CopyConflict>* reviewedConflicts=nullptr;
};

struct FilingPreview
{
    std::wstring root;
    std::vector<std::filesystem::path> paths, sourcePaths;
    std::vector<std::uint64_t> sizes; // UINT64_MAX means unknown
    TransferTotals totals;
};
FilingPreview PreviewFilingList(const std::wstring& file, unsigned threshold,
    unsigned percent = 0, std::uint64_t seed = 0, const std::wstring& measureRoot = {},
    const std::function<bool()>& cancelled = [] { return false; }, bool adoptLayout = true);

struct ExpectedSourceFile
{
    std::wstring path;
    std::uint64_t logicalBytes, modifiedTicks;
};
struct SourceMetadataCheck
{
    std::uint64_t unchanged = 0, missing = 0, changed = 0, unavailable = 0;
};
SourceMetadataCheck CompareSourceMetadata(const std::wstring& root, const std::vector<ExpectedSourceFile>& files,
    const std::function<bool()>& cancelled);

struct TextPreview
{
    std::wstring text;
    bool truncated = false;
};
TextPreview ReadTextPreview(const std::wstring& filename);

struct TransferDestinationResult
{
    std::wstring destination;
    TransferResult transfer;
    std::string error;
};

std::vector<TransferDestinationResult> CopyFilingListToDestinations(const std::wstring& list, const std::wstring& sourceRoot,
    const std::vector<std::wstring>& destinations, const std::function<bool()>& cancelled,
    const TransferProgress& progress = {}, const std::function<void(const TransferTotals&)>& overall = {},
    bool adoptLayout = true, bool cleanCompletedJob = false, unsigned flattenThreshold = 0, unsigned randomPercent = 0, std::uint64_t seed = 0,
    ExistingFilePolicy existingPolicy = ExistingFilePolicy::Separate);

void WriteRelativeFilingList(const std::wstring& root, const std::wstring& output,
    const std::vector<PlannedCopy>& entries, const std::function<bool()>& cancelled, bool snapshot = false);
// Merge relative lists without weakening their existing root identity.
std::uint64_t MergeFilingLists(const std::vector<std::wstring>& lists, const std::wstring& output,
    const std::function<bool()>& cancelled);
struct DestinationPrecheck
{
    std::uint64_t identical = 0, different = 0, unavailable = 0, checked = 0;
    std::vector<CopyConflict> conflicts;
};
DestinationPrecheck CheckFilingListDestination(const std::wstring& list, const std::wstring& sourceRoot,
    const std::wstring& destination, unsigned threshold, unsigned percent, std::uint64_t seed, bool adoptLayout,
    const std::function<bool()>& cancelled, const std::function<void(std::uint64_t)>& progress = {});
// Read-only detection: only identity-bound jobs with the exact selected plan.
std::vector<std::wstring> FindMatchingCopyJobs(const std::wstring& sourceRoot, const std::wstring& destination,
    const FilingPreview& selection, const std::function<bool()>& cancelled);
bool IsFilingListPath(std::wstring_view path);
std::string EncodeFilingPath(std::wstring_view path);
TransferResult CopySelection(const std::wstring& source, const std::wstring& destination,
    bool fromFilingList, const std::function<bool()>& cancelled, const TransferProgress& progress = {},
    const TransferOptions& options = {});
}
