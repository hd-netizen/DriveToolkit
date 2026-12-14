// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "CsvLoader.h"
#include <shlobj.h>
#include <map>
#include "FileTreeView.h"
#include "FileTopControl.h"
#include "FileSearchControl.h"
#include "FilePermsControl.h"
#include "FinderBasic.h"
#include "FinderMtp.h"
#include "FinderRemote.h"
#include "FinderNtfs.h"
#include "FinderWsl.h"
#include "SearchDlg.h"
#include "ProgressDlg.h"
#include "Filtering.h"
#include "ToolkitReports.h"
#include "TransferFiles.h"
#include <random>
#include <stdexcept>

static std::optional<std::wstring> ChooseReportPath(const CDialog::FilePickerMode mode, bool snapshot)
{
    if (snapshot)
        return CDialog::PickFile(mode,
            L"Saved scan (*.tsv)|*.tsv|Legacy scan (*.txt)|*.txt|CSV inventory (*.csv)|*.csv|JSON inventory (*.json)|*.json||",
            nullptr, L"tsv");
    return CDialog::PickFile(mode,
        std::format(L"{} (*.csv;*.json)|*.csv;*.json|{} (*.*)|*.*||",
        Localization::Lookup(IDS_FILE_FILTER), Localization::Lookup(IDS_ALL_FILES)));
}
void CWinDirStatModel::OnUpdateCentralHandler(CCmdUI* pCmdUI)
{
    struct commandFilter
    {
        bool allowNone = false; // allow display when nothing is selected
        bool allowMany = false; // allow display when multiple items are selected
        bool allowEarly = false; // allow display before processing is finished
        LOGICAL_FOCUS focus = LF_NONE; // restrict which views support this selection
        ITEMTYPE typesAllow = ITF_ANY; // only display if these types are allowed (bitmask)
        bool (*extra)(CItem*) = nullptr; // extra checks
    };

    // special conditions
    static auto model = this;
    static bool (*isZoomed)(CItem*) = [](CItem*) { return Get()->IsZoomed(); };
    static bool (*canZoomIn)(CItem*) = [](CItem* i) { return i != nullptr && (i = i->IsLeaf() ? i->GetParent() : i) != nullptr && i != model->GetZoomItem() && i->TmiGetSize() > 0; };
    static bool (*canZoomOut)(CItem*) = [](CItem*) { return model->GetZoomItem() != model->GetRootItem(); };
    static bool (*parentNotNull)(CItem*) = [](CItem* i) { return i != nullptr && i->GetParent() != nullptr; };
    static bool (*reselectAvail)(CItem*) = [](CItem*) { return model->IsReselectChildAvailable(); };

    static bool (*isRefreshable)(CItem*) = [](CItem* item)
    {
        if (item != nullptr && item->IsTypeOrFlag(ITF_REMOTE)) return !item->IsTypeOrFlag(IT_FILE);
        return item != nullptr && (!item->IsTypeOrFlag(ITF_MTP) ||
            (item->HasShellIdentity() && !item->IsTypeOrFlag(IT_FILE)));
    };
    static bool (*isResumable)(CItem*) = [](CItem*) { return CMainFrame::Get()->IsScanSuspended(); };
    static bool (*isSuspendable)(CItem*) = [](CItem*) { return model->HasRootItem() && !model->IsRootDone() && !CMainFrame::Get()->IsScanSuspended(); };
    static bool (*isStoppable)(CItem*) = [](CItem*) { return model->HasRootItem() && !model->IsRootDone(); };
    static bool (*hasShellIdentity)(CItem* item) = [](CItem* item) { return item != nullptr && item->HasShellIdentity(); };
    static bool (*isDupeTabVisible)(CItem*) = [](CItem*)
    {
        return CMainFrame::Get()->GetFileTabbedView()->IsTabVisible(FileTab::Duplicates);
    };
    static bool (*isPermsTabVisible)(CItem*) = [](CItem*)
    {
        return CMainFrame::Get()->GetFileTabbedView()->IsTabVisible(FileTab::Permissions);
    };
    static bool (*isDriveOrDirOrFile)(CItem*) = [](CItem* i) { return i != nullptr && i->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY, IT_FILE); };
    static constexpr ITEMTYPE shellTypes = IT_MYCOMPUTER | IT_DRIVE | IT_DIRECTORY | IT_FILE;

    // Map each command to its selection rules and shell or filesystem capability requirements.
    static std::unordered_map<UINT, const commandFilter> filters
    {
        // ID                           none   many   early  focus        types
        { ID_COMPUTE_HASH,            { false, false, true,  LF_NONE,     IT_FILE, hasShellIdentity } },
        { ID_EDIT_COPY_CLIPBOARD,     { false, true,  true,  LF_NONE,     IT_DRIVE | IT_DIRECTORY | IT_FILE } },
        { ID_FILTER,                  { true,  true,  true,  LF_NONE,     ITF_ANY } },
        { ID_FILTER_EXCLUDE_ITEM,     { false, true,  false, LF_NONE,     ITF_ANY, isDriveOrDirOrFile } },
        { ID_POPUP_CANCEL,            { true,  true,  true,  LF_NONE,     ITF_ANY } },
        { ID_REFRESH_ALL,             { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_REFRESH_SELECTED,        { false, true,  false, LF_NONE,     shellTypes, isRefreshable } },
        { ID_SAVE_DUPLICATES,         { true,  true,  false, LF_NONE,     ITF_ANY, isDupeTabVisible } },
        { ID_SAVE_PERMISSIONS,        { true,  true,  false, LF_NONE,     ITF_ANY, isPermsTabVisible } },
        { ID_SAVE_RESULTS,            { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_SCAN_RESUME,             { true,  true,  true,  LF_NONE,     ITF_ANY, isResumable } },
        { ID_SCAN_STOP,               { true,  true,  true,  LF_NONE,     ITF_ANY, isStoppable } },
        { ID_SCAN_SUSPEND,            { true,  true,  true,  LF_NONE,     ITF_ANY, isSuspendable } },
        { ID_SEARCH,                  { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_TREEMAP_RESELECT_CHILD,  { true,  true,  false, LF_FILETREE, ITF_ANY, reselectAvail } },
        { ID_TREEMAP_SELECT_PARENT,   { false, false, false, LF_FILETREE, ITF_ANY, parentNotNull } },
        { ID_TREEMAP_ZOOMRESET,       { true,  true,  false, LF_FILETREE, ITF_ANY, isZoomed } },
        { ID_TREEMAP_ZOOMIN,          { false, false, false, LF_FILETREE, IT_MYCOMPUTER | IT_DRIVE | IT_DIRECTORY | IT_FILE, canZoomIn } },
        { ID_TREEMAP_ZOOMOUT,         { true,  true,  false, LF_FILETREE, ITF_ANY, canZoomOut } },
        { ID_VIEW_SHOWFREESPACE,      { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_VIEW_SHOWUNKNOWN,        { true,  true,  false, LF_NONE,     ITF_ANY } }
    };

    const auto it = filters.find(pCmdUI->m_nID);
    if (it == filters.end())
    {
        assert(false);
        return;
    }

    const auto& [allowNone, allowMany, allowEarly, focus, typesAllow, extra] = it->second;
    bool allow = focus == LF_NONE || (CMainFrame::Get()->GetLogicalFocus() & focus) > 0;
    allow &= allowEarly || IsScanSettled();
    if (!allow) { pCmdUI->Enable(false); return; }

    const auto items = !allowNone || extra != nullptr ?
        GetSelectedItemsView() : std::span<CItem* const>{};
    allow &= allowNone || !items.empty();

    // File tree commands count rows, so a <Files> row counts once however many files it lists
    allow &= allowMany || (focus == LF_FILETREE ? CFileTreeControl::Get()->GetSelectedCount() : items.size()) <= 1;
    if (items.empty() && extra != nullptr) allow &= extra(nullptr);
    for (const auto& item : items)
    {
        if (!allow) break;
        allow &= typesAllow == ITF_ANY || (!item->IsTypeOrFlag(ITF_RESERVED) && item->IsTypeOrFlag(typesAllow));
        allow &= extra == nullptr || extra(item);
    }
    pCmdUI->Enable(allow);
}

void CWinDirStatModel::OnFilterExcludeItem()
{
    StopScanningEngine();
    const auto& selected = GetAllSelected();
    for (const auto* item : selected)
    {
        const bool isFile = item->IsTypeOrFlag(IT_FILE);
        std::wstring value = isFile ? item->GetName() : item->GetPath();

        // Regex filters must read the selected name literally.
        if (COptions::FilteringUseRegex)
            value = std::regex_replace(value, std::wregex(LR"([.^$|()\[\]{}*+?\\])"), LR"(\$&)");
        else value = EscapeGlobLiteral(value);
        std::wstring& current = isFile ?
            COptions::FilteringExcludeFiles.Obj() : COptions::FilteringExcludeDirs.Obj();
        if (!current.empty() && current.back() != L'\n') current += L"\r\n";
        current += value;
    }

    CFiltering::CompileFilters();
    RefreshItem(selected);
}

void CWinDirStatModel::OnRefreshSelected()
{
    // Optimize refresh selected when done on root item
    const auto& selected = GetAllSelected();
    if (selected.size() == 1 && selected.front() == GetRootItem() && !SearchListHasFocus()) OnRefreshAll();
    else RefreshItem(selected);
}

void CWinDirStatModel::OnRefreshAll()
{
    StartScan(Get()->GetScanPathSpec());
}

void CWinDirStatModel::OnSaveReport(const UINT commandId) const
{
    const auto path = ChooseReportPath(CDialog::FilePickerMode::Save, commandId == ID_SAVE_RESULTS);
    if (!path) return;
    bool saved = false;
    CItem* recoveredSnapshot = nullptr;
    CProgressDlg(0, CProgressDlg::Flags::NoCancel, GetMainWindow(), [&](CProgressDlg* progress)
    {
        switch (commandId)
        {
            case ID_SAVE_RESULTS:
                saved = SaveResults(*path, GetRootItem(),progress);
                if (saved && !IsLoadedInventory()) recoveredSnapshot = LoadResults(*path,progress);
                break;
            case ID_SAVE_DUPLICATES: saved = SaveDuplicates(*path, CFileDupeControl::Get()->GetRootItem()); break;
            case ID_SAVE_PERMISSIONS: saved = SavePermissions(*path, CFilePermsControl::Get()->GetPermItems()); break;
        }
    }).ShowModal();
    if (recoveredSnapshot) Get()->OpenLoadedScan(recoveredSnapshot,*path);
    if (!saved)
        ShowMessageBox(GetMainWindowHandle(), L"The report could not be saved. Choose a new filename in a writable folder.",
            L"DriveToolkit", MB_OK | MB_ICONERROR);
}

namespace
{
std::optional<std::uint64_t> ParseReportNumber(std::wstring_view input)
{
    if (input.empty()) return std::nullopt;
    std::uint64_t value = 0;
    for (const wchar_t c : input)
    {
        if (c < L'0' || c > L'9') return std::nullopt;
        const auto digit = static_cast<unsigned>(c - L'0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) return std::nullopt;
        value = value * 10 + digit;
    }
    return value;
}

class ToolkitReportDialog final : public CDialog
{
public:
    ToolkitReportDialog(WindowRef parent, bool audit, std::wstring scope = {})
        : CDialog(audit ? IDD_TOOLKIT_PHOTO_AUDIT : IDD_TOOLKIT_INVENTORY, parent),
          m_audit(audit), m_scope(std::move(scope))
    {
    }

    DriveToolkit::InventoryOptions inventory;
    DriveToolkit::PhotoAuditOptions photo;

protected:
    bool OnInitDialog() override
    {
        DarkMode::AdjustControls(Handle());
        GetDlgItem(IDC_TOOLKIT_PARAMETER).SetText(std::to_wstring(m_audit ? photo.percentage : inventory.rowsPerPart));
        if (m_audit) GetDlgItem(IDC_CAPTION).SetText(m_scope);
        return CDialog::OnInitDialog();
    }

    void OnOK() override
    {
        const auto number = ParseReportNumber(GetDlgItem(IDC_TOOLKIT_PARAMETER).GetText());
        const unsigned max = m_audit ? 100 : 10000000;
        if (!number || *number == 0 || *number > max)
        {
            ShowMessageBox(Handle(), std::format(L"Enter a whole number from 1 to {}.", max), L"DriveToolkit", MB_ICONWARNING);
            return;
        }

        if (m_audit)
        {
            const auto text = GetDlgItem(IDC_TOOLKIT_SEED).GetText();
            if (text.empty())
            {
                std::random_device random;
                photo.seed = (static_cast<std::uint64_t>(random()) << 32) | random();
            }
            else
            {
                const auto seed = ParseReportNumber(text);
                if (!seed)
                {
                    ShowMessageBox(Handle(), L"Enter a seed from 0 to 18446744073709551615.", L"DriveToolkit", MB_ICONWARNING);
                    return;
                }
                photo.seed = *seed;
            }
            photo.percentage = static_cast<unsigned>(*number);
        }
        else
        {
            inventory.rowsPerPart = static_cast<unsigned>(*number);
            inventory.redactPaths = IsDlgButtonChecked(Handle(), IDC_TOOLKIT_REDACT) == BST_CHECKED;
        }
        CDialog::OnOK();
    }

private:
    bool m_audit;
    std::wstring m_scope;
};

std::wstring NewReportPath(std::wstring_view parent, std::wstring_view prefix)
{
    SYSTEMTIME time{};
    GetSystemTime(&time);
    const auto name = std::format(L"DriveToolkit-{}-{:04}{:02}{:02}-{:02}{:02}{:02}-{:03}Z", prefix,
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
    return (std::filesystem::path(parent) / name).wstring();
}

void ShowReportResult(DriveToolkit::ReportResult result, const std::wstring& path, const std::wstring& error)
{
    if (!error.empty())
        ShowMessageBox(GetMainWindowHandle(),
            std::format(L"The report could not be completed. Check the destination and available space.\n\n{}\n{}", path, error),
            L"DriveToolkit", MB_ICONERROR | MB_OK);
    else if (result == DriveToolkit::ReportResult::Cancelled)
        ShowMessageBox(GetMainWindowHandle(), L"Report cancelled. Any files in the output folder are incomplete.",
            L"DriveToolkit", MB_ICONINFORMATION | MB_OK);
    else
        ShowMessageBox(GetMainWindowHandle(),
            std::format(L"Report written to:\n{}{}", path, result == DriveToolkit::ReportResult::Partial ?
                L"\n\nReview Summary.txt and Scan_Errors.txt for scan limitations." : L""),
            L"DriveToolkit", MB_ICONINFORMATION | MB_OK);
}
}

void CWinDirStatModel::OnUpdateToolkitReport(CCmdUI* cmd) const
{
    cmd->Enable(IsScanSettled());
}

void CWinDirStatModel::OnExportInventory() const
{
    if (!IsScanSettled()) return;
    ToolkitReportDialog dialog(GetMainWindow(), false);
    if (dialog.ShowModal() != IDOK) return;
    const auto parent = CDialog::PickFolder(GetMainWindow());
    if (!parent) return;

    const auto path = NewReportPath(*parent, L"Inventory");
    const auto* root = GetRootItem();
    auto result = DriveToolkit::ReportResult::Cancelled;
    std::wstring error;
    CProgressDlg(root->GetItemsCount() + 1, CProgressDlg::Flags::None, GetMainWindow(), [&](auto* progress)
    {
        try { result = DriveToolkit::ExportInventory(*root, path, dialog.inventory, progress); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    }).ShowModal();
    ShowReportResult(result, path, error);
}

void CWinDirStatModel::OnPhotoAudit()
{
    if (!IsScanSettled()) return;
    const auto items = GetSelectedItemsView();
    const auto* root = GetRootItem();
    if (items.size() == 1 && items.front()->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY))
        root = items.front();
    RunPhotoAudit(*root);
}

void CWinDirStatModel::RunPhotoAudit(const CItem& auditRoot)
{
    if (!IsScanSettled()) return;
    const auto* root = &auditRoot;
    const auto scope = root->IsTypeOrFlag(IT_MYCOMPUTER) ? L"All scanned drives and folders" : root->GetPath();
    ToolkitReportDialog dialog(GetMainWindow(), true, scope);
    if (dialog.ShowModal() != IDOK) return;

    DriveToolkit::PhotoAuditCounts counts;
    std::wstring error;
    CProgressDlg preview(root->GetFoldersCount() + 1, CProgressDlg::Flags::None, GetMainWindow(), [&](auto* progress)
    {
        try { counts = DriveToolkit::PreviewPhotoAudit(*root, dialog.photo, progress); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    preview.ShowModal();
    if (!error.empty())
    {
        ShowMessageBox(GetMainWindowHandle(), error, L"Photo Audit Sampling", MB_ICONERROR | MB_OK);
        return;
    }
    if (preview.WasCancelled()) return;
    if (counts.selected == 0)
    {
        ShowMessageBox(GetMainWindowHandle(), L"No scanned folder in this scope contains two eligible JPEGs.",
            L"Photo Audit Sampling", MB_ICONINFORMATION | MB_OK);
        return;
    }
    const auto message = std::format(
        L"Scope: {}\nEligible JPEGs: {}\nSingleton folders skipped: {}\nSample size: {}\nSeed: {}\n"
        L"\nChoose a destination for the population and sample registers?",
        scope, counts.eligible, counts.singletonFolders, counts.selected, dialog.photo.seed);
    if (ShowMessageBox(GetMainWindowHandle(), message, L"Photo Audit Sampling", MB_ICONQUESTION | MB_YESNO) != IDYES)
        return;
    const auto parent = CDialog::PickFolder(GetMainWindow());
    if (!parent) return;
    const auto path = NewReportPath(*parent, L"PhotoAudit");
    auto result = DriveToolkit::ReportResult::Cancelled;
    CProgressDlg(root->GetFoldersCount() + 1, CProgressDlg::Flags::None, GetMainWindow(), [&](auto* progress)
    {
        try { result = DriveToolkit::ExportPhotoAudit(*root, path, dialog.photo, progress); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    }).ShowModal();
    ShowReportResult(result, path, error);
}

void CWinDirStatModel::OnLoadResults()
{
    // Request the file path from the user
    const auto path = ChooseReportPath(CDialog::FilePickerMode::Open, true);
    if (!path) return;

    CItem* newroot = nullptr;
    CProgressDlg(0, CProgressDlg::Flags::NoCancel, GetMainWindow(), [&](CProgressDlg* progress)
    { newroot = LoadResults(*path,progress); }).ShowModal();
    if (!newroot)
    {
        ShowMessageBox(GetMainWindowHandle(), L"DriveToolkit could not open this inventory. Choose a saved CSV, JSON or scan TSV file.",
            L"Open inventory", MB_OK | MB_ICONERROR);
        return;
    }

    Get()->OpenLoadedScan(newroot, *path);
}

void CWinDirStatModel::AutoSaveInventory()
{
    if (!IsScanSettled() || m_loadedInventory || m_saveAttempted || !GetRootItem()) return;
    m_saveAttempted = true;
    PWSTR downloads = nullptr;
    bool saved = false;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_CREATE, nullptr, &downloads)))
    {
        const std::filesystem::path folder(downloads);
        CoTaskMemFree(downloads);
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const auto path = folder / std::format(L"DriveToolkit_Scan_{:04}{:02}{:02}_{:02}{:02}{:02}_{:03}.tsv",
            now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
        CItem* loaded = nullptr;
        CProgressDlg(0, CProgressDlg::Flags::NoCancel, GetMainWindow(), [&](CProgressDlg* progress)
        {
            saved = SaveResults(path.native(), GetRootItem(),progress);
            if (saved) loaded = LoadResults(path.native(),progress);
        }).ShowModal();
        if (loaded) { OpenLoadedScan(loaded, path.native()); return; }
    }
    ShowMessageBox(GetMainWindowHandle(), L"Could not save and reopen the scan in Downloads. Use Save scan to choose a location.",
        L"Save inventory", MB_OK | MB_ICONERROR);
}

void CWinDirStatModel::VerifyInventory()
{
    const auto* newroot = GetRootItem();
    if (!IsScanSettled() || !newroot || m_snapshotPath.empty()) return;
    size_t checked = 0, changed = 0, added = 0, unavailable = 0;
    CProgressDlg verification(0, CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* progress)
    {
        std::vector<const CItem*> pending{newroot};
        while (!pending.empty() && !progress->IsCancelled())
        {
            const auto* folder = pending.back();
            pending.pop_back();
            if (folder->IsTypeOrFlag(IT_MYCOMPUTER)) { pending.append_range(folder->GetChildren()); continue; }
            if (!folder->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE) || !folder->SupportsFilesystemApis()) continue;
            const auto path = std::filesystem::path(folder->GetPathLong());
            const auto attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) { ++unavailable; continue; }
            std::map<std::wstring,const CItem*> expected;
            for (const auto* item : folder->GetChildren())
                if (item->IsTypeOrFlag(IT_FILE, IT_DIRECTORY)) expected.emplace(item->GetName(),item);
            WIN32_FIND_DATAW data{};
            const auto find = FindFirstFileW((path / L"*").c_str(), &data);
            if (find == INVALID_HANDLE_VALUE)
            {
                if (GetLastError() == ERROR_FILE_NOT_FOUND) changed += expected.size();
                else ++unavailable;
                continue;
            }
            do
            {
                if (progress->IsCancelled()) break;
                if (wcscmp(data.cFileName,L".") == 0 || wcscmp(data.cFileName,L"..") == 0) continue;
                const auto it = expected.find(data.cFileName);
                if (it == expected.end()) { ++added; continue; }
                const auto* item = it->second;
                expected.erase(it);
                ++checked;
                const bool directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (directory != item->IsTypeOrFlag(IT_DIRECTORY)) { ++changed; continue; }
                if (directory) pending.push_back(item);
                else if (((static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow) != item->GetSizeLogical() ||
                    std::bit_cast<ULONGLONG>(data.ftLastWriteTime)/10000000 != std::bit_cast<ULONGLONG>(item->GetLastChange())/10000000) ++changed;
            } while (FindNextFileW(find,&data));
            if (GetLastError() != ERROR_NO_MORE_FILES) ++unavailable;
            else changed += expected.size();
            FindClose(find);
        }
    });
    verification.ShowModal();
    if (verification.WasCancelled()) return;
    const auto text = std::format(L"{} entries checked. {} changed or missing. {} on disk but absent from the scan. "
        L"{} folders inaccessible or skipped.\n\nScan the source again and save an updated inventory?",
        checked, changed, added, unavailable);
    if (ShowMessageBox(GetMainWindowHandle(), text, L"Saved inventory",
        MB_YESNO | MB_DEFBUTTON2 | (changed || added || unavailable ? MB_ICONWARNING : MB_ICONINFORMATION)) == IDYES)
        OnRefreshAll();
}

void CWinDirStatModel::OnEditCopy()
{
    // create concatenated paths
    std::wstring paths;
    for (const auto & item : GetAllSelected())
    {
        if (!paths.empty()) paths += L"\r\n";
        paths += item->GetPath();
    }

    if (!CMainFrame::Get()->CopyTextToClipboard(paths)) DisplayError(TranslateError());
}

void CWinDirStatModel::OnUpdateViewSpaceItem(CCmdUI* pCmdUI)
{
    OnUpdateCentralHandler(pCmdUI);
    pCmdUI->SetCheck(pCmdUI->m_nID == ID_VIEW_SHOWFREESPACE ? COptions::ShowFreeSpace : COptions::ShowUnknown);
}

void CWinDirStatModel::OnViewSpaceItem(const UINT commandId)
{
    const bool freeSpace = commandId == ID_VIEW_SHOWFREESPACE;
    auto& visible = freeSpace ? COptions::ShowFreeSpace : COptions::ShowUnknown;
    const ITEMTYPE type = freeSpace ? IT_FREESPACE : IT_UNKNOWN;
    for (CItem* root : GetRootItem()->GetSpaceItems())
    {
        if (!visible) root->CreateSpaceItem(type);
        else if (auto child = root->FindChildByType(type))
        {
            if (GetZoomItem() == child) m_zoomItem = root;
            root->RemoveSpaceItem(child);
        }
    }

    // Recalculate totals and refresh the graph with the new setting.
    visible = !visible;
    StartScanningEngine({});
}

void CWinDirStatModel::OnTreeMapZoomIn()
{
    // A <Files> row zooms to its folder, as its files do
    auto* item = CFileTreeControl::Get()->GetFirstSelectedItem<CItem>();
    if (item != nullptr && !item->IsTypeOrFlag(IT_FILES_NODE)) item = item->GetLinkedItem();
    if (item != nullptr)
    {
        SetZoomItem(item->IsRootItem() ? GetRootItem() :
            item->IsTypeOrFlag(IT_FILE, IT_FILES_NODE) ? item->GetParent() : item);
        if (!CMainFrame::Get()->IsVisualizationShown())
            CMainFrame::Get()->RestoreVisualizationPane(true);
    }
}

void CWinDirStatModel::OnTreeMapZoomOut()
{
    const CItem* zoomItem = GetZoomItem();
    if (zoomItem != nullptr && zoomItem->GetParent() != nullptr)
    {
        SetZoomItem(zoomItem->GetParent());
        if (!CMainFrame::Get()->IsVisualizationShown())
            CMainFrame::Get()->RestoreVisualizationPane(true);
    }
}

void CWinDirStatModel::OnTreeMapZoomReset()
{
    if (IsZoomed())
    {
        SetZoomItem(GetRootItem());
    }
}

void CWinDirStatModel::OnSearch()
{
    SearchDlg search;
    search.ShowModal();
}

void CWinDirStatModel::OnTreeMapSelectParent()
{
    // A <Files> row selects its folder and is the child to reselect
    auto* item = CFileTreeControl::Get()->GetFirstSelectedItem<CItem>();
    if (item != nullptr && !item->IsTypeOrFlag(IT_FILES_NODE)) item = item->GetLinkedItem();
    if (item == nullptr || item->GetParent() == nullptr) return;

    PushReselectChild(item);
    CFileTreeControl::Get()->SelectItem(item->GetParent(), true, true, true);
    NotifyPanes(MODEL_CHANGE_SELECTION_REFRESH);
}

void CWinDirStatModel::OnTreeMapReselectChild()
{
    const CItem* item = PopReselectChild();
    if (item == nullptr) return;

    CFileTreeControl::Get()->ExpandPathToItem(item); // ensure item is visible before selecting
    CFileTreeControl::Get()->SelectItem(item, true, true, true);
    NotifyPanes(MODEL_CHANGE_SELECTION_REFRESH);
}

void CWinDirStatModel::OnComputeHash()
{
    // Compute the hashes in a worker thread
    std::wstring hashResult;
    CItem* const item = GetAllSelected().front();
    const ULONGLONG logicalSize = item->GetSizeLogical();
    const ULONGLONG totalBlocks = logicalSize / wds::Mi + (logicalSize % wds::Mi != 0);
    CProgressDlg(totalBlocks, CProgressDlg::Flags::PercentageOnly, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        hashResult = ComputeFileHashes(item, pdlg);
    }).ShowModal();

    if (!hashResult.empty())
    {
        // Display result in message box
        CMessageBoxDlg dlg(hashResult, wds::strWinDirStat, MB_OK | MB_ICONINFORMATION);
        dlg.SetWidthAuto();
        dlg.ShowModal();
    }
}

void CWinDirStatModel::OnScanSuspend()
{
    // Wait for system to fully shut down
    for (auto& queue : m_queues | std::views::values)
        CWinApp::RunTaskWithUiUpdates([&queue] { queue.SuspendExecution(); });

    // Freeze the shared item clock only after every scan worker is idle.
    CItem::SuspendScanClock();

    // Mark as suspended
    if (CMainFrame::Get() != nullptr)
        CMainFrame::Get()->SuspendState(true);
}

void CWinDirStatModel::OnScanResume()
{
    // Resume the shared clock before allowing any scan worker to continue.
    CItem::ResumeScanClock();

    for (auto& queue : m_queues | std::views::values)
        queue.ResumeExecution();

    if (CMainFrame::Get() != nullptr)
        CMainFrame::Get()->SuspendState(false);
}

void CWinDirStatModel::OnScanStop()
{
    StopScanningEngine(Stop);
}

void CWinDirStatModel::StopScanningEngine(StopReason stopReason)
{
    // Cancel pending and active work before joining the coordinator.
    for (auto& queue : m_queues | std::views::values)
        CWinApp::RunTaskWithUiUpdates([&queue, &stopReason] { queue.CancelExecution(stopReason); });

    // Wait for wrapper thread to complete
    if (m_thread.joinable())
    {
        CWaitCursor waitCursor;
        CWinApp::RunTaskWithUiUpdates([this] { m_thread.join(); });
        m_thread = {};
        m_queues.clear();
    }

    // Resume the shared clock if a scan is stopped or replaced while suspended.
    CItem::ResumeScanClock();
}

void CWinDirStatModel::StartScanningEngine(std::vector<CItem*> items)
{
    // Stop any previous executions; a request to open virtual disks belongs to this scan alone
    CWaitCursor wc;
    StopScanningEngine();

    // Watcher entries are detached snapshots; refresh the matching scan item or its nearest scanned ancestor.
    if (!HasRootItem()) return;
    for (auto*& item : items)
        if (item != nullptr && item != GetRootItem() && item->GetParent() == nullptr)
            item = GetRootItem()->FindItemByPath(item->GetPath(), true);
    std::erase(items, nullptr);

    // Resolve hardlink references before their derived snapshot can be discarded.
    for (auto*& item : items)
        if (item != nullptr && item->IsTypeOrFlag(IT_HLINKS_FILE)) item = item->GetLinkedItem();

    // Native WSL metadata comes from the containing folder; changing engines must replace the whole tree's identities.
    for (auto*& item : items)
    {
        if (item == nullptr || !item->IsTypeOrFlag(ITF_WSL)) continue;
        CItem* const root = item->GetEnumRoot();
        const bool native = COptions::UseFastScanEngine || !root->IsScanRoot();
        if (native != (root->GetIndex() != 0)) item = root;
        else if (item->IsTypeOrFlag(IT_FILE)) item = item->GetParent();
    }
    std::erase_if(items, [](const CItem* item)
    {
        return item != nullptr && item->IsTypeOrFlag(IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX);
    });
    std::unordered_set<const CItem*> missingRemote;
    if (!FinderRemote::PrepareRefresh(items, missingRemote)) return;

    // Address conflicts with currently zoomed/selected items
    const auto zoomItem = GetZoomItem();
    for (const auto item : items)
    {
        // Abort if bad entry detected
        if (item == nullptr)
        {
            return;
        }

        // Bring the zoom out if it would be invalidated
        if (item->IsAncestorOf(zoomItem))
        {
            SetZoomItem(item);
        }
    }

    // Clear any reselection options since they may be invalidated
    ClearReselectChildStack();

    // Do not attempt to update visualizations while scanning
    CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(true);

    // Prune descendants: if both an ancestor and a descendant are in the list,
    // remove any descendant since it will be rescanned as part of the ancestor scan
    CItem::PruneNested(items);

    // If scanning drive(s) just rescan the child nodes
    if (items.size() == 1 && items.front()->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        items.front()->ResetScanStartTime();
        items = items.front()->GetChildren();
    }

    const std::unordered_set<CItem*> selectedItems(std::from_range, GetAllSelected());
    std::unordered_set<CItem*> affectedWslRoots;
    for (CItem* item : items)
        if (item->IsTypeOrFlag(ITF_WSL) && !item->IsWslRoot()) affectedWslRoots.insert(item->GetEnumRoot());
    std::unordered_set<CItem*> doneItems;
    for (auto* item : items)
        if (item->IsDone()) doneItems.insert(item);
    for (CItem* root : affectedWslRoots) root->AdjustWslHardlinks(true);

    // Paint scan feedback before pruning results and keep it visible through final sorting.
    if (!items.empty())
    {
        GetRootItem()->UpwardSetUndone();
        CMainFrame::Get()->UpdateProgress();
        CMainFrame::Get()->RedrawWindow(RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    }

    auto* searchRoot = CFileSearchControl::Get()->GetRootItem();
    searchRoot->SetTotalsPending(true);
    if (!items.empty()) searchRoot->SetLimitExceeded(true);

    // Hardlink results are a derived snapshot and cannot outlive mutations to their target drive.
    std::unordered_set<CItem*> affectedDrives;
    for (auto* item : items)
        if (CItem* drive = item->GetParentDrive(); drive != nullptr) affectedDrives.insert(drive);
    for (auto* drive : affectedDrives)
    {
        if (const CItem* hardlinks = drive->FindHardlinksItem();
            hardlinks != nullptr && hardlinks->IsAncestorOf(GetZoomItem())) SetZoomItem(drive);
        drive->RemoveHardlinksItem();
    }

    // Remove items in UI thread so we do not conflict with the timer updates
    CFileDupeControl::Get()->RemoveItems(items);
    CFileTopControl::Get()->UpdateItems(items);
    CFileSearchControl::Get()->RemoveItems(items);

    using VisualInfo = struct { bool wasExpanded; bool isSelected; };
    std::unordered_map<CItem*, VisualInfo> visualInfo;

    // Both pruning and enumeration use the same filter cutoffs for this refresh.
    CFiltering::CompileFilters();

    // Volume details do not change during one refresh, so the lookups below share them per volume
    std::unordered_map<const CItem*, FinderBasicContext> volumeContexts;
    const auto volumeContext = [&](const CItem* item)
    {
        const CItem* volumeRoot = item->GetVolumeRoot();
        return &volumeContexts.try_emplace(volumeRoot, volumeRoot->GetPath()).first->second;
    };

    // Listing a folder once is cheaper than looking up many of its refreshed items one by one; each listing maps
    // the upper-cased names of those items to the first name on disk that upper-cases the same
    constexpr size_t listingRatio = 20;
    const auto fold = [](const std::wstring_view name)
    {
        std::wstring folded(name);
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, name.data(), static_cast<int>(name.size()),
            folded.data(), static_cast<int>(folded.size()), nullptr, nullptr, 0) == 0) folded.clear();
        return folded;
    };
    struct ListedEntry { std::wstring name; bool included = true; };
    std::unordered_map<const CItem*, std::unordered_map<std::wstring, ListedEntry>> listings;
    const auto includeFile = [](const FinderBasic& finder)
    {
        return !CFiltering::IsFilterActive() || finder.IsDirectory() || !CFiltering::IsFilteredOut(
            finder.GetFileName(), CFiltering::IncludeDirsRegex.empty() ? std::wstring() : finder.GetFilePath(),
            finder.GetFileSizeLogical(), finder.GetLastWriteTime());
    };
    for (CItem* item : items)
    {
        const CItem* parent = item->GetParent();
        if (!doneItems.contains(item) || parent == nullptr || parent->IsTypeOrFlag(IT_MYCOMPUTER) ||
            !item->IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE) || item->IsTypeOrFlag(ITF_REMOTE, ITF_MTP) ||
            item->IsWslRoot()) continue;
        if (std::wstring folded = fold(item->GetNameView()); !folded.empty())
            listings[parent].try_emplace(std::move(folded));
    }
    std::erase_if(listings, [&](auto& listing)
    {
        // The disk may hold far more entries than the model shows, so a listing stops where single lookups
        // would have been cheaper; an incomplete listing leaves its items to the single lookups
        auto& [parent, names] = listing;
        const size_t limit = names.size() * listingRatio;
        if (limit < parent->GetChildren().size()) return true;

        FinderBasic finder(volumeContext(parent));
        bool found = finder.FindFile(parent->GetPath());
        for (size_t entries = 0; found && entries < limit; found = finder.FindNext(), ++entries)
        {
            const std::wstring folded = fold(finder.GetFileName());
            if (folded.empty()) return true;
            if (const auto name = names.find(folded); name != names.end() && name->second.name.empty())
                name->second = { std::wstring(finder.GetFileName()), includeFile(finder) };
        }
        return found || finder.GetResult().outcome != ScanOutcome::Complete;
    });
    const auto keepItem = [&](const CItem* item)
    {
        if (missingRemote.contains(item)) return false;
        // Virtual items and folders use model paths. Files are filtered using this refresh's size and timestamp.
        if ((!item->IsTypeOrFlag(IT_FILE) || !item->SupportsFilesystemApis()) && CFiltering::IsFilteredOut(item))
            return false;
        if (item->IsTypeOrFlag(ITF_REMOTE) || item->IsWslRoot() || !item->IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE))
            return true;
        if (item->IsTypeOrFlag(ITF_MTP)) return FinderMtp::DoesFileExist(item);

        // A drive root has no entry of its own to look up, so open the root and keep it unless it is gone.
        if (item->IsTypeOrFlag(IT_DRIVE))
        {
            FinderBasic root(volumeContext(item));
            return root.FindFile(item->GetPath()) || root.GetResult().outcome != ScanOutcome::Missing;
        }

        // A listing settles exact and missing names; a name found only in another case is looked up below
        if (const auto listing = listings.find(item->GetParent()); listing != listings.end())
        {
            if (const auto name = listing->second.find(fold(item->GetNameView())); name != listing->second.end())
            {
                if (name->second.name == item->GetNameView()) return name->second.included;
                if (name->second.name.empty()) return false;
            }
        }

        // Retain inaccessible filesystem items so enumeration can report their failure.
        FinderBasic finder(true, volumeContext(item));
        if (finder.FindFile(item->GetPath())) return includeFile(finder);
        return finder.GetResult().outcome != ScanOutcome::Missing;
    };

    // Vanished items are detached together after the loop
    std::unordered_set<CItem*> vanished;
    std::unordered_set<CItem*> recalcParents;
    for (auto item : std::vector(items))
    {
        // Record current visual arrangement to reapply afterward
        if (item->IsVisible())
        {
            visualInfo[item].isSelected = selectedItems.contains(item);
            visualInfo[item].wasExpanded = item->IsExpanded();
        }

        // Skip pruning if it is a new element
        if (!doneItems.contains(item)) continue;

        // Reconcile surviving local timestamps after enumeration, including changes to older times.
        if (item->SupportsFilesystemApis())
        {
            if (!item->IsLeaf()) recalcParents.insert(item);
            else if (auto* parent = item->GetParent(); parent != nullptr) recalcParents.insert(parent);
        }

        // Evaluate filters before removing the item's contribution to the tree.
        const bool retain = keepItem(item);
        item->ExtensionDataProcessChildren(true);
        item->UpwardSubtractSizePhysical(item->GetSizePhysicalRaw());
        item->UpwardSubtractSizeLogical(item->GetSizeLogical());
        item->UpwardSubtractCounts(item->GetFilesCount(), item->GetFoldersCount());
        item->RemoveAllChildren();
        item->UpwardSetUndone();

        // Child removal will collapse the item, so re-expand it
        if (const auto iter = visualInfo.find(item);
            iter != visualInfo.end() && item->IsVisible())
            item->SetExpanded(iter->second.wasExpanded);

        // Detach vanished or filtered items before launching the workers.
        if (!retain)
        {
            if (item->IsRootItem())
            {
                Get()->UnlinkRoot();
                // No worker is launched to release this scan's suspension.
                CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(false);
                return;
            }

            // Handle non-root item by removing from parent
            CItem* const parent = item->GetParent();
            if (GetZoomItem() == item) SetZoomItem(parent);
            // Direct multi-root branches are not included in the synthetic root's folder count.
            if (!parent->IsTypeOrFlag(IT_MYCOMPUTER))
            {
                const bool file = item->IsTypeOrFlag(IT_FILE);
                parent->UpwardSubtractCounts(file, !file);
            }
            visualInfo.erase(item);
            vanished.insert(item);
            recalcParents.erase(item);
            if (!item->IsTypeOrFlag(ITF_REMOTE)) recalcParents.insert(parent);
        }
    }

    // Remove vanished items from the list so we do not rescan them.
    std::erase_if(items, [&](CItem* item) { return vanished.contains(item); });
    CItem::RemoveChildren(vanished);
    InvalidateSelectionCache();

    std::unordered_map<const CItem*, FinderBasicContext> folderContexts;

    // Publish every queue before the coordinator starts so Stop and Suspend see a stable collection.
    for (const auto & item : items)
    {
        item->SetFlag(ITF_SCANERROR, true);
        item->SetScanResult({});

        // Skip any items we should not follow
        if (!item->IsTypeOrFlag(ITF_ROOTITEM) && !CDirStatApp::Get()->IsFollowingAllowed(item->GetReparseTag()))
        {
            item->SetScanResult({ ScanOutcome::Complete, {} });
            continue;
        }

        item->UpwardAddReadJobs(1);
        item->UpwardSetUndone();

        // Share a bounded worker pool for folder roots while keeping volume metadata separate.
        const CItem* volumeRoot = item->GetVolumeRoot();
        const std::wstring volumePath = volumeRoot->GetPath();
        const bool basicFolder = volumeRoot->IsTypeOrFlag(IT_DIRECTORY) && volumeRoot->SupportsFilesystemApis() &&
            !volumeRoot->IsTypeOrFlag(ITF_WSL);
        if (basicFolder) folderContexts.try_emplace(volumeRoot, volumePath);
        m_queues[basicFolder ? std::wstring() : volumePath].Push(item);
    }

    // Start the scan workers off the UI thread.
    m_thread = std::jthread([this, items, visualInfo, recalcParents = std::move(recalcParents),
        affectedWslRoots = std::move(affectedWslRoots),
        folderContexts = std::move(folderContexts)] () mutable
    {
        const std::vector<WslDistro> wslDisks;
        // Create subordinate threads if there is work to do
        std::unordered_map<std::wstring, FinderNtfsContext> queueContextNtfs;
        std::unordered_map<std::wstring, FinderBasicContext> queueContextBasic;
        std::unordered_map<std::wstring, FinderWslContext> queueContextWsl;
        for (auto& queue : m_queues)
        {
            queueContextNtfs.try_emplace(queue.first);
            queueContextBasic.try_emplace(queue.first, queue.first);
            queueContextWsl.try_emplace(queue.first);

            auto* queuePtr = &queue.second;
            auto* ntfsCtx = &queueContextNtfs[queue.first];
            auto* basicCtx = &queueContextBasic[queue.first];
            auto* wslCtx = &queueContextWsl[queue.first];
            const bool remote = StorageSource::IsPath(queue.first);
            // Workers on this queue share one connection and credential scope.
            const auto remoteSource = remote ? StorageSource::Open(queue.first) : nullptr;
            const unsigned int threads = remote ? std::clamp(COptions::ScanningThreads.Obj(), 1, 4) :
                FinderMtp::IsPath(queue.first) ? 1 : COptions::ScanningThreads.Obj();
            auto* contexts = queue.first.empty() ? &folderContexts : nullptr;
            auto* disks = &wslDisks;
            queue.second.StartThreads(threads, [queuePtr, ntfsCtx, basicCtx, wslCtx, contexts, remoteSource, disks]
            {
                CItem::ScanItems(queuePtr, *ntfsCtx, *basicCtx, *wslCtx, contexts, remoteSource, disks);
            });
        }

        // Ensure toolbar buttons reflect scanning status
        CMainFrame::Get()->InvokeInMessageThread([]
        {
            CDirStatApp::Get()->OnIdle(0);
            CMainFrame::Get()->Invalidate();
        });

        // Wait for all threads to run out of work
        StopReason stopReason = Default;
        for (auto& queue : m_queues | std::views::values)
            stopReason = static_cast<StopReason>(std::max(static_cast<int>(stopReason), queue.WaitForCompletion()));
        for (auto& queue : m_queues | std::views::values) queue.JoinThreads();
        queueContextNtfs.clear();
        queueContextWsl.clear();

        // If new scan or closing, complete scan UI cleanup before the old
        // tree is torn down.
        if (stopReason == Abort)
        {
            CMainFrame::Get()->InvokeInMessageThread([]
            {
                CMainFrame::Get()->SetProgressComplete();
                // Preserve the current layout. A replacement scan expands All Files
                // before aborting this worker and must remain expanded.
                CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(false);
            });
            return;
        }

        // Recalculate each refreshed folder after workers have supplied the final child timestamps.
        for (CItem* parent : recalcParents) parent->UpwardRecalcLastChange([&](const CItem* item)
        {
            const CItem* root = item->GetVolumeRoot();
            return &folderContexts.try_emplace(root, root->GetPath()).first->second;
        });

        // Account for virtual disk space that no WSL file uses
        CItem::UpdateWslDiskItems(items, std::move(affectedWslRoots), !wslDisks.empty());

        // Restore unknown and freespace items
        for (const auto& item : items)
        {
            if (!item->SupportsSpaceItems()) continue;

            if (COptions::ShowFreeSpace)
            {
                item->CreateSpaceItem(IT_FREESPACE);
            }
            if (COptions::ShowUnknown)
            {
                item->CreateSpaceItem(IT_UNKNOWN);
            }
        }

        // Handle hardlink counting for the drive
        auto drives = GetRootItem()->GetDriveItems();
        if (COptions::ProcessHardlinks) std::for_each(std::execution::par, drives.begin(), drives.end(), [](auto* drive)
        {
            // Existing snapshots belong to drives untouched by this scan.
            if (drive->FindHardlinksItem() != nullptr) return;
            drive->CreateHardlinksItem();
            drive->DoHardlinkAdjustment();
        });
        else std::for_each(std::execution::par, drives.begin(), drives.end(), [](auto* drive)
        {
            // Remove hardlink item if processing is disabled
            if (drive->FindHardlinksItem() != nullptr)
            {
                drive->RemoveHardlinksItem();
            }
        });
        // After hardlink adjustment GetProgressPos() holds the corrected scan-based size.
        // Resync the progress range to this value so position and range share exactly the
        // same calculation basis — they will converge to 100%, not drop to 99%.
        // Using GetProgressRange() (GetFreeDiskSpace) here would still be a mismatch.
        {
            const ULONGLONG correctedRange = GetRootItem()->GetProgressPos();
            CMainFrame::Get()->InvokeInMessageThread([correctedRange]
            {
                CMainFrame::Get()->UpdateProgressRange(correctedRange);
            });
        }

        // Recompute ancestor completeness after branch refreshes without hiding untouched failures.
        CItem::ReconcileScanResults(GetRootItem(), stopReason == Stop);
        constexpr size_t maxReported = 10;
        std::wstring scanErrors;
        std::unordered_set<std::wstring> reported;
        std::vector<CItem*> pending = items.empty() ? std::vector{ GetRootItem() } : items;
        while (!pending.empty() && reported.size() <= maxReported)
        {
            auto* item = pending.back(); pending.pop_back();
            const auto& result = item->GetScanResult();
            if (item->IsTypeOrFlag(ITF_REMOTE) && !result.error.empty())
            {
                const auto& message = result.error;
                if (reported.insert(message).second)
                    scanErrors += (scanErrors.empty() ? L"" : L"\n") +
                        (reported.size() > maxReported ? L"..." : message);
            }
            if (!item->IsLeaf()) for (auto* child : item->GetChildren())
                if (!child->IsLeaf() && child->IsTypeOrFlag(ITF_REMOTE)) pending.push_back(child);
        }

        // Sorting and other finalization tasks
        CItem::ScanItemsFinalize(GetRootItem());
        Get()->RebuildExtensionData();

        if (const auto& path = CDirStatApp::Get()->GetInventoryPath(); !path.empty())
        {
            try
            {
                const auto result = DriveToolkit::ExportInventory(*GetRootItem(), path,
                    {.aiReview = CDirStatApp::Get()->IsAiReviewExport()});
                ExitProcess(result == DriveToolkit::ReportResult::Complete ? 0 : 2);
            }
            catch (const std::exception&)
            {
                ExitProcess(1);
            }
        }

        // Handle quiet save mode if path is set
        if (const auto savePath = CDirStatApp::Get()->GetSaveToPath(); !savePath.empty())
        {
            // Get the model and root item
            const auto* model = Get();
            if (!model->HasRootItem()) ExitProcess(1);

            // Run scan and exit with success == 0 or failure == 1
            ExitProcess(SaveResults(savePath, model->GetRootItem()) &&
                !model->GetRootItem()->IsTypeOrFlag(ITF_SCANERROR) ? 0 : 1);
        }

        // Handle quiet save duplicates mode if path is set
        if (const auto dupeSavePath = CDirStatApp::Get()->GetSaveDupesToPath(); !dupeSavePath.empty())
        {
            // Get the duplicate root item
            CMainFrame::Get()->InvokeInMessageThread([]
            {
                CFileDupeControl::Get()->SortItems();
            });
            const auto* dupeRoot = CFileDupeControl::Get()->GetRootItem();
            if (dupeRoot == nullptr) ExitProcess(1);

            // Run scan and exit with success == 0 or failure == 1
            ExitProcess(SaveDuplicates(dupeSavePath, dupeRoot) && !GetRootItem()->IsTypeOrFlag(ITF_SCANERROR) ? 0 : 1);
        }

        // Handle quiet save permissions mode if path is set
        if (const auto permsSavePath = CDirStatApp::Get()->GetSavePermsToPath(); !permsSavePath.empty())
        {
            // Scan the tree headlessly and exit with success == 0 or failure == 1
            if (!HasRootItem()) ExitProcess(1);
            const auto rows = CFilePermsControl::ScanTree(GetRootItem());
            const std::vector<const CItemPerm*> ptrs(rows.begin(), rows.end());
            ExitProcess(SavePermissions(permsSavePath, ptrs) && !GetRootItem()->IsTypeOrFlag(ITF_SCANERROR) ? 0 : 1);
        }

        CMainFrame::Get()->InvokeInMessageThread([]
        {
            CFileSearchControl::Get()->RestoreItems();
        });
        const auto searchTotals = CFileSearchControl::Get()->GetRootItem()->CalculateTotals();

        // Invoke a UI thread to do updates
        CMainFrame::Get()->InvokeInMessageThread([&]
        {
            CMainFrame::Get()->LockWindowUpdate();
            CFileSearchControl::Get()->GetRootItem()->SetTotals(searchTotals);
            Get()->NotifyPanes();
            CMainFrame::Get()->SetProgressComplete();
            CMainFrame::Get()->ApplyPaneVisibility(true);
            CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(false);
            CMainFrame::Get()->UnlockWindowUpdate();

            // Restore pre-scan visual orientation
            for (const auto& item : visualInfo | std::views::keys)
            {
                if (GetFocusControl()->FindTreeItem(item) == -1 || !item->IsVisible()) continue;

                // Restore selection if previously set
                if (visualInfo[item].isSelected) GetFocusControl()->SelectItem(item, false, true);
            }
        });

        // Present remote failures after the scan UI has settled.
        if (!scanErrors.empty()) CMainFrame::Get()->InvokeInMessageThread([&]
        {
            DisplayError(Localization::Lookup(IDS_SCAN_INCOMPLETE) + L"\n\n" + scanErrors);
        });

        // Defer heap cleanup until the timer observes that this thread has exited.
        m_heapMinPending.store(true, std::memory_order_relaxed);
    });
}
