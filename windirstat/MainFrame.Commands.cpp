// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FinderRemote.h"
#include "Filtering.h"
#include "TreeMap.h"
#include "VisualizationPane.h"
#include "FileTabbedView.h"
#include "FileTreeView.h"
#include "DrawTextCache.h"
#include "ExtensionView.h"
#include "ProgressDlg.h"
#include "RecoveryDlg.h"


namespace
{
constexpr UINT NavFirst = 33000;
constexpr std::array NavLabels{ L"Overview", L"Disk Analyzer", L"Explorer", L"Transfer", L"Audit Sampling",
    L"Duplicates", L"Discovery", L"Reports", L"Snapshots", L"Settings" };
constexpr UINT ScanButton = NavFirst + 10;
constexpr UINT ExportButton = ScanButton + 1;
constexpr UINT RecoverButton = ExportButton + 1;
constexpr UINT GraphButton = RecoverButton + 1;

enum Workspace { Overview, Analyzer, Explorer, Transfer, Audit, Duplicates, Discovery, Reports, Snapshots, Settings };

COLORREF Surface(bool sidebar)
{
    if (DarkMode::IsHighContrastActive()) return DarkMode::Color(DarkMode::ColorRole::Window);
    if (DarkMode::IsDarkModeActive()) return sidebar ? RGB(29, 33, 39) : RGB(21, 24, 29);
    return sidebar ? RGB(241, 245, 250) : RGB(251, 252, 254);
}

COLORREF Accent()
{
    return DarkMode::IsHighContrastActive() ? GetSysColor(COLOR_HIGHLIGHT) : RGB(39, 90, 153);
}

void DrawWorkspaceText(HDC dc, CRect bounds, const std::wstring& text, COLORREF color)
{
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void DrawCard(HDC dc, CRect r, const std::wstring& label, const std::wstring& value, int pad)
{
    const auto background = CreateSolidBrush(DarkMode::Color(DarkMode::ColorRole::Window));
    const auto border = CreatePen(PS_SOLID, 1, DarkMode::Color(DarkMode::ColorRole::Shadow));
    {
        const GdiObjectSelection brush(dc, background);
        const GdiObjectSelection pen(dc, border);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, pad, pad);
    }
    DeleteObject(background);
    DeleteObject(border);
    const int middle = r.top + r.Height() / 2;
    DrawWorkspaceText(dc, CRect(r.left + pad, r.top, r.right - pad, middle + 1), label,
        DarkMode::Color(DarkMode::ColorRole::WindowText));
    DrawWorkspaceText(dc, CRect(r.left + pad, middle, r.right - pad, r.bottom - 2), value,
        DarkMode::Color(DarkMode::ColorRole::WindowText));
}
}

void CWorkspaceButton::DrawItem(LPDRAWITEMSTRUCT item)
{
    const bool focused = (item->itemState & ODS_FOCUS) != 0;
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const bool selected = !disabled && (active || (item->itemState & ODS_SELECTED) != 0);
    const auto back = selected ? Accent() : Surface(nav);
    const auto fore = disabled ? DarkMode::Color(DarkMode::ColorRole::DisabledText) :
        selected ? (DarkMode::IsHighContrastActive() ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(255, 255, 255)) :
        DarkMode::Color(DarkMode::ColorRole::WindowText);
    const HBRUSH brush = CreateSolidBrush(back);
    FillRect(item->hDC, &item->rcItem, brush);
    DeleteObject(brush);
    CRect bounds(item->rcItem);
    bounds.left += ScaleForDpi(8);
    const GdiObjectSelection font(item->hDC, GetAppFont(Handle()));
    DrawWorkspaceText(item->hDC, bounds, GetText(), fore);
    if (focused) DrawFocusRect(item->hDC, &item->rcItem);
}

bool CMainFrame::CreateWorkspace()
{
    constexpr DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW;
    for (UINT i = 0; i < NavLabels.size(); ++i)
    {
        auto& button = m_navigation[i];
        button.nav = true;
        button.active = i == Analyzer;
        if (!button.Create(NavLabels[i], style, CRect(), this, NavFirst + i)) return false;
    }
    m_scanButton.active = true;
    return m_scanButton.Create(L"Scan drive", style, CRect(), this, ScanButton) &&
        m_exportButton.Create(L"Export", style | WS_DISABLED, CRect(), this, ExportButton) &&
        m_recoverButton.Create(IsElevationActive() ? L"Recover files" : L"Run elevated", style & ~WS_VISIBLE, CRect(), this, RecoverButton) &&
        m_graphButton.Create(L"File treemap", style | WS_DISABLED, CRect(), this, GraphButton);
}

void CMainFrame::LayoutClient(const CRect& client)
{
    if (!m_scanButton.Handle()) return CFrameWnd::LayoutClient(client);
    m_workspace = client;
    const int gutter = ScaleForDpi(12);
    const int rail = std::min(ScaleForDpi(138), client.Width() / 3);
    const int x = rail + gutter;
    const int top = client.top;
    const int height = std::max(0, client.Height());
    const int buttonHeight = std::clamp((height - gutter * 2) / static_cast<int>(NavLabels.size()),
        ScaleForDpi(18), ScaleForDpi(34));
    constexpr UINT position = SWP_NOZORDER | SWP_NOACTIVATE;
    for (size_t i = 0; i < m_navigation.size(); ++i)
        m_navigation[i].SetWindowPos(nullptr, gutter / 2, top + gutter + static_cast<int>(i) * buttonHeight,
            std::max(0, rail - gutter), buttonHeight, position);
    const int toolbarY = top + ScaleForDpi(42);
    m_scanButton.SetWindowPos(nullptr, x, toolbarY, ScaleForDpi(100), ScaleForDpi(28), position);
    m_exportButton.SetWindowPos(nullptr, x + ScaleForDpi(108), toolbarY, ScaleForDpi(75), ScaleForDpi(28), position);
    m_recoverButton.SetWindowPos(nullptr, x, top + ScaleForDpi(166), ScaleForDpi(132), ScaleForDpi(30), position);
    m_graphButton.SetWindowPos(nullptr, std::max(x, client.Width() - gutter - ScaleForDpi(112)),
        top + ScaleForDpi(8), ScaleForDpi(112), ScaleForDpi(28), position);
    const bool transfer = m_workspacePage == Transfer;
    m_graphButton.ShowWindow(transfer ? SW_HIDE : SW_SHOW);
    m_scanButton.ShowWindow(transfer ? SW_HIDE : SW_SHOW);
    m_exportButton.ShowWindow(transfer ? SW_HIDE : SW_SHOW);
    m_recoverButton.ShowWindow(transfer ? SW_SHOW : SW_HIDE);
    const int headerHeight = ScaleForDpi(height >= ScaleForDpi(350) ? 212 : 80);
    m_splitter.SetWindowPos(nullptr, x, top + headerHeight, std::max(0, client.Width() - x - gutter),
        std::max(0, height - headerHeight - gutter), position);
    m_splitter.ShowWindow(transfer ? SW_HIDE : SW_SHOW);
    Invalidate(FALSE);
}

