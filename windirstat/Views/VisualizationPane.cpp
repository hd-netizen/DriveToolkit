// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "VisualizationPane.h"
#include "TreeMapView.h"
#include "FlameGraphView.h"
#include "SunburstView.h"

static_assert(std::to_underlying(GraphPane::TreeMap) == 0
    && std::to_underlying(GraphPane::FlameGraph) == 1
    && std::to_underlying(GraphPane::Sunburst) == 2);

namespace
{
struct CategoryTile
{
    ULONGLONG bytes;
    const wchar_t* label;
    COLORREF color;
};

constexpr auto CategoryTiles = std::to_array<CategoryTile>({
    { 0, L"Videos", RGB(65, 110, 158) },
    { 0, L"Photos", RGB(47, 115, 104) },
    { 0, L"Archives", RGB(109, 92, 146) },
    { 0, L"Documents", RGB(145, 104, 41) },
    { 0, L"Apps", RGB(74, 109, 131) },
    { 0, L"Other", RGB(82, 92, 106) },
});
static_assert(CategoryTiles.size() == std::to_underlying(DriveToolkit::StorageCategory::Count));

void DrawCategoryTiles(CDC& dc, CRect area, std::span<const CategoryTile> tiles, int gap, int inset)
{
    if (tiles.empty() || area.IsEmpty()) return;
    if (tiles.size() > 1)
    {
        // Divide the longest axis in proportion to the bytes in each group.
        const auto sum = [](auto range)
        {
            double bytes = 0;
            for (const auto& tile : range) bytes += static_cast<double>(tile.bytes);
            return bytes;
        };
        const double total = sum(tiles);
        size_t split = 1;
        while (split < tiles.size() - 1 && sum(tiles.first(split)) < total / 2) ++split;
        const double share = sum(tiles.first(split)) / total;
        CRect first = area, last = area;
        if (area.Width() >= area.Height())
        {
            first.right = area.left + static_cast<int>(area.Width() * share);
            last.left = first.right;
        }
        else
        {
            first.bottom = area.top + static_cast<int>(area.Height() * share);
            last.top = first.bottom;
        }
        DrawCategoryTiles(dc, first, tiles.first(split), gap, inset);
        DrawCategoryTiles(dc, last, tiles.subspan(split), gap, inset);
        return;
    }

    area.Deflate(gap, gap);
    if (area.IsEmpty()) return;
    const auto& tile = tiles.front();
    const bool contrast = DarkMode::IsHighContrastActive();
    const auto background = contrast ? GetSysColor(COLOR_HIGHLIGHT) : tile.color;
    const auto foreground = contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(255, 255, 255);
    const CBrush brush(background);
    const CPen pen(PS_SOLID, 1, background);
    const GdiObjectSelection useBrush(&dc, &brush);
    const GdiObjectSelection usePen(&dc, &pen);
    ::RoundRect(dc, area.left, area.top, area.right, area.bottom, inset, inset);
    if (area.Width() < inset * 6 || area.Height() < inset * 4) return;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, foreground);
    constexpr UINT textFlags = DT_END_ELLIPSIS | DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX;
    const int center = area.top + area.Height() / 2;
    CRect name(area.left + inset, center - inset * 2, area.right - inset, center);
    CRect bytes(area.left + inset, center, area.right - inset, center + inset * 2);
    DrawTextW(dc, tile.label, -1, &name, textFlags);
    DrawTextW(dc, FormatBytes(tile.bytes).c_str(), -1, &bytes, textFlags);
}
}

CVisualizationPane::~CVisualizationPane()
{
    DestroyWindow();
}

bool CVisualizationPane::PreCreateWindow(CREATESTRUCT& cs)
{
    cs.style |= WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    return CWinDirStatPane::PreCreateWindow(cs);
}

int CVisualizationPane::OnCreate(const LPCREATESTRUCT lpCreateStruct)
{
    if (CWinDirStatPane::OnCreate(lpCreateStruct) == -1) return -1;

    struct ViewDefinition
    {
        std::unique_ptr<CGraphView> (*create)();
        DWORD style;
    };
    const std::array definitions{
        ViewDefinition{ []() -> std::unique_ptr<CGraphView> { return std::make_unique<CTreeMapView>(); }, WS_CHILD },
        ViewDefinition{ []() -> std::unique_ptr<CGraphView> { return std::make_unique<CFlameGraphView>(); },
            WS_CHILD | WS_VSCROLL },
        ViewDefinition{ []() -> std::unique_ptr<CGraphView> { return std::make_unique<CSunburstView>(); }, WS_CHILD },
    };

    for (const auto [index, def] : std::views::enumerate(definitions))
    {
        m_views[index] = def.create();
        if (!m_views[index]->Create(nullptr, nullptr, def.style, CRect{}, this,
            static_cast<UINT>(WDS_PANE_ID_BASE + index)))
            return -1;
    }

    m_activePane = DecodeGraphPane(COptions::GraphPaneStyle);
    m_showVisualization = COptions::ShowVisualization;
    m_showStorageCategories = COptions::ShowStorageCategories;
    ShowVisualization(m_showVisualization);
    return 0;
}

