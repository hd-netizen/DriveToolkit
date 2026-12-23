// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "PacMan.h"
#include "FileTabbedView.h"
#include "Dialogs/ProgressDlg.h"
#include "LayoutPopup.h"
#include "FolderGraph.h"
#include "ExplorerPane.h"

namespace DriveToolkit::PdfTools { struct Scratch; }
class CWdsSplitterWnd;
class CMainFrame;

class CFileTreeView;
class CExtensionView;
class CVisualizationPane;

//
// The "logical focus" can be
// - on the Directory List
// - on the Extension List
// Although these windows can lose the real focus, for instance
// when a dialog box is opened, the logical focus will not be lost.
//
enum LOGICAL_FOCUS : uint8_t
{
    LF_NONE             = 0,
    LF_FILETREE         = 1 << 0,
    LF_DUPELIST         = 1 << 1,
    LF_TOPLIST          = 1 << 2,
    LF_SEARCHLIST       = 1 << 3,
    LF_WATCHERLIST      = 1 << 4,
    LF_PERMSLIST        = 1 << 5,
    LF_EXTLIST          = 1 << 6,
    LF_STORAGEANALYTICS = 1 << 7,
};

//
// CSettingsSheet.
//
class CSettingsSheet final : public MessageTarget<CSettingsSheet, CPropertySheet>
{
public:
    CSettingsSheet();
    void SetRestartRequired(const int darkMode, const int language)
    {
        m_restartRequest = darkMode != m_initialDarkMode || language != m_initialLanguage;
    }
    bool OnInitDialog() override;
    static bool ShowSettings(int initialPage = -1, bool refreshOnFilteringChange = true);

    bool m_restartApplication = false; // [out]
    int m_initialPage = -1;

protected:
    bool OnCommand(WPARAM wParam, LPARAM lParam) override;
    bool OnEraseBkgnd(CDC* pDC) const;
    bool ConfirmApply(UINT command) override;
    void OnApplied(UINT command) override;

    const int m_initialDarkMode = COptions::DarkMode;
    const int m_initialLanguage = COptions::LanguageId;
    bool m_restartAfterApply = false;
    bool m_restartRequest = false;
    bool m_alreadyAsked = false;

public:
    static std::span<const RouteEntry> Routes();

};

//
// CWdsSplitterWnd. A CSplitterWnd with 2 columns or rows, which
// knows about the current split ratio and retains it even when resized.
//
class CWdsSplitterWnd final : public MessageTarget<CWdsSplitterWnd, CSplitterWnd>
{
public:
    CWdsSplitterWnd(double * splitterPos);
    void StopTracking(bool bAccept) override;
    void SetSplitterPos(double pos);
    void RestoreSplitterPos(double posIfVirgin);
    void ResetUserPosition() { m_wasTrackedByUser = false; }
    void SetStorage(double* ptr) { m_userSplitterPos = ptr; m_wasTrackedByUser = (*ptr > 0.0 && *ptr < 1.0); }
    void ClearPaneTracking();
    void TrackPane(int pane, std::function<void(bool)> onToggle, std::function<void()> onMinimize);

protected:
    bool PreCreateWindow(CREATESTRUCT& cs) override;
    void OnTrackingChanged(bool tracking) override;

    struct PaneTracking
    {
        std::function<void(bool)> onToggle;
        std::function<void()> onMinimize;
    };

    double m_splitterPos{0};    // Current split ratio
    bool m_wasTrackedByUser;    // True as soon as user has modified the splitter position
    double * m_userSplitterPos; // Split ratio as set by the user
    PaneTracking m_paneTracking[2];

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnSize(UINT nType, int cx, int cy);
};

//
// CPacmanControl. Pacman on the status bar.
//
class CPacmanControl final : public MessageTarget<CPacmanControl, CWnd>
{
public:
    CPacmanControl() = default;
    void Drive();
    void Start();
    void Stop();

protected:
    CPacman m_pacman;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnPaint();
    int OnCreate(LPCREATESTRUCT lpCreateStruct);
    bool OnEraseBkgnd(CDC* pDC);
};

class CWatcherFilterEdit final : public MessageTarget<CWatcherFilterEdit, CEdit>
{
public:
    bool PreprocessMessage(MSG* message) override;
    static std::span<const RouteEntry> Routes();

private:
    void OnChange();
    void OnPaint();
    bool m_valid = true;
};