void CMainFrame::OnWorkspaceCommand(UINT id)
{
    if (id == ScanButton || id == ExportButton || id == RecoverButton)
    {
        const UINT command = id == ScanButton ? ID_FILE_SELECT : id == ExportButton ? ID_TOOLKIT_INVENTORY :
            IsElevationActive() ? ID_TOOLS_RECOVERY : ID_RUN_ELEVATED;
        RouteCommand(command, CommandCode, nullptr);
        return;
    }
    if (id == GraphButton)
    {
        if (!CWinDirStatModel::Get()->IsScanSettled()) return;
        if (m_visualizationPane->ShowsStorageCategories()) SelectGraphPane(GraphPane::TreeMap);
        else
        {
            m_visualizationPane->ShowStorageCategories(true);
            ShowVisualization(true);
            ApplyPaneVisibility();
        }
        RefreshWorkspace();
        return;
    }
    const auto page = id - NavFirst;
    if (page == Audit || page == Reports || page == Snapshots || page == Settings || page == Discovery)
    {
        const UINT command = page == Audit ? ID_TOOLKIT_PHOTO_AUDIT : page == Reports ? ID_TOOLKIT_INVENTORY :
            page == Snapshots ? ID_LOAD_RESULTS : page == Settings ? ID_CONFIGURE : ID_SEARCH;
        if ((page == Audit || page == Reports || page == Discovery) && !CWinDirStatModel::Get()->IsScanSettled())
        {
            ShowMessageBox(Handle(), L"Finish a drive or folder scan first.", L"DriveToolkit", MB_OK | MB_ICONINFORMATION);
            return;
        }
        RouteCommand(command, CommandCode, nullptr);
        return;
    }
    m_navigation[m_workspacePage].active = false;
    m_navigation[m_workspacePage].Invalidate(FALSE);
    m_workspacePage = page;
    m_navigation[page].active = true;
    m_navigation[page].Invalidate(FALSE);
    UpdateLayout();
    if (page == Explorer) GetFileTabbedView()->SetActiveTab(FileTab::Tree);
    if (page == Duplicates)
    {
        if (GetFileTabbedView()->IsTabVisible(FileTab::Duplicates)) GetFileTabbedView()->SetActiveTab(FileTab::Duplicates);
        else ShowMessageBox(Handle(), L"Enable duplicate scanning in Settings and scan a drive or folder.",
            L"DriveToolkit", MB_OK | MB_ICONINFORMATION);
    }
}

void CMainFrame::RefreshWorkspace()
{
    if (!m_exportButton.Handle()) return;
    const auto* model = CWinDirStatModel::Get();
    const bool settled = model && model->IsScanSettled();
    m_exportButton.EnableWindow(settled);
    m_graphButton.EnableWindow(settled);
    const wchar_t* graphAction = m_visualizationPane->ShowsStorageCategories() ? L"File treemap" : L"By category";
    if (m_graphButton.GetText() != graphAction) m_graphButton.SetText(graphAction);
    if (settled != std::exchange(m_workspaceScanSettled, settled))
        m_visualizationPane->Invalidate(false);
    ::InvalidateRect(Handle(), &m_workspace, FALSE);
}

void CMainFrame::OnWorkspacePaint()
{
    CPaintDC dc(this);
    if (!m_scanButton.Handle()) return;
    const auto bounds = m_workspace;
    const int rail = std::min(ScaleForDpi(138), bounds.Width() / 3);
    const int gap = ScaleForDpi(8), top = bounds.top, x = rail + ScaleForDpi(12);
    const int right = bounds.right - ScaleForDpi(12);
    dc.FillSolidRect(bounds, Surface(false));
    dc.FillSolidRect(CRect(bounds.left, top, rail, bounds.bottom), Surface(true));
    if (right - x < gap * 6) return;

    const HDC hdc = dc;
    const GdiObjectSelection font(hdc, GetAppFont(Handle()));
    const auto text = DarkMode::Color(DarkMode::ColorRole::WindowText);
    LOGFONTW heading{};
    GetObjectW(GetAppFont(Handle()), sizeof(heading), &heading);
    heading.lfHeight = -ScaleForDpi(20);
    heading.lfWeight = FW_SEMIBOLD;
    const auto headingFont = CreateFontIndirectW(&heading);
    {
        const GdiObjectSelection titleFont(hdc, headingFont);
        DrawWorkspaceText(hdc, CRect(x, top + gap, right, top + ScaleForDpi(38)),
            m_workspacePage == Transfer ? L"Transfer Manager" : NavLabels[m_workspacePage], text);
    }
    DeleteObject(headingFont);

    const auto* model = CWinDirStatModel::Get();
    const auto* root = model ? model->GetRootItem() : nullptr;
    const std::wstring source = model && !model->GetScanTitle().empty() ? model->GetScanTitle() : L"No scan selected";
    const int middle = x + (right - x) / 2;
    const auto row = [&](int y, const std::wstring& leftLabel, const std::wstring& leftValue,
        const std::wstring& rightLabel, const std::wstring& rightValue)
    {
        const int yBottom = top + ScaleForDpi(y + 46);
        DrawCard(hdc, CRect(x, top + ScaleForDpi(y), middle - gap / 2, yBottom), leftLabel, leftValue, gap);
        DrawCard(hdc, CRect(middle + gap / 2, top + ScaleForDpi(y), right, yBottom), rightLabel, rightValue, gap);
    };

    if (m_workspacePage == Transfer)
    {
        row(46, L"Source", L"Choose a volume in Recovery", L"Destination", L"Choose a different local volume");
        DrawWorkspaceText(hdc, CRect(x, top + ScaleForDpi(102), right, top + ScaleForDpi(130)),
            L"Recover deleted files · Copy only", text);
        DrawWorkspaceText(hdc, CRect(x, top + ScaleForDpi(128), right, top + ScaleForDpi(154)),
            L"Original files stay intact. Existing destination files are preserved.", text);
        return;
    }

    DrawWorkspaceText(hdc, CRect(x + ScaleForDpi(195), top + ScaleForDpi(42), right, top + ScaleForDpi(70)),
        source, text);
    if (bounds.Height() < ScaleForDpi(350)) return;
    const bool settled = root && model->IsScanSettled();
    const auto unavailable = root ? L"Scanning…" : L"—";
    row(80, L"Scanned size", settled ? FormatBytes(root->GetSizeLogical()) : unavailable,
        L"Allocated size", settled && root->HasSizePhysical() ? FormatBytes(root->GetSizePhysical()) :
            settled ? L"—" : unavailable);
    row(132, L"Total files", settled ? FormatCount(root->GetFilesCount()) : unavailable,
        L"Folders", settled ? FormatCount(root->GetFoldersCount()) : unavailable);
    const int track = top + ScaleForDpi(186);
    const int height = ScaleForDpi(4);
    dc.FillSolidRect(x, track, right - x, height, DarkMode::Color(DarkMode::ColorRole::Shadow));
    const double progress = settled ? 1.0 : m_progressVisible && m_progressRange > 0 ?
        std::clamp(static_cast<double>(m_progressPos) / m_progressRange, 0.0, 1.0) : 0.0;
    if (progress > 0) dc.FillSolidRect(x, track, static_cast<int>((right - x) * progress), height, Accent());
    DrawWorkspaceText(hdc, CRect(x, track + height, right, top + ScaleForDpi(212)),
        m_visualizationPane->ShowsStorageCategories() ? L"Storage distribution · By category" : L"Storage distribution · By file", text);
}

