// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pch.h"
#include <condition_variable>
#include <deque>

class CFolderGraph final : public MessageTarget<CFolderGraph, CWnd>
{
public:
    void Reset();
    void ResetViewport();
    void ExpandAll();
    void InvalidateInventory() { m_contents.clear(); m_outline.clear(); }
    void SetAnalysis(bool enabled);
    void SetPhotoMode(bool photos);
    void TogglePreview();
    bool IsPreviewEnabled() const { return m_preview; }
    void ToggleExtraLayer();
    const auto& Rates() const { return m_rates; }
    const auto& ExtraLayers() const { return m_extraLayers; }
    std::vector<const CItem*> AuditImages(const CItem& folder, unsigned percentage) const;
    void SetAuditSelectionOnly(bool value) { m_auditSelectionOnly = value; InvalidateInventory(); }
    bool IsAuditSelectionOnly() const { return m_auditSelectionOnly; }
    bool IncludesInAudit(const CItem& item) const
    {
        return !m_auditSelectionOnly || MatchesSelection(item.GetPath(), m_otherSelection, m_otherExcluded);
    }
    static bool IsPicture(const CItem& item);
    void ChangeLayer(bool expand);
    void FocusSelection();
    void ClearFocus();
    void HideSelection();
    void RestoreHidden();
    CItem* Scope() const;
    std::vector<CItem*> Selection() const;
    int ExtractionState(const CItem& item) const;
    void SetExtraction(const CItem& item, bool include);
    void ClearExtraction();
    void CheckpointExtraction();
    bool UndoExtraction();
    void SetScope(const CItem* folder);
    void ShareExtraction(CFolderGraph& owner) { m_sharedExtraction = &owner; }
    void SetExplorerInteractions(bool enabled) { m_explorerInput = enabled; }
    std::function<void()> onExtractionChanged;
    std::function<void(const std::wstring&)> onFocus;
    std::function<bool(const CItem*)> isVisibleInExplorer;
    std::shared_ptr<Gdiplus::Bitmap> Thumbnail(const std::wstring& path) { return GetThumbnail(path); }
    void CancelQueuedThumbnails();
    bool HasFocusedFolder() const { return !m_scope.empty(); }
    static std::span<const RouteEntry> Routes();

private:
    struct FolderRow
    {
        const CItem* item;
        int depth;
        int parent = -1;
        double level = 0, last = -1;
        CRect box;
        bool expandable = false;
        bool compact = false;
    };
    bool m_analysis = false;
    std::vector<FolderRow> m_outline;
    std::unordered_set<const CItem*> m_collapsed;

    void BuildOutline(const CItem* root);
    void DrawOutline(HDC dc, const CRect& area, const CItem* root);
    const FolderRow* HitOutline(CPoint point) const;
    void ShowOutlineTip(CPoint point);
    void HideOutlineTip();
    void OnMouseLeave();
    HWND m_outlineTip = nullptr;
    const CItem* m_hoveredFolder = nullptr;
    std::wstring m_outlineTipText;
    bool m_trackingOutlineMouse = false;
    double m_outlineFitXScale = 1.0, m_outlineFitYScale = 1.0;
    int m_outlineDepth = 0;
    double m_outlineMinLevel = 0, m_outlineMaxLevel = 0;

    struct Node
    {
        std::wstring path, label;
        int parent, column, y = 0;
        bool folder, more = false;
        size_t offset = 0;
        CRect hit, disclosure, check;
        bool expanded = false, expandable = false;
        COLORREF color = 0;
        std::uint64_t size = 0;
        bool dummy = false;
        int sampleLayer = 0;
    };
    std::wstring m_scope;
    CFolderGraph* m_sharedExtraction = nullptr;
    bool m_explorerInput = false;
    std::wstring m_focusedPath;
    using SelectionPaths = std::unordered_set<std::wstring>;
    SelectionPaths m_selection, m_excluded, m_otherSelection, m_otherExcluded, m_hidden;
    std::optional<std::pair<SelectionPaths, SelectionPaths>> m_extractionUndo;
    std::wstring m_selectionAnchor;
    std::optional<CRect> m_selectionBox;
    bool m_boxSelecting = false, m_subtractBox = false, m_moved = false;
    bool IsSelected(std::wstring_view path) const;
    int ExtractionStateForPath(std::wstring_view path, bool folder) const;
    static bool MatchesSelection(std::wstring_view path, const SelectionPaths& included, const SelectionPaths& excluded);
    void SelectNode(const std::wstring& path, bool include);
    std::unordered_map<std::wstring, size_t> m_pageOffsets;
    std::vector<Node> m_nodes;
    std::unordered_map<std::wstring, bool> m_expanded;
    std::unordered_map<std::wstring, CPoint> m_positions;
    std::unordered_map<std::wstring, std::wstring> m_notes;
    struct FolderContents
    {
        std::vector<const CItem*> ranked;
        COLORREF color = 0;
    };
    std::unordered_map<const CItem*, FolderContents> m_contents;
    std::unordered_set<std::wstring> m_extraLayers;
    std::unordered_map<int, unsigned> m_rates;
    std::wstring m_dragPath, m_notePath;
    CEdit m_noteEdit;
    CPoint m_dragStart, m_dragOrigin;
    double m_zoom = 1.0, m_fitZoom = 1.0;
    bool m_fit = true, m_showAll = false;
    double m_fitX = 0, m_fitY = 0;
    int m_panX = 0;
    bool m_photoMode = false, m_preview = false, m_auditSelectionOnly = false;
    int m_layers = 1;
    int m_panY = 0;

    int AddBranch(const CItem& item, int parent, int column, int& row, int sampleLayer = 0);
    void OnPaint();
    bool OnEraseBkgnd(CDC*) { return true; }
    void OnLButtonDown(UINT keys, CPoint pt);
    void OnLButtonDblClk(UINT keys, CPoint pt);
    void OnLButtonUp(UINT keys, CPoint pt);
    void OnMouseMove(UINT keys, CPoint pt);
    void OnCaptureChanged(WindowRef window);
    void OnRButtonUp(UINT keys, CPoint pt);
    void SaveNote();
    const Node* Hit(CPoint point) const;
    std::shared_ptr<Gdiplus::Bitmap> GetThumbnail(const std::wstring& path);
    void LoadThumbnails(std::stop_token stop, HWND window);
    std::mutex m_thumbnailMutex;
    std::condition_variable_any m_thumbnailReady;
    std::deque<std::wstring> m_thumbnailQueue;
    std::deque<std::wstring> m_thumbnailOrder;
    std::unordered_map<std::wstring, std::shared_ptr<Gdiplus::Bitmap>> m_thumbnails;
    std::jthread m_thumbnailWorker;
    bool OnMouseWheel(UINT keys, short delta, CPoint point);
    void ToggleBranch(const Node& node);
};
