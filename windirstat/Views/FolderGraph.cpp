// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pch.h"
#include "FolderGraph.h"
#include "TransferFiles.h"
#include <limits>

namespace
{
enum FileKind { Pdf, PowerPoint, Word, Excel, Pictures, Other, FolderDefault, KindCount };
constexpr std::array<COLORREF, KindCount> Colors{
    RGB(200, 67, 67), RGB(209, 109, 64), RGB(60, 121, 211), RGB(36, 148, 91),
    RGB(148, 95, 199), RGB(123, 137, 154), RGB(188, 142, 65)
};

FileKind Kind(const CItem& item)
{
    const auto ext = item.GetExtension();
    if (ext == L".pdf") return Pdf;
    if (ext == L".ppt" || ext == L".pptx" || ext == L".pptm") return PowerPoint;
    if (ext == L".doc" || ext == L".docx" || ext == L".docm") return Word;
    if (ext == L".xls" || ext == L".xlsx" || ext == L".xlsm") return Excel;
    constexpr std::array<std::wstring_view, 16> images{L".jpg", L".jpeg", L".png", L".gif", L".bmp", L".tif", L".tiff",
        L".webp", L".heic", L".heif", L".avif", L".svg", L".dng", L".raw", L".cr2", L".nef"};
    return std::ranges::contains(images, ext) ? Pictures : Other;
}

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
        Route::Window<&OnLButtonDblClk>(WM_LBUTTONDBLCLK),
        Route::Window<&OnLButtonUp>(WM_LBUTTONUP),
        Route::Window<&OnMouseMove>(WM_MOUSEMOVE),
        Route::Window<&OnMouseLeave>(WM_MOUSELEAVE),
        Route::Window<&OnCaptureChanged>(WM_CAPTURECHANGED),
        Route::Window<&OnRButtonUp>(WM_RBUTTONUP),
        Route::Control<&SaveNote>(EN_KILLFOCUS, 33101),
        Route::Window<&OnMouseWheel>(WM_MOUSEWHEEL),
    };
    return routes;
}

void CFolderGraph::Reset()
{
    HideOutlineTip();
    m_outline.clear();
    m_collapsed.clear();

    {
        const std::scoped_lock lock(m_thumbnailMutex);
        m_thumbnailQueue.clear();
        m_thumbnailOrder.clear();
        m_thumbnails.clear();
    }
    m_scope.clear();
    m_focusedPath.clear();
    m_extractionUndo.reset();
    m_selection.clear();
    m_excluded.clear();
    m_otherSelection.clear();
    m_otherExcluded.clear();
    m_selectionAnchor.clear();
    m_hidden.clear();
    m_pageOffsets.clear();
    m_expanded.clear();
    m_positions.clear();
    m_notes.clear();
    m_contents.clear();
    m_extraLayers.clear();
    m_rates.clear();
    m_preview = false;
    m_auditSelectionOnly = false;
    ResetViewport();
    m_layers = 1;
    m_showAll = false;
    m_panY = 0;
    if (Handle()) Invalidate(false);
}

void CFolderGraph::SetAnalysis(bool enabled)
{
    if (m_analysis == enabled) return;
    HideOutlineTip();
    m_analysis = enabled;
    ResetViewport();
}

void CFolderGraph::ResetViewport()
{
    HideOutlineTip();
    m_fit = true;
    m_panX = m_panY = 0;
    if (Handle()) Invalidate(false);
}

void CFolderGraph::SetPhotoMode(bool photos)
{
    if (m_photoMode == photos) return;
    m_photoMode = photos;
    m_extractionUndo.reset();
    m_selection.swap(m_otherSelection);
    m_excluded.swap(m_otherExcluded);
    m_selectionAnchor.clear();
    m_contents.clear();
    ResetViewport();
}

void CFolderGraph::TogglePreview()
{
    m_preview = !m_preview;
    Invalidate(false);
}

void CFolderGraph::ToggleExtraLayer()
{
    const auto selection = Selection();
    if (selection.size() != 1 || !IsFolder(*selection.front())) return;
    const auto path = selection.front()->GetPath();
    if (!m_extraLayers.erase(path)) m_extraLayers.insert(path);
    m_expanded[path] = true;
    Invalidate(false);
}

bool CFolderGraph::IsPicture(const CItem& item)
{
    return item.IsTypeOrFlag(IT_FILE) && Kind(item) == Pictures;
}

std::vector<const CItem*> CFolderGraph::AuditImages(const CItem& folder, unsigned percentage) const
{
    std::vector<const CItem*> files;
    for (const auto* item : folder.GetChildren())
        if (IsPicture(*item) && !(item->GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT) &&
            (!m_auditSelectionOnly || MatchesSelection(item->GetPath(), m_otherSelection, m_otherExcluded))) files.push_back(item);
    if (percentage < 100)
    {
        const auto count = (files.size() * percentage + 50) / 100;
        const auto key = [](const CItem* file) { return std::hash<std::wstring_view>{}(file->GetNameView()); };
        std::ranges::partial_sort(files, files.begin() + count, [&](const auto* left, const auto* right)
        {
            return std::pair(key(left), left->GetNameView()) < std::pair(key(right), right->GetNameView());
        });
        files.resize(count);
    }
    return files;
}

CItem* CFolderGraph::Scope() const
{
    auto* model = CWinDirStatModel::Get();
    if (!model || !model->IsScanSettled()) return nullptr;
    auto* root = model->GetRootItem();
    if (!root || m_scope.empty()) return root;
    return root->FindItemByPath(m_scope, false, IT_DRIVE | IT_DIRECTORY);
}

bool CFolderGraph::IsSelected(std::wstring_view path) const
{
    return m_sharedExtraction ? m_sharedExtraction->IsSelected(path) : MatchesSelection(path, m_selection, m_excluded);
}

bool CFolderGraph::MatchesSelection(std::wstring_view path, const SelectionPaths& included, const SelectionPaths& excluded)
{
    while (!path.empty())
    {
        if (included.contains(std::wstring(path))) return true;
        if (excluded.contains(std::wstring(path))) return false;
        const auto slash = path.find_last_of(L"\\/");
        if (slash == path.npos) break;
        const auto parent = path.substr(0, slash);
        if (parent.size() == 2 && path[1] == L':')
        {
            const auto drive = std::wstring(path.substr(0, 3));
            return included.contains(drive);
        }
        path = parent;
    }
    return false;
}

