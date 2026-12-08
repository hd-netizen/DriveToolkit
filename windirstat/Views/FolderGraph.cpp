// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pch.h"
#include "FolderGraph.h"

namespace
{
bool IsFolder(const CItem& item)
{
    return item.IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE, IT_MYCOMPUTER);
}
}

std::span<const RouteEntry> CFolderGraph::Routes()
{
    static constexpr std::array routes{
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnMouseWheel>(WM_MOUSEWHEEL),
        Route::Window<&OnVScroll>(WM_VSCROLL),
    };
    return routes;
}

void CFolderGraph::Reset()
{
    m_scope.clear();
    m_selection.clear();
    m_hidden.clear();
    m_pageOffsets.clear();
    m_layers = 1;
    m_scroll = 0;
    Invalidate(false);
}

CItem* CFolderGraph::Scope() const
{
    auto* model = CWinDirStatModel::Get();
    if (!model || !model->IsScanSettled()) return nullptr;
    auto* root = model->GetRootItem();
    if (!root || m_scope.empty()) return root;
    return root->FindItemByPath(m_scope, false, IT_DRIVE | IT_DIRECTORY);
}

std::vector<CItem*> CFolderGraph::Selection() const
{
    std::vector<CItem*> items;
    auto* scope = Scope();
    if (!scope) return items;
    CItem::ChildNameIndex index;
    for (const auto& path : m_selection)
    {
        auto* item = scope->FindItemByPath(path, false, IT_DIRECTORY | IT_DRIVE | IT_FILE, &index);
        if (item) items.push_back(item);
    }
    return items;
}

void CFolderGraph::ChangeLayer(bool expand)
{
    m_layers = std::clamp(m_layers + (expand ? 1 : -1), 0, 5);
    Invalidate(false);
}

void CFolderGraph::FocusSelection()
{
    const auto selection = Selection();
    if (selection.size() != 1 || !IsFolder(*selection.front())) return;
    m_scope = selection.front()->GetPath();
    m_selection.clear();
    m_layers = std::max(1, m_layers);
    m_scroll = 0;
    Invalidate(false);
}

void CFolderGraph::ClearFocus()
{
    m_scope.clear();
    m_selection.clear();
    m_scroll = 0;
    Invalidate(false);
}

void CFolderGraph::HideSelection()
{
    const auto* scope = Scope();
    for (const auto* item : Selection())
        if (item != scope && IsFolder(*item)) m_hidden.insert(item->GetPath());
    m_selection.clear();
    Invalidate(false);
}

void CFolderGraph::RestoreHidden()
{
    m_hidden.clear();
    m_pageOffsets.clear();
    Invalidate(false);
}

int CFolderGraph::AddBranch(const CItem& item, int parent, int column, int& row)
{
    const auto path = item.IsTypeOrFlag(IT_MYCOMPUTER) ? std::wstring{} : item.GetPath();
    const auto id = static_cast<int>(m_nodes.size());
    const bool folder = IsFolder(item);
    m_nodes.push_back({ path, item.IsTypeOrFlag(IT_MYCOMPUTER) ? L"Scanned locations" : item.GetName(),
        parent, column, 0, folder });
    if (!folder || column >= m_layers)
    {
        m_nodes[id].y = row++;
        return id;
    }

    const size_t start = m_pageOffsets.contains(path) ? m_pageOffsets.at(path) : 0;
    size_t examined = 0;
    int shown = 0;
    const int firstRow = row;
    for (const auto* child : item.GetChildren())
    {
        if (!child->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY, IT_FILE)) continue;
        if (IsFolder(*child) && !m_hidden.empty() && m_hidden.contains(child->GetPath())) continue;
        if (examined++ < start) continue;
        if (shown == 3)
        {
            m_nodes.push_back({ path, L"…  Next 3", id, column + 1, row++, false, true, start + 3 });
            break;
        }
        AddBranch(*child, id, column + 1, row);
        ++shown;
    }
    if (start && shown < 4 && (m_nodes.back().parent != id || !m_nodes.back().more))
        m_nodes.push_back({ path, L"…  First 3", id, column + 1, row++, false, true, 0 });
    m_nodes[id].y = firstRow == row ? row++ : (firstRow + row - 1) / 2;
    return id;
}