//
// CMainFrame. The main application window.
//
class CWorkspaceButton final : public CButton
{
public:
    bool nav = false;
    bool active = false;
    int moduleIcon = -1;
    void DrawItem(LPDRAWITEMSTRUCT item) override;
};

class CMainFrame final : public MessageTarget<CMainFrame, CFrameWnd>
{
protected:
    static constexpr DWORD WM_CALLBACKUI = WM_APP + 1;
    static UINT s_TaskBarMessage;
    inline static CMainFrame* s_Singleton = nullptr;

public:
    CMainFrame();
    ~CMainFrame() override;

    void InitialShowWindow();
    void InvokeInMessageThread(std::function<void()> callback) const;

    void RestoreVisualizationPane(bool force = false);
    void ExpandFileTabbedView();
    void RestoreSplitterPositions();
    void ApplyPaneVisibility(bool restoreDuringScan = false);

    // The main panes; the splitters only arrange them
    std::unique_ptr<CFileTabbedView> m_fileTabbedView;
    std::unique_ptr<CExtensionView> m_extensionView;
    std::unique_ptr<CVisualizationPane> m_visualizationPane;
    CFileTreeView* GetFileTreeView() const
    {
        return static_cast<CFileTreeView*>(m_fileTabbedView->GetPane(FileTab::Tree));
    }
    CFileTabbedView* GetFileTabbedView() const { return m_fileTabbedView.get(); }
    CExtensionView* GetExtensionView() const { return m_extensionView.get(); }
    GraphPane GetGraphPaneType() const;
    void SelectGraphPane(GraphPane pane);
    void ShowVisualization(bool show) const;
    bool IsVisualizationShown() const;
    CWinDirStatPane* GetVisualizationPane() const;
    CWinDirStatPane* GetActiveVisualization() const;

    void CreateProgress(ULONGLONG range);
    void UpdateProgressRange(ULONGLONG range);
    void SetProgressComplete();
    void SuspendState(bool suspend);
    bool IsScanSuspended() const { return m_scanSuspend; }

    void UpdateProgress();

    void SetLogicalFocus(LOGICAL_FOCUS lf);
    LOGICAL_FOCUS GetLogicalFocus() const { return m_logicalFocus; }
    void MoveFocus(LOGICAL_FOCUS logicalFocus);
    void UpdatePaneText();

    bool OnCreateClient() override;
    bool PreCreateWindow(CREATESTRUCT& cs) override;

    void CreateStatusProgress();
    void CreatePacmanProgress();
    void LayoutProgress();
    void DestroyProgress();

    void SetStatusPaneText(const CDC& cdc, CStatusBar::PaneId pane, const std::wstring& text, int minWidth = 0);

    UINT_PTR m_timer = 0;           // Timer for updating the display
    bool m_progressVisible = false; // True while progress must be shown (either pacman or progress bar)
    bool m_scanSuspend = false;     // True if the scan has been suspended
    bool m_placementRestored = false;
    bool m_fontChangePending = false;
    bool m_shuttingDown = false;    // Marks the process is shutting down so we can exit timers
    ULONGLONG m_progressRange = 0;  // Progress range. A range of 0 means Pacman should be used.
    ULONGLONG m_progressPos = 0;    // Progress position (<= progressRange, or an item count when m_progressRange == 0)
    CItem* m_workingItem = nullptr;