void CMainFrame::OnToolsRecovery()
{
    if (IsElevationActive()) RecoveryDlg(this).ShowModal();
}

void CMainFrame::OnUpdateToolsRecovery(CCmdUI* pCmdUI) const
{
    pCmdUI->Enable(IsElevationActive());
}

void CMainFrame::SetLogicalFocus(const LOGICAL_FOCUS lf)
{
    if (lf != m_logicalFocus)
    {
        m_logicalFocus = lf;
        UpdatePaneText();

        CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_SELECTION_STYLE);
    }
}

void CMainFrame::MoveFocus(const LOGICAL_FOCUS logicalFocus)
{
    switch (logicalFocus)
    {
        case LF_EXTLIST: GetExtensionView()->SetFocus(); break;
        case LF_DUPELIST: m_fileTabbedView->GetPane(FileTab::Duplicates)->SetFocus(); break;
        case LF_TOPLIST: m_fileTabbedView->GetPane(FileTab::Largest)->SetFocus(); break;
        case LF_SEARCHLIST: m_fileTabbedView->GetPane(FileTab::Search)->SetFocus(); break;
        case LF_WATCHERLIST: m_fileTabbedView->GetPane(FileTab::Watcher)->SetFocus(); break;
        case LF_PERMSLIST: m_fileTabbedView->GetPane(FileTab::Permissions)->SetFocus(); break;
        case LF_STORAGEANALYTICS:
        {
            GetFileTabbedView()->SetActiveTab(FileTab::StorageAnalytics);
            GetFileTabbedView()->SetFocus();
            break;
        }
        case LF_FILETREE:
        {
            GetFileTabbedView()->SetActiveTab(FileTab::Tree);
            GetFileTreeView()->SetFocus();
            break;
        }
        case LF_NONE:
        {
            SetLogicalFocus(LF_NONE);
            SetFocus();
        }
    }
}

void CMainFrame::UpdatePaneText()
{
    const auto focus = GetLogicalFocus();
    std::wstring fileSelectionText = !CWinDirStatModel::Get()->IsScanRunning() ?
        Localization::Lookup(IDS_IDLEMESSAGE) : wds::strEmpty;
    ULONGLONG size = MAXULONGLONG;
    bool logicalSize = COptions::TreeMapUseLogical;

    // Allow the active visualization to override the selection text while hovered
    if (const auto hoverInfo = GetActiveVisualization()->GetHoverInfo(); !hoverInfo.path.empty())
    {
        fileSelectionText = hoverInfo.path;
        size = hoverInfo.size;
        logicalSize |= hoverInfo.logicalSize;
    }

    // Only get the data if the scan model is not actively updating
    else if (CWinDirStatModel::Get()->IsScanSettled())
    {
        if (focus != LF_EXTLIST)
        {
            const auto& items = CWinDirStatModel::Get()->GetAllSelected();
            logicalSize |= std::ranges::any_of(items, [](const CItem* item) { return !item->HasSizePhysical(); });
            if (items.size() == 1)
            {
                // If single item selected, show full path
                const auto path = items.front()->GetPath();
                if (!path.empty()) fileSelectionText = path;
            }
            else if (items.size() > 1)
            {
                // If multiple items are selected, show the statistics of selected items, files, and folders
                ULONGLONG totalFiles = 0;
                ULONGLONG totalFolders = 0;
                for (const auto& item : items)
                {
                    if (item->IsTypeOrFlag(IT_FILE)) totalFiles++;
                    if (item->IsTypeOrFlag(IT_DIRECTORY)) totalFolders++;
                    totalFiles += item->GetFilesCount();
                    totalFolders += item->GetFoldersCount();
                }
                fileSelectionText = Localization::Format(IDS_ITEMSs_SELECTED_FILESs_FOLDERSs,
                    FormatCount(items.size()), FormatCount(totalFiles), FormatCount(totalFolders));
            }

            for (size = 0; const auto& item : items)
            {
                size += logicalSize ? item->GetSizeLogical() : item->GetSizePhysical();
            }

        }
        else if (fileSelectionText.empty())
        {
            fileSelectionText = wds::chrStar + CWinDirStatModel::Get()->GetHighlightExtension();
        }
    }

    // Update selected size
    CClientDC dc(this);
    const GdiObjectSelection selectFont(&dc, GetAppFont(m_hWnd));
    SetStatusPaneText(dc, CStatusBar::PaneId::Idle, fileSelectionText);
    SetStatusPaneText(dc, CStatusBar::PaneId::Size, (size == MAXULONGLONG) ? wds::strEmpty :
        std::format(L"{}: \u2211 {}", Localization::Lookup(logicalSize ?
            IDS_COL_SIZE_LOGICAL : IDS_COL_SIZE_PHYSICAL), FormatBytes(size)), 175);
    SetStatusPaneText(dc, CStatusBar::PaneId::Ram, CDirStatApp::GetCurrentProcessMemoryInfo(), 175);
    LayoutProgress();
}

void CMainFrame::OnSize(const UINT nType, const int cx, const int cy)
{
    CFrameWnd::OnSize(nType, cx, cy);
    LayoutProgress();
    LayoutWatcherFilter();
}