void CVisualizationPane::OnDraw(CDC* pDC)
{
    CRect area = GetClientRect();
    pDC->FillSolidRect(area, CGraphView::GetBackgroundColor());
    if (!m_showVisualization || !m_showStorageCategories) return;
    const auto* model = CWinDirStatModel::Get();
    if (!model || !model->IsScanSettled()) return;

    auto tiles = CategoryTiles;
    const auto& totals = model->GetStorageTotals();
    for (size_t i = 0; i < tiles.size(); ++i) tiles[i].bytes = totals[i];
    std::ranges::stable_sort(tiles, std::greater{}, &CategoryTile::bytes);
    const auto positive = std::ranges::find(tiles, 0, &CategoryTile::bytes);
    if (positive == tiles.begin())
    {
        SetBkMode(*pDC, TRANSPARENT);
        SetTextColor(*pDC, DarkMode::Color(DarkMode::ColorRole::WindowText));
        DrawTextW(*pDC, L"No file data in this scan", -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const GdiObjectSelection font(pDC, GetAppFont(Handle()));
    DrawCategoryTiles(*pDC, area, std::span(tiles.begin(), positive), ScaleForDpi(2), ScaleForDpi(7));
}

void CVisualizationPane::SelectPane(const GraphPane pane)
{
    CGraphView* previous = GetActiveView();
    if (m_activePane != pane)
    {
        if (previous != nullptr)
        {
            previous->ShowWindow(SW_HIDE);
            previous->TrimRenderCache();
        }
        m_activePane = pane;
    }

    ShowStorageCategories(false);
}

void CVisualizationPane::ShowStorageCategories(const bool show)
{
    m_showStorageCategories = show;
    COptions::ShowStorageCategories = show;
    ShowVisualization(m_showVisualization);
}

void CVisualizationPane::ShowVisualization(const bool show)
{
    m_showVisualization = show;
    CGraphView* active = GetActiveView();
    if (active == nullptr) return;

    if (!show || m_showStorageCategories)
    {
        active->ShowWindow(SW_HIDE);
        active->TrimRenderCache();
        Invalidate(false);
        return;
    }

    active->MoveWindow(GetClientRect(), false);
    active->ShowWindow(SW_SHOW);
    active->Invalidate(false);
}

void CVisualizationPane::OnUpdate(CWnd* sender, const MODEL_CHANGE change, CItem* item)
{
    if (m_showStorageCategories) Invalidate(false);
    for (const auto& view : m_views)
    {
        if (view != nullptr && view.get() != sender)
            static_cast<CWinDirStatPane*>(view.get())->OnUpdate(sender, change, item);
    }
}

HoverInfo CVisualizationPane::GetHoverInfo() const
{
    if (!m_showVisualization || m_showStorageCategories) return {};
    const CGraphView* active = GetActiveView();
    return active == nullptr ? HoverInfo{} : active->GetHoverInfo();
}

void CVisualizationPane::SuspendRecalculationDrawing(const bool suspend)
{
    // Scans and interactive window resizing can overlap. Keep their paired
    // suspension requests independent so ending one does not resume the views
    // while the other still owns a suspension.
    if (suspend)
    {
        if (m_drawingSuspensionCount++ != 0) return;
    }
    else
    {
        if (m_drawingSuspensionCount == 0)
        {
            assert(false);
            return;
        }
        if (--m_drawingSuspensionCount != 0) return;
    }

    for (const auto& view : m_views)
    {
        if (view != nullptr) view->SuspendRecalculationDrawing(suspend);
    }
}

void CVisualizationPane::OnSetFocus(WindowRef /*pOldWnd*/)
{
    if (CGraphView* active = GetActiveView(); m_showVisualization && !m_showStorageCategories && active != nullptr)
        active->SetFocus();
}

void CVisualizationPane::OnSize(UINT /*nType*/, const int cx, const int cy)
{
    if (CGraphView* active = GetActiveView(); active != nullptr && active->Handle())
        active->MoveWindow(0, 0, cx, cy);
}