    CWdsSplitterWnd m_subSplitter{ COptions::SubSplitterPos.Ptr() }; // Nested splitter holding two of the panes
    std::array<CWorkspaceButton, 7> m_navigation;
    std::array<CWorkspaceButton, 5> m_moduleTiles;
    CWorkspaceButton m_homeButton;
    std::array<HWND, 8> m_pdfSettings{};
    std::filesystem::path m_pdfSource, m_pdfOutput;
    std::vector<std::unique_ptr<Gdiplus::Bitmap>> m_pdfPreview;
    std::vector<int> m_pdfPageOffsets;
    int m_pdfScroll=0,m_pdfScrollMax=0;
    bool m_pdfAdvanced=false,m_pdfTargetSync=false,m_pdfTargetValid=false;
    double m_pdfSourceMB=0,m_pdfTargetMB=0;
    std::wstring m_pdfInfo, m_pdfResult;
    unsigned m_pdfPage = 1, m_pdfPages = 0;
    bool m_pdfCompare = false, m_pdfTrialReady = false, m_pdfTargetMet = true;
    double m_pdfZoom=1.0, m_pdfPanX=0.0, m_pdfPanY=0.0;
    int m_pdfRenderDpi=96;
    CRect m_pdfViewport;
    std::shared_ptr<DriveToolkit::PdfTools::Scratch> m_pdfScratch;
    HWND m_pdfTarget{},m_pdfPercent{},m_pdfSlider{},m_pdfAdvancedToggle{},m_pdfScrollBar{};
    std::array<HWND,3> m_pdfPresets{};
    void SetPdfTarget(double mb, UINT editing=0);
    void OnPdfTargetChanged(UINT id);
    void OnPdfTargetButton(UINT id);
    LRESULT OnPdfSlider(WPARAM,LPARAM);
    LRESULT OnPdfScrollBar(WPARAM,LPARAM);
    void SyncPdfScrollBar();
    void ScrollPdfToPage(unsigned page);
    CWorkspaceButton m_pdfZoomButton, m_pdfOpenButton, m_pdfSaveButton;
    bool OnPdfWheel(UINT keys, short delta, CPoint screen);
    void SavePdfPreview();
    void CreatePdfSettings();
    void LayoutPdfSettings(int x, int y, int width, bool show);
    std::vector<std::filesystem::path> m_pageInputs;
    HWND m_pageList{}, m_pageRange{};
    void EditPdfPages(UINT id);
    void OnPageSelected(UINT) { RefreshWorkspace(); }
    void RefreshPageList(int selected);
    void ChoosePdf();
    void PreviewPdf();
    void OnPdfSettingsChanged(UINT);
    void PaintPdf(HDC dc, const CRect& bounds);
    CWorkspaceButton m_scanButton, m_exportButton, m_extraButton, m_copyButton, m_importButton, m_advancedButton, m_layoutButton,
        m_folderOptions, m_flattenButton, m_fitGraph, m_quickButton;
    CFolderGraph m_folderGraph;
    CExplorerPane m_explorer{m_folderGraph};
    bool m_explorerDetails = false;
    const CItem* m_graphRoot = nullptr;
    bool ShowsFolderGraph() const;
    void ShowFolderOptions();
    void ShowAnalyzerLayout();
    void ExportFilingList(bool transfer = false);
    void SendExplorerSelectionToAudit();
    void RunTransfer(bool verifyOnly = false, const std::wstring& resumeJob = {});
    void ExportPhotoFilingList(bool preview = false);
    void RunGeneralAudit();
    void OpenPhotoAudit();
    void RunSnapshotComparison();
    void LoadExplorerBackupStatus(const std::wstring& report);
    void RememberFilingList(const std::wstring& root, const std::wstring& path);
    void ChooseTransferMethod();
    void RunMultiDestinationTransfer();
    std::wstring m_transferSource, m_transferTarget, m_filingList;
    CWnd m_copyPreview, m_copySourcePreview, m_beforeTree, m_afterTree;
    std::array<HWND,4> m_copyDepth{};
    std::array<int,2> m_copyLayer{1,1};
    void ApplyCopyDepth(int index);
    void OnCopyDepth(UINT id);
    DriveToolkit::GeneralAuditPlan m_sample;
    DriveToolkit::GeneralAuditOptions m_settings;
    std::vector<std::wstring> m_extensions;
    std::wstring m_beforeLabel, m_afterLabel;
    bool m_comparePhotos = false;
    std::vector<std::wstring> m_beforePhotos, m_afterPhotos;
    bool m_auditConfigured = false;
    void RefreshSample(bool automatic = false);
    void SaveSample();
    void CompareSample(std::vector<std::filesystem::path>& before, std::vector<std::filesystem::path>& after,
        uint64_t sourceBytes, uint64_t sampledBytes, std::optional<std::uint64_t> population = {}, std::optional<std::uint64_t> selected = {});
    unsigned m_photoAuditPercent = 20;
    bool m_photoKeepCompanions = true, m_photoKeepSingletons = true;
    unsigned m_flattenThreshold = 0;
    bool m_adoptFilingLayout = true;
    void RefreshCopyPreview();
    bool ImportFilingLists();
    std::map<HTREEITEM,std::wstring> m_copyDetails,m_copySourceDetails;
    std::wstring m_copyStatus, m_driveStatus, m_savedListStatus;
    ULONGLONG m_savedListUntil = 0;
    MessageResult OnNotify(WPARAM wParam, LPARAM lParam) override;
    bool m_copyPreviewReady = false, m_sourceFromList = false;
    std::wstring m_copySelection;
    std::uint64_t m_sampleSeed = 0;
    unsigned m_randomPercent = 0;
    std::wstring m_photoPattern;
    int m_flattenDepth = -1;
    bool IsAuditReady() const;
    bool m_workspaceScanSettled = false;
    bool m_workspaceRunning = false, m_workspaceLoaded = false, m_workspaceReady = false;
    ULONGLONG m_driveRefreshAt = 0;
    bool m_pdfEngineAvailable = false;
    bool m_workspaceHasRoot = false;
    unsigned m_workspacePage = 7; // Module launcher
    CRect m_workspace;
    bool CreateWorkspace();
    bool ShowsExplorer() const;
    void SelectWorkspace(UINT page);
    void ShowAdvancedMenu();
    void ShowQuickActions();
    enum class RetirementAction { ImportSelection, ExportTemplate, ExportReports };
    void RunRetirementAssistant(RetirementAction action);
    void ExportRecoveryTemplate() { RunRetirementAssistant(RetirementAction::ExportTemplate); }
    void ShowExplorerTab(FileTab tab);
    void OnUpdateWorkspaceTreemap(CCmdUI* action) const;
    void LayoutClient(const CRect& client) override;
    void OnWorkspaceCommand(UINT id);
    void OpenWorkspaceSearch();
    void RefreshWorkspace();
    void PollWorkspace();
    void CompressLocalPdf();
    void PackLocalDownloads();
    void ConvertLocalMarkdown();
    void OnWorkspacePaint();
    HBRUSH OnWorkspaceColor(CDC* dc, WindowRef window, UINT type);

