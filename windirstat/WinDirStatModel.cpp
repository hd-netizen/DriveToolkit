// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileTreeView.h"
#include "TreeMapView.h"
#include "FileTopControl.h"
#include "FileSearchControl.h"
#include "FileWatcherControl.h"
#include "FilePermsControl.h"
#include "FinderBasic.h"
#include "FinderMtp.h"
#include "FinderRemote.h"
#include "FinderWsl.h"
#include "ProgressDlg.h"

CWinDirStatModel::CWinDirStatModel()
{
    assert(nullptr == s_singleton);
    s_singleton = this;

    VTRACE(L"sizeof(CItem) = {}", sizeof(CItem));
    VTRACE(L"sizeof(CTreeListItem) = {}", sizeof(CTreeListItem));
    VTRACE(L"sizeof(CWdsListItem) = {}", sizeof(CWdsListItem));
}

CWinDirStatModel::~CWinDirStatModel()
{
    delete m_rootItem;
    s_singleton = nullptr;
}

CWinDirStatModel* CWinDirStatModel::s_singleton = nullptr;

void CWinDirStatModel::ClearScanState()
{
    m_snapshotPath.clear();
    m_saveAttempted = false;
    m_loadedInventory = false;
    CWaitCursor wc;

    // Wait for system to fully shut down
    StopScanningEngine(Abort);

    // Stop watchers
    if (CFileWatcherControl::Get() != nullptr) CFileWatcherControl::Get()->StopMonitoring();

    // Clean out icon queue
    GetIconHandler()->ClearAsyncShellInfoQueue();

    // Reset extension data
    GetExtensionData()->clear();
    m_registeredExtensions.clear();

    // Clean up visual artifacts - controllers manage their own root items
    if (CFileTopControl::Get() != nullptr) CFileTopControl::Get()->DeleteAllItems();
    if (CFileTreeControl::Get() != nullptr) CFileTreeControl::Get()->DeleteAllItems();
    if (CFileDupeControl::Get() != nullptr) CFileDupeControl::Get()->DeleteAllItems();
    if (CFileSearchControl::Get() != nullptr) CFileSearchControl::Get()->DeleteAllItems();
    if (CFileWatcherControl::Get() != nullptr) CFileWatcherControl::Get()->ClearResults();
    if (CFilePermsControl::Get() != nullptr) CFilePermsControl::Get()->DeleteAllItems();

    // Clean up structures
    delete m_rootItem;
    m_rootItem = nullptr;
    m_zoomItem = nullptr;
}

bool CWinDirStatModel::ResetScan()
{
    ClearScanState();
    SetScanPathSpec(wds::strEmpty);
    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    return true;
}