void CMainFrame::LayoutProgress()
{
    if (!IsWindow(m_wndStatusBar)) return;

    const CRect rc = m_wndStatusBar.GetPaneRect(CStatusBar::PaneId::Idle);

    if (m_progress != nullptr)
    {
        CRect progRc = rc;
        progRc.Deflate(m_wndStatusBar.ScaleForDpi(3), m_wndStatusBar.ScaleForDpi(4),
            m_wndStatusBar.ScaleForDpi(5), m_wndStatusBar.ScaleForDpi(4));
        progRc.right = std::max(progRc.left, progRc.right);
        progRc.bottom = std::max(progRc.top, progRc.bottom);
        if (m_wndStatusBar.GetChildWindowRect(m_progress.m_hWnd) != progRc) m_progress.MoveWindow(progRc);
    }
    else if (m_pacman.m_hWnd != nullptr && m_wndStatusBar.GetChildWindowRect(m_pacman.m_hWnd) != rc)
    {
        m_pacman.MoveWindow(rc);
    }
}

/////////////////////////////////////////////////////////////////////////////

void CMainFrame::OnUpdateViewShowVisualization(CCmdUI* pCmdUI) const
{
    pCmdUI->SetCheck(IsVisualizationShown());
}

void CMainFrame::OnUpdateViewTreeMapSize(CCmdUI* pCmdUI)
{
    pCmdUI->Enable(!CWinDirStatModel::Get()->IsScanRunning());
    pCmdUI->SetRadio(COptions::TreeMapUseLogical == (pCmdUI->m_nID == ID_TREEMAP_LOGICAL_SIZE));
}

void CMainFrame::OnUpdateViewAbsolutePercentages(CCmdUI* pCmdUI)
{
    pCmdUI->SetCheck(COptions::UseAbsolutePercentages);
}

void CMainFrame::OnUpdateViewShowFileTypes(CCmdUI* pCmdUI) const
{
    pCmdUI->SetCheck(GetExtensionView()->IsShowTypes());
}

void CMainFrame::OnUpdateViewGroupUnregisteredTypes(CCmdUI* pCmdUI) const
{
    const CWinDirStatModel* model = CWinDirStatModel::Get();
    pCmdUI->Enable(GetExtensionView()->IsShowTypes() && model->IsScanSettled());
    pCmdUI->SetCheck(COptions::GroupUnregisteredTypes);
}

void CMainFrame::OnUpdateViewShowWatcher(CCmdUI* pCmdUI) const
{
    pCmdUI->SetCheck(GetFileTabbedView()->IsTabVisible(FileTab::Watcher));
}

GraphPane CMainFrame::GetGraphPaneType() const
{
    return m_visualizationPane->GetActivePaneType();
}

void CMainFrame::SelectGraphPane(const GraphPane pane)
{
    // Accelerators still dispatch WM_COMMAND while the corresponding menu
    // item is disabled. Do not switch away from the pane suspended for a scan.
    if (CWinDirStatModel::Get()->IsScanRunning()) return;
    if (GetGraphPaneType() == pane && IsVisualizationShown() && !m_visualizationPane->ShowsStorageCategories()) return;

    COptions::GraphPaneStyle = EncodeGraphPane(pane);
    m_visualizationPane->SelectPane(pane);
    ShowVisualization(true);
    ApplyPaneVisibility();
}

void CMainFrame::OnViewShowVisualization()
{
    ShowVisualization(!IsVisualizationShown());
    ApplyPaneVisibility();
}

static_assert(ID_VIEW_TREEMAP_ROWS + static_cast<int>(TreeMapLayout::Style::Squarified)
        == ID_VIEW_TREEMAP_SQUARIFIED
    && ID_VIEW_TREEMAP_ROWS + static_cast<int>(TreeMapLayout::Style::Hilbert) == ID_VIEW_TREEMAP_HILBERT
    && ID_VIEW_TREEMAP_ROWS + static_cast<int>(TreeMapLayout::Style::Moore) == ID_VIEW_TREEMAP_MOORE);

void CMainFrame::OnViewTreeMapStyle(const UINT commandId)
{
    if (CWinDirStatModel::Get()->IsScanRunning()) return;

    const int styleValue = commandId - ID_VIEW_TREEMAP_ROWS;
    assert(styleValue >= static_cast<int>(TreeMapLayout::Style::Rows)
        && styleValue <= static_cast<int>(TreeMapLayout::Style::Moore));
    CTreeMap::Options options = COptions::TreeMapOptions;
    options.style = static_cast<TreeMapLayout::Style>(styleValue);
    COptions::SetTreeMapOptions(options);
    SelectGraphPane(GraphPane::TreeMap);
}

void CMainFrame::OnUpdateViewTreeMapStyle(CCmdUI* pCmdUI) const
{
    pCmdUI->Enable(!CWinDirStatModel::Get()->IsScanRunning());
    const auto style = static_cast<TreeMapLayout::Style>(pCmdUI->m_nID - ID_VIEW_TREEMAP_ROWS);
    pCmdUI->SetRadio(GetGraphPaneType() == GraphPane::TreeMap
        && COptions::TreeMapOptions.style == style);
}

static_assert(ID_VIEW_GRAPH_PRESET_CLASSIC + std::to_underlying(CTreeMap::Preset::Calm) == ID_VIEW_GRAPH_PRESET_CALM
    && ID_VIEW_GRAPH_PRESET_CLASSIC + std::to_underlying(CTreeMap::Preset::Flat) == ID_VIEW_GRAPH_PRESET_FLAT
    && ID_VIEW_GRAPH_PRESET_CLASSIC + std::to_underlying(CTreeMap::Preset::Pastel) == ID_VIEW_GRAPH_PRESET_PASTEL
    && ID_VIEW_GRAPH_PRESET_CLASSIC + std::to_underlying(CTreeMap::Preset::HighContrast)
        == ID_VIEW_GRAPH_PRESET_HIGH_CONTRAST);

void CMainFrame::OnViewGraphPreset(const UINT commandId)
{
    if (CWinDirStatModel::Get()->IsScanRunning()) return;

    const auto preset = static_cast<CTreeMap::Preset>(commandId - ID_VIEW_GRAPH_PRESET_CLASSIC);
    CTreeMap::Options options = COptions::TreeMapOptions;
    if (commandId == ID_VIEW_GRAPH_PRESET_CUSTOM)
    {
        const auto custom = COptions::GetCustomTreeMapPreset();
        if (!custom) return;
        options.SetAppearance(*custom);
    }
    else options.SetAppearance(CTreeMap::GetPreset(preset));
    COptions::SetTreeMapOptions(options);
}

void CMainFrame::OnUpdateViewGraphPreset(CCmdUI* pCmdUI) const
{
    const bool custom = pCmdUI->m_nID == ID_VIEW_GRAPH_PRESET_CUSTOM;
    pCmdUI->Enable(!CWinDirStatModel::Get()->IsScanRunning()
        && (!custom || COptions::GetCustomTreeMapPreset().has_value()));
    const auto preset = static_cast<CTreeMap::Preset>(pCmdUI->m_nID - ID_VIEW_GRAPH_PRESET_CLASSIC);
    const auto current = CTreeMap::GetMatchingPreset(COptions::TreeMapOptions);
    pCmdUI->SetRadio(custom ? !current : current == preset);
}