    CWdsSplitterWnd m_splitter{ COptions::MainSplitterPos.Ptr() };    // Holds the nested splitter and the remaining pane
    CLayoutPopup m_layoutPopup;                                        // Floating layout-picker popup

    CStatusBar m_wndStatusBar; // Status bar
    CWatcherFilterEdit m_watcherFilter;
    CWdsProgressCtrl m_progress;  // Progress control. Is Create()ed and Destroy()ed again every time.
    CPacmanControl m_pacman;      // Static control for Pacman
    LOGICAL_FOCUS m_logicalFocus = LF_NONE; // Which view has the logical focus

    CComPtr<ITaskbarList3> m_taskbarList;
    TBPFLAG m_taskbarButtonState = TBPF_INDETERMINATE;
    TBPFLAG m_taskbarButtonPreviousState = TBPF_INDETERMINATE;

    // Cached values for cleanup menu queries (updated asynchronously)

static std::span<const RouteEntry> Routes();

protected:
    void PostNcDestroy() override;
    void SavePersistentAttributes() const override;
    void OnEndSession(bool ending) const;
    CCmdTarget* GetCommandTarget() const override { return CWinDirStatModel::Get(); }
    int OnCreate(LPCREATESTRUCT lpCreateStruct);
    void OnSetFocus(WindowRef pOldWnd);
    void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
    LRESULT OnEnterSizeMove(WPARAM, LPARAM) const;
    LRESULT OnExitSizeMove(WPARAM, LPARAM) const;
    LRESULT OnCallbackRequest(WPARAM, LPARAM lParam);
    void OnTimer(UINT_PTR nIDEvent);
    void OnClose();
    void OnSize(UINT nType, int cx, int cy);
    void OnUpdateViewShowVisualization(CCmdUI* pCmdUI) const;
    void OnUpdateViewTreeMapSize(CCmdUI* pCmdUI);
    void OnUpdateViewAbsolutePercentages(CCmdUI* pCmdUI);
    void OnUpdateViewShowFileTypes(CCmdUI* pCmdUI) const;
    void OnUpdateViewGroupUnregisteredTypes(CCmdUI* pCmdUI) const;
    void OnUpdateViewShowWatcher(CCmdUI* pCmdUI) const;
    void OnViewShowVisualization();
    void OnViewTreeMapStyle(UINT commandId);
    void OnUpdateViewTreeMapStyle(CCmdUI* pCmdUI) const;
    void OnViewGraphPreset(UINT commandId);
    void OnUpdateViewGraphPreset(CCmdUI* pCmdUI) const;
    void OnViewZoomAnimation() const;
    void OnUpdateViewZoomAnimation(CCmdUI* pCmdUI) const;
    void OnViewGraphPane(UINT commandId);
    void OnUpdateViewGraphPane(CCmdUI* pCmdUI) const;
    void OnViewTreeMapSize(UINT commandId);
    void OnViewAbsolutePercentages() const;
    void OnViewShowFileTypes();
    void OnViewGroupUnregisteredTypes() const;
    void OnViewTreeMapOverlay(UINT commandId) const;
    void OnUpdateViewTreeMapOverlay(CCmdUI* pCmdUI) const;
    void OnViewAllFiles() { ShowExplorerTab(FileTab::Tree); }
    void OnViewLargestFiles() { ShowExplorerTab(FileTab::Largest); }
    void OnViewDuplicateFiles() { ShowExplorerTab(FileTab::Duplicates); }
    void OnViewSearchResults() { ShowExplorerTab(FileTab::Search); }
    void OnViewFontSize(UINT commandId);
    void OnUpdateViewFontSize(CCmdUI* pCmdUI) const;
    void OnToolsWatcher();
    void OnWatcherStart();
    void OnUpdateWatcherStart(CCmdUI* pCmdUI);
    void OnWatcherPause();
    void OnUpdateWatcherPause(CCmdUI* pCmdUI);
    void OnWatcherAutoScroll();
    void OnUpdateWatcherAutoScroll(CCmdUI* pCmdUI);
    void OnWatcherClear();
    void OnUpdateWatcherClear(CCmdUI* pCmdUI);
    void OnToolsTab(UINT commandId);
    void OnUpdateToolsTab(CCmdUI* pCmdUI) const;
    void OnViewWindowLayout();
    void OnConfigure();
    void OnDestroy();
    LRESULT OnTaskButtonCreated(WPARAM, LPARAM);
    UINT OnPowerBroadcast(UINT, LPARAM);
    void OnSysColorChange();
    void OnAppearanceChanged() override;
    void OnSettingChange(UINT, LPCTSTR);
    LRESULT OnUahDrawMenu(WPARAM wParam, LPARAM lParam) const;
    void OnNcPaint();
    bool OnNcActivate(bool bActive);
    bool OnEraseBkgnd(CDC* dc);
public:
    static CMainFrame* Get() { return s_Singleton; }
    static std::wstring GetFullBaseTitle();
    void UpdateFrameTitleForScan(std::wstring_view scanName = {});
    void UpdateAllPanes(CWnd* sender, MODEL_CHANGE change, CItem* item);
    void RebuildLayout(bool resetPositions = false);
    bool CreateFromResource(UINT nIDResource) override;

private:
    void OnFontSizeChanged(int oldPercent, int newPercent) override;
    void BuildSplitterLayout();
};