void CFolderGraph::OnPaint()
{
    CPaintDC dc(this);
    const CRect area = GetClientRect();
    const auto background = DarkMode::Color(DarkMode::ColorRole::Window);
    const auto foreground = DarkMode::Color(DarkMode::ColorRole::WindowText);
    dc.FillSolidRect(area, background);
    SetBkMode(dc, TRANSPARENT);
    const GdiObjectSelection font(&dc, GetAppFont(Handle()));
    m_nodes.clear();
    const auto* scope = Scope();
    if (!scope)
    {
        CRect box = area;
        box.Deflate(ScaleForDpi(16), 0);
        SetTextColor(dc, foreground);
        DrawTextW(dc, L"Scan a drive or folder to browse its files.", -1, &box, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        return;
    }

    int rows = 0;
    AddBranch(*scope, -1, 0, rows);
    const int gap = ScaleForDpi(32), pad = ScaleForDpi(16), dot = ScaleForDpi(5);
    const int columns = 1 + std::ranges::max(m_nodes, {}, &Node::column).column;
    const int width = std::max(1, (area.Width() - pad) / columns);
    m_contentHeight = rows * gap + pad * 2;
    m_scroll = std::clamp(m_scroll, 0, std::max(0, m_contentHeight - area.Height()));
    const SCROLLINFO scroll{ sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS,
        0, m_contentHeight - 1, static_cast<UINT>(area.Height()), m_scroll, 0 };
    SetScrollInfo(Handle(), SB_VERT, &scroll, TRUE);

    const auto x = [&](const Node& node) { return pad + node.column * width; };
    const auto y = [&](const Node& node) { return pad + gap / 2 + node.y * gap - m_scroll; };
    const CPen line(PS_SOLID, 1, DarkMode::IsHighContrastActive() ? foreground : DarkMode::Color(DarkMode::ColorRole::Shadow));
    {
        const GdiObjectSelection select(&dc, &line);
        for (const auto& node : m_nodes)
        {
            if (node.parent < 0) continue;
            const auto& parent = m_nodes[node.parent];
            const int left = x(parent) + dot, right = x(node) - dot;
            const int bend = (left + right) / 2;
            const POINT curve[] = { { left, y(parent) }, { bend, y(parent) }, { bend, y(node) }, { right, y(node) } };
            PolyBezier(dc, curve, 4);
        }
    }

    const COLORREF accent = DarkMode::IsHighContrastActive() ? GetSysColor(COLOR_HIGHLIGHT) :
        DarkMode::IsDarkModeActive() ? RGB(243, 171, 104) : RGB(177, 104, 43);
    const CPen marker(PS_SOLID, 2, accent);
    const CBrush markerFill(background);
    const GdiObjectSelection selectPen(&dc, &marker);
    const GdiObjectSelection selectFill(&dc, &markerFill);
    for (auto& node : m_nodes)
    {
        const int left = x(node), center = y(node);
        if (center + gap / 2 < 0 || center - gap / 2 > area.bottom) continue;
        node.hit = CRect(left - dot, center - gap / 2, left + width - dot, center + gap / 2);
        const bool selected = !node.more && m_selection.contains(node.path);
        if (selected) dc.FillSolidRect(node.hit, DarkMode::Color(DarkMode::ColorRole::Selection));
        Ellipse(dc, left - dot, center - dot, left + dot, center + dot);
        SetTextColor(dc, selected ? DarkMode::Color(DarkMode::ColorRole::SelectionText) : foreground);
        CRect label(left + dot * 2, center - gap / 2, left + width - dot, center + gap / 2);
        DrawTextW(dc, node.label.c_str(), -1, &label, DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
}

void CFolderGraph::OnLButtonDown(UINT keys, CPoint pt)
{
    if (!Scope()) return;
    const auto node = std::ranges::find_if(m_nodes, [pt](const Node& entry) { return entry.hit.Contains(pt); });
    if (node == m_nodes.end()) return;
    if (node->more)
    {
        m_pageOffsets[node->path] = node->offset;
    }
    else if (!node->path.empty())
    {
        if (!(keys & MK_CONTROL)) m_selection.clear();
        if (!m_selection.insert(node->path).second) m_selection.erase(node->path);
    }
    Invalidate(false);
}

void CFolderGraph::ScrollTo(int position)
{
    m_scroll = std::clamp(position, 0, std::max(0, m_contentHeight - GetClientRect().Height()));
    Invalidate(false);
}

bool CFolderGraph::OnMouseWheel(UINT, short delta, CPoint)
{
    ScrollTo(m_scroll - delta * ScaleForDpi(3) / 4);
    return true;
}

void CFolderGraph::OnVScroll(UINT code, UINT, WindowRef)
{
    SCROLLINFO scroll{ sizeof(SCROLLINFO), SIF_TRACKPOS };
    switch (code)
    {
        case SB_LINEUP: ScrollTo(m_scroll - ScaleForDpi(32)); break;
        case SB_LINEDOWN: ScrollTo(m_scroll + ScaleForDpi(32)); break;
        case SB_PAGEUP: ScrollTo(m_scroll - GetClientRect().Height()); break;
        case SB_PAGEDOWN: ScrollTo(m_scroll + GetClientRect().Height()); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            if (GetScrollInfo(Handle(), SB_VERT, &scroll)) ScrollTo(scroll.nTrackPos);
            break;
    }
}
