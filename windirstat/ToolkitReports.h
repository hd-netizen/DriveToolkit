// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <map>
#include <unordered_map>
#include <string>
#include <vector>
#include "TransferFiles.h"

class CItem;
class CProgressDlg;

namespace DriveToolkit
{
const char* InventoryCategory(std::wstring_view ext);

struct InventoryOptions
{
    unsigned rowsPerPart = 250000;
    bool redactPaths = false;
    bool aiReview = false;
};

enum class AuditMethod { RandomPercentage, RandomCount, SystematicPercentage, SystematicCount };
enum class AuditGrouping { None, Folder, ModifiedYear, Extension, CustomFolders };

struct GeneralAuditOptions
{
    AuditMethod method = AuditMethod::RandomPercentage;
    AuditGrouping grouping = AuditGrouping::None;
    unsigned amount = 20;
    std::uint64_t seed = 0;
    std::vector<std::wstring> folders;
};

struct GeneralAuditPlan
{
    struct Row
    {
        std::wstring relative;
        std::uint64_t bytes;
        bool selected = false;
    };
    std::map<std::wstring, std::vector<Row>> groups;
    std::uint64_t population = 0, selected = 0, excluded = 0;
    std::wstring examples;
};

GeneralAuditPlan PlanGeneralAudit(const CItem& root, const GeneralAuditOptions& options,
    const std::function<bool(const CItem&)>& selected, CProgressDlg* progress);
bool ExportGeneralAudit(const CItem& root, const std::wstring& destination, const GeneralAuditOptions& options,
    const GeneralAuditPlan& audit, CProgressDlg* progress, bool snapshot = false);
bool ExportSnapshotComparison(const CItem& current, const std::wstring& baseline, const std::wstring& destination,
    CProgressDlg* progress);

struct PhotoAuditOptions
{
    unsigned percentage = 20;
    std::uint64_t seed = 0;
};

struct PhotoAuditCounts
{
    std::uint64_t eligible = 0;
    std::uint64_t selected = 0;
    std::uint64_t singletonFolders = 0;
};

enum class BackupStatus { Unknown, Verified, Changed, Missing, Failed, Mixed };
using BackupStatuses = std::unordered_map<std::wstring, BackupStatus>;
BackupStatuses ReadBackupStatuses(const std::wstring& report, CProgressDlg* progress);

struct RecoveryPreview
{
    std::vector<PlannedCopy> matched;
    std::uint64_t bytes = 0, unmatched = 0, duplicates = 0;
    std::wstring matchedExamples, unmatchedExamples;
    SourceMetadataCheck live;
};

void ExportRecoveryTemplate(const std::wstring& root, const std::wstring& destination);
RecoveryPreview PreviewRecoverySelection(const CItem& root, const std::wstring& filename, CProgressDlg* progress);

enum class ReportResult { Complete, Partial, Cancelled };

ReportResult ExportInventory(const CItem& root, const std::wstring& destination,
    const InventoryOptions& options = {}, CProgressDlg* progress = nullptr);
ReportResult ExportFilingList(std::vector<CItem*> roots, const std::wstring& scope, const std::wstring& filePath, CProgressDlg* progress, bool snapshot = false);
PhotoAuditCounts PreviewPhotoAudit(const CItem& root, const PhotoAuditOptions& options, CProgressDlg* progress);
ReportResult ExportPhotoAudit(const CItem& root, const std::wstring& destination,
    const PhotoAuditOptions& options, CProgressDlg* progress);
}