void CMainFrame::OnViewZoomAnimation() const
{
    COptions::GraphViewZoomAnimation = !COptions::GraphViewZoomAnimation;
}

void CMainFrame::OnUpdateViewZoomAnimation(CCmdUI* pCmdUI) const
{
    pCmdUI->SetCheck(COptions::GraphViewZoomAnimation);
}

static GraphPane GraphPaneForCommand(const UINT commandId)
{
    return commandId == ID_VIEW_FLAMEGRAPH ? GraphPane::FlameGraph : GraphPane::Sunburst;
}

void CMainFrame::OnViewGraphPane(const UINT commandId)
{
    SelectGraphPane(GraphPaneForCommand(commandId));
}

void CMainFrame::OnUpdateViewGraphPane(CCmdUI* pCmdUI) const
{
    pCmdUI->Enable(!CWinDirStatModel::Get()->IsScanRunning());
    pCmdUI->SetRadio(!m_visualizationPane->ShowsStorageCategories() && GetGraphPaneType() == GraphPaneForCommand(pCmdUI->m_nID));
}

static void SortItemRecursive(CItem* item)
{
    if (item == nullptr || item->IsLeaf()) return;
    item->SortItemsBySize(COptions::TreeMapUseLogical);
    for (CItem* child : item->GetChildren())
    {
        SortItemRecursive(child);
    }
}

void CMainFrame::OnViewTreeMapSize(const UINT commandId)
{
    const bool logical = commandId == ID_TREEMAP_LOGICAL_SIZE;
    if (COptions::TreeMapUseLogical == logical) return;

    // Reorder the tree once when the visualization's size basis changes.
    COptions::TreeMapUseLogical = logical;
    if (CItem* root = CWinDirStatModel::Get()->GetRootItem())
    {
        SortItemRecursive(root);
        CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_SIZE_MODE);
    }
    UpdatePaneText();
}

void CMainFrame::OnViewAbsolutePercentages() const
{
    COptions::UseAbsolutePercentages = !COptions::UseAbsolutePercentages.Obj();
    GetFileTreeView()->RefreshPercentages();
}

void CMainFrame::OnViewShowFileTypes()
{
    GetExtensionView()->ShowTypes(!GetExtensionView()->IsShowTypes());
    COptions::ShowFileTypes = GetExtensionView()->IsShowTypes();
    ApplyPaneVisibility();
}

void CMainFrame::OnViewGroupUnregisteredTypes() const
{
    if (!CWinDirStatModel::Get()->IsScanSettled()) return;
    COptions::GroupUnregisteredTypes = !COptions::GroupUnregisteredTypes;

    // Recolor extensions so the unregistered group shares one color, then refresh the list and graph
    CWinDirStatModel::Get()->RebuildExtensionData();
    GetExtensionView()->OnUpdate(nullptr, MODEL_CHANGE_NONE, nullptr);
    CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_TREEMAP_STYLE);
}

void CMainFrame::OnViewTreeMapOverlay(const UINT commandId) const
{
    if (GetGraphPaneType() != GraphPane::TreeMap) return;
    const bool extensions = commandId == ID_TREEMAP_SHOW_EXTENSIONS;
    auto& setting = extensions ? COptions::TreeMapShowExtensions : COptions::TreeMapShowFolderFrames;
    auto& visible = extensions ? COptions::TreeMapOptions.showExtensions : COptions::TreeMapOptions.showFolderFrames;
    visible = setting = !setting;
    CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_TREEMAP_STYLE);
}

void CMainFrame::OnUpdateViewTreeMapOverlay(CCmdUI* pCmdUI) const
{
    pCmdUI->Enable(GetGraphPaneType() == GraphPane::TreeMap && !CWinDirStatModel::Get()->IsScanRunning());
    pCmdUI->SetCheck(pCmdUI->m_nID == ID_TREEMAP_SHOW_EXTENSIONS ? COptions::TreeMapOptions.showExtensions :
        COptions::TreeMapOptions.showFolderFrames);
}

static void PaintWatcherAutoScroll(Gdiplus::Graphics& g, const bool enabled)
{
    Icons::PaintCharacter(g, L'⤓', enabled ? RGB(0, 156, 221) : Icons::NeutralRef());
    if (!enabled)
    {
        Gdiplus::Pen slash(Icons::C(204, 0, 0), 6);
        slash.SetStartCap(Gdiplus::LineCapRound);
        slash.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&slash, 12, 52, 52, 12);
    }
}

