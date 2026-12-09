// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pch.h"
#include "FolderGraph.h"
#include "TransferFiles.h"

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
        Route::Window<&OnCaptureChanged>(WM_CAPTURECHANGED),
        Route::Window<&OnRButtonUp>(WM_RBUTTONUP),
        Route::Control<&SaveNote>(EN_KILLFOCUS, 33101),
        Route::Window<&OnMouseWheel>(WM_MOUSEWHEEL),
        Route::Window<&OnVScroll>(WM_VSCROLL),
    };
    return routes;
}

void CFolderGraph::Reset()
{
    {
        const std::scoped_lock lock(m_thumbnailMutex);
        m_thumbnailQueue.clear();
        m_thumbnails.clear();
    }
    m_scope.clear();
    m_selection.clear();
    m_excluded.clear();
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
    ResetViewport();
    m_layers = 1;
    m_scroll = 0;
    if (Handle()) Invalidate(false);
}

void CFolderGraph::ResetViewport()
{
    m_zoom = 1.0;
    m_panX = m_scroll = 0;
    if (Handle()) Invalidate(false);
}

void CFolderGraph::SetPhotoMode(bool photos)
{
    if (m_photoMode == photos) return;
    m_photoMode = photos;
    Reset();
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

std::vector<const CItem*> CFolderGraph::SampleImages(const CItem& folder, unsigned percentage)
{
    std::vector<const CItem*> files;
    for (const auto* item : folder.GetChildren())
        if (IsPicture(*item) && !(item->GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT)) files.push_back(item);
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
    while (!path.empty())
    {
        if (m_selection.contains(std::wstring(path))) return true;
        if (m_excluded.contains(std::wstring(path))) return false;
        const auto slash = path.find_last_of(L"\\/");
        if (slash == path.npos) break;
        const auto parent = path.substr(0, slash);
        if (parent.size() == 2 && path[1] == L':')
        {
            const auto drive = std::wstring(path.substr(0, 3));
            return m_selection.contains(drive);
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
    std::erase_if(m_selection, [&](const auto& value) { return InBranch(value, path); });
    std::erase_if(m_excluded, [&](const auto& value) { return InBranch(value, path); });
    (include ? m_selection : m_excluded).insert(path);
}

std::vector<CItem*> CFolderGraph::Selection() const
{
    std::vector<CItem*> items;
    auto* scope = Scope();
    if (!scope || m_selection.empty()) return items;
    for (const auto& path : m_selection)
    {
        auto* root = scope->FindItemByPath(path, false, IT_DIRECTORY | IT_DRIVE | IT_FILE);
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

void CFolderGraph::ChangeLayer(bool expand)
{
    m_layers = std::clamp(m_layers + (expand ? 1 : -1), 0, 32);
    m_expanded.clear();
    Invalidate(false);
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
    m_scroll = 0;
    Invalidate(false);
}

void CFolderGraph::ClearFocus()
{
    ResetViewport();
    m_scope.clear();
    m_selection.clear();
    m_excluded.clear();
    m_selectionAnchor.clear();
    m_scroll = 0;
    Invalidate(false);
}

void CFolderGraph::HideSelection()
{
    const auto* scope = Scope();
    for (const auto* item : Selection())
        if (item != scope && IsFolder(*item)) m_hidden.insert(item->GetPath());
    m_selection.clear();
    m_excluded.clear();
    m_selectionAnchor.clear();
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
                if (!m_photoMode || kind == Pictures) ranked.push_back(child);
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
    if (column >= 64 || (expansion == m_expanded.end() ? column >= m_layers : !expansion->second))
    {
        m_nodes[id].y = row++;
        return id;
    }

    const size_t limit = m_pageOffsets.contains(path) ? m_pageOffsets.at(path) : m_photoMode ? 6 : 3;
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
    const auto sampled = m_photoMode && m_preview ? SampleImages(item, m_rates.contains(sampleLayer) ? m_rates.at(sampleLayer) : 100)
        : std::vector<const CItem*>{};
    const std::unordered_set<const CItem*> visibleSamples(sampled.begin(), sampled.end());
    for (const auto* child : ranked)
    {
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
    const int gap = static_cast<int>(ScaleForDpi(m_photoMode ? 66 : 32) * m_zoom);
    const int pad = static_cast<int>(ScaleForDpi(16) * m_zoom);
    const int dot = std::max(2, static_cast<int>(ScaleForDpi(5) * m_zoom));
    const int width = static_cast<int>(ScaleForDpi(208) * m_zoom);
    m_contentHeight = rows * gap + pad * 2;

    const SCROLLINFO scroll{ sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS,
        0, m_contentHeight - 1, static_cast<UINT>(area.Height()), m_scroll, 0 };
    ::SetScrollInfo(Handle(), SB_VERT, &scroll, TRUE);

    const auto offset = [&](const Node& node)
    {
        const auto it = m_positions.find(node.path);
        return node.more || node.dummy || it == m_positions.end() ? CPoint(0, 0) : it->second;
    };
    const auto x = [&](const Node& node) { return pad + node.column * width + static_cast<int>(offset(node).x * m_zoom) - m_panX; };
    const auto y = [&](const Node& node) { return pad + gap / 2 + node.y * gap + static_cast<int>(offset(node).y * m_zoom) - m_scroll; };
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

    for (auto& node : m_nodes)
    {
        const int left = x(node), center = y(node);
        if (center + gap / 2 < 0 || center - gap / 2 > area.bottom ||
            left + width < 0 || left - dot > area.right) continue;
        node.hit = CRect(left - dot, center - gap / 2, left + width - dot, center + gap / 2);
        const bool selected = !node.more && !node.dummy && IsSelected(node.path);
        if (selected)
        {
            CRect highlight(node.hit);
            highlight.Deflate(0, std::max(1, gap / 10));
            dc.FillSolidRect(highlight, DarkMode::Color(DarkMode::ColorRole::Selection));
        }
        const CBrush marker(DarkMode::IsHighContrastActive() || node.more ? accent : node.color);
        {
            const GdiObjectSelection brush(&dc, &marker);
            Ellipse(dc, left - dot, center - dot, left + dot, center + dot);
        }
        SetTextColor(dc, selected ? DarkMode::Color(DarkMode::ColorRole::SelectionText) : foreground);
        CRect label(left + dot * 2, center - gap / 2, left + width - dot, center + gap / 2);
        if (m_photoMode && !node.folder && !node.more)
        {
            if (const auto thumbnail = GetThumbnail(node.path))
            {
                const int size = std::max(1, gap - ScaleForDpi(8));
                Gdiplus::Graphics graphics(dc.Handle());
                graphics.DrawImage(thumbnail.get(), label.left, center - size / 2, size, size);
                label.left += size + dot;
            }
        }
        const auto note = m_notes.find(node.path);
        if (!node.more && !node.dummy && note != m_notes.end() && !note->second.empty())
        {
            label.bottom = center;
            CRect textBox(label.left, center, label.right, center + gap / 2);
            dc.FillSolidRect(textBox, DarkMode::Color(DarkMode::ColorRole::Window));
            DrawTextW(dc, note->second.c_str(), -1, &textBox, DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
        DrawTextW(dc, node.label.c_str(), -1, &label, DT_END_ELLIPSIS | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    if (m_selectionBox) DrawFocusRect(dc, &*m_selectionBox);
}

std::shared_ptr<Gdiplus::Bitmap> CFolderGraph::GetThumbnail(const std::wstring& path)
{
    if (!DriveToolkit::IsFilingListPath(path)) return {};
    const std::scoped_lock lock(m_thumbnailMutex);
    if (const auto it = m_thumbnails.find(path); it != m_thumbnails.end()) return it->second;
    if (m_thumbnailQueue.size() >= 64) return {};
    if (m_thumbnails.size() >= 512) return {};
    m_thumbnails.emplace(path, nullptr);
    m_thumbnailQueue.push_back(path);
    if (!m_thumbnailWorker.joinable())
        m_thumbnailWorker = std::jthread([this, window = Handle()](std::stop_token stop) { LoadThumbnails(stop, window); });
    m_thumbnailReady.notify_one();
    return {};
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
    }
}

const CFolderGraph::Node* CFolderGraph::Hit(CPoint point) const
{
    for (const auto& node : m_nodes | std::views::reverse)
        if (node.hit.Contains(point)) return &node;
    return nullptr;
}

void CFolderGraph::OnLButtonDown(UINT keys, CPoint pt)
{
    if (!Scope()) return;
    const auto node = Hit(pt);
    m_moved = false;
    m_dragStart = pt;
    if (!node)
    {
        m_dragPath.clear();
        m_dragOrigin = CPoint(m_panX, m_scroll);
        m_boxSelecting = !(keys & MK_CONTROL);
        m_subtractBox = (keys & MK_SHIFT) != 0;
        ::SetCapture(Handle());
        return;
    }
    if (node->more)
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
    if (!node || !node->folder || node->dummy) return;
    const auto found = m_expanded.find(node->path);
    m_expanded[node->path] = !(found == m_expanded.end() ? node->column < m_layers : found->second);
    Invalidate(false);
}

void CFolderGraph::OnLButtonUp(UINT keys, CPoint)
{
    if (::GetCapture() != Handle()) return;
    if (m_selectionBox)
    {
        for (const auto& node : m_nodes)
        {
            CRect overlap;
            if (!node.more && !node.dummy && !node.path.empty() && overlap.Intersect(node.hit, *m_selectionBox))
                SelectNode(node.path, !m_subtractBox);
        }
    }
    else if (!m_moved && !m_dragPath.empty())
    {
        if ((keys & MK_SHIFT) && !m_selectionAnchor.empty())
        {
            const auto anchor = std::ranges::find(m_nodes, m_selectionAnchor, &Node::path);
            const auto end = std::ranges::find(m_nodes, m_dragPath, &Node::path);
            if (anchor != m_nodes.end() && end != m_nodes.end())
                for (auto it = std::min(anchor, end); it <= std::max(anchor, end); ++it)
                    if (!it->more && !it->dummy && !it->path.empty()) SelectNode(it->path, true);
        }
        else SelectNode(m_dragPath, !IsSelected(m_dragPath));
        m_selectionAnchor = m_dragPath;
    }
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
    if (!(keys & MK_LBUTTON) || ::GetCapture() != Handle()) return;
    if (!m_moved && std::abs(pt.x - m_dragStart.x) < GetSystemMetrics(SM_CXDRAG) &&
        std::abs(pt.y - m_dragStart.y) < GetSystemMetrics(SM_CYDRAG)) return;
    m_moved = true;
    if (m_boxSelecting)
        m_selectionBox = CRect(std::min(pt.x, m_dragStart.x), std::min(pt.y, m_dragStart.y),
            std::max(pt.x, m_dragStart.x), std::max(pt.y, m_dragStart.y));
    else if (m_dragPath.empty())
    {
        m_panX = m_dragOrigin.x + m_dragStart.x - pt.x;
        m_scroll = m_dragOrigin.y + m_dragStart.y - pt.y;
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

void CFolderGraph::ScrollTo(int position)
{
    m_scroll = std::clamp(position, 0, std::max(0, m_contentHeight - GetClientRect().Height()));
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
    if (keys & MK_SHIFT)
    {
        ScrollTo(m_scroll - delta * ScaleForDpi(3) / 4);
        return true;
    }
    const auto next = std::clamp(m_zoom * std::pow(1.2, delta / 120.0), 0.65, 5.0);
    m_panX = static_cast<int>(std::lround((m_panX + point.x) * next / m_zoom - point.x));
    m_scroll = static_cast<int>(std::lround((m_scroll + point.y) * next / m_zoom - point.y));
    m_zoom = next;
    Invalidate(false);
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
            if (::GetScrollInfo(Handle(), SB_VERT, &scroll)) ScrollTo(scroll.nTrackPos);
            break;
    }
}