inline std::span<const RouteEntry> CSettingsSheet::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}

inline std::span<const RouteEntry> CWdsSplitterWnd::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnSize>(WM_SIZE),
    };
    return entries;
}

inline std::span<const RouteEntry> CPacmanControl::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnCreate>(WM_CREATE),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}

inline std::span<const RouteEntry> CWatcherFilterEdit::Routes()
{
    static constexpr std::array entries
    {
        Route::ReflectControl<&OnChange>(EN_CHANGE),
        Route::Window<&OnPaint>(WM_NCPAINT),
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnPaint>(WM_PRINT),
    };
    return entries;
}

inline std::span<const RouteEntry> CMainFrame::Routes()
{
    static constexpr std::array entries
    {
        Route::Control<&OnWorkspaceCommand>(BN_CLICKED, 33000, 33024),
        Route::Command<&OnWorkspaceCommand>(33001, 33009),
        Route::Control<&OnWorkspaceCommand>(BN_CLICKED, 33500, 33508),
        Route::Control<&OnPageSelected>(LBN_SELCHANGE, 33520, 33520),
        Route::Control<&OnPdfTargetChanged>(EN_CHANGE,33518,33518),
        Route::Control<&OnPdfTargetChanged>(EN_CHANGE,33522,33522),
        Route::Control<&OnPdfTargetButton>(BN_CLICKED,33524,33527),
        Route::Control<&OnCopyDepth>(BN_CLICKED,33530,33533),
        Route::Window<&OnPdfSlider>(WM_HSCROLL),
        Route::Window<&OnPdfScrollBar>(WM_VSCROLL),
        Route::Window<&OnPdfWheel>(WM_MOUSEWHEEL),
        Route::Control<&OnPdfSettingsChanged>(CBN_SELCHANGE, 33510, 33515),
        Route::Control<&OnPdfSettingsChanged>(BN_CLICKED, 33516, 33517),
        Route::Command<&OnWorkspaceCommand>(ID_WORKSPACE_TREEMAP, ID_WORKSPACE_ADVANCED),
        Route::Update<&OnUpdateWorkspaceTreemap>(ID_WORKSPACE_TREEMAP),
        Route::Window<&OnWorkspacePaint>(WM_PAINT),
        Route::Window<&OnWorkspaceColor>(WM_CTLCOLOR),
        Route::Command<&OnConfigure>(ID_CONFIGURE),
        Route::Command<&OnViewShowFileTypes>(ID_VIEW_SHOWFILETYPES),
        Route::Command<&OnViewGroupUnregisteredTypes>(ID_VIEW_GROUP_TYPES),
        Route::Command<&OnViewShowVisualization>(ID_VIEW_SHOWVISUALIZATION),
        Route::Command<&OnViewTreeMapStyle>(ID_VIEW_TREEMAP_ROWS, ID_VIEW_TREEMAP_MOORE),
        Route::Command<&OnViewGraphPreset>(ID_VIEW_GRAPH_PRESET_CLASSIC, ID_VIEW_GRAPH_PRESET_CUSTOM),
        Route::Command<&OnViewZoomAnimation>(ID_VIEW_ZOOM_ANIMATION),
        Route::Command<&OnViewGraphPane>(ID_VIEW_FLAMEGRAPH),
        Route::Command<&OnViewGraphPane>(ID_VIEW_SUNBURST),
        Route::Command<&OnViewTreeMapSize>(ID_TREEMAP_LOGICAL_SIZE, ID_TREEMAP_PHYSICAL_SIZE),
        Route::Command<&OnViewAbsolutePercentages>(ID_VIEW_ABSOLUTE_PERCENTAGES),
        Route::Window<&OnEnterSizeMove>(WM_ENTERSIZEMOVE),
        Route::Window<&OnExitSizeMove>(WM_EXITSIZEMOVE),
        Route::Window<&OnCallbackRequest>(WM_CALLBACKUI),
        Route::Window<&OnUahDrawMenu>(DarkMode::WM_UAHDRAWMENU),
        Route::Window<&OnUahDrawMenu>(DarkMode::WM_UAHDRAWMENUITEM),
        Route::Registered<&OnTaskButtonCreated>(s_TaskBarMessage),
        Route::Update<&OnUpdateViewShowVisualization>(ID_VIEW_SHOWVISUALIZATION),
        Route::Update<&OnUpdateViewTreeMapStyle>(ID_VIEW_TREEMAP_ROWS, ID_VIEW_TREEMAP_MOORE),
        Route::Update<&OnUpdateViewGraphPreset>(ID_VIEW_GRAPH_PRESET_CLASSIC, ID_VIEW_GRAPH_PRESET_CUSTOM),
        Route::Update<&OnUpdateViewZoomAnimation>(ID_VIEW_ZOOM_ANIMATION),
        Route::Update<&OnUpdateViewGraphPane>(ID_VIEW_FLAMEGRAPH),
        Route::Update<&OnUpdateViewGraphPane>(ID_VIEW_SUNBURST),
        Route::Update<&OnUpdateViewShowFileTypes>(ID_VIEW_SHOWFILETYPES),
        Route::Update<&OnUpdateViewGroupUnregisteredTypes>(ID_VIEW_GROUP_TYPES),
        Route::Update<&OnUpdateViewTreeMapSize>(ID_TREEMAP_LOGICAL_SIZE, ID_TREEMAP_PHYSICAL_SIZE),
        Route::Update<&OnUpdateViewAbsolutePercentages>(ID_VIEW_ABSOLUTE_PERCENTAGES),
        Route::Command<&OnViewTreeMapOverlay>(ID_TREEMAP_SHOW_EXTENSIONS, ID_TREEMAP_SHOW_FOLDER_FRAMES),
        Route::Update<&OnUpdateViewTreeMapOverlay>(ID_TREEMAP_SHOW_EXTENSIONS, ID_TREEMAP_SHOW_FOLDER_FRAMES),
        Route::Update<&OnUpdateViewShowWatcher>(ID_TOOLS_WATCHER),
        Route::Window<&OnClose>(WM_CLOSE),
        Route::Window<&OnEndSession>(WM_ENDSESSION),
        Route::Window<&OnCreate>(WM_CREATE),
        Route::Window<&OnDestroy>(WM_DESTROY),
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnSysColorChange>(WM_SYSCOLORCHANGE),
        Route::Window<&OnSettingChange>(WM_SETTINGCHANGE),
        Route::Window<&OnPowerBroadcast>(WM_POWERBROADCAST),
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnNcPaint>(WM_NCPAINT),
        Route::Window<&OnNcActivate>(WM_NCACTIVATE),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
        Route::Window<&OnSetFocus>(WM_SETFOCUS),
        Route::Window<&OnKeyDown>(WM_KEYDOWN),
        Route::Command<&OnViewAllFiles>(ID_VIEW_ALL_FILES),
        Route::Command<&OnViewLargestFiles>(ID_VIEW_LARGEST_FILES),
        Route::Command<&OnViewDuplicateFiles>(ID_VIEW_DUPLICATE_FILES),
        Route::Command<&OnViewSearchResults>(ID_VIEW_SEARCH_RESULTS),
        Route::Command<&OnViewFontSize>(ID_VIEW_FONT_SIZE_100, ID_VIEW_FONT_SIZE_USE_WINDOWS),
        Route::Update<&OnUpdateViewFontSize>(ID_VIEW_FONT_SIZE_100, ID_VIEW_FONT_SIZE_USE_WINDOWS),
        Route::Command<&OnToolsWatcher>(ID_TOOLS_WATCHER),
        Route::Command<&OpenWorkspaceSearch>(ID_SEARCH),
        Route::Command<&OpenPhotoAudit>(ID_TOOLKIT_PHOTO_AUDIT, ID_TOOLKIT_GENERAL_AUDIT),
        Route::Command<&RunSnapshotComparison>(ID_TOOLKIT_COMPARE_SNAPSHOT),
        Route::Command<&ExportRecoveryTemplate>(ID_TOOLKIT_RECOVERY_TEMPLATE),
        Route::Command<&OnWatcherStart>(ID_WATCHER_START),
        Route::Update<&OnUpdateWatcherStart>(ID_WATCHER_START),
        Route::Command<&OnWatcherPause>(ID_WATCHER_PAUSE),
        Route::Update<&OnUpdateWatcherPause>(ID_WATCHER_PAUSE),
        Route::Command<&OnWatcherAutoScroll>(ID_WATCHER_AUTOSCROLL),
        Route::Update<&OnUpdateWatcherAutoScroll>(ID_WATCHER_AUTOSCROLL),
        Route::Command<&OnWatcherClear>(ID_WATCHER_CLEAR),
        Route::Update<&OnUpdateWatcherClear>(ID_WATCHER_CLEAR),
        Route::Command<&OnToolsTab>(ID_TOOLS_PERMISSIONS),
        Route::Update<&OnUpdateToolsTab>(ID_TOOLS_PERMISSIONS),
        Route::Command<&OnToolsTab>(ID_TOOLS_STORAGE_ANALYTICS),
        Route::Update<&OnUpdateToolsTab>(ID_TOOLS_STORAGE_ANALYTICS),
        Route::Command<&OnViewWindowLayout>(ID_VIEW_WINDOW_LAYOUT),
    };
    return entries;
}
