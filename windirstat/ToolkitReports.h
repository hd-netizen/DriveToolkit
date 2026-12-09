// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <vector>

class CItem;
class CProgressDlg;

namespace DriveToolkit
{
struct InventoryOptions
{
    unsigned rowsPerPart = 250000;
    bool redactPaths = false;
};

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

enum class ReportResult { Complete, Partial, Cancelled };

ReportResult ExportInventory(const CItem& root, const std::wstring& destination,
    const InventoryOptions& options = {}, CProgressDlg* progress = nullptr);
ReportResult ExportFilingList(std::vector<CItem*> roots, const std::wstring& scope, const std::wstring& filePath, CProgressDlg* progress);
PhotoAuditCounts PreviewPhotoAudit(const CItem& root, const PhotoAuditOptions& options, CProgressDlg* progress);
ReportResult ExportPhotoAudit(const CItem& root, const std::wstring& destination,
    const PhotoAuditOptions& options, CProgressDlg* progress);
}