void CMainFrame::RebuildToolBar(const bool rebuildButtons)
{
    constexpr int baseImageSize = 20;
    const int imageSize = ScaleForToolBarDpi(baseImageSize, m_wndToolBar);
    const SIZE buttonSize
    {
        ScaleForToolBarDpi(m_defaultButtonSize.cx, m_wndToolBar),
        ScaleForToolBarDpi(m_defaultButtonSize.cy, m_wndToolBar)
    };

    if (CDirStatApp::Get()->m_pMainWnd == nullptr) return;
    m_wndToolBar.SetFont(GetAppFont(m_wndToolBar));
    m_watcherFilter.SetFont(GetAppFont(m_wndToolBar));
    const auto toolTip = reinterpret_cast<HWND>(m_wndToolBar.SendNativeMessage(TB_GETTOOLTIPS));
    ::SendMessageW(toolTip, WM_SETFONT, reinterpret_cast<WPARAM>(GetAppFont(toolTip)), true);
    if (!rebuildButtons)
    {
        m_wndToolBar.SetButtonSize(buttonSize);
        m_wndToolBar.UpdateLayout();
        LayoutWatcherFilter();
        return;
    }

    // Remove all existing buttons
    m_wndToolBar.ClearButtons();

    // Resize buttons and images to match the selected toolbar size
    m_wndToolBar.SetMetrics(buttonSize, imageSize);

    using Painter = std::function<void(Gdiplus::Graphics&)>;
    static const auto toolbarButtons = std::to_array<std::tuple<UINT, std::wstring_view, Painter>>({
        { ID_FILE_SELECT,             IDS_FILE_SELECT,             Icons::PaintFileSelect},
        { ID_SEPARATOR,               {},{}},
        { ID_SCAN_RESUME,             IDS_RESUME,                  Icons::Char(L'▶', RGB( 50, 205,  50))},
        { ID_SCAN_SUSPEND,            IDS_SUSPEND,                 Icons::PaintPause},
        { ID_SCAN_STOP,               IDS_STOP,                    Icons::Char(L'■', RGB(220,  20,  60))},
        { ID_SEPARATOR,               {},{}},
        { ID_REFRESH_ALL,             IDS_REFRESH_ALL,             Icons::Char(L'↻', RGB(  0, 156, 221))},
        { ID_REFRESH_SELECTED,        IDS_REFRESH_SELECTED,        Icons::PaintRefreshSelected},
        { ID_SEPARATOR,               {},{}},
        { ID_SEARCH,                  IDS_SEARCH_TITLE,            [](auto& g) { Icons::PaintCharacter(g, L'⌕', Icons::NeutralRef()); }},
        { ID_FILTER,                  IDS_PAGE_FILTERING_TITLE,    [](auto& g){ Icons::PaintFilter(g, CFiltering::IsFilterActive()); } },
        { ID_SEPARATOR,               {},{}},
        { ID_EDIT_COPY_CLIPBOARD,     IDS_EDIT_COPY_CLIPBOARD,     Icons::PaintEditCopyClipboard},
        { ID_SEPARATOR,               {},{}},
        { ID_TREEMAP_ZOOMIN,          IDS_TREEMAP_ZOOMIN,          [](auto& g) { Icons::PaintMagnifier(g, true);}},
        { ID_TREEMAP_ZOOMOUT,         IDS_TREEMAP_ZOOMOUT,         [](auto& g){ Icons::PaintMagnifier(g, false);}},
        { ID_SEPARATOR,               {},{}},
        { ID_VIEW_WINDOW_LAYOUT,      IDS_WINDOW_LAYOUT,           Icons::PaintWindowLayout},
        { ID_SEPARATOR,               {},{}},
        { ID_CONFIGURE,               IDS_MENU_SETTINGS,           Icons::PaintGear},
        { ID_HELP_MANUAL,             IDS_HELP_MANUAL,             Icons::PaintHelp},
        { ID_SEPARATOR,               {},{}},
        { ID_WATCHER_LABEL,           IDS_WATCHER,                 {}},
        { ID_WATCHER_START,           {},                          Icons::Char(L'▶', RGB( 50, 205,  50))},
        { ID_WATCHER_PAUSE,           {},                          Icons::PaintPause},
        { ID_WATCHER_AUTOSCROLL,      {},                          {}},
        { ID_WATCHER_CLEAR,           {},                          Icons::PaintDelete},
    });

    for (const auto& [id, text, painter] : toolbarButtons)
    {
        if (id == ID_SEPARATOR)
        {
            m_wndToolBar.AddSeparator();
            continue;
        }

        if (id == ID_WATCHER_LABEL)
        {
            m_wndToolBar.AddButton(CToolBarButton(id, Localization::Lookup(text) + L":"));
            continue;
        }

        int index = 0;
        if (id == ID_WATCHER_AUTOSCROLL)
        {
            CBitmap onBitmap(Icons::MakeBitmap(imageSize,
                [](auto& g) { PaintWatcherAutoScroll(g, true); }));
            CBitmap offBitmap(Icons::MakeBitmap(imageSize,
                [](auto& g) { PaintWatcherAutoScroll(g, false); }));
            m_watcherAutoScrollOnImage = m_wndToolBar.AddImage(onBitmap);
            m_watcherAutoScrollOffImage = m_wndToolBar.AddImage(offBitmap);
            index = COptions::WatcherAutoScroll ? m_watcherAutoScrollOnImage : m_watcherAutoScrollOffImage;
        }
        else if (painter)
        {
            CBitmap bitmap(Icons::MakeBitmap(imageSize, painter));
            index = m_wndToolBar.AddImage(bitmap);
        }

        m_wndToolBar.AddButton(CToolBarButton(id, index,
            text.empty() ? std::wstring{} : Localization::Lookup(text)));
    }

    // The watcher buttons are contextual and only shown while its tab is active
    SetWatcherToolBarButtons(m_fileTabbedView != nullptr &&
        m_fileTabbedView->IsActive(FileTab::Watcher), false);

    m_wndToolBar.UpdateLayout();
    LayoutWatcherFilter();
}

void CMainFrame::SetWatcherToolBarButtons(const bool visible, const bool updateLayout)
{
    if (m_wndToolBar.Handle() == nullptr) return;

    // The group spans the separator before the caption label through the last button
    const int labelIndex = m_wndToolBar.GetButtonIndex(ID_WATCHER_LABEL);
    if (labelIndex < 1) return;

    bool changed = false;
    for (const int index : std::views::iota(labelIndex - 1, labelIndex + 5))
        changed |= m_wndToolBar.SetButtonVisible(index, visible);

    // Recompute button locations and repaint; a size-only adjustment does
    // not refresh the layout when the docked toolbar extents are unchanged
    if (changed && updateLayout) m_wndToolBar.UpdateLayout();
    LayoutWatcherFilter();
}

void CMainFrame::LayoutWatcherFilter()
{
    if (m_watcherFilter.Handle() == nullptr) return;

    CRect button;
    const bool active = m_wndToolBar.SendNativeMessage(TB_ISBUTTONHIDDEN, ID_WATCHER_CLEAR) == 0;
    const bool hasButton = m_wndToolBar.GetButtonRect(m_wndToolBar.GetButtonIndex(ID_WATCHER_CLEAR), button);
    CRect rect = m_wndToolBar.GetClientRect();
    rect.Deflate(ScaleForToolBarDpi(4, m_wndToolBar), ScaleForToolBarDpi(2, m_wndToolBar));
    rect.left = button.right + ScaleForToolBarDpi(6, m_wndToolBar);
    rect.right = std::min<LONG>(rect.right, rect.left + ScaleForToolBarDpi(220, m_wndToolBar));
    const bool visible = active && hasButton && rect.Height() > 0 &&
        rect.Width() >= ScaleForToolBarDpi(80, m_wndToolBar);
    if (!visible && m_watcherFilter.HasFocus()) m_fileTabbedView->FocusActiveTabContent();
    m_watcherFilter.ShowWindow(visible ? SW_SHOWNA : SW_HIDE);
    if (!visible) return;

    CClientDC dc(&m_watcherFilter);
    const GdiObjectSelection font(&dc, GetAppFont(m_wndToolBar));
    const int height = std::min<int>(rect.Height(), dc.GetTextExtent(L"Ag").cy + ScaleForToolBarDpi(6, m_wndToolBar));
    rect.top += (rect.Height() - height) / 2;
    rect.bottom = rect.top + height;
    m_watcherFilter.MoveWindow(rect);
}

void CWatcherFilterEdit::OnChange()
{
    auto* watcher = CFileWatcherControl::Get();
    if (watcher == nullptr) return;

    m_valid = watcher->SetQuickFilter(GetText());
    RedrawWindow(RDW_INVALIDATE | RDW_FRAME);
}