bool CWinDirStatModel::StartScan(const std::wstring& pathSpec)
{
    // Expand All Files view to full window during scan
    CMainFrame::Get()->ExpandFileTabbedView();

    // Decode list of folders to scan, discarding blanks and selections already covered by another root
    const std::vector<std::wstring> selections = NormalizeScanPaths(pathSpec);
    if (selections.empty()) return false;

    // Prepare for new root and delete any existing data
    ClearScanState();

    // Persist the full scan spec, which may contain pipe-separated roots.
    Get()->SetScanPathSpec(JoinString(selections));

    const auto isDrivePath = [](const std::wstring& path)
    {
        return path.size() == 3 && path[1] == L':' && path[2] == L'\\' &&
            (path[0] >= L'A' && path[0] <= L'Z' || path[0] >= L'a' && path[0] <= L'z');
    };

    // Build and register an MTP root with its display name and shell path
    const auto createMtpItem = [](const std::wstring& path, const ITEMTYPE flags)
    {
        std::wstring name = FinderMtp::GetDisplayName(path);
        if (name.empty()) name = path;
        const auto item = CItem::Create(IT_DIRECTORY | ITF_MTP | flags, name);
        item->SetIndex(FinderMtp::RegisterPath(path, path));
        return item;
    };

    // Determine if we should add multiple roots under a single node
    if (selections.size() >= 2)
    {
        // Fetch the localized string for the root computer object
        CComHeapPtr<wchar_t> ppszName;
        CComPtr<IShellItem> psi;
        if (FAILED(SHGetKnownFolderItem(FOLDERID_ComputerFolder, KF_FLAG_DEFAULT, nullptr,
            IID_PPV_ARGS(&psi))) ||
            FAILED(psi->GetDisplayName(SIGDN_NORMALDISPLAY, &ppszName)))
        {
            assert(false);
        }

        const std::wstring name = ppszName != nullptr ?
            static_cast<wchar_t*>(ppszName) : Localization::Lookup(IDS_THISPC);
        m_rootItem = CItem::Create(IT_MYCOMPUTER | ITF_ROOTITEM, name);

        // Add the selected filesystem, device, and remote roots under This PC.
        for (const auto& rootFolder : selections)
        {
            if (StorageSource::IsPath(rootFolder))
            {
                m_rootItem->AddChild(CItem::Create(IT_DIRECTORY | ITF_REMOTE, rootFolder));
                continue;
            }
            if (FinderMtp::IsPath(rootFolder))
            {
                m_rootItem->AddChild(createMtpItem(rootFolder, ITF_NONE));
                continue;
            }

            const bool isDrive = isDrivePath(rootFolder);
            const auto child = CItem::Create(isDrive ? IT_DRIVE :
                FinderWsl::IsPath(rootFolder) ? IT_DIRECTORY | ITF_WSL : IT_DIRECTORY, rootFolder);
            m_rootItem->AddChild(child);

            // Folder roots are never visited by the drive metadata pass, so read their stats here
            if (!isDrive) child->UpdateStatsFromDisk();
        }
    }
    else
    {
        // Create a storage-specific root for a single selection
        const ITEMTYPE type = isDrivePath(selections.front()) ? IT_DRIVE :
            FinderWsl::IsPath(selections.front()) ? IT_DIRECTORY | ITF_WSL : IT_DIRECTORY;
        m_rootItem = StorageSource::IsPath(selections.front()) ?
            CItem::Create(IT_DIRECTORY | ITF_REMOTE | ITF_ROOTITEM, selections.front()) :
            FinderMtp::IsPath(selections.front()) ? createMtpItem(selections.front(), ITF_ROOTITEM) :
            CItem::Create(type | ITF_ROOTITEM, selections.front());
        m_rootItem->UpdateStatsFromDisk();
    }

    // Restore zoom scope to be the root
    m_zoomItem = m_rootItem;

    // Update new root for display
    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    StartScanningEngine(std::vector({ Get()->GetRootItem() }));
    return true;
}

bool CWinDirStatModel::OpenLoadedScan(CItem* loadedRoot, const std::wstring& filename)
{
    CMainFrame::Get()->ExpandFileTabbedView();

    ClearScanState();

    // Determine root spec string using GetNameView to avoid temporary allocations
    std::wstring spec(loadedRoot->GetNameView());
    // Preserve registered MTP paths when rebuilding single- or multi-root scan specs
    if (loadedRoot->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        std::vector<std::wstring> folders;
        std::ranges::transform(loadedRoot->GetChildren(), std::back_inserter(folders),
            [](const CItem* obj) -> std::wstring
            {
                // GetPath() already yields the registered MTP path or the stored folder path
                return obj->IsTypeOrFlag(IT_DRIVE) ? GetDrive(obj->GetNameView()) : obj->GetPath();
            });
        spec = JoinString(folders);
    }
    else if (loadedRoot->IsTypeOrFlag(ITF_MTP))
    {
        spec = loadedRoot->GetPath();
    }
    else if (loadedRoot->IsTypeOrFlag(IT_DRIVE))
    {
        spec = GetDrive(loadedRoot->GetNameView());
    }

    Get()->SetScanPathSpec(spec);

    m_rootItem = loadedRoot;
    m_loadedInventory = true;
    m_snapshotPath = filename;
    m_zoomItem = m_rootItem;

    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    StartScanningEngine({});
    return true;
}

// The scan spec can be a pipe-separated list of folders, not a filesystem path.
//
void CWinDirStatModel::SetScanPathSpec(const std::wstring& pathSpec)
{
    // MRU would be fine but is not implemented yet.
    m_scanPathSpec = pathSpec;
    SetScanTitle(m_scanPathSpec);
}

// Prefix the window title (with percentage or "Scanning")
//
void CWinDirStatModel::SetScanTitlePrefix(const std::wstring& prefix) const
{
    std::wstring scanName = std::format(L"{} {}", prefix, GetScanTitle());
    scanName = TrimString(scanName);
    CMainFrame::Get()->UpdateFrameTitleForScan(scanName);
}