static bool InBranch(std::wstring_view path, std::wstring_view branch)
{
    return path == branch || (path.starts_with(branch) && path.size() > branch.size() &&
        (branch.ends_with(L'\\') || path[branch.size()] == L'\\'));
}

void CFolderGraph::SelectNode(const std::wstring& path, bool include)
{
    if (m_sharedExtraction) { m_sharedExtraction->SelectNode(path, include); return; }
    std::erase_if(m_selection, [&](const auto& value) { return InBranch(value, path); });
    std::erase_if(m_excluded, [&](const auto& value) { return InBranch(value, path); });
    (include ? m_selection : m_excluded).insert(path);
}

void CFolderGraph::SetExtraction(const CItem& item, bool include)
{
    if (m_sharedExtraction) { m_sharedExtraction->SetExtraction(item, include); return; }
    if (IsFolder(item)) { SelectNode(item.GetPath(), include); return; }
    auto path = item.GetPath();
    if (include) m_excluded.erase(path);
    else m_selection.erase(path);
    (include ? m_selection : m_excluded).insert(std::move(path));
}

std::vector<CItem*> CFolderGraph::Selection() const
{
    std::vector<CItem*> items;
    if (m_sharedExtraction) return m_sharedExtraction->Selection();
    const auto* model = CWinDirStatModel::Get();
    auto* scope = model && model->IsScanSettled() ? model->GetRootItem() : nullptr;
    if (!scope || m_selection.empty()) return items;
    CItem::ChildNameIndex childNames;
    for (const auto& path : m_selection)
    {
        auto* root = scope->FindItemByPath(path, false, IT_DIRECTORY | IT_DRIVE | IT_FILE, &childNames);
        if (!root) continue;
        std::vector<CItem*> pending{root};
        while (!pending.empty())
        {
            auto* item = pending.back();
            pending.pop_back();
            const auto current = item->GetPath();
            if (m_excluded.contains(current)) continue;
            if (IsFolder(*item) && std::ranges::any_of(m_excluded,
                [&](const auto& excluded) { return InBranch(excluded, current); }))
            {
                for (auto* child : item->GetChildren())
                    if (child->IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE)) pending.push_back(child);
            }
            else items.push_back(item);
        }
    }
    CItem::PruneNested(items);
    return items;
}

int CFolderGraph::ExtractionState(const CItem& item) const
{
    return ExtractionStateForPath(item.GetPath(), !item.IsLeaf());
}

int CFolderGraph::ExtractionStateForPath(std::wstring_view path, bool folder) const
{
    if (m_sharedExtraction) return m_sharedExtraction->ExtractionStateForPath(path, folder);
    const bool selected = IsSelected(path);
    if (folder)
    {
        const auto& exceptions = selected ? m_excluded : m_selection;
        if (std::ranges::any_of(exceptions, [&](const auto& child) { return child != path && InBranch(child, path); }))
            return 3;
    }
    return selected ? 2 : 1;
}

void CFolderGraph::CheckpointExtraction()
{
    if (m_sharedExtraction) { m_sharedExtraction->CheckpointExtraction(); return; }
    m_extractionUndo.emplace(m_selection, m_excluded);
}

bool CFolderGraph::UndoExtraction()
{
    if (m_sharedExtraction) return m_sharedExtraction->UndoExtraction();
    if (!m_extractionUndo) return false;
    m_selection = std::move(m_extractionUndo->first);
    m_excluded = std::move(m_extractionUndo->second);
    m_extractionUndo.reset();
    m_selectionAnchor.clear();
    Invalidate(false);
    return true;
}

void CFolderGraph::ClearExtraction()
{
    m_selection.clear();
    m_excluded.clear();
    m_selectionAnchor.clear();
    Invalidate(false);
}

void CFolderGraph::SetScope(const CItem* folder)
{
    auto path = folder && !folder->IsTypeOrFlag(IT_MYCOMPUTER) ? folder->GetPath() : std::wstring{};
    if (path == m_scope) return;
    m_scope = std::move(path);
    m_expanded.clear();
    m_pageOffsets.clear();
    ResetViewport();
}

void CFolderGraph::ChangeLayer(bool expand)
{
    if (!expand && m_showAll && !m_nodes.empty())
        m_layers = std::ranges::max(m_nodes, {}, &Node::column).column;
    m_layers = std::clamp(m_layers + (expand ? 1 : -1), 0, 64);
    m_showAll = false;
    if (!m_photoMode) m_pageOffsets.clear();
    m_expanded.clear();
    Invalidate(false);
}

void CFolderGraph::ExpandAll()
{
    m_layers = 64;
    m_pageOffsets.clear();
    m_showAll = true;
    m_expanded.clear();
    ResetViewport();
}

void CFolderGraph::FocusSelection()
{
    const auto selection = Selection();
    if (selection.size() != 1 || !IsFolder(*selection.front())) return;
    ResetViewport();
    m_scope = selection.front()->GetPath();
    m_selection.clear();
    m_excluded.clear();
    m_selectionAnchor.clear();
    m_layers = std::max(1, m_layers);
    m_panY = 0;
    Invalidate(false);
}

void CFolderGraph::ClearFocus()
{
    ResetViewport();
    m_scope.clear();
    m_selection.clear();
    m_excluded.clear();
    m_selectionAnchor.clear();
    m_panY = 0;
    Invalidate(false);
}

void CFolderGraph::HideSelection()
{
    const auto* scope = Scope();
    for (const auto* item : Selection())
        if (item != scope && IsFolder(*item)) m_hidden.insert(item->GetPath());
    if (!m_explorerInput) ClearExtraction();
    Invalidate(false);
}

void CFolderGraph::RestoreHidden()
{
    m_hidden.clear();
    m_pageOffsets.clear();
    Invalidate(false);
}