void CWatcherFilterEdit::OnPaint()
{
    CallDefaultHandler();
    const auto& message = CurrentMessage();
    if (m_valid || (message.message == WM_PRINT && (message.lParam & PRF_NONCLIENT) == 0)) return;

    CWindowDC windowDC(this);
    auto dc = CDC::Borrow(message.message == WM_PRINT ? reinterpret_cast<HDC>(message.wParam) : windowDC.Handle());
    CBrush border(RGB(220, 60, 60));
    const auto size = GetWindowRect().Size();
    dc.FrameRect(CRect(0, 0, size.cx, size.cy), &border);
}

bool CWatcherFilterEdit::PreprocessMessage(MSG* message)
{
    if (message == nullptr || message->message != WM_KEYDOWN) return false;
    if (message->wParam == VK_ESCAPE) { SetText(L""); return true; }
    if (message->wParam == VK_RETURN || message->wParam == VK_TAB)
    {
        CMainFrame::Get()->MoveFocus(LF_WATCHERLIST);
        return true;
    }
    if (message->wParam == 'A' && IsKeyDown(VK_CONTROL)) { SetSel(0, -1); return true; }
    if (IsKeyDown(VK_MENU)) return false;

    TranslateMessage(message);
    DispatchMessage(message);
    return true;
}

void CMainFrame::OnWatcherStart()
{
    CFileWatcherControl::Get()->StartMonitoring();
}

void CMainFrame::OnUpdateWatcherStart(CCmdUI* pCmdUI)
{
    const auto* watcher = CFileWatcherControl::Get();
    pCmdUI->Enable(watcher != nullptr && !watcher->IsMonitoring() &&
        CWinDirStatModel::Get()->HasRootItem());
}

void CMainFrame::OnWatcherPause()
{
    CFileWatcherControl::Get()->StopMonitoring();
}

void CMainFrame::OnUpdateWatcherPause(CCmdUI* pCmdUI)
{
    const auto* watcher = CFileWatcherControl::Get();
    pCmdUI->Enable(watcher != nullptr && watcher->IsMonitoring());
}

void CMainFrame::OnWatcherAutoScroll()
{
    COptions::WatcherAutoScroll = !COptions::WatcherAutoScroll;
    const int image = COptions::WatcherAutoScroll ? m_watcherAutoScrollOnImage : m_watcherAutoScrollOffImage;
    if (image < 0 || !m_wndToolBar.SendNativeMessage(TB_CHANGEBITMAP, ID_WATCHER_AUTOSCROLL, image))
    {
        RebuildToolBar();
        return;
    }
    m_wndToolBar.Invalidate(false);
}

void CMainFrame::OnUpdateWatcherAutoScroll(CCmdUI* pCmdUI)
{
    pCmdUI->Enable(true);
    pCmdUI->SetCheck(false);
}

void CMainFrame::OnWatcherClear()
{
    CFileWatcherControl::Get()->ClearResults();
}

void CMainFrame::OnUpdateWatcherClear(CCmdUI* pCmdUI)
{
    const auto* watcher = CFileWatcherControl::Get();
    pCmdUI->Enable(watcher != nullptr && watcher->HasResults());
}

static constexpr auto sizePercents = std::to_array<int>({ 100, 125, 150, 175, 200, 0 });
static_assert(ID_VIEW_FONT_SIZE_200 - ID_VIEW_FONT_SIZE_100 == 4 &&
    ID_VIEW_FONT_SIZE_USE_WINDOWS - ID_VIEW_FONT_SIZE_100 == 5 &&
    ID_VIEW_TOOLBAR_SIZE_200 - ID_VIEW_TOOLBAR_SIZE_100 == 4 &&
    ID_VIEW_TOOLBAR_SIZE_USE_WINDOWS - ID_VIEW_TOOLBAR_SIZE_100 == 5);

static constexpr int SizePercentFromCommand(const UINT commandId, const UINT firstCommand) noexcept
{
    const UINT index = commandId - firstCommand;
    assert(commandId >= firstCommand && std::cmp_less(index, sizePercents.size()));
    return sizePercents[index];
}

void CMainFrame::OnViewToolBarSize(const UINT commandId)
{
    const int percent = SizePercentFromCommand(commandId, ID_VIEW_TOOLBAR_SIZE_100);
    if (COptions::ToolBarSizePercent == percent) return;

    COptions::ToolBarSizePercent = percent;
    SetToolBarSizePercent(ResolveTextScalePercent(percent));
    RebuildToolBar();
}

void CMainFrame::OnUpdateViewToolBarSize(CCmdUI* pCmdUI) const
{
    const int percent = SizePercentFromCommand(pCmdUI->m_nID, ID_VIEW_TOOLBAR_SIZE_100);
    pCmdUI->SetRadio(COptions::ToolBarSizePercent == percent);
    pCmdUI->Enable((m_wndToolBar.GetStyle() & WS_VISIBLE) != 0);
}

void CMainFrame::OnViewFontSize(const UINT commandId)
{
    const int percent = SizePercentFromCommand(commandId, ID_VIEW_FONT_SIZE_100);
    if (COptions::FontSizePercent == percent) return;

    COptions::FontSizePercent = percent;
    OnFontSizeChanged(0, 0);
}

void CMainFrame::OnUpdateViewFontSize(CCmdUI* pCmdUI) const
{
    const int percent = SizePercentFromCommand(pCmdUI->m_nID, ID_VIEW_FONT_SIZE_100);
    pCmdUI->SetRadio(COptions::FontSizePercent == percent);
}

void CMainFrame::OnConfigure()
{
    const bool restart = CSettingsSheet::ShowSettings();

    // Rebuild the toolbar so icons (e.g. the filter indicator) reflect the new settings
    RebuildToolBar();

    // Save settings in case the application exits abnormally
    PersistedSetting::WritePersistedProperties();

    if (restart)
    {
        CDirStatApp::Get()->RestartApplication();
    }
}

void CMainFrame::OnFontSizeChanged(const int oldPercent, const int newPercent)
{
    if (oldPercent != 0 || newPercent != 0) return;

    // Keep modal controls and their persisted dimensions at the same scale until they close.
    m_fontChangePending = !::IsWindowEnabled(m_hWnd);
    if (m_fontChangePending) return;

    const int previousPercent = GetFontSizePercent();
    const int fontPercent = ResolveTextScalePercent(COptions::FontSizePercent);
    const int toolBarPercent = ResolveTextScalePercent(COptions::ToolBarSizePercent);
    const bool toolBarChanged = toolBarPercent != GetToolBarSizePercent();
    // Menu item measurements remain cached until the menu closes.
    if (fontPercent != previousPercent) EndMenu();
    COptions::RescaleFontDependentState(previousPercent, fontPercent);
    SetFontSizePercent(fontPercent);
    SetToolBarSizePercent(toolBarPercent);
    DrawTextCache::Get().ClearCache();
    ApplyAppFont(m_hWnd, previousPercent);
    RebuildToolBar(toolBarChanged);
    UpdatePaneText();
    RedrawWindow(RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE | RDW_ALLCHILDREN);
}