COLORREF CWinDirStatModel::GetCushionColor(const std::wstring & ext)
{
    const auto& record = GetExtensionData()->find(ext);
    assert(record != GetExtensionData()->end());
    return record->second.color;
}

SExtensionRecord* CWinDirStatModel::GetExtensionDataRecord(const std::wstring& ext)
{
    std::scoped_lock guard(m_extensionMutex);
    return &m_extensionData[ext];
}

// Snapshots every ".ext" key directly under HKEY_CLASSES_ROOT. Rebuilt with the extension
// data so registration tests are lock-free set lookups
void CWinDirStatModel::RebuildRegisteredExtensions()
{
    if (!m_registeredExtensions.empty()) return;

    CRegKey classes;
    if (classes.Open(HKEY_CLASSES_ROOT, nullptr, KEY_READ) != ERROR_SUCCESS) return;

    wchar_t name[UCHAR_MAX + 1];
    for (DWORD i = 0, length = std::size(name); classes.EnumKey(i, name, &length) == ERROR_SUCCESS; ++i, length = std::size(name))
    {
        if (name[0] != L'.') continue;
        _wcslwr_s(name, std::size(name));
        m_registeredExtensions.emplace(name);
    }
}

// True if the extension was present in the HKEY_CLASSES_ROOT snapshot (registered on this PC)
ULONGLONG CWinDirStatModel::GetRootSize() const
{
    assert(m_rootItem != nullptr);
    assert(IsRootDone());
    return m_rootItem->GetSizeLogical();
}

// Starts a refresh of all mount points in our tree.
// Called when the user changes the follow mount points option.
//
void CWinDirStatModel::RefreshReparsePointItems() const
{
    CWaitCursor wc;

    if (CItem* root = GetRootItem(); nullptr != root)
    {
        RecurseRefreshReparsePoints(root);
    }
}

bool CWinDirStatModel::IsRootDone() const
{
    return HasRootItem() && m_rootItem->IsDone();
}

bool CWinDirStatModel::IsScanRunning() const
{
    if (!m_thread.joinable()) return false;

    DWORD exitCode = 0;
    return GetExitCodeThread(const_cast<std::jthread&>(m_thread).native_handle(), &exitCode) &&
        exitCode == STILL_ACTIVE;
}

bool CWinDirStatModel::IsScanSettled() const
{
    return IsRootDone() && !IsScanRunning();
}

void CWinDirStatModel::RunPendingHeapCleanup()
{
    if (!m_heapMinPending.load(std::memory_order_relaxed) || IsScanRunning()) return;

    if (m_heapMinTask.valid() &&
        m_heapMinTask.wait_for(std::chrono::seconds::zero()) != std::future_status::ready) return;

    m_heapMinTask = std::async(std::launch::async, []
    {
        (void) _heapmin();
        ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    });
    m_heapMinPending.store(false, std::memory_order_relaxed);
}

void CWinDirStatModel::SetHighlightExtension(const std::wstring & ext, const bool unregistered)
{
    m_highlightExtension = ext;
    m_highlightUnregistered = unregistered;

    // Precompute the unregistered extensions once so the treemap highlight can test each
    // leaf with a single lock-free lookup instead of a per-leaf registry query
    m_highlightExtensions.clear();
    if (unregistered)
    {
        for (const auto& key : m_extensionData | std::views::keys)
        {
            if (!key.empty() && !IsExtensionRegistered(key)) m_highlightExtensions.insert(key);
        }
    }

    CMainFrame::Get()->UpdatePaneText();
}

// The root item has been deleted.
//
void CWinDirStatModel::UnlinkRoot()
{
    CMainFrame::Get()->InvokeInMessageThread([this]
    {
        CMainFrame::Get()->ExpandFileTabbedView();
        ClearScanState();
        NotifyPanes(MODEL_CHANGE_NEW_ROOT);
        CMainFrame::Get()->SetProgressComplete();
    });
}

// Determines whether a UDC works for a given item.
//
void CWinDirStatModel::RecurseRefreshReparsePoints(CItem* items) const
{
    std::vector<CItem*> toRefresh;

    if (items == nullptr) return;
    std::vector reparseStack({items});
    while (!reparseStack.empty())
    {
        const auto qitem = reparseStack.back();
        reparseStack.pop_back();

        if (!qitem->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE)) continue;
        for (const auto& child : qitem->GetChildren())
        {
            if (!(child->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE) || child->IsTypeOrFlag(ITF_ROOTITEM)))
            {
                continue;
            }

            if (CDirStatApp::Get()->IsFollowingAllowed(child->GetReparseTag()))
            {
                toRefresh.push_back(child);
            }
            else
            {
                reparseStack.push_back(child);
            }
        }
    }

    if (!toRefresh.empty())
    {
        RefreshItem(toRefresh);
    }
}