int CFolderGraph::AddBranch(const CItem& item, int parent, int column, int& row, int sampleLayer)
{
    const auto path = item.IsTypeOrFlag(IT_MYCOMPUTER) ? std::wstring{} : item.GetPath();
    const auto id = static_cast<int>(m_nodes.size());
    const bool folder = IsFolder(item);
    m_nodes.push_back({ path, path.empty() ? L"Scanned locations" : item.GetName(), parent, column, 0, folder });
    m_nodes[id].sampleLayer = sampleLayer;
    m_nodes[id].size = item.GetSizeLogical();
    if (!folder)
    {
        m_nodes[id].color = Colors[Kind(item)];
        m_nodes[id].y = row++;
        return id;
    }

    auto [entry, inserted] = m_contents.try_emplace(&item);
    auto& [ranked, color] = entry->second;
    if (inserted)
    {
        std::array<unsigned, KindCount> kinds{};
        for (const auto* child : item.GetChildren())
        {
            if (m_photoMode && (child->GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            if (IsFolder(*child)) ranked.push_back(child);
            else if (child->IsTypeOrFlag(IT_FILE))
            {
                const auto kind = Kind(*child);
                ++kinds[kind];
                if (!m_photoMode || (kind == Pictures && (!m_auditSelectionOnly || MatchesSelection(child->GetPath(), m_otherSelection, m_otherExcluded)))) ranked.push_back(child);
            }
        }
        const auto dominant = std::ranges::max_element(kinds);
        color = Colors[*dominant ? dominant - kinds.begin() : FolderDefault];
        std::ranges::sort(ranked, [](const CItem* left, const CItem* right)
        {
            if (IsFolder(*left) != IsFolder(*right)) return IsFolder(*left);
            if (left->GetSizeLogical() != right->GetSizeLogical()) return left->GetSizeLogical() > right->GetSizeLogical();
            return left->GetNameView() < right->GetNameView();
        });
    }
    m_nodes[id].color = color;
    const auto expansion = m_expanded.find(path);
    m_nodes[id].expandable = !ranked.empty() && column < 64;
    m_nodes[id].expanded = m_nodes[id].expandable &&
        (expansion == m_expanded.end() ? column < m_layers : expansion->second);
    if (!m_nodes[id].expanded)
    {
        m_nodes[id].y = row++;
        return id;
    }

    const auto page = m_pageOffsets.find(path);
    const size_t limit = page != m_pageOffsets.end() ? page->second : m_showAll ? ranked.size() : m_photoMode ? 6 : 3;
    const int firstRow = row;
    size_t shown = 0;
    int branch = id;
    const bool extra = m_photoMode && m_extraLayers.contains(path);
    if (extra)
    {
        branch = static_cast<int>(m_nodes.size());
        m_nodes.push_back({ path, L"Extra layer", id, column + 1, 0, true });
        m_nodes.back().dummy = true;
        m_nodes.back().color = Colors[FolderDefault];
        m_nodes.back().sampleLayer = ++sampleLayer;
    }
    if (m_photoMode)
    {
        m_nodes[branch].label += std::format(L"  [{}%]", m_rates.contains(sampleLayer) ? m_rates.at(sampleLayer) : 100);
        m_nodes[id].sampleLayer = sampleLayer;
    }
    const auto sampled = m_photoMode && m_preview ? AuditImages(item, m_rates.contains(sampleLayer) ? m_rates.at(sampleLayer) : 100)
        : std::vector<const CItem*>{};
    const std::unordered_set<const CItem*> visibleSamples(sampled.begin(), sampled.end());
    for (const auto* child : ranked)
    {
        if (m_explorerInput && isVisibleInExplorer && !isVisibleInExplorer(child)) continue;
        if (!m_hidden.empty() && IsFolder(*child) && m_hidden.contains(child->GetPath())) continue;
        if (m_photoMode && m_preview && !IsFolder(*child) && !visibleSamples.contains(child)) continue;
        if (m_nodes.size() >= 10000) break;
        if (shown == limit)
        {
            m_nodes.push_back({ path, L"…  Show next 47", branch, column + 1 + extra, row++, false, true, limit + 47 });
            break;
        }
        AddBranch(*child, branch, column + 1 + extra, row, sampleLayer + 1);
        ++shown;
    }
    m_nodes[id].y = firstRow == row ? row++ : (firstRow + row - 1) / 2;
    m_nodes[branch].y = m_nodes[id].y;
    return id;
}

// Build a flat index once. Drawing costs depend on the viewport, even for a deep scan.
void CFolderGraph::BuildOutline(const CItem* root)
{
    HideOutlineTip();
    m_outlineDepth = 0;
    std::vector<FolderRow> pending{{root, 0}};
    while (!pending.empty())
    {
        auto row = pending.back();
        pending.pop_back();
        const auto start = pending.size();
        const auto count = std::ranges::count_if(row.item->GetChildren(),
            [](const CItem* child) { return IsFolder(*child); });
        row.expandable = count > 0;
        m_outlineDepth = std::max(m_outlineDepth, row.depth);
        if (!m_collapsed.contains(row.item))
        {
            for (const auto* child : row.item->GetChildren())
            {
                if (!IsFolder(*child)) continue;
                FolderRow next{child, row.depth + 1, static_cast<int>(m_outline.size())};
                next.compact = count > 100;
                pending.push_back(next);
            }
            std::sort(pending.begin() + start, pending.end(), [](const FolderRow& a, const FolderRow& b) {
                return a.item->GetNameView() > b.item->GetNameView();
            });
        }
        m_outline.push_back(row);
    }
    // All folders remain in the outline. Dense sibling groups use smaller leaf slots.
    double leaf = 0;
    m_outlineMinLevel = std::numeric_limits<double>::max();
    m_outlineMaxLevel = 0;
    for (auto& row : m_outline | std::views::reverse)
    {
        if (row.last < 0)
        {
            const double slot = row.compact ? 0.23 : 1.0;
            row.level = leaf + slot / 2;
            leaf += slot;
        }
        else row.level = (row.level + row.last) / 2;
        m_outlineMinLevel = std::min(m_outlineMinLevel, row.level);
        m_outlineMaxLevel = std::max(m_outlineMaxLevel, row.level);
        if (row.parent < 0) continue;
        auto& parent = m_outline[row.parent];
        if (parent.last == -1) parent.last = row.level;
        parent.level = row.level;
    }
}

void CFolderGraph::DrawOutline(HDC dc, const CRect& area, const CItem* root)
{
    if (m_outline.empty()) BuildOutline(root);
    if (area.IsEmpty() || m_outline.empty()) return;
    const double pitch = ScaleForDpi(88), step = ScaleForDpi(291);
    const double left = 0, right = m_outlineDepth * step + ScaleForDpi(233);
    const double top = -m_outlineMaxLevel * pitch - ScaleForDpi(34);
    const double bottom = -m_outlineMinLevel * pitch + ScaleForDpi(34);
    const int margin = ScaleForDpi(18);
    m_outlineFitXScale = std::min(1.0, std::max(1, area.Width() - 2 * margin) / (right - left));
    m_outlineFitYScale = std::min(1.0, std::max(1, area.Height() - 2 * margin) / (bottom - top));
    m_fitZoom = std::min(m_outlineFitXScale, m_outlineFitYScale);
    if (m_fit)
    {
        m_zoom = m_fitZoom;
        m_panX = static_cast<int>(std::lround((left + right) * m_outlineFitXScale / 2 - area.Width() / 2.0));
        m_panY = static_cast<int>(std::lround((top + bottom) * m_outlineFitYScale / 2 - area.Height() / 2.0));
    }
    // A very tall tree needs independent overview scales so its depth columns do not
    // collapse into a single vertical line. At reading zoom both axes are uniform.
    const double sx = std::max(m_zoom, m_outlineFitXScale), sy = std::max(m_zoom, m_outlineFitYScale);
    const auto px = [&](int value) { return std::max(1, static_cast<int>(ScaleForDpi(value) * m_zoom)); };
    const bool dark = DarkMode::IsDarkModeActive(), high = DarkMode::IsHighContrastActive();
    const auto text = DarkMode::Color(DarkMode::ColorRole::WindowText);
    const auto muted = high ? text : dark ? RGB(192,210,229) : RGB(62,86,108);
    const auto blue = high ? text : dark ? RGB(115,189,248) : RGB(29,107,171);
    const CPen edge(PS_SOLID,px(2),high ? text : dark ? RGB(84,126,162) : RGB(146,182,214));
    const GdiObjectSelection pen(dc,&edge);
    const bool overview = m_zoom < 0.55;
    std::vector<std::pair<int,int>> lastEdge(static_cast<size_t>(m_outlineDepth)+1, {INT_MIN,INT_MIN});
    for (auto& node : m_outline)
    {
        const int x = static_cast<int>(std::lround(node.depth * step * sx)) - m_panX;
        const int y = static_cast<int>(std::lround(-node.level * pitch * sy)) - m_panY;
        const bool tiny = overview || node.compact;
        const int w = tiny ? std::max(2, px(node.compact ? 42 : 28)) : px(233);
        const int h = tiny ? px(node.compact ? 12 : 20) : px(68);
        node.box = CRect(x, y-h/2, x+w, y-h/2+h);
        if (node.parent < 0) continue;
        const auto& from = m_outline[node.parent].box;
        const int start = (from.top+from.bottom)/2;
        if (std::max(static_cast<int>(from.right),x) < area.left || std::min(static_cast<int>(from.right),x) > area.right ||
            std::max(start,y) < area.top || std::min(start,y) > area.bottom) continue;
        if (overview)
        {
            // Consecutive branches landing on the same pixels need drawing only once.
            auto& previous = lastEdge[node.depth];
            if (previous == std::pair{start,y}) continue;
            previous = {start,y};
            MoveToEx(dc,from.right,start,nullptr);
            LineTo(dc,x,y);
        }
        else
        {
            const int bend = (from.right+x)/2;
            const POINT curve[] = {{from.right,start},{bend,start},{bend,y},{x,y}};
            PolyBezier(dc,curve,4);
        }
    }
    const CFont title(-px(15),FW_SEMIBOLD,wds::strFontSegoeUI);
    const CFont detail(-px(13),FW_NORMAL,wds::strFontSegoeUI);
    const CBrush face(high ? GetSysColor(COLOR_WINDOW) : dark ? RGB(37,48,61) : RGB(243,248,253));
    const CBrush marker(blue);
    const GdiObjectSelection brush(dc,&face);
    std::vector<int> lastDot(static_cast<size_t>(m_outlineDepth)+1,INT_MIN);
    for (const auto& node : m_outline)
    {
        const auto& box = node.box;
        if (box.right <= area.left || box.left >= area.right || box.bottom <= area.top || box.top >= area.bottom) continue;
        if (overview || node.compact)
        {
            if (overview && lastDot[node.depth] == box.top) continue;
            lastDot[node.depth] = box.top;
            const GdiObjectSelection dot(dc,&marker);
            if (box.Height() <= 1) { MoveToEx(dc,box.left,box.top,nullptr); LineTo(dc,box.right,box.top); }
            else Rectangle(dc,box.left,box.top,box.right,box.bottom);
            continue;
        }
        const int pad = px(12);
        RoundRect(dc,box.left,box.top,box.right,box.bottom,pad,pad);
        const auto* item = node.item;
        auto name = item->IsTypeOrFlag(IT_MYCOMPUTER) ? std::wstring(L"Scanned locations") : item->GetName();
        if (item->IsScanRoot() && item->IsTypeOrFlag(IT_DIRECTORY))
        {
            auto leaf = std::filesystem::path(name).filename().wstring();
            if (!leaf.empty()) name = leaf;
        }
        const UINT flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
        CRect label(box.left+pad,box.top+px(5),box.right-pad,box.top+px(30));
        CRect stats(label.left,label.bottom,label.right,box.bottom-px(17));
        CRect volume(label.left,stats.bottom,label.right,box.bottom-px(2));
        {
            const GdiObjectSelection font(dc,&title);
            SetTextColor(dc,text);
            DrawTextW(dc,name.c_str(),-1,&label,flags);
        }
        const GdiObjectSelection font(dc,&detail);
        SetTextColor(dc,muted);
        const auto folders = item->GetFoldersCount();
        const auto files = item->GetFilesCount();
        auto summary = std::format(L"{} {}   ·   {} {}",FormatCount(folders),folders == 1 ? L"folder" : L"folders",
            FormatCount(files),files == 1 ? L"file" : L"files");
        DrawTextW(dc,summary.c_str(),-1,&stats,flags);
        SetTextColor(dc,blue);
        const auto bytes = FormatBytes(item->GetSizeLogical());
        DrawTextW(dc,bytes.c_str(),-1,&volume,flags);
        if (node.expandable)
        {
            const int cx = box.right, cy = (box.top+box.bottom)/2, r = px(9);
            const GdiObjectSelection dot(dc,&marker);
            Ellipse(dc,cx-r,cy-r,cx+r,cy+r);
            CRect sign(cx-r,cy-r,cx+r,cy+r);
            SetTextColor(dc,high ? GetSysColor(COLOR_WINDOW) : dark ? RGB(10,27,44) : RGB(255,255,255));
            DrawTextW(dc,m_collapsed.contains(item) ? L"+" : L"−",-1,&sign,flags|DT_CENTER);
        }
    }
}

const CFolderGraph::FolderRow* CFolderGraph::HitOutline(CPoint point) const
{
    const double sx = std::max(m_zoom,m_outlineFitXScale), sy = std::max(m_zoom,m_outlineFitYScale);
    const double pitch = ScaleForDpi(88), step = ScaleForDpi(291);
    const FolderRow* best = nullptr;
    double distance = std::numeric_limits<double>::max();
    for (const auto& node : m_outline)
    {
        const auto& box = node.box;
        if (point.x < box.left-4 || point.x > box.right+4 ||
            point.y < box.top-4 || point.y > box.bottom+4) continue;
        const double dx = point.x - (node.depth * step * sx - m_panX + box.Width()/2.0);
        const double dy = point.y - (-node.level * pitch * sy - m_panY);
        const double score = dx*dx+dy*dy;
        if (score < distance) { distance = score; best = &node; }
    }
    return best;
}

void CFolderGraph::HideOutlineTip()
{
    m_hoveredFolder = nullptr;
    if (!m_outlineTip) return;
    TTTOOLINFOW tool{sizeof(tool)};
    tool.hwnd = Handle();
    tool.uId = 1;
    ::SendMessageW(m_outlineTip,TTM_TRACKACTIVATE,FALSE,reinterpret_cast<LPARAM>(&tool));
}

void CFolderGraph::OnMouseLeave()
{
    m_trackingOutlineMouse = false;
    HideOutlineTip();
}

void CFolderGraph::ShowOutlineTip(CPoint point)
{
    if (!m_trackingOutlineMouse)
    {
        TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,Handle(),0};
        m_trackingOutlineMouse = TrackMouseEvent(&tracking) != FALSE;
    }
    const auto* row = HitOutline(point);
    if (!row) { HideOutlineTip(); return; }
    const auto* item = row->item;
    if (!m_outlineTip)
    {
        m_outlineTip = CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,
            Handle(),nullptr,GetAppInstance(),nullptr);
        if (!m_outlineTip) return;
        TTTOOLINFOW tool{sizeof(tool)};
        tool.hwnd = Handle();
        tool.uId = 1;
        tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
        tool.lpszText = const_cast<wchar_t*>(L"");
        ::SendMessageW(m_outlineTip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool));
        ::SendMessageW(m_outlineTip,TTM_SETMAXTIPWIDTH,0,ScaleForDpi(440));
    }
    const auto screen = ToScreen(point);
    ::SendMessageW(m_outlineTip,TTM_TRACKPOSITION,0,MAKELPARAM(screen.x+ScaleForDpi(14),screen.y+ScaleForDpi(18)));
    if (m_hoveredFolder == item) return;
    HideOutlineTip();
    m_hoveredFolder = item;
    m_outlineTipText = std::format(L"{}\n{} folders · {} files · {}\n{}",
        item->IsTypeOrFlag(IT_MYCOMPUTER) ? std::wstring(L"Scanned locations") : item->GetName(),
        FormatCount(item->GetFoldersCount()),FormatCount(item->GetFilesCount()),
        FormatBytes(item->GetSizeLogical()),item->GetPath());
    TTTOOLINFOW tool{sizeof(tool)};
    tool.hwnd = Handle();
    tool.uId = 1;
    tool.lpszText = m_outlineTipText.data();
    ::SendMessageW(m_outlineTip,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&tool));
    ::SendMessageW(m_outlineTip,TTM_TRACKACTIVATE,TRUE,reinterpret_cast<LPARAM>(&tool));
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
    const auto* scope = m_analysis && CWinDirStatModel::Get()->IsScanSettled() ? CWinDirStatModel::Get()->GetRootItem() : Scope();
    if (m_analysis && scope) { DrawOutline(dc, area, scope); return; }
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
    if (area.IsEmpty()) return;
    const double gap = ScaleForDpi(m_photoMode ? 66 : 32);
    const double width = ScaleForDpi(232);
    const auto offset = [&](const Node& node)
    {
        const auto it = m_positions.find(node.path);
        return node.more || node.dummy || it == m_positions.end() ? CPoint(0, 0) : it->second;
    };
    const auto worldX = [&](const Node& node) { return node.column * width + offset(node).x; };
    const auto worldY = [&](const Node& node) { return node.y * gap + offset(node).y; };
    const auto [leftNode, rightNode] = std::ranges::minmax_element(m_nodes, {}, worldX);
    const auto [topNode, bottomNode] = std::ranges::minmax_element(m_nodes, {}, worldY);
    const double left = worldX(*leftNode) - 16, right = worldX(*rightNode) + width;
    const double top = worldY(*topNode) - gap / 2, bottom = worldY(*bottomNode) + gap / 2;
    const int margin = ScaleForDpi(16);
    m_fitZoom = std::min({1.0, std::max(1, area.Width() - 2 * margin) / (right - left),
        std::max(1, area.Height() - 2 * margin) / (bottom - top)});
    m_fitX = left * m_fitZoom - margin;
    m_fitY = (top + bottom) * m_fitZoom / 2 - area.Height() / 2.0;
    if (m_fit)
    {
        m_zoom = m_fitZoom;
        m_panX = static_cast<int>(std::floor(m_fitX));
        m_panY = static_cast<int>(std::floor(m_fitY));
    }
    const auto x = [&](const Node& node) { return static_cast<int>(std::lround(worldX(node) * m_zoom)) - m_panX; };
    const auto y = [&](const Node& node) { return static_cast<int>(std::lround(worldY(node) * m_zoom)) - m_panY; };
    const int rowHeight = std::max(1, static_cast<int>(gap * m_zoom));
    const int cardWidth = std::max(1, static_cast<int>(width * m_zoom));
    const auto radiusFor = [&](const Node& node)
    {
        if (m_photoMode || node.more || node.dummy)
            return std::clamp(static_cast<int>(ScaleForDpi(4) * m_zoom), 1, 6);
        const auto sizeRadius = 2.0 + std::log2(1.0 + static_cast<double>(node.size)) / 7.0;
        return std::clamp(static_cast<int>(ScaleForDpi(10) * sizeRadius * m_zoom / 10),
            1, std::max(1, rowHeight / 2 - 1));
    };
    const auto blend = [](int a, int b) { return (a + b) / 2; };
    const auto connector = RGB(blend(GetRValue(background), GetRValue(foreground)),
        blend(GetGValue(background), GetGValue(foreground)), blend(GetBValue(background), GetBValue(foreground)));
    const CPen line(PS_SOLID, 1, DarkMode::IsHighContrastActive() ? foreground : connector);
    {
        const GdiObjectSelection select(&dc, &line);
        for (const auto& node : m_nodes)
        {
            if (node.parent < 0) continue;
            const auto& parent = m_nodes[node.parent];
            const int left = x(parent) + radiusFor(parent), right = x(node) - radiusFor(node);
            const int bend = (left + right) / 2;
            const POINT curve[] = { { left, y(parent) }, { bend, y(parent) }, { bend, y(node) }, { right, y(node) } };
            PolyBezier(dc, curve, 4);
        }
    }

    const COLORREF accent = DarkMode::IsHighContrastActive() ? GetSysColor(COLOR_HIGHLIGHT) :
        DarkMode::IsDarkModeActive() ? RGB(243, 171, 104) : RGB(177, 104, 43);

    for (auto& node : m_nodes)
    {
        node.hit = CRect(); node.disclosure = CRect(); node.check = CRect();
        const int left = x(node), center = y(node), dot = radiusFor(node);
        if (center + rowHeight / 2 < 0 || center - rowHeight / 2 > area.bottom ||
            left + cardWidth < 0 || left - dot > area.right) continue;
        node.hit = CRect(left - dot, center - rowHeight / 2,
            std::max(left + 1, left + cardWidth - dot), center + (rowHeight + 1) / 2);
        const bool selected = !node.more && !node.dummy && IsSelected(node.path);
        if (!m_photoMode && !selected && rowHeight >= ScaleForDpi(13) &&
            cardWidth >= ScaleForDpi(38) && !DarkMode::IsHighContrastActive())
        {
            const auto tint = [](BYTE base, BYTE accent) { return (base * 7 + accent) / 8; };
            CRect card(node.hit);
            card.Deflate(0, std::max(1, rowHeight / 10));
            dc.FillSolidRect(card, RGB(tint(GetRValue(background), GetRValue(node.color)),
                tint(GetGValue(background), GetGValue(node.color)),
                tint(GetBValue(background), GetBValue(node.color))));
        }
        if (selected && !m_explorerInput)
        {
            CRect highlight(node.hit);
            highlight.Deflate(0, std::max(1, rowHeight / 10));
            dc.FillSolidRect(highlight, DarkMode::Color(DarkMode::ColorRole::Selection));
        }
        if (node.expandable && rowHeight >= ScaleForDpi(15))
        {
            const int radius = std::min(rowHeight / 2 - 1, std::max(dot, ScaleForDpi(6)));
            node.disclosure = CRect(left - radius, center - radius, left + radius + 1, center + radius + 1);
            const CBrush fill(selected && !m_explorerInput ? DarkMode::Color(DarkMode::ColorRole::Selection) : background);
            const CPen border(PS_SOLID, 1, selected && !m_explorerInput ? DarkMode::Color(DarkMode::ColorRole::SelectionText) : foreground);
            const GdiObjectSelection brush(&dc, &fill);
            const GdiObjectSelection pen(&dc, &border);
            Ellipse(dc, node.disclosure.left, node.disclosure.top, node.disclosure.right, node.disclosure.bottom);
            MoveToEx(dc, left - radius / 2, center, nullptr);
            LineTo(dc, left + radius / 2 + 1, center);
            if (!node.expanded)
            {
                MoveToEx(dc, left, center - radius / 2, nullptr);
                LineTo(dc, left, center + radius / 2 + 1);
            }
        }
        else
        {
            const CBrush marker(DarkMode::IsHighContrastActive() || node.more ? accent : node.color);
            const GdiObjectSelection brush(&dc, &marker);
            Ellipse(dc, left - dot, center - dot, left + dot + 1, center + dot + 1);
        }
        if (rowHeight < ScaleForDpi(13) || cardWidth < ScaleForDpi(38)) continue;
        SetTextColor(dc, selected && !m_explorerInput ? DarkMode::Color(DarkMode::ColorRole::SelectionText) : foreground);
        CRect label(left + std::max(dot * 2, ScaleForDpi(12)), center - rowHeight / 2, left + cardWidth - dot, center + rowHeight / 2);
        if (m_explorerInput && !node.more && !node.dummy && !node.path.empty() && rowHeight >= ScaleForDpi(18) && label.Width() >= ScaleForDpi(38))
        {
            const int side = ScaleForDpi(14);
            node.check = CRect(label.left, center - side / 2, label.left + side, center - side / 2 + side);
            const int state = ExtractionStateForPath(node.path, node.folder);
            DrawFrameControl(dc, &node.check, DFC_BUTTON, (state == 3 ? DFCS_BUTTON3STATE : DFCS_BUTTONCHECK) | (state != 1 ? DFCS_CHECKED : 0));
            label.left += side + ScaleForDpi(4);
        }
        if (m_photoMode && !node.folder && !node.more)
        {
            if (const auto thumbnail = GetThumbnail(node.path))
            {
                const int size = std::max(1, rowHeight - ScaleForDpi(8));
                Gdiplus::Graphics graphics(dc.Handle());
                graphics.DrawImage(thumbnail.get(), label.left, center - size / 2, size, size);
                label.left += size + dot;
            }
        }
        const auto note = m_notes.find(node.path);
        if (!node.more && !node.dummy && note != m_notes.end() && !note->second.empty())
        {
            label.bottom = center;
            CRect textBox(label.left, center, label.right, center + rowHeight / 2);
            dc.FillSolidRect(textBox, DarkMode::Color(DarkMode::ColorRole::Window));
            DrawTextW(dc, note->second.c_str(), -1, &textBox, DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
        DrawTextW(dc, node.label.c_str(), -1, &label, DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        if (m_explorerInput && m_focusedPath == node.path && !node.path.empty()) DrawFocusRect(dc, &node.hit);
    }
    if (m_selectionBox) DrawFocusRect(dc, &*m_selectionBox);
}

std::shared_ptr<Gdiplus::Bitmap> CFolderGraph::GetThumbnail(const std::wstring& path)
{
    if (!DriveToolkit::IsFilingListPath(path)) return {};
    const std::scoped_lock lock(m_thumbnailMutex);
    if (const auto it = m_thumbnails.find(path); it != m_thumbnails.end()) return it->second;
    if (m_thumbnailQueue.size() >= 64) return {};
    if (m_thumbnails.size() >= 512)
    {
        m_thumbnails.erase(m_thumbnailOrder.front());
        m_thumbnailOrder.pop_front();
    }
    m_thumbnailOrder.push_back(path);
    m_thumbnails.emplace(path, nullptr);
    m_thumbnailQueue.push_back(path);
    if (!m_thumbnailWorker.joinable())
        m_thumbnailWorker = std::jthread([this, window = Handle()](std::stop_token stop) { LoadThumbnails(stop, window); });
    m_thumbnailReady.notify_one();
    return {};
}

void CFolderGraph::CancelQueuedThumbnails()
{
    const std::scoped_lock lock(m_thumbnailMutex);
    for (const auto& path : m_thumbnailQueue) m_thumbnails.erase(path);
    std::erase_if(m_thumbnailOrder, [this](const auto& path) { return !m_thumbnails.contains(path); });
    m_thumbnailQueue.clear();
}

void CFolderGraph::LoadThumbnails(std::stop_token stop, HWND window)
{
    while (!stop.stop_requested())
    {
        std::wstring path;
        {
            std::unique_lock lock(m_thumbnailMutex);
            if (!m_thumbnailReady.wait(lock, stop, [this] { return !m_thumbnailQueue.empty(); })) return;
            path = std::move(m_thumbnailQueue.front());
            m_thumbnailQueue.pop_front();
        }
        const auto attributes = GetFileAttributesW(Finder::MakeLongPathCompatible(path).c_str());
        constexpr DWORD deferred = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (deferred | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
        auto thumbnail = std::make_shared<Gdiplus::Bitmap>(100, 100, PixelFormat32bppARGB);
        {
            Gdiplus::Bitmap source(path.c_str(), FALSE);
            const auto width = source.GetWidth(), height = source.GetHeight();
            if (!width || !height || static_cast<std::uint64_t>(width) * height > 80'000'000) thumbnail.reset();
            else
            {
                const double scale = 100.0 / std::max(width, height);
                const int w = std::max(1, static_cast<int>(width * scale));
                const int h = std::max(1, static_cast<int>(height * scale));
                Gdiplus::Graphics graphics(thumbnail.get());
                graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
                // DrawImage may decode the source, so leave the queue unlocked.
                graphics.DrawImage(&source, (100 - w) / 2, (100 - h) / 2, w, h);
            }
        }
        {
            const std::scoped_lock lock(m_thumbnailMutex);
            if (const auto it = m_thumbnails.find(path); it != m_thumbnails.end()) it->second = std::move(thumbnail);
        }
        ::InvalidateRect(window, nullptr, FALSE);
        // The comparison strips use thumbnails from the hidden graph.
        if (!::IsWindowVisible(window))
            if (const auto parent = ::GetParent(window)) ::InvalidateRect(parent,nullptr,FALSE);
    }
}

const CFolderGraph::Node* CFolderGraph::Hit(CPoint point) const
{
    for (const auto& node : m_nodes | std::views::reverse)
        if (node.disclosure.Contains(point) || node.hit.Contains(point)) return &node;
    return nullptr;
}

void CFolderGraph::OnLButtonDown(UINT keys, CPoint pt)
{
    if (m_analysis)
    {
        HideOutlineTip();
        if (const auto* node = HitOutline(pt); node && node->expandable)
        {
            if (!m_collapsed.erase(node->item)) m_collapsed.insert(node->item);
            m_outline.clear();
            Invalidate(false);
            return;
        }
        m_moved = m_boxSelecting = false;
        m_dragPath.clear();
        m_dragStart = pt;
        m_dragOrigin = CPoint(m_panX,m_panY);
        ::SetCapture(Handle());
        return;
    }
    if (!Scope()) return;
    const auto node = Hit(pt);
    m_moved = false;
    m_dragStart = pt;
    if (!node)
    {
        m_dragPath.clear();
        m_dragOrigin = CPoint(m_panX, m_panY);
        m_boxSelecting = !m_explorerInput && !(keys & MK_CONTROL);
        m_subtractBox = (keys & MK_SHIFT) != 0;
        ::SetCapture(Handle());
        return;
    }
    if (m_explorerInput && node->check.Contains(pt))
    {
        CheckpointExtraction();
        SelectNode(node->path, ExtractionStateForPath(node->path, node->folder) != 2);
        if (onExtractionChanged) onExtractionChanged();
    }
    else if (node->disclosure.Contains(pt))
        ToggleBranch(*node);
    else if (node->more)
        m_pageOffsets[node->path] = node->offset;
    else if (!node->path.empty() && !node->dummy)
    {
        m_dragPath = node->path;
        m_dragOrigin = m_positions.try_emplace(node->path, CPoint(0, 0)).first->second;
        ::SetCapture(Handle());
    }
    Invalidate(false);
}

void CFolderGraph::OnLButtonDblClk(UINT, CPoint pt)
{
    const auto node = Hit(pt);
    if (node && node->expandable && !node->disclosure.Contains(pt) && !node->check.Contains(pt)) ToggleBranch(*node);
}

void CFolderGraph::ToggleBranch(const Node& node)
{
    m_expanded[node.path] = !node.expanded;
    if (!m_photoMode) m_pageOffsets[node.path] = 3;
    Invalidate(false);
}

void CFolderGraph::OnLButtonUp(UINT keys, CPoint)
{
    if (::GetCapture() != Handle()) return;
    bool changed = false;
    if (!m_explorerInput && m_selectionBox)
    {
        changed = true;
        for (const auto& node : m_nodes)
        {
            CRect overlap;
            if (!node.more && !node.dummy && !node.path.empty() && overlap.Intersect(node.hit, *m_selectionBox))
                SelectNode(node.path, !m_subtractBox);
        }
    }
    else if (!m_moved && !m_dragPath.empty())
    {
        if (m_explorerInput)
        {
            m_focusedPath = m_dragPath;
            if (onFocus) onFocus(m_dragPath);
        }
        else if ((keys & MK_SHIFT) && !m_selectionAnchor.empty())
        {
            const auto anchor = std::ranges::find(m_nodes, m_selectionAnchor, &Node::path);
            const auto end = std::ranges::find(m_nodes, m_dragPath, &Node::path);
            if (anchor != m_nodes.end() && end != m_nodes.end())
                for (auto it = std::min(anchor, end); it <= std::max(anchor, end); ++it)
                    if (!it->more && !it->dummy && !it->path.empty()) SelectNode(it->path, true);
        }
        else SelectNode(m_dragPath, !IsSelected(m_dragPath));
        changed = !m_explorerInput;
        m_selectionAnchor = m_dragPath;
    }
    if (changed && onExtractionChanged) onExtractionChanged();
    ::ReleaseCapture();
    Invalidate(false);
}

void CFolderGraph::OnCaptureChanged(WindowRef)
{
    m_dragPath.clear();
    m_boxSelecting = false;
    m_selectionBox.reset();
    Invalidate(false);
}

void CFolderGraph::OnMouseMove(UINT keys, CPoint pt)
{
    if (!(keys & MK_LBUTTON) || ::GetCapture() != Handle())
    {
        if (m_analysis && !(keys & MK_LBUTTON)) ShowOutlineTip(pt);
        return;
    }
    if (m_analysis) HideOutlineTip();
    if (!m_moved && std::abs(pt.x - m_dragStart.x) < GetSystemMetrics(SM_CXDRAG) &&
        std::abs(pt.y - m_dragStart.y) < GetSystemMetrics(SM_CYDRAG)) return;
    m_moved = true;
    if (!m_boxSelecting) m_fit = false;
    if (m_boxSelecting)
        m_selectionBox = CRect(std::min(pt.x, m_dragStart.x), std::min(pt.y, m_dragStart.y),
            std::max(pt.x, m_dragStart.x), std::max(pt.y, m_dragStart.y));
    else if (m_dragPath.empty())
    {
        m_panX = m_dragOrigin.x + m_dragStart.x - pt.x;
        m_panY = m_dragOrigin.y + m_dragStart.y - pt.y;
    }
    else
        m_positions[m_dragPath] = CPoint(m_dragOrigin.x + static_cast<int>((pt.x - m_dragStart.x) / m_zoom),
            m_dragOrigin.y + static_cast<int>((pt.y - m_dragStart.y) / m_zoom));
    Invalidate(false);
}

void CFolderGraph::OnRButtonUp(UINT, CPoint pt)
{
    const auto node = Hit(pt);
    if (!node || node->more || node->dummy || node->path.empty()) return;
    const auto path = node->path;
    const auto rect = node->hit;
    if (m_explorerInput)
    {
        auto menu = CMenu::CreatePopup();
        const bool fullyChecked = ExtractionStateForPath(path, node->folder) == 2;
        menu.Append(MF_STRING, 1, fullyChecked ? L"Uncheck from export and copy" : L"Check for export and copy");
        menu.Append(MF_STRING, 2, L"Add or edit note");
        const auto screen = ToScreen(pt);
        const auto action = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{screen.x, screen.y}, this);
        if (action == 1)
        {
            CheckpointExtraction();
            SelectNode(path, !fullyChecked);
            if (onExtractionChanged) onExtractionChanged();
            Invalidate(false);
            return;
        }
        if (action != 2) return;
    }
    if (m_noteEdit.Handle()) SaveNote();
    if (!m_noteEdit.Handle() &&
        !m_noteEdit.Create(WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, rect, this, 33101)) return;
    m_notePath = path;
    m_noteEdit.SetText(m_notes[path]);
    m_noteEdit.SetWindowPos(nullptr, rect.left + 12, rect.top, rect.Width() - 12, rect.Height(), SWP_NOZORDER);
    m_noteEdit.ShowWindow(SW_SHOW);
    m_noteEdit.SetFocus();
}

void CFolderGraph::SaveNote()
{
    if (m_notePath.empty()) return;
    auto path = std::exchange(m_notePath, {});
    m_notes[path] = m_noteEdit.GetText();
    m_noteEdit.ShowWindow(SW_HIDE);
    Invalidate(false);
}

bool CFolderGraph::OnMouseWheel(UINT keys, short delta, CPoint screen)
{
    const auto point = ToClient(screen);
    if (m_photoMode && !(keys & MK_CONTROL))
    {
        const auto node = Hit(point);
        if (node && node->folder)
        {
            auto& rate = m_rates.try_emplace(node->sampleLayer, 100).first->second;
            rate = static_cast<unsigned>(std::clamp(static_cast<int>(rate) + (delta > 0 ? 5 : -5), 0, 100));
            Invalidate(false);
            return true;
        }
    }
    if (m_analysis)
    {
        HideOutlineTip();
        const auto next = std::clamp(m_zoom * std::pow((keys & MK_CONTROL) ? 2.0 : 1.5, delta / 120.0), m_fitZoom, 5.0);
        if (next <= m_fitZoom) { ResetViewport(); return true; }
        m_fit = false;
        const auto oldX = std::max(m_zoom,m_outlineFitXScale), oldY = std::max(m_zoom,m_outlineFitYScale);
        const auto nextX = std::max(next,m_outlineFitXScale), nextY = std::max(next,m_outlineFitYScale);
        m_panX = static_cast<int>(std::lround((m_panX+point.x)*nextX/oldX-point.x));
        m_panY = static_cast<int>(std::lround((m_panY+point.y)*nextY/oldY-point.y));
        m_zoom = next;
        Invalidate(false);
        return true;
    }
    const auto next = std::clamp(m_zoom * std::pow(1.2, delta / 120.0), std::min(0.01, m_fitZoom), 5.0);
    m_fit = false;
    const auto area = GetClientRect();
    const CPoint anchor = delta < 0 ? CPoint(area.Width() / 2, area.Height() / 2) : point;
    m_panX = static_cast<int>(std::lround((m_panX + anchor.x) * next / m_zoom - anchor.x));
    m_panY = static_cast<int>(std::lround((m_panY + anchor.y) * next / m_zoom - anchor.y));
    m_zoom = next;
    Invalidate(false);
    return true;
}
