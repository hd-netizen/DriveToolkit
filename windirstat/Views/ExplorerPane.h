// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "FolderGraph.h"
#include "ToolkitReports.h"
#include <map>

class CExplorerPane final : public MessageTarget<CExplorerPane, CWnd>
{
public:
    enum class Action { Export, Transfer, Audit, Layout, ScanLive };
    explicit CExplorerPane(CFolderGraph& graph) : m_graph(graph) {}
    ~CExplorerPane() override;
    bool Create(CWnd* parent, std::function<void(Action)> action);
    void Activate(bool active);
    void ResetInventory();
    void RefreshInventory();
    void RefreshTheme();
    void SetBackupStatuses(DriveToolkit::BackupStatuses statuses);
    void FocusSearch();
    void BrowseLive();
    const std::wstring& LiveFolder() const { return m_liveFolders[0]; }
    bool IsGraph() const { return m_mode == 1; }
    CItem* Folder() const { return m_mainFolder; }
    void RefreshSelection();
    bool Reviewing() const { return m_reviewing; }
    void PopulatePreview(HWND tree, const std::vector<std::filesystem::path>& paths, const wchar_t* emptyText,
        std::map<HTREEITEM,std::wstring>* details = nullptr, const std::vector<std::uint64_t>* sizes = nullptr) const;
    static std::span<const RouteEntry> Routes();

private:
    struct FileList
    {
        HWND window = nullptr;
        std::vector<CItem*> rows;
        CItem* folder = nullptr;
        int sort = 0;
        bool descending = false;
    };
    struct LiveEntry
    {
        std::wstring name, path;
        bool folder = false, reparse = false;
        std::uint64_t bytes = 0;
        FILETIME modified{};
    };
    struct LiveRequest { std::wstring path; size_t pane; std::uint64_t generation; };
    struct LiveResult { LiveRequest request; std::vector<LiveEntry> rows; DWORD error = 0; bool limited = false; };
    std::array<std::wstring, 2> m_liveFolders;
    std::array<std::vector<LiveEntry>, 2> m_liveRows;
    std::vector<LiveEntry> m_liveAll;
    std::array<int, 2> m_liveSort{};
    std::array<bool, 2> m_liveDescending{}, m_liveLimited{};
    std::array<DWORD, 2> m_liveErrors{};
    void SortLive(size_t pane);
    void ShowLiveCount(size_t pane);
    std::array<std::vector<std::wstring>, 2> m_liveBack, m_liveForward;
    std::array<std::atomic<std::uint64_t>, 2> m_liveGeneration{};
    std::array<std::optional<LiveRequest>, 2> m_livePending;
    std::array<std::optional<LiveResult>, 2> m_liveFinished;
    std::mutex m_liveMutex;
    std::condition_variable_any m_liveReady;
    std::jthread m_liveWorker;
    bool m_livePinned = false, m_liveSync = false;
    void QueueLive(std::wstring path, size_t pane, bool remember = true);
    void LiveWorker(std::stop_token stop);
    void PollLive();
    void FilterLive();
    void LeaveLive();
    bool LiveCommand(UINT id);
    MessageResult LiveNotify(const NMHDR* info, LPARAM lParam);
    struct SearchFrame { CItem* folder; size_t next = 0; };
    struct Filters
    {
        std::wstring name, extension, category, folder, backup;
        std::uint64_t minBytes = 0, maxBytes = UINT64_MAX;
        std::wstring modifiedAfter, modifiedBefore;
        int selected = 0;
        bool suggested = false;
    };