void CMainFrame::OnSysColorChange()
{
    // Redraw menus for dark mode
    if (DarkMode::SetAppDarkMode()) EndMenu();
    DrawTextCache::Get().ClearCache();
    RebuildToolBar();
    EnumThreadWindows(GetCurrentThreadId(), [](const HWND window, LPARAM) -> BOOL
    {
        if (CWnd::FindAttached(window) == nullptr && !IsWindowClass(window, TOOLTIPS_CLASSW)) return TRUE;

        DarkMode::AdjustControls(window);
        NotifyAppearanceChanged(window);
        ApplyMenuFont(window);
        ::RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        return TRUE;
    }, 0);
}

void CMainFrame::OnSettingChange(UINT /*flags*/, LPCTSTR /*section*/)
{
    CallDefaultHandler();
    OnSysColorChange();
    OnFontSizeChanged(0, 0);
}

UINT CMainFrame::OnPowerBroadcast(UINT, LPARAM)
{
    OnSysColorChange();
    return true;
}

LRESULT CMainFrame::OnUahDrawMenu(const WPARAM wParam, const LPARAM lParam) const
{
    return DarkMode::HandleMenuMessage(CurrentMessage().message, wParam, lParam, *this);
}

void CMainFrame::OnNcPaint()
{
    // Update the bottom of the menu bar that is not properly painted
    CallDefaultHandler();
    DarkMode::DrawMenuClientArea(*this);
}

bool CMainFrame::OnNcActivate(bool /*bActive*/)
{
    // Update the bottom of the menu bar that is not properly painted
    const bool ret = CallDefaultHandler() != 0;
    DarkMode::DrawMenuClientArea(*this);
    return ret;
}

bool CMainFrame::CreateFromResource(const UINT nIDResource)
{
    if (!CFrameWnd::CreateFromResource(nIDResource))
    {
        return false;
    }

    Localization::UpdateMenu(GetMenu());
    ApplyMenuFont(m_hWnd);
    Localization::UpdateDialogs(*this);
    UpdateFrameTitleForScan();

    return true;
}

void CMainFrame::OnToolsWatcher() const
{
    const bool visible = !GetFileTabbedView()->IsTabVisible(FileTab::Watcher);
    GetFileTabbedView()->SetTabVisible(FileTab::Watcher, visible);
    if (visible)
    {
        GetFileTabbedView()->SetActiveTab(FileTab::Watcher);
    }
}

static FileTab ToolTabForCommand(const UINT commandId)
{
    return commandId == ID_TOOLS_PERMISSIONS ? FileTab::Permissions : FileTab::StorageAnalytics;
}

void CMainFrame::OnToolsTab(const UINT commandId) const
{
    const FileTab tab = ToolTabForCommand(commandId);
    m_fileTabbedView->SetTabVisible(tab, !m_fileTabbedView->IsTabVisible(tab));
    // A canceled permissions scan leaves the tab hidden.
    if (m_fileTabbedView->IsTabVisible(tab)) m_fileTabbedView->SetActiveTab(tab);
}

void CMainFrame::OnUpdateToolsTab(CCmdUI* pCmdUI) const
{
    const bool visible = m_fileTabbedView->IsTabVisible(ToolTabForCommand(pCmdUI->m_nID));
    pCmdUI->SetCheck(visible);
    pCmdUI->Enable(visible || CWinDirStatModel::Get()->IsScanSettled());
}

void CMainFrame::OnViewWindowLayout()
{
    const int idx = m_wndToolBar.GetButtonIndex(ID_VIEW_WINDOW_LAYOUT);
    CRect btnRect;
    m_wndToolBar.GetButtonRect(idx, btnRect);
    btnRect = m_wndToolBar.ToScreen(btnRect);
    m_layoutPopup.ShowAtButton(btnRect);
}

void CMainFrame::BuildSplitterLayout()
{
    // The splitters persist; a layout only changes their orientations and the nested splitter's slot.
    const auto& layout = CLayoutPopup::CurrentLayout();
    m_splitter.SetOrientation(layout.orientation);
    m_subSplitter.SetOrientation(layout.subOrientation);
    SetWindowLongPtrW(m_subSplitter.Handle(), GWLP_ID, m_splitter.PaneId(layout.subPane));
    m_splitter.ClearPaneTracking();
    m_subSplitter.ClearPaneTracking();

    // Attach each stable view and its visibility action to the owning splitter.
    const std::array<CWinDirStatPane*, 3> views{ GetFileTabbedView(), GetExtensionView(), GetVisualizationPane() };
    for (const auto [slot, viewType] : std::views::enumerate(layout.views))
    {
        auto& splitter = slot == 0 ? m_splitter : m_subSplitter;
        const int pane = slot == 0 ? 1 - layout.subPane : static_cast<int>(slot) - 1;
        const HWND window = views[viewType]->Handle();
        SetParent(window, splitter.Handle());
        SetWindowLongPtrW(window, GWLP_ID, splitter.PaneId(pane));
        if (viewType == VT_ALLFILES) continue;

        splitter.TrackPane(pane, [this, viewType](const bool visible)
        {
            if (viewType == VT_VISUALIZATION) ShowVisualization(visible);
            else
            {
                GetExtensionView()->ShowTypes(visible);
                COptions::ShowFileTypes = visible;
            }
        }, [this] { ApplyPaneVisibility(); });
    }
}

void CMainFrame::RebuildLayout(const bool resetPositions)
{
    if (resetPositions)
    {
        COptions::MainSplitterPos = -1.0;
        COptions::SubSplitterPos  = -1.0;
    }

    BuildSplitterLayout();
    m_splitter.SetStorage(COptions::MainSplitterPos.Ptr());
    m_subSplitter.SetStorage(COptions::SubSplitterPos.Ptr());

    // The reused splitters may keep their size, so lay out their reassigned panes explicitly.
    UpdateLayout();
    m_splitter.UpdateLayout();
    m_subSplitter.UpdateLayout();

    ApplyPaneVisibility();

    DarkMode::AdjustControls(Handle());
    GetFileTabbedView()->RedrawWindow();
    GetActiveVisualization()->RedrawWindow();
    GetExtensionView()->RedrawWindow();
}