namespace
{
DriveToolkit::StorageCategory ClassifyStorageExtension(std::wstring_view ext)
{
    using enum DriveToolkit::StorageCategory;
    using namespace std::literals;
    static constexpr std::array videos{ L".mp4"sv, L".mov"sv, L".avi"sv, L".mkv"sv, L".wmv"sv, L".webm"sv, L".m4v"sv, L".mpeg"sv };
    static constexpr std::array photos{ L".jpg"sv, L".jpeg"sv, L".png"sv, L".heic"sv, L".webp"sv, L".gif"sv, L".tiff"sv, L".tif"sv, L".raw"sv, L".dng"sv };
    static constexpr std::array backups{ L".bak"sv, L".zip"sv, L".7z"sv, L".rar"sv, L".tgz"sv, L".gz"sv, L".vhd"sv, L".vhdx"sv, L".iso"sv, L".tar"sv };
    static constexpr std::array documents{ L".doc"sv, L".docx"sv, L".pdf"sv, L".xls"sv, L".xlsx"sv, L".ppt"sv, L".pptx"sv, L".txt"sv, L".csv"sv, L".odt"sv, L".md"sv, L".rtf"sv };
    static constexpr std::array apps{ L".exe"sv, L".dll"sv, L".msi"sv, L".msix"sv, L".sys"sv, L".appx"sv };
    if (std::ranges::contains(videos, ext)) return Videos;
    if (std::ranges::contains(photos, ext)) return Photos;
    if (std::ranges::contains(backups, ext)) return Archives;
    if (std::ranges::contains(documents, ext)) return Documents;
    if (std::ranges::contains(apps, ext)) return Apps;
    return Other;
}
}

void CWinDirStatModel::RebuildExtensionData()
{
    // Snapshot the registered extensions up front so all registration tests below (and on
    // the UI thread afterwards) are lock-free lookups against an immutable set
    RebuildRegisteredExtensions();

    // Do initial extension information population if necessary
    if (m_extensionData.empty())
    {
        GetRootItem()->ExtensionDataProcessChildren();
    }

    // Each registered extension is colored on its own; when grouping is enabled the
    // unregistered extensions are gathered so the whole group can share one color
    const bool group = COptions::GroupUnregisteredTypes;
    std::vector<CExtensionData::iterator> individual;
    std::vector<CExtensionData::iterator> unregistered;
    individual.reserve(m_extensionData.size());
    m_storageTotals.fill(0);
    for (auto it = m_extensionData.begin(); it != m_extensionData.end(); ++it)
    {
        m_storageTotals[std::to_underlying(ClassifyStorageExtension(it->first))] += it->second.GetBytes();
        const bool grouped = group && !it->first.empty() && !IsExtensionRegistered(it->first);
        (grouped ? unregistered : individual).emplace_back(it);
    }

    // Rank color units by descending bytes; the unregistered group is a single unit
    // (marked with index 'groupUnit') sized by the sum of its members
    constexpr size_t groupUnit = SIZE_MAX;
    const ULONGLONG unregisteredBytes = std::ranges::fold_left(unregistered, ULONGLONG{ 0 },
        [](const ULONGLONG total, const auto& it) { return total + it->second.GetBytes(); });

    std::vector<std::pair<ULONGLONG, size_t>> units;
    units.reserve(individual.size() + 1);
    for (const auto [i, it] : std::views::enumerate(individual))
    {
        units.emplace_back(it->second.GetBytes(), static_cast<size_t>(i));
    }
    if (!unregistered.empty()) units.emplace_back(unregisteredBytes, groupUnit);

    // Sort the color units based on total bytes in descending order
    std::ranges::sort(units, [](const auto& a, const auto& b) { return a.first > b.first; });

    // Initialize colors if not already done
    static std::vector<COLORREF> colors;
    if (colors.empty())
    {
        CTreeMap::GetDefaultPalette(colors);
    }

    // Assign palette colors by rank: distinct primary colors first, then the shared fallback
    for (const auto [rank, unit] : std::views::enumerate(units))
    {
        const COLORREF color = colors[std::min(static_cast<size_t>(rank), colors.size() - 1)];
        if (unit.second == groupUnit)
        {
            for (const auto& it : unregistered) it->second.color = color;
        }
        else
        {
            individual[unit.second]->second.color = color;
        }
    }
}