    CFolderGraph& m_graph;
    CFolderGraph m_peekGraph;
    std::function<void(Action)> m_action;
    HWND m_tree = nullptr, m_address = nullptr, m_addressEdit = nullptr, m_search = nullptr, m_scope = nullptr;
    HWND m_peekAddress = nullptr, m_peekText = nullptr, m_peekMode = nullptr, m_summary = nullptr, m_matches = nullptr;
    HWND m_gallery = nullptr, m_view = nullptr, m_previewText = nullptr;
    HIMAGELIST m_icons = nullptr, m_states = nullptr, m_largeIcons = nullptr;
    mutable std::unordered_map<std::wstring, int> m_fileIcons, m_largeFileIcons;
    mutable std::array<int, 4> m_documentGlyphs{-1, -1, -1, -1}, m_largeDocumentGlyphs{-1, -1, -1, -1};
    FileList m_main, m_peek;
    CItem* m_root = nullptr;
    HWND m_checkedTree = nullptr;
    std::array<HWND, 16> m_crumbButtons{};
    std::array<CItem*, 16> m_crumbFolders{};
    void LayoutPath(bool peek, int left, int top, int width);
    void UpdateLayerCheck();
    int m_layerState = 0;
    static LRESULT CALLBACK HeaderClick(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK CheckClick(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    CItem* m_mainFolder = nullptr;
    CItem* m_peekFolder = nullptr;
    CItem* m_peekFile = nullptr;
    CItem* m_peekBuilding = nullptr;
    size_t m_peekNext = 0;
    std::map<std::wstring_view, size_t> m_peekBreakdown;
    std::vector<CItem*> m_mainBack, m_mainForward, m_peekBack;
    std::vector<SearchFrame> m_searchStack;
    std::unordered_map<CItem*, HTREEITEM> m_treeItems;
    std::unordered_map<std::wstring, int> m_galleryImages, m_galleryRequests;
    std::deque<std::wstring> m_galleryOrder;
    std::wstring m_query;
    DriveToolkit::BackupStatuses m_backup;
    std::unordered_set<const CItem*> m_filteredGraph;
    bool m_filterGraph = false, m_showText = false;
    std::shared_ptr<Gdiplus::Bitmap> m_peekImage;
    int m_peekImagePolls = 0;
    struct DocumentPreviewJob { std::wstring path; bool pdf; std::uint64_t generation; };
    struct DocumentPreviewResult
    {
        std::shared_ptr<Gdiplus::Bitmap> image;
        std::wstring text;
        std::uint64_t generation = 0;
    };
    std::atomic<std::uint64_t> m_documentGeneration{};
    std::mutex m_documentMutex;
    std::condition_variable_any m_documentReady;
    std::optional<DocumentPreviewJob> m_documentPending;
    std::optional<DocumentPreviewResult> m_documentFinished;
    std::jthread m_documentWorker;
    bool m_documentLoading = false;
    CRect m_imageArea;
    Filters m_filter;
    bool m_active = false, m_pinned = false, m_syncing = false, m_peekDirty = false, m_searching = false;
    bool m_galleryPending = false, m_reviewing = false, m_searchDebounced = false, m_editingAddress = false;
    bool m_autoColumns = true;
    int m_searchScope = 0;
    int m_mode = 0, m_rightMode = 0, m_drag = 0, m_leftSplit = -1, m_rightSplit = -1;
    CRect m_body;

    HWND AddControl(const wchar_t* type, const wchar_t* title, DWORD style, int id, DWORD extended = 0);
    void AddColumns(HWND list, bool peek);
    void SaveColumns();
    void FitColumns(int width);
    void Layout();
    void SetMain(CItem* folder, bool remember = true);
    void SetPeek(CItem* folder, CItem* file = nullptr, bool remember = false);
    void FollowMain(CItem* item);
    void ShowPeekSummary();
    void PreviewFileContents();
    void PollImagePreview();
    void StartDocumentPreview(bool pdf);
    void RunDocumentPreview(std::stop_token stop);
    void ResetFilePreview();
    void StartSearch();
    void SearchBatch();
    bool Matches(const CItem& item) const;
    DriveToolkit::BackupStatus Backup(const CItem& item) const;
    void RefreshGraphScope();
    void DisplayRows(FileList& list, bool preserveFocus = false);
    void Sort(FileList& list);
    void BrowseBreadcrumb(bool right);
    void BeginAddress();
    void EndAddress(bool navigate);
    static LRESULT CALLBACK AddressKeys(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR context);
    void ShowFilters();
    void ShowColumns();
    void ShowSelection();
    void SaveBasket();
    void LoadBasket();
    void InsertTree(CItem* folder, HTREEITEM parent);
    void PopulateTree(HTREEITEM parent);
    void SyncTree();
    void ToggleCheck(FileList& list, int index);
    int FileIcon(std::wstring_view name, bool large = false) const;
    int GalleryImage(const CItem& item);
    CItem* Focused(HWND window, const FileList& list) const;
    void OnSize(UINT, int, int);
    void OnTimer(UINT_PTR timer);
    void OnPaint();
    HBRUSH OnCtlColor(CDC* dc, WindowRef window, UINT type);
    void OnLButtonDown(UINT, CPoint point);
    void OnLButtonUp(UINT, CPoint);
    void OnMouseMove(UINT, CPoint point);
    void OnCaptureChanged(WindowRef);
    bool OnSetCursor(WindowRef, UINT, UINT);
    bool OnCommand(WPARAM wParam, LPARAM lParam) override;
    MessageResult OnNotify(WPARAM wParam, LPARAM lParam) override;
};