void CWinDirStatModel::SetZoomItem(CItem* item)
{
    if (item == nullptr) return;

    CItem* const previousZoom = std::exchange(m_zoomItem, item);
    CTreeListControl* pControl = GetFocusControl();
    pControl->Invalidate();
    pControl->UpdateWindow();
    NotifyPanes(MODEL_CHANGE_ZOOM, previousZoom);
}

// Starts a refresh of an item.
// If the physical item has been deleted,
// updates selection, zoom and working item accordingly.
//
void CWinDirStatModel::RefreshItem(const std::vector<CItem*>& item) const
{
    Get()->StartScanningEngine(item);
}

void CWinDirStatModel::PushReselectChild(CItem* item)
{
    if (item != nullptr) m_reselectChildStack.push_back(item);
}

CItem* CWinDirStatModel::PopReselectChild()
{
    if (m_reselectChildStack.empty()) return nullptr;
    CItem* item = m_reselectChildStack.back();
    m_reselectChildStack.pop_back();
    return item;
}

bool CWinDirStatModel::FileTreeHasFocus()
{
    return LF_FILETREE == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::DupeListHasFocus()
{
    return LF_DUPELIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::TopListHasFocus()
{
    return LF_TOPLIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::SearchListHasFocus()
{
    return LF_SEARCHLIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::WatcherListHasFocus()
{
    return LF_WATCHERLIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::PermsListHasFocus()
{
    return LF_PERMSLIST == CMainFrame::Get()->GetLogicalFocus();
}

CTreeListControl* CWinDirStatModel::GetFocusControl()
{
    if (DupeListHasFocus()) return CFileDupeControl::Get();
    if (TopListHasFocus()) return CFileTopControl::Get();
    if (SearchListHasFocus()) return CFileSearchControl::Get();
    if (WatcherListHasFocus()) return CFileWatcherControl::Get();
    if (PermsListHasFocus()) return CFilePermsControl::Get();
    return CFileTreeControl::Get();
}

void CWinDirStatModel::NotifyPanes(const MODEL_CHANGE change, CItem* item)
{
    NotifyPanesExcept(nullptr, change, item);
}

void CWinDirStatModel::NotifyPanesExcept(CWnd* sender, const MODEL_CHANGE change, CItem* item)
{
    InvalidateSelectionCache();

    if (CMainFrame::Get() != nullptr)
    {
        CMainFrame::Get()->UpdateAllPanes(sender, change, item);
    }
}

std::span<CItem* const> CWinDirStatModel::GetSelectedItemsView()
{
    // Check if we can use cached results
    const auto currentFocus = CMainFrame::Get()->GetLogicalFocus();
    if (m_selectionCacheValid && m_cachedFocus == currentFocus)
    {
        return m_cachedSelection;
    }

    // Query fresh selection data
    auto selection = GetFocusControl()->GetAllSelected<CItem>();

    // Expand any visual items if the direct item fetch did not work, and file tree <Files> nodes in any selection
    const bool expandVisual = selection.empty() || GetFocusControl() == CFileTreeControl::Get();
    if (expandVisual) for (const auto item : GetFocusControl()->GetAllSelected<CTreeListItem>(true))
    {
        // If item has no direct link but has children, expand to children
        // Skip root container nodes (no parent) - they should not proxy as a full selection
        if (item->GetLinkedItem()) continue;
        if (item->GetParent() == nullptr) continue;

        for (const auto i : std::views::iota(0, item->GetTreeListChildCount()))
        {
            if (const auto linkedItem = item->GetTreeListChild(i)->GetLinkedItem())
            {
                selection.push_back(linkedItem);
            }
        }
    }

    // Update cache
    m_cachedFocus = currentFocus;
    m_cachedSelection = std::move(selection);
    m_selectionCacheValid = true;

    return m_cachedSelection;
}

std::vector<CItem*> CWinDirStatModel::GetAllSelected()
{
    const auto selection = GetSelectedItemsView();
    return { selection.begin(), selection.end() };
}
