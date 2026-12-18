// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "ExplorerPane.h"
#include "ProgressDlg.h"
#include "PdfTools.h"
#include <shlwapi.h>
#include <shlobj.h>
#include <sstream>
#include <fstream>
#include <numeric>
#include "TransferFiles.h"

// Common-control macros must call the Win32 API from inside CWnd methods.
#undef SNDMSG
#define SNDMSG ::SendMessageW

namespace
{
enum Control
{
    Tree = 33201, MainList, PeekList, Gallery, View, Scope, Search, Address, PeekAddress, PeekMode,
    Back, Up, ToggleTree, TogglePeek, Filter, Columns, PeekBack, PeekUp, Pin, OpenMain, ClosePeek,
    Review, Clear, Export, Transfer, Audit, SelectResults, PreviewFile, Forward, ClearSearch = 33231
};
constexpr UINT_PTR SearchTimer = 1, PeekTimer = 2, GalleryTimer = 3, ColumnsTimer = 4, ImagePreviewTimer = 5, LiveTimer = 6;
constexpr std::array columns{L"Name", L"Size", L"Modified", L"Files", L"Folders", L"", L"Type", L"Recovery", L"Backup", L"Path"};
constexpr std::array initialWidths{170, 79, 119, 65, 0, 65, 0, 0, 0, 0};
bool IsFolder(const CItem* item) { return item && item->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE, IT_MYCOMPUTER); }
bool IsEntry(const CItem* item) { return IsFolder(item) || (item && item->IsTypeOrFlag(IT_FILE)); }
constexpr std::array backupLabels{L"Unknown", L"Verified", L"Changed", L"Missing", L"Failed", L"Mixed"};

std::wstring Location(const CItem* item)
{
    if (!item) return L"Open or scan an inventory";
    return item->IsTypeOrFlag(IT_MYCOMPUTER) ? L"Scanned locations" : item->GetPath();
}
std::wstring FolderLabel(const CItem& item)
{
    if (item.IsTypeOrFlag(IT_MYCOMPUTER)) return L"Scanned locations";
    auto name = item.GetName();
    if (item.IsScanRoot() && item.IsTypeOrFlag(IT_DIRECTORY) && item.SupportsFilesystemApis())
    {
        const auto last = std::filesystem::path(name).filename();
        if (!last.empty()) name = last.wstring();
    }
    return name;
}

std::wstring Breadcrumb(const CItem* item)
{
    if (!item) return Location(nullptr);
    const auto* parent = item->GetParent();
    const auto name = FolderLabel(*item);
    if (!parent) return name;
    // Keep the active component visible. The button opens the full ancestor menu.
    auto path = FolderLabel(*parent) + L" › " + name;
    if (path.size() > 32) path = L"… › " + name;
    return path;
}

std::wstring FileSizeLabel(std::uint64_t bytes)
{
    if (bytes < 1000000) return L"< 1 MB";
    if (bytes < 1000000000) return std::format(L"{} MB", bytes / 1000000);
    return std::format(L"{:.1f} GB", bytes / 1.0e9);
}

LRESULT CALLBACK DrawDarkHeader(HWND list, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR context)
{
    if (message != WM_NOTIFY || !lParam)
        return DefSubclassProc(list, message, wParam, lParam);
    const auto& header = *reinterpret_cast<const NMHDR*>(lParam);
    if (header.code != NM_CUSTOMDRAW || header.hwndFrom != ListView_GetHeader(list))
        return DefSubclassProc(list, message, wParam, lParam);
    const auto& draw = *reinterpret_cast<const NMCUSTOMDRAW*>(lParam);
    if (draw.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    const bool layer = context && draw.dwItemSpec == 0;
    if (!layer && (!DarkMode::IsDarkModeActive() || DarkMode::IsHighContrastActive())) return CDRF_DODEFAULT;
    RECT box = draw.rc;
    const CBrush fill(DarkMode::Color(DarkMode::ColorRole::Window));
    const CBrush edge(DarkMode::Color(DarkMode::ColorRole::Edge));
    FillRect(draw.hdc, &box, fill);
    RECT line{box.right - 1, box.top, box.right, box.bottom};
    FillRect(draw.hdc, &line, edge);
    wchar_t title[64]{};
    HDITEMW item{HDI_TEXT | HDI_FORMAT};
    item.pszText = title;
    item.cchTextMax = static_cast<int>(std::size(title));
    if (!Header_GetItem(header.hwndFrom, static_cast<int>(draw.dwItemSpec), &item)) return CDRF_DODEFAULT;
    const GdiObjectSelection font(draw.hdc, GetAppFont(header.hwndFrom));
    SetBkMode(draw.hdc, TRANSPARENT);
    SetTextColor(draw.hdc, DarkMode::Color(DarkMode::ColorRole::WindowText));
    const auto label = std::wstring(title) + (item.fmt & HDF_SORTUP ? L"  ↑" : item.fmt & HDF_SORTDOWN ? L"  ↓" : L"");
    if (layer)
    {
        const int size = ScaleForDpi(16, list);
        const int state = *reinterpret_cast<const int*>(context);
        ImageList_Draw(ListView_GetImageList(list, LVSIL_STATE), state, draw.hdc,
            box.left, (box.top + box.bottom - size) / 2, ILD_TRANSPARENT);
        box.left += size;
    }
    InflateRect(&box, -5, 0);
    DrawTextW(draw.hdc, label.c_str(), -1, &box, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
        ((item.fmt & HDF_JUSTIFYMASK) == HDF_RIGHT ? DT_RIGHT : DT_LEFT));
    return CDRF_SKIPDEFAULT;
}

std::wstring Text(HWND control)
{
    std::wstring result(GetWindowTextLengthW(control) + 1, L'\0');
    const auto length = GetWindowTextW(control, result.data(), static_cast<int>(result.size()));
    result.resize(length);
    return result;
}
std::wstring Modified(const CItem& item)
{
    const auto raw = item.GetLastChange();
    FILETIME local{};
    SYSTEMTIME time{};
    if (!FileTimeToLocalFileTime(&raw, &local) || !FileTimeToSystemTime(&local, &time) || time.wYear < 1900) return L"—";
    return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute);
}
std::wstring_view Extension(const CItem& item)
{
    if (IsFolder(&item)) return {};
    const auto name = item.GetNameView();
    const auto dot = name.rfind(L'.');
    return dot == name.npos ? std::wstring_view{} : name.substr(dot + 1);
}
bool CanPreviewText(const CItem* item)
{
    if (!item || !item->SupportsFilesystemApis() ||
        (item->GetAttributes() & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
            FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))) return false;
    constexpr std::array<std::wstring_view, 8> types{L".txt", L".md", L".log", L".ini", L".csv", L".tsv", L".json", L".xml"};
    return std::ranges::contains(types, item->GetExtension());
}

bool CanPreviewImage(const CItem* item)
{
    return item && item->SupportsFilesystemApis() && CFolderGraph::IsPicture(*item) &&
        item->GetSizeLogical() <= 32ull * 1024 * 1024 &&
        !(item->GetAttributes() & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
            FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS));
}

bool CanPreviewDocument(const CItem* item)
{
    if (!item || !item->SupportsFilesystemApis() ||
        (item->GetAttributes() & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
            FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))) return false;
    const auto ext = item->GetExtension();
    return (ext == L".pdf" && item->GetSizeLogical() <= 64ull * 1024 * 1024) ||
        ((ext == L".docx" || ext == L".docm") && item->GetSizeLogical() <= 16ull * 1024 * 1024);
}

std::wstring PreviewLineEndings(std::wstring_view text)
{
    std::wstring display;
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) display += L'\r';
        display += text[i];
    }
    return display;
}

std::wstring_view Category(const CItem& item)
{
    if (IsFolder(&item)) return L"Folder";
    const auto ext = item.GetExtension();
    if (CFolderGraph::IsPicture(item)) return L"Image";
    if (ext == L".pdf" || ext == L".docx" || ext == L".txt" || ext == L".xlsx" || ext == L".pptx" ||
        ext == L".doc" || ext == L".xls" || ext == L".csv" || ext == L".odt" || ext == L".rtf") return L"Document";
    if (ext == L".zip" || ext == L".7z" || ext == L".rar" || ext == L".bak" || ext == L".tar") return L"Archive";
    if (ext == L".mp4" || ext == L".mp3" || ext == L".wav" || ext == L".mov" || ext == L".mkv") return L"Media";
    return L"Other";
}
int TextOrder(std::wstring_view left, std::wstring_view right)
{
    return CompareStringOrdinal(left.empty() ? L"" : left.data(), static_cast<int>(left.size()),
        right.empty() ? L"" : right.data(), static_cast<int>(right.size()), TRUE) - CSTR_EQUAL;
}
void SetCount(HWND window, size_t count)
{
    ListView_SetItemCountEx(window, static_cast<int>(std::min<size_t>(count, INT_MAX)), LVSICF_NOSCROLL);
}
void PutIcon(HIMAGELIST images, SHSTOCKICONID id, UINT size)
{
    SHSTOCKICONINFO stock{ sizeof(stock) };
    if (SUCCEEDED(SHGetStockIconInfo(id, SHGSI_ICON | size, &stock)) && stock.hIcon)
    {
        ImageList_AddIcon(images, stock.hIcon);
        DestroyIcon(stock.hIcon);
    }
    else if (const auto fallback = ::LoadIconW(nullptr, IDI_APPLICATION))
        ImageList_AddIcon(images, fallback);
}

enum class FileGlyph { None, Pdf, Word, Sheet, Text, Image };
FileGlyph GlyphFor(std::wstring_view extension)
{
    using enum FileGlyph;
    if (extension == L".pdf") return Pdf;
    if (std::ranges::contains(std::array<std::wstring_view, 5>{L".doc", L".docx", L".docm", L".rtf", L".odt"}, extension)) return Word;
    if (std::ranges::contains(std::array<std::wstring_view, 7>{L".xls", L".xlsx", L".xlsm", L".xlsb", L".ods", L".csv", L".tsv"}, extension)) return Sheet;
    if (std::ranges::contains(std::array<std::wstring_view, 6>{L".txt", L".md", L".log", L".ini", L".json", L".xml"}, extension)) return Text;
    if (std::ranges::contains(std::array<std::wstring_view, 9>{L".jpg", L".jpeg", L".png", L".webp", L".heic", L".gif", L".bmp", L".tif", L".tiff"}, extension)) return Image;
    return None;
}

int PutDocumentGlyph(HIMAGELIST images, int size, FileGlyph glyph)
{
    // Built-in extension badges keep common formats distinguishable without Office or a PDF viewer.
    const BITMAPINFO format{ .bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB } };
    void* pixels = nullptr;
    GdiObject color(CreateDIBSection(nullptr, &format, DIB_RGB_COLORS, &pixels, nullptr, 0));
    if (!color || !pixels) return -1;

    auto* rgba = static_cast<std::uint32_t*>(pixels);
    std::fill_n(rgba, static_cast<size_t>(size) * size, 0u);
    const int stride = (size + 15) / 16 * 2;
    std::vector<BYTE> mask(static_cast<size_t>(size) * stride, 0xff);
    const auto ink = [=](int x, int y) -> std::uint32_t
    {
        // Coordinates are specified on a 16x16 grid, independent of the display DPI.
        const std::uint32_t accent = glyph == FileGlyph::Pdf ? 0xffad282e :
            glyph == FileGlyph::Word ? 0xff23599b : glyph == FileGlyph::Sheet ? 0xff216e48 : 0xff475569;
        if (x >= 1 && x <= 14 && y >= 7 && y <= 13)
        {
            constexpr std::array<std::array<int, 5>, 4> shapes{{
                {{0b11011110101, 0b10110110100, 0b11010110110, 0b10010110100, 0b10011110100}}, // PDF
                {{0b10001, 0b10001, 0b10101, 0b10101, 0b01010}}, // W
                {{0b10001, 0b01010, 0b00100, 0b01010, 0b10001}}, // X
                {{0b111111, 0b000000, 0b111111, 0b000000, 0b111100}}, // text lines
            }};
            const auto index = glyph == FileGlyph::Pdf ? 0u : glyph == FileGlyph::Word ? 1u :
                glyph == FileGlyph::Sheet ? 2u : 3u;
            const int width = index == 0 ? 11 : index == 3 ? 6 : 5;
            const int column = x - (16 - width) / 2;
            const int row = y - 8;
            if (row >= 0 && row < 5 && column >= 0 && column < width &&
                (shapes[index][row] & (1 << (width - column - 1))))
                return 0xffffffff;
            return accent;
        }
        if (x < 3 || x > 12 || y < 1 || y > 14 || (y < 4 && x > 9 + y - 1)) return 0;
        if (x == 3 || x == 12 || y == 1 || y == 14 || (y <= 4 && x == 8 + y)) return 0xff7c8796;
        return 0xffedf2f8;
    };
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
            if (const auto pixel = ink(x * 16 / size, y * 16 / size))
            {
                rgba[y * size + x] = pixel;
                mask[y * stride + x / 8] &= static_cast<BYTE>(~(0x80 >> (x % 8)));
            }
    GdiObject monochrome(CreateBitmap(size, size, 1, 1, mask.data()));
    if (!monochrome) return -1;
    ICONINFO info{TRUE, 0, 0, static_cast<HBITMAP>(monochrome.Handle()), static_cast<HBITMAP>(color.Handle())};
    const auto icon = CreateIconIndirect(&info);
    if (!icon) return -1;
    const auto result = ImageList_AddIcon(images, icon);
    DestroyIcon(icon);
    return result;
}

void PutExtractionIcon(HIMAGELIST images, int size, int state)
{
    const BITMAPINFO format{ .bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB } };
    void* pixels = nullptr;
    GdiObject color(CreateDIBSection(nullptr, &format, DIB_RGB_COLORS, &pixels, nullptr, 0));
    if (!color) return;
    auto* rgba = static_cast<std::uint32_t*>(pixels);
    const int inset = std::max(2, size / 8);
    const int end = size - inset - 1;
    const int stride = (size + 15) / 16 * 2;
    std::vector<BYTE> mask(static_cast<size_t>(size) * stride, 0xff);
    for (int y = inset; y <= end; ++y)
        for (int x = inset; x <= end; ++x)
        {
            if (!state && x > inset && x < end && y > inset && y < end) continue;
            rgba[y * size + x] = state ? 0xff26744c : 0xff707d8d;
            mask[y * stride + x / 8] &= static_cast<BYTE>(~(0x80 >> (x % 8)));
        }
    if (state != 0)
    {
        const int left = size * 5 / 16, middle = size * 7 / 16, right = size * 11 / 16;
        const int height = std::max(1, size / 9);
        for (int x = left; x <= right; ++x)
        {
            const int y = state == 2 ? size / 2 : size * 10 / 16 - std::abs(x - middle);
            for (int offset = 0; offset < height; ++offset) rgba[(y + offset) * size + x] = 0xffffffff;
        }
    }
    GdiObject monochrome(CreateBitmap(size, size, 1, 1, mask.data()));
    if (!monochrome) return;
    ICONINFO info{TRUE, 0, 0, static_cast<HBITMAP>(monochrome.Handle()), static_cast<HBITMAP>(color.Handle())};
    if (const auto icon = CreateIconIndirect(&info))
    {
        ImageList_AddIcon(images, icon);
        DestroyIcon(icon);
    }
}
}

std::span<const RouteEntry> CExplorerPane::Routes()
{
    static constexpr std::array routes{
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnCtlColor>(WM_CTLCOLOR),
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnLButtonUp>(WM_LBUTTONUP),
        Route::Window<&OnMouseMove>(WM_MOUSEMOVE),
        Route::Window<&OnCaptureChanged>(WM_CAPTURECHANGED),
        Route::Window<&OnSetCursor>(WM_SETCURSOR)
    };
    return routes;
}

CExplorerPane::~CExplorerPane()
{
    if (m_documentWorker.joinable())
    {
        m_documentWorker.request_stop();
        m_documentReady.notify_all();
        CancelSynchronousIo(m_documentWorker.native_handle());
        m_documentWorker.join();
    }
    if (m_liveWorker.joinable())
    {
        m_liveWorker.request_stop();
        m_liveReady.notify_all();
        CancelSynchronousIo(m_liveWorker.native_handle());
        m_liveWorker.join();
    }
    if (m_icons) ImageList_Destroy(m_icons);
    if (m_largeIcons) ImageList_Destroy(m_largeIcons);
    if (m_states) ImageList_Destroy(m_states);
}

HWND CExplorerPane::AddControl(const wchar_t* type, const wchar_t* title, DWORD style, int id, DWORD extended)
{
    auto control = CreateWindowExW(extended, type, title, WS_CHILD | style, 0, 0, 0, 0, Handle(),
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetAppInstance(), nullptr);
    if (control) ::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetAppFont(control)), 0);
    return control;
}

bool CExplorerPane::Create(CWnd* parent, std::function<void(Action)> action)
{
    if (!CWnd::Create(nullptr, L"Explorer workspace", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, CRect(), parent, 33024))
        return false;
    m_action = std::move(action);
    for (int i = 0; i < 16; ++i)
    {
        m_crumbButtons[i] = AddControl(WC_BUTTONW, L"", WS_TABSTOP | BS_PUSHBUTTON | BS_FLAT, 33310 + i);
        if (!m_crumbButtons[i]) return false;
    }
    m_checkedTree = AddControl(WC_TREEVIEWW, L"Checked files and folders",
        WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS, 33330, WS_EX_CLIENTEDGE);
    if (!m_checkedTree) return false;
    constexpr DWORD list = WS_TABSTOP | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS;
    m_tree = AddControl(WC_TREEVIEWW, L"Folders", WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_NOHSCROLL, Tree, WS_EX_CLIENTEDGE);
    m_main.window = AddControl(WC_LISTVIEWW, L"Files", list | LVS_REPORT, MainList, WS_EX_CLIENTEDGE);
    m_peek.window = AddControl(WC_LISTVIEWW, L"Folder Peek contents", list | LVS_REPORT, PeekList, WS_EX_CLIENTEDGE);
    m_gallery = AddControl(WC_LISTVIEWW, L"Gallery", list | LVS_ICON | LVS_AUTOARRANGE, Gallery, WS_EX_CLIENTEDGE);
    m_address = AddControl(WC_BUTTONW, L"Location", WS_TABSTOP | BS_PUSHBUTTON, Address);
    m_addressEdit = AddControl(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, 33230, WS_EX_CLIENTEDGE);
    if (!m_addressEdit || !SetWindowSubclass(m_addressEdit, AddressKeys, 1, reinterpret_cast<DWORD_PTR>(this))) return false;
    m_peekAddress = AddControl(WC_BUTTONW, L"Peek location", WS_TABSTOP | BS_PUSHBUTTON, PeekAddress);
    m_search = AddControl(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, Search, WS_EX_CLIENTEDGE);
    ::SendMessageW(m_search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search files"));
    m_matches = AddControl(WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, 0);
    m_summary = AddControl(WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, 0);
    m_peekText = AddControl(WC_STATICW, L"", SS_LEFT | SS_NOPREFIX, 0);
    m_previewText = AddControl(WC_EDITW, L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY |
        ES_AUTOVSCROLL, 0, WS_EX_CLIENTEDGE);
    const auto combo = [&](int id, std::initializer_list<const wchar_t*> values)
    {
        const auto control = AddControl(WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, id);
        for (auto value : values) ::SendMessageW(control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value));
        ::SendMessageW(control, CB_SETCURSEL, 0, 0);
        return control;
    };
    m_view = combo(View, {L"Details", L"Map", L"Photos", L"Live files"});
    m_scope = combo(Scope, {L"This folder", L"Subfolders", L"All scanned"});
    m_peekMode = combo(PeekMode, {L"Contents", L"Structure", L"Summary"});
    const std::pair<int, const wchar_t*> buttons[]{
        {Back,L"←"}, {Forward,L"→"}, {Up,L"↑"}, {ToggleTree,L"Folders"}, {TogglePeek,L"Peek"}, {Filter,L"Filters…"},
        {Columns,L"Columns…"}, {PeekBack,L"←"}, {PeekUp,L"↑"}, {Pin,L"Pin"}, {OpenMain,L"Open in main"},
        {ClosePeek,L"×"}, {Review,L"Review selection"}, {Clear,L"Clear"}, {Export,L"Export selection"},
        {Transfer,L"Transfer"}, {Audit,L"Send to Audit"}, {SelectResults,L"Select files…"}, {PreviewFile,L"Preview text"}, {ClearSearch,L"×"}
    };
    for (const auto& [id, title] : buttons) AddControl(WC_BUTTONW, title, WS_TABSTOP | BS_PUSHBUTTON, id);
    if (!m_tree || !m_main.window || !m_peek.window || !m_gallery || !m_view || !m_scope || !m_peekMode)
        return false;
    if (!SetWindowSubclass(m_main.window, CheckClick, 2, reinterpret_cast<DWORD_PTR>(this))) return false;
    const auto iconSize = ScaleForDpi(16);
    m_icons = ImageList_Create(iconSize, iconSize, ILC_COLOR32 | ILC_MASK, 2, 2);
    const auto large = ScaleForDpi(72);
    m_largeIcons = ImageList_Create(large, large, ILC_COLOR32 | ILC_MASK, 130, 4);
    for (const auto id : {SIID_FOLDER, SIID_DOCNOASSOC})
    {
        PutIcon(m_icons, id, SHGSI_SMALLICON);
        PutIcon(m_largeIcons, id, SHGSI_LARGEICON);
    }
    PutIcon(m_icons, SIID_IMAGEFILES, SHGSI_SMALLICON);
    PutIcon(m_largeIcons, SIID_IMAGEFILES, SHGSI_LARGEICON);
    m_states = ImageList_Create(iconSize, iconSize, ILC_COLOR32 | ILC_MASK, 3, 0);
    for (int state = 0; state < 3; ++state) PutExtractionIcon(m_states, iconSize, state);
    TreeView_SetImageList(m_tree, m_icons, TVSIL_NORMAL);
    for (auto window : {m_main.window, m_peek.window, m_gallery})
    {
        ListView_SetImageList(window, m_states, LVSIL_STATE);
        ListView_SetCallbackMask(window, LVIS_STATEIMAGEMASK);
        ListView_SetImageList(window, m_icons, LVSIL_SMALL);
        ListView_SetExtendedListViewStyle(window, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER |
            (window == m_main.window ? LVS_EX_HEADERDRAGDROP : 0));
    }
    ListView_SetImageList(m_gallery, m_largeIcons, LVSIL_NORMAL);
    m_autoColumns = COptions::ExplorerColumns.Obj().size() != columns.size();
    AddColumns(m_main.window, false);
    AddColumns(m_peek.window, true);
    SetWindowSubclass(m_main.window, DrawDarkHeader, 1, reinterpret_cast<DWORD_PTR>(&m_layerState));
    SetWindowSubclass(ListView_GetHeader(m_main.window), HeaderClick, 1, reinterpret_cast<DWORD_PTR>(this));
    SetWindowSubclass(m_peek.window, DrawDarkHeader, 1, 0);
    if (!m_peekGraph.Create(nullptr, L"Peek structure", WS_CHILD | WS_CLIPSIBLINGS, CRect(), this, 33270))
        return false;
    m_peekGraph.ShareExtraction(m_graph);
    m_peekGraph.SetExplorerInteractions(true);
    m_peekGraph.onExtractionChanged = [this] { RefreshSelection(); };
    m_graph.onExtractionChanged = [this] { if (m_active) RefreshSelection(); };
    m_graph.isVisibleInExplorer = [this](const CItem* item) { return !m_filterGraph || m_filteredGraph.contains(item); };
    m_graph.onFocus = [this](const std::wstring& path)
    {
        if (!m_active || m_pinned || !m_root) return;
        if (auto* item = m_root->FindItemByPath(path, false, IT_FILE | IT_DIRECTORY | IT_DRIVE))
            FollowMain(item);
    };
    RefreshTheme();
    return true;
}

void CExplorerPane::AddColumns(HWND window, bool peek)
{
    const auto& widths = COptions::ExplorerColumns.Obj();
    for (int i = 0; i < (peek ? 2 : static_cast<int>(columns.size())); ++i)
    {
        LVCOLUMNW column{LVCF_TEXT | LVCF_WIDTH | LVCF_FMT};
        column.pszText = const_cast<wchar_t*>(columns[i]);
        column.cx = ScaleForDpi(peek ? (i ? 81 : 128) : widths.size() == columns.size() ? widths[i] : initialWidths[i]);
        if (i == 5) column.cx = 0;
        if (i == 6 && !column.cx) column.cx = ScaleForDpi(64);
        column.fmt = i == 1 || (i >= 3 && i <= 5) ? LVCFMT_RIGHT : LVCFMT_LEFT;
        ListView_InsertColumn(window, i, &column);
    }
    const auto& order = COptions::ExplorerColumnOrder.Obj();
    if (!peek && order.size() == columns.size())
        ListView_SetColumnOrderArray(window, static_cast<int>(order.size()), const_cast<int*>(order.data()));
}

void CExplorerPane::SaveColumns()
{
    m_autoColumns = false;
    std::vector<int> widths(columns.size()), order(columns.size());
    for (int i = 0; i < static_cast<int>(columns.size()); ++i)
        widths[i] = UnscaleForDpi(ListView_GetColumnWidth(m_main.window, i), Handle());
    COptions::ExplorerColumns = widths;
    COptions::ExplorerColumns.WritePersistedProperty();
    if (ListView_GetColumnOrderArray(m_main.window, static_cast<int>(order.size()), order.data()))
    {
        COptions::ExplorerColumnOrder = order;
        COptions::ExplorerColumnOrder.WritePersistedProperty();
    }
}

void CExplorerPane::FitColumns(int width)
{
    if (!m_autoColumns) return;
    const int available = std::max(1, width - ScaleForDpi(22));
    std::array<int, columns.size()> target{};
    target[1] = ScaleForDpi(86);
    target[6] = ScaleForDpi(64);
    if (available >= ScaleForDpi(360)) target[2] = ScaleForDpi(102);
    if (available >= ScaleForDpi(540) && m_mode != 3) target[3] = ScaleForDpi(68);
    target[0] = std::max(ScaleForDpi(100), available - target[1] - target[2] - target[3] - target[5] - target[6]);
    for (size_t i = 0; i < target.size(); ++i)
        if (ListView_GetColumnWidth(m_main.window, static_cast<int>(i)) != target[i])
            ListView_SetColumnWidth(m_main.window, static_cast<int>(i), target[i]);
}

void CExplorerPane::RefreshTheme()
{
    if (!Handle()) return;
    DarkMode::AdjustControls(Handle());
    const auto background = DarkMode::Color(DarkMode::ColorRole::Window);
    const auto text = DarkMode::Color(DarkMode::ColorRole::WindowText);
    if (!m_tree) return;
    TreeView_SetBkColor(m_checkedTree, background);
    TreeView_SetTextColor(m_checkedTree, text);
    TreeView_SetBkColor(m_tree, background);
    TreeView_SetTextColor(m_tree, text);
    for (auto window : {m_main.window, m_peek.window, m_gallery})
    {
        ListView_SetBkColor(window, background);
        ListView_SetTextBkColor(window, background);
        ListView_SetTextColor(window, text);
    }
    Invalidate(true);
}

void CExplorerPane::Activate(bool active)
{
    if (m_active == active) return;
    m_active = active;
    if (!active)
    {
        ::KillTimer(Handle(), GalleryTimer);
        ResetFilePreview();
        ::KillTimer(Handle(), LiveTimer);
        m_peekGraph.CancelQueuedThumbnails();
        return;
    }
    RefreshInventory();
    if (m_mode == 3) { ::SetTimer(Handle(), LiveTimer, 40, nullptr); Layout(); return; }

    RefreshGraphScope();
    RefreshSelection();
    Layout();
}

void CExplorerPane::RefreshInventory()
{
    if (!Handle()) return;
    const auto* model = CWinDirStatModel::Get();
    auto* root = model && model->IsLoadedInventory() && model->IsScanSettled() && model->HasRootItem() ? model->GetRootItem() : nullptr;
    if (root == m_root) return;
    if (m_mode == 3) { LeaveLive(); m_mode = 0; ::SendMessageW(m_view, CB_SETCURSEL, 0, 0); }
    ResetInventory();
    m_root = root;
    if (root)
    {
        InsertTree(root, TVI_ROOT);
        TreeView_Expand(m_tree, TreeView_GetRoot(m_tree), TVE_EXPAND);
    }
    SetMain(root, false);
    RefreshSelection();
}

void CExplorerPane::ResetInventory()
{
    if (!Handle()) return;
    if (m_mode == 3) { LeaveLive(); m_mode = 0; ::SendMessageW(m_view, CB_SETCURSEL, 0, 0); }
    ::KillTimer(Handle(), SearchTimer);
    ::KillTimer(Handle(), PeekTimer);
    ::KillTimer(Handle(), GalleryTimer);
    m_searchStack.clear();
    m_filterGraph = false;
    ResetFilePreview();
    m_filteredGraph.clear();
    m_backup.clear();
    m_searching = m_peekDirty = m_searchDebounced = m_reviewing = m_editingAddress = false;
    m_filter = {};
    m_main.rows.clear();
    m_peek.rows.clear();
    m_main.folder = m_peek.folder = nullptr;
    TreeView_DeleteAllItems(m_checkedTree);
    m_crumbFolders.fill(nullptr);
    m_root = m_mainFolder = m_peekFolder = m_peekFile = m_peekBuilding = nullptr;
    m_peekNext = 0;
    m_peekBreakdown.clear();
    m_mainBack.clear();
    m_mainForward.clear();
    m_peekBack.clear();
    if (m_largeIcons) ImageList_SetImageCount(m_largeIcons, 3);
    m_largeFileIcons.clear();
    m_largeDocumentGlyphs.fill(-1);
    m_galleryImages.clear();
    m_galleryRequests.clear();
    m_galleryOrder.clear();
    m_treeItems.clear();
    m_pinned = false;
    SetWindowTextW(::GetDlgItem(Handle(), Pin), L"Pin");
    if (m_tree) TreeView_DeleteAllItems(m_tree);
    if (m_main.window) DisplayRows(m_main);
    if (m_peek.window) DisplayRows(m_peek);
    m_peekGraph.Reset();
    SetWindowTextW(m_address, Location(nullptr).c_str());
    SetWindowTextW(m_matches, L"0 files");
    ShowPeekSummary();
    RefreshSelection();
}

void CExplorerPane::LayoutPath(bool peek, int left, int top, int width)
{
    const int base = peek ? 8 : 0;
    const int row = ScaleForDpi(30);
    auto* current = peek ? m_peekFolder : m_mainFolder;
    std::vector<CItem*> chain;
    for (auto* item = current; item; item = item->GetParent()) chain.push_back(item);
    const int count = std::min({8, static_cast<int>(chain.size()), std::max(2, width / ScaleForDpi(100))});
    const bool overflow = static_cast<int>(chain.size()) > count;
    int space = width;
    for (int i = 0; i < 8; ++i)
    {
        const auto button = m_crumbButtons[base+i];
        if (i >= count || width <= 0)
        {
            ::ShowWindow(button, SW_HIDE);
            m_crumbFolders[base+i] = nullptr;
            continue;
        }
        auto* folder = overflow && !i ? nullptr : chain[count-1-i];
        m_crumbFolders[base+i] = folder;
        auto name = folder ? FolderLabel(*folder) : std::wstring(L"…");
        for (auto pos = name.find(L'&'); pos != name.npos; pos = name.find(L'&',pos+2)) name.insert(pos,1,L'&');
        if (!i && folder) name = L"▣   " + name;
        if (i+1 < count) name += L"   ›";
        SetWindowTextW(button, name.c_str());
        const int desired = folder ? ScaleForDpi(28 + 8 * static_cast<int>(name.size())) : ScaleForDpi(38);
        const int span = std::min(desired, space / (count-i));
        ::SetWindowPos(button,nullptr,left,top,std::max(1,span),row,SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        space -= span;
        left += span;
    }
}

void CExplorerPane::Layout()
{
    if (!m_tree || !m_main.window) return;
    const auto area = GetClientRect();
    const int width = area.Width(), height = area.Height();
    const int gap = ScaleForDpi(5), row = ScaleForDpi(30), split = ScaleForDpi(7);
    const auto place = [&](HWND window, int x, int y, int w, int h, bool show = true)
    {
        if (!window) return;
        ::SetWindowPos(window, nullptr, x, y, std::max(1, w), std::max(1, h),
            SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    };
    const auto control = [&](int id) { return ::GetDlgItem(Handle(), id); };
    const int bottom = std::max(2 * row + gap, height - row - 2 * gap);
    m_body = CRect(0, 2 * (row + gap), width, bottom);
    const bool live = m_mode == 3;
    const bool treeVisible = !live && COptions::ExplorerTreeVisible && width >= ScaleForDpi(780);
    const bool peekVisible = COptions::ExplorerPeekVisible && width >= ScaleForDpi(560);
    int left = treeVisible ? std::max(ScaleForDpi(112), width * COptions::ExplorerTreeWidth / 100) : 0;
    int right = peekVisible ? std::max(ScaleForDpi(188), width * COptions::ExplorerPeekWidth / 100) : 0;
    const int centerMinimum = ScaleForDpi(330);
    if (left + right + centerMinimum > width)
    {
        if (left) left = ScaleForDpi(108);
        right = std::min(right, std::max(0, width - left - centerMinimum - 2 * split));
    }
    const int peekX = width - right;
    m_leftSplit = left ? left : -1;
    m_rightSplit = right ? peekX - split : -1;
    const int mainX = left ? left + split : 0;
    const int mainWidth = std::max(1, (right ? peekX - split : width) - mainX);

    const int nav = ScaleForDpi(32);
    for (auto id : {Forward, ToggleTree, TogglePeek, PeekBack, PeekUp, Pin, ClosePeek, OpenMain, SelectResults})
        ::ShowWindow(control(id), SW_HIDE);
    for (auto window : {m_view,m_address,m_peekAddress,m_peekMode}) ::ShowWindow(window, SW_HIDE);
    place(control(Back),0,0,nav,row);
    place(control(Up),nav+gap,0,nav,row);
    ::EnableWindow(control(Back), !m_mainBack.empty());
    ::EnableWindow(control(Up), m_mainFolder && m_mainFolder->GetParent());
    const int start = 2 * (nav + gap);
    place(m_addressEdit, start, 0, width-start, row, m_editingAddress);
    LayoutPath(false, start, 0, m_editingAddress ? 0 : width-start);
    const int scope = ScaleForDpi(105), counts = width > ScaleForDpi(410) ? ScaleForDpi(100) : 0;
    const int search = std::max(40, width - (live ? 0 : scope + gap) - counts - gap);
    const int clearWidth = ScaleForDpi(25);
    place(m_search, 0, row + gap, std::max(1, search - clearWidth - gap), row);
    place(control(ClearSearch), search - clearWidth, row + gap, clearWidth, row, !Text(m_search).empty());
    place(m_scope, search + gap, row + gap, scope, 6 * row, !live);
    ::ShowWindow(control(Filter), SW_HIDE);
    ::ShowWindow(control(Columns), SW_HIDE);
    place(m_matches, width - counts, row + gap + ScaleForDpi(6), counts, row, counts != 0);
    place(m_tree, 0, m_body.top, left, m_body.Height(), left != 0);
    place(m_main.window, mainX, m_body.top, mainWidth, m_body.Height(), m_mode == 0 || live);
    if (m_mode == 0 || live) FitColumns(mainWidth);
    place(m_gallery, mainX, m_body.top, mainWidth, m_body.Height(), m_mode == 2);
    if (m_active && IsGraph())
    {
        const auto screen = ToScreen(POINT{mainX, m_body.top});
        POINT inFrame{screen.x, screen.y};
        ::ScreenToClient(::GetParent(m_graph.Handle()), &inFrame);
        ::SetWindowPos(m_graph.Handle(), HWND_TOP, inFrame.x, inFrame.y, mainWidth, std::max(1, m_body.Height()), SWP_NOACTIVATE);
    }
    LayoutPath(true, peekX, m_body.top, right);
    const bool canPreviewImage = !live && CanPreviewImage(m_peekFile);
    const bool canPreviewDocument = !live && CanPreviewDocument(m_peekFile);
    const bool previewable = !live && (canPreviewImage || canPreviewDocument || CanPreviewText(m_peekFile));
    // A file-specific action belongs under the metadata, outside the navigation strip.
    place(control(PreviewFile), peekX + gap, bottom-row-gap, right-2*gap, row, right && previewable);
    SetWindowTextW(control(PreviewFile), (m_showText || m_peekImage) ? L"Metadata" :
        (m_peekImagePolls || m_documentLoading) ? L"Cancel preview" : canPreviewImage ? L"Preview image" :
        canPreviewDocument ? L"Preview document" : L"Preview text");
    const int peekY = m_body.top + row + gap;
    const int previewEnd = bottom - (previewable ? row + 2*gap : 0);
    const bool contents = live || (m_rightMode == 0 && !m_peekFile);
    const bool structure = !live && m_rightMode == 1 && !m_peekFile && m_peekFolder;
    const int metaHeight = contents ? ScaleForDpi(42) : previewEnd - peekY;
    m_imageArea = right && !live ? CRect(peekX + gap, peekY, width - gap, previewEnd) : CRect();
    place(m_peekText, peekX + gap, peekY, right - 2 * gap, metaHeight,
        right != 0 && (live || (!structure && !m_showText && !m_peekImage && !m_peekImagePolls && !m_documentLoading)));
    place(m_previewText, peekX + gap, peekY, right - 2 * gap, previewEnd - peekY, right != 0 && m_showText && !live);
    place(m_peek.window, peekX, peekY + metaHeight, right, bottom - peekY - metaHeight, right != 0 && contents);
    if (right && contents)
    {
        const int sizeWidth = std::clamp(right / 3, ScaleForDpi(58), ScaleForDpi(81));
        const int nameWidth = std::max(ScaleForDpi(70), right - sizeWidth - ScaleForDpi(20));
        if (ListView_GetColumnWidth(m_peek.window, 0) != nameWidth) ListView_SetColumnWidth(m_peek.window, 0, nameWidth);
        if (ListView_GetColumnWidth(m_peek.window, 1) != sizeWidth) ListView_SetColumnWidth(m_peek.window, 1, sizeWidth);
    }
    place(m_peekGraph.Handle(), peekX, peekY, right, bottom - peekY, right != 0 && structure);
    const int footer = bottom + gap;
    const int actionWidth = ScaleForDpi(128);
    const int actions = 2 * actionWidth + gap;
    place(m_summary, 0, footer + gap, std::max(1,width - actions - gap), row-gap);
    SetWindowTextW(control(Review), m_reviewing ? L"Back to files" : L"Review checked");
    SetWindowTextW(control(Export), L"Export filing list");

    place(control(Review), width - actions, footer, actionWidth, row, !live);
    place(control(Export), width - actionWidth, footer, actionWidth, row, !live);
    for (auto id : {Clear, Transfer, Audit}) ::ShowWindow(control(id), SW_HIDE);
    if (m_reviewing)
    {
        m_leftSplit = m_rightSplit = -1;
        m_imageArea = CRect();
        for (auto window : {m_tree,m_main.window,m_peek.window,m_search,m_scope,m_matches,m_previewText,
            m_peekText,control(Back),control(Up),control(PreviewFile),control(ClearSearch),m_addressEdit})
            ::ShowWindow(window,SW_HIDE);
        for (auto window : m_crumbButtons) ::ShowWindow(window,SW_HIDE);
    }
    const int inset = std::max(gap,width/18);
    place(m_checkedTree,inset,row+gap,width-2*inset,bottom-row-2*gap,m_reviewing);
    Invalidate(false);
}

void CExplorerPane::OnSize(UINT, int, int) { Layout(); }

void CExplorerPane::OnPaint()
{
    CPaintDC dc(this);
    dc.FillSolidRect(GetClientRect(), DarkMode::Color(DarkMode::ColorRole::Window));
    if (m_reviewing)
    {
        const int inset = GetClientRect().Width()/18;
        CRect band(0,0,GetClientRect().right,m_body.bottom);
        dc.FillSolidRect(band, DarkMode::IsHighContrastActive() ? GetSysColor(COLOR_WINDOW) :
            DarkMode::IsDarkModeActive() ? RGB(24,43,61) : RGB(220,234,248));
        band.left = inset;
        band.bottom = ScaleForDpi(34);
        const GdiObjectSelection font(dc.Handle(),GetAppFont(Handle()));
        SetTextColor(dc, DarkMode::Color(DarkMode::ColorRole::WindowText));
        SetBkMode(dc,TRANSPARENT);
        DrawTextW(dc,L"Checked files and folders", -1, &band, DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const int grip = ScaleForDpi(6);
    for (int x : {m_leftSplit, m_rightSplit})
        if (x >= 0) dc.FillSolidRect(CRect(x + grip / 2, m_body.top, x + grip / 2 + 1, m_body.bottom),
            DarkMode::Color(DarkMode::ColorRole::Edge));
    if (!m_imageArea.IsEmpty())
    {
        if (m_peekImage)
        {
            Gdiplus::Graphics graphics(static_cast<HDC>(dc));
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
            const auto width = m_peekImage->GetWidth(), height = m_peekImage->GetHeight();
            if (width && height)
            {
                const auto scale = std::min(static_cast<double>(m_imageArea.Width()) / width,
                    static_cast<double>(m_imageArea.Height()) / height);
                const int w = std::max(1, static_cast<int>(width * scale));
                const int h = std::max(1, static_cast<int>(height * scale));
                graphics.DrawImage(m_peekImage.get(), m_imageArea.left + (m_imageArea.Width() - w) / 2,
                    m_imageArea.top, w, h);
            }
        }
        else if (m_peekImagePolls || m_documentLoading)
        {
            auto label = m_imageArea;
            SetBkMode(static_cast<HDC>(dc), TRANSPARENT);
            SetTextColor(static_cast<HDC>(dc), DarkMode::Color(DarkMode::ColorRole::WindowText));
            const GdiObjectSelection font(static_cast<HDC>(dc), GetAppFont(Handle()));
            DrawTextW(static_cast<HDC>(dc), L"Loading preview…", -1, &label, DT_LEFT | DT_SINGLELINE);
        }
    }
}

HBRUSH CExplorerPane::OnCtlColor(CDC* dc, WindowRef, UINT type)
{
    const auto brush = DarkMode::OnCtlColor(dc, type);
    return brush ? brush : reinterpret_cast<HBRUSH>(CallDefaultHandler());
}

void CExplorerPane::OnLButtonDown(UINT, CPoint point)
{
    if (point.y < m_body.top || point.y >= m_body.bottom) return;
    const auto hit = [&](int x) { return x >= 0 && point.x >= x && point.x < x + ScaleForDpi(6); };
    m_drag = hit(m_leftSplit) ? 1 : hit(m_rightSplit) ? 2 : 0;
    if (m_drag) ::SetCapture(Handle());
}
void CExplorerPane::OnLButtonUp(UINT, CPoint) { if (m_drag) ::ReleaseCapture(); }
void CExplorerPane::OnCaptureChanged(WindowRef)
{
    if (m_drag == 1) COptions::ExplorerTreeWidth.WritePersistedProperty();
    if (m_drag == 2) COptions::ExplorerPeekWidth.WritePersistedProperty();
    m_drag = 0;
}
void CExplorerPane::OnMouseMove(UINT, CPoint point)
{
    const auto width = GetClientRect().Width();
    if (!m_drag || width <= 0) return;
    if (m_drag == 1) COptions::ExplorerTreeWidth = std::clamp(MulDiv(point.x, 100, width), 10, 45);
    else COptions::ExplorerPeekWidth = std::clamp(MulDiv(width - point.x, 100, width), 18, 55);
    Layout();
}
bool CExplorerPane::OnSetCursor(WindowRef, UINT, UINT)
{
    POINT point{};
    GetCursorPos(&point);
    const auto at = ToClient(point);
    for (int x : {m_leftSplit, m_rightSplit})
        if (x >= 0 && at.y >= m_body.top && at.y < m_body.bottom && at.x >= x && at.x < x + ScaleForDpi(6))
        {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return true;
        }
    return false;
}

void CExplorerPane::InsertTree(CItem* folder, HTREEITEM parent)
{
    const auto title = FolderLabel(*folder);
    TVINSERTSTRUCTW insert{};
    insert.hParent = parent;
    insert.hInsertAfter = TVI_LAST;
    insert.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    insert.item.pszText = const_cast<wchar_t*>(title.c_str());
    insert.item.lParam = reinterpret_cast<LPARAM>(folder);
    insert.item.cChildren = std::ranges::any_of(folder->GetChildren(), IsFolder);
    if (auto node = TreeView_InsertItem(m_tree, &insert)) m_treeItems.emplace(folder, node);
}

void CExplorerPane::PopulateTree(HTREEITEM parent)
{
    if (TreeView_GetChild(m_tree, parent)) return;
    TVITEMW item{TVIF_PARAM};
    item.hItem = parent;
    if (!TreeView_GetItem(m_tree, &item)) return;
    const auto* folder = reinterpret_cast<const CItem*>(item.lParam);
    for (auto* child : folder->GetChildren()) if (IsFolder(child)) InsertTree(child, parent);
    TreeView_SortChildren(m_tree, parent, FALSE);
}

void CExplorerPane::SyncTree()
{
    std::vector<CItem*> chain;
    for (auto* folder = m_mainFolder; folder; folder = folder->GetParent()) chain.push_back(folder);
    m_syncing = true;
    for (auto* folder : chain | std::views::reverse)
    {
        const auto node = m_treeItems.find(folder);
        if (node == m_treeItems.end()) break;
        if (folder == m_mainFolder)
        {
            TreeView_SelectItem(m_tree, node->second);
            TreeView_EnsureVisible(m_tree, node->second);
        }
        else TreeView_Expand(m_tree, node->second, TVE_EXPAND);
    }
    m_syncing = false;
}

void CExplorerPane::SetMain(CItem* folder, bool remember)
{
    if (folder && !IsFolder(folder)) return;
    if (remember && m_mainFolder && m_mainFolder != folder)
    {
        m_mainBack.push_back(m_mainFolder);
        m_mainForward.clear();
    }
    if (m_mainFolder != folder)
    {
        m_peekGraph.CancelQueuedThumbnails();
        m_galleryRequests.clear();
    }
    m_mainFolder = folder;
    m_reviewing = false;
    if (folder && folder->SupportsFilesystemApis() && !folder->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        const auto path = folder->GetPath();
        auto& recent = COptions::ExplorerRecent.Obj();
        if (recent.empty() || recent.front() != path)
        {
            std::erase(recent, path);
            recent.insert(recent.begin(), path);
            if (recent.size() > 15) recent.resize(15);
            COptions::ExplorerRecent.WritePersistedProperty();
        }
    }
    SyncTree();
    SetWindowTextW(m_address, Breadcrumb(folder).c_str());
    if (!m_pinned) FollowMain(folder);
    RefreshGraphScope();
    StartSearch();
    Layout();
}

void CExplorerPane::FollowMain(CItem* item)
{
    auto* folder = IsFolder(item) ? item : item ? item->GetParent() : nullptr;
    auto* file = IsFolder(item) ? nullptr : item;
    if (folder == m_peekFolder && file == m_peekFile) return;
    m_peekBack.clear();
    SetPeek(folder, file);
}

void CExplorerPane::SetPeek(CItem* folder, CItem* file, bool remember)
{
    if (remember && m_peekFolder && folder != m_peekFolder) m_peekBack.push_back(m_peekFolder);
    if (folder != m_peekFolder)
    {
        m_peek.folder = m_peekBuilding = nullptr;
        m_peekNext = 0;
        m_peek.rows.clear();
        m_peekBreakdown.clear();
        DisplayRows(m_peek);
    }
    m_peekFolder = folder;
    const bool changed = file != m_peekFile;
    if (changed) ResetFilePreview();
    m_peekFile = file;
    m_peekDirty = true;
    ShowPeekSummary();
    if (changed && m_active && COptions::ExplorerPeekVisible && (CanPreviewImage(file) || CanPreviewDocument(file)))
        PreviewFileContents();
    else Layout();
    ::SetTimer(Handle(), PeekTimer, 32, nullptr);
}

CItem* CExplorerPane::Focused(HWND window, const FileList& list) const
{
    const int row = ListView_GetNextItem(window, -1, LVNI_FOCUSED);
    return row >= 0 && static_cast<size_t>(row) < list.rows.size() ? list.rows[row] : nullptr;
}

void CExplorerPane::ShowPeekSummary()
{
    SetWindowTextW(m_peekAddress, Breadcrumb(m_peekFolder).c_str());
    std::wstring summary;
    if (m_peekFile)
    {
        summary = std::format(L"{}\r\n{} · {}\r\nModified {}\r\n\r\n{}", m_peekFile->GetName(),
            Category(*m_peekFile), FormatBytes(m_peekFile->GetSizeLogical()), Modified(*m_peekFile), m_peekFile->GetPath());
        if (m_peekFile->GetAttributes() & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN |
            FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))
            summary += L"\r\nOnline-only file. Peek will not download it.";
        else if (m_peekFile->GetExtension() == L".doc")
            summary += L"\r\nWord preview is available for DOCX and DOCM.";
    }
    else if (m_peekFolder)
    {
        summary = std::format(L"{} · {} direct\r\n{} files · {} folders", FormatBytes(m_peekFolder->GetSizeLogical()),
            FormatCount(m_peekFolder->GetChildren().size()), FormatCount(m_peekFolder->GetFilesCount()),
            FormatCount(m_peekFolder->GetFoldersCount()));
        if (m_rightMode == 2)
        {
            summary += L"\r\n\r\nDirect file types";
            if (m_peekDirty) summary += L"\r\nCounting…";
            else for (const auto& [type, count] : m_peekBreakdown)
                summary += std::format(L"\r\n{}   {}", type, FormatCount(count));
            if (m_peekFolder->IsTypeOrFlag(ITF_SCANERROR)) summary += L"\r\nInventory has scan errors.";
        }
    }
    else summary = L"Focus a folder in the main list to peek inside.";
    SetWindowTextW(m_peekText, summary.c_str());
}

void CExplorerPane::PreviewFileContents()
{
    if (m_showText || m_peekImage || m_peekImagePolls || m_documentLoading)
    {
        ResetFilePreview();
        ShowPeekSummary();
        Layout();
        return;
    }
    if (CanPreviewDocument(m_peekFile))
    {
        StartDocumentPreview(m_peekFile->GetExtension() == L".pdf");
        return;
    }
    if (CanPreviewImage(m_peekFile))
    {
        m_peekImagePolls = 24;
        PollImagePreview();
        return;
    }
    if (!CanPreviewText(m_peekFile)) return;
    const auto path = m_peekFile->GetPath();
    DriveToolkit::TextPreview preview;
    std::wstring error;
    CProgressDlg dialog(0, CProgressDlg::Flags::None, this, [&](auto*)
    {
        try { preview = DriveToolkit::ReadTextPreview(path); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    dialog.ShowModal();
    if (dialog.WasCancelled()) return;
    if (!error.empty())
    {
        ShowMessageBox(Handle(), error, L"Text preview unavailable", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring display = preview.truncated ? L"First 64 KiB\r\n\r\n" : L"";
    display += PreviewLineEndings(preview.text);
    SetWindowTextW(m_previewText, display.c_str());
    m_showText = true;
    Layout();
}

void CExplorerPane::ResetFilePreview()
{
    ++m_documentGeneration;
    {
        const std::scoped_lock lock(m_documentMutex);
        m_documentPending.reset();
        m_documentFinished.reset();
    }
    m_documentLoading = false;
    m_showText = false;
    m_peekImage.reset();
    m_peekImagePolls = 0;
    ::KillTimer(Handle(), ImagePreviewTimer);
}

void CExplorerPane::StartDocumentPreview(bool pdf)
{
    if (!m_documentWorker.joinable())
        m_documentWorker = std::jthread([this](std::stop_token stop) { RunDocumentPreview(stop); });
    {
        const std::scoped_lock lock(m_documentMutex);
        m_documentPending = DocumentPreviewJob{m_peekFile->GetPath(), pdf, ++m_documentGeneration};
    }
    m_documentLoading = true;
    m_documentReady.notify_one();
    ::SetTimer(Handle(), ImagePreviewTimer, 100, nullptr);
    Layout();
}

void CExplorerPane::RunDocumentPreview(std::stop_token stop)
{
    namespace pdfTools = DriveToolkit::PdfTools;
    while (!stop.stop_requested())
    {
        DocumentPreviewJob job;
        {
            std::unique_lock lock(m_documentMutex);
            if (!m_documentReady.wait(lock, stop, [this] { return m_documentPending.has_value(); })) return;
            job = std::move(*m_documentPending);
            m_documentPending.reset();
        }
        DocumentPreviewResult result;
        result.generation = job.generation;
        try
        {
            const auto path = Finder::MakeLongPathCompatible(job.path);
            WIN32_FILE_ATTRIBUTE_DATA info{};
            constexpr DWORD skip = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
                FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
            const auto deadline = GetTickCount64() + 8000;
            const auto cancelled = [&] { return stop.stop_requested() || m_documentGeneration != job.generation ||
                GetTickCount64() >= deadline; };
            if (!cancelled() && GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
                !(info.dwFileAttributes & skip) && !info.nFileSizeHigh &&
                info.nFileSizeLow <= (job.pdf ? 64u : 16u) * 1024u * 1024u)
            {
                if (job.pdf)
                {
                    const auto pages = pdfTools::RenderPreviewPages(path, 1, cancelled);
                    if (!pages.empty() && !pages.front().empty() && !cancelled())
                    {
                        const auto& png = pages.front();
                        CComPtr<IStream> stream;
                        stream.Attach(SHCreateMemStream(png.data(), static_cast<UINT>(png.size())));
                        if (stream)
                        {
                            const std::unique_ptr<Gdiplus::Bitmap> decoded(Gdiplus::Bitmap::FromStream(stream));
                            if (decoded && decoded->GetLastStatus() == Gdiplus::Ok && decoded->GetWidth() && decoded->GetHeight() &&
                                static_cast<std::uint64_t>(decoded->GetWidth()) * decoded->GetHeight() <= 16000000)
                                result.image.reset(decoded->Clone(0, 0, static_cast<INT>(decoded->GetWidth()),
                                    static_cast<INT>(decoded->GetHeight()), PixelFormat32bppARGB));
                        }
                    }
                }
                else
                {
                    const auto worker = pdfTools::ImageWorkerPath(DriveToolkit::Utilities::QpdfPath());
                    if (pdfTools::Available(worker))
                    {
                        const auto bytes = pdfTools::Capture(worker, {L"--preview-word", path}, 64 * 1024, cancelled);
                        if (!bytes.empty())
                            result.text = Localization::ConvertToWideString(
                                std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
                    }
                }
            }
        }
        catch (...) { result.image.reset(); result.text.clear(); }
        if (!stop.stop_requested() && m_documentGeneration == job.generation)
        {
            const std::scoped_lock lock(m_documentMutex);
            if (m_documentGeneration == job.generation) m_documentFinished = std::move(result);
        }
    }
}

void CExplorerPane::PollImagePreview()
{
    ::KillTimer(Handle(), ImagePreviewTimer);
    if (m_documentLoading)
    {
        std::optional<DocumentPreviewResult> result;
        {
            const std::scoped_lock lock(m_documentMutex);
            if (m_documentFinished && m_documentFinished->generation == m_documentGeneration)
                result = std::exchange(m_documentFinished, std::nullopt);
        }
        if (!result) { ::SetTimer(Handle(), ImagePreviewTimer, 100, nullptr); return; }
        m_documentLoading = false;
        m_peekImage = std::move(result->image);
        if (!result->text.empty())
        {
            SetWindowTextW(m_previewText, PreviewLineEndings(result->text).c_str());
            m_showText = true;
        }
        else if (!m_peekImage)
            SetWindowTextW(m_peekText, L"Document preview unavailable. The file may be protected, unavailable locally, or too large to preview.");
        Layout();
        return;
    }
    if (!CanPreviewImage(m_peekFile) || !m_peekImagePolls) return;
    m_peekImage = m_peekGraph.Thumbnail(m_peekFile->GetPath());
    if (m_peekImage) m_peekImagePolls = 0;
    else if (--m_peekImagePolls) ::SetTimer(Handle(), ImagePreviewTimer, 125, nullptr);
    else SetWindowTextW(m_peekText, L"Image preview unavailable. Focus another item to continue browsing.");
    Layout();
}

void CExplorerPane::StartSearch()
{
    if (m_mode == 3) { FilterLive(); return; }
    ::KillTimer(Handle(), SearchTimer);
    m_searchDebounced = false;
    m_main.rows.clear();
    m_main.folder = m_mainFolder;
    m_searchStack.clear();
    m_filter = {};
    m_query = Text(m_search);
    std::wistringstream words(m_query);
    std::wstring word;
    const auto bytes = [](std::wstring_view value)
    {
        std::uint64_t result = 0;
        if (value.empty()) return std::optional<std::uint64_t>{};
        for (auto digit : value)
        {
            if (digit < L'0' || digit > L'9' || result > (UINT64_MAX - (digit - L'0')) / 10) return std::optional<std::uint64_t>{};
            result = result * 10 + (digit - L'0');
        }
        return std::optional(result);
    };
    while (words >> word)
    {
        const auto split = word.find(L':');
        const auto key = MakeLower(word.substr(0, split));
        const auto value = split == word.npos ? std::wstring{} : MakeLower(word.substr(split + 1));
        if (value.empty()) { m_filter.name += (m_filter.name.empty() ? L"" : L" ") + word; continue; }
        if (key == L"ext") m_filter.extension = value.starts_with(L'.') ? value.substr(1) : value;
        else if (key == L"type") m_filter.category = value;
        else if (key == L"folder") m_filter.folder = value;
        else if (key == L"backup") m_filter.backup = value;
        else if (key == L"min") m_filter.minBytes = bytes(value).value_or(0);
        else if (key == L"max") m_filter.maxBytes = bytes(value).value_or(UINT64_MAX);
        else if (key == L"after") m_filter.modifiedAfter = value;
        else if (key == L"before") m_filter.modifiedBefore = value;
        else if (key == L"checked" && (value == L"yes" || value == L"no")) m_filter.selected = value == L"yes" ? 1 : -1;
        else if (key == L"recovery" && value == L"suggested") m_filter.suggested = true;
        else m_filter.name += (m_filter.name.empty() ? L"" : L" ") + word;
    }
    m_filter.name = MakeLower(m_filter.name);
    m_searchScope = static_cast<int>(::SendMessageW(m_scope, CB_GETCURSEL, 0, 0));
    auto* base = m_searchScope == 2 ? m_root : m_mainFolder;
    m_searching = base != nullptr;
    if (base) m_searchStack.push_back({base});
    DisplayRows(m_main);
    if (m_searching) SearchBatch();
    else SetWindowTextW(m_matches, L"0 files");
}

bool CExplorerPane::Matches(const CItem& item) const
{
    if (!m_filter.name.empty() && !MakeLower(item.GetName()).contains(m_filter.name) &&
        !MakeLower(item.GetPath()).contains(m_filter.name)) return false;
    if (!m_filter.extension.empty() && TextOrder(Extension(item), m_filter.extension)) return false;
    const auto size = item.GetSizeLogical();
    if (size < m_filter.minBytes || size > m_filter.maxBytes) return false;
    if (!m_filter.category.empty() && TextOrder(Category(item), m_filter.category)) return false;
    if (!m_filter.folder.empty())
    {
        const auto* folder = IsFolder(&item) ? &item : item.GetParent();
        if (!folder || !MakeLower(folder->GetPath()).contains(m_filter.folder)) return false;
    }
    if (!m_filter.backup.empty() && TextOrder(backupLabels[static_cast<size_t>(Backup(item))], m_filter.backup)) return false;
    if (m_filter.selected)
    {
        const bool selected = m_graph.ExtractionState(item) != 1;
        if (selected != (m_filter.selected > 0)) return false;
    }
    if (m_filter.suggested && (IsFolder(&item) || Category(item) == L"Other")) return false;
    if (!m_filter.modifiedAfter.empty() || !m_filter.modifiedBefore.empty())
    {
        const auto date = Modified(item).substr(0, 10);
        if (date == L"—" || (!m_filter.modifiedAfter.empty() && date < m_filter.modifiedAfter) ||
            (!m_filter.modifiedBefore.empty() && date > m_filter.modifiedBefore)) return false;
    }
    return true;
}

DriveToolkit::BackupStatus CExplorerPane::Backup(const CItem& item) const
{
    if (m_backup.empty() || !item.IsTypeOrFlag(IT_FILE)) return DriveToolkit::BackupStatus::Unknown;
    const auto found = m_backup.find(Finder::MakeLongPathCompatible(item.GetPath()));
    return found == m_backup.end() ? DriveToolkit::BackupStatus::Unknown : found->second;
}

void CExplorerPane::SetBackupStatuses(DriveToolkit::BackupStatuses statuses)
{
    m_backup = std::move(statuses);
    if (m_active) StartSearch();
}

void CExplorerPane::RefreshGraphScope()
{
    if (IsGraph()) m_graph.SetScope(m_filterGraph && m_searchScope == 2 ? m_root : m_mainFolder);
}

void CExplorerPane::SearchBatch()
{
    if (!m_root || !CWinDirStatModel::Get()->IsScanSettled()) { ResetInventory(); return; }
    for (int visited = 0; visited < 2200 && !m_searchStack.empty(); ++visited)
    {
        auto& frame = m_searchStack.back();
        if (frame.next == frame.folder->GetChildren().size()) { m_searchStack.pop_back(); continue; }
        auto* item = frame.folder->GetChildren()[frame.next++];
        if (!IsEntry(item)) continue;
        if (Matches(*item)) m_main.rows.push_back(item);
        if (m_searchScope && IsFolder(item)) m_searchStack.push_back({item});
    }
    if (!m_searchStack.empty())
    {
        SetWindowTextW(m_matches, L"Searching…");
        ::SetTimer(Handle(), SearchTimer, 12, nullptr);
        return;
    }
    ::KillTimer(Handle(), SearchTimer);
    m_searching = false;
    Sort(m_main);
    DisplayRows(m_main);
    m_filterGraph = !m_query.empty();
    m_filteredGraph.clear();
    if (m_filterGraph)
        for (const auto* item : m_main.rows)
            for (auto* node = item; node && m_filteredGraph.insert(node).second; node = node->GetParent()) {}
    RefreshGraphScope();
    m_graph.Invalidate(false);
    SetWindowTextW(m_matches, std::format(L"{} items", FormatCount(m_main.rows.size())).c_str());
}

void CExplorerPane::DisplayRows(FileList& list, bool preserveFocus)
{
    m_syncing = true;
    const auto apply = [&](HWND window)
    {
        if (!preserveFocus) ListView_SetItemState(window, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        SetCount(window, list.rows.size());
        if (!preserveFocus && !list.rows.empty()) ListView_EnsureVisible(window, 0, FALSE);
        InvalidateRect(window, nullptr, FALSE);
    };
    apply(list.window);
    if (&list == &m_main) { apply(m_gallery); UpdateLayerCheck(); }
    m_syncing = false;
}

void CExplorerPane::Sort(FileList& list)
{
    std::ranges::sort(list.rows, [&](const CItem* left, const CItem* right)
    {
        if (IsFolder(left) != IsFolder(right)) return IsFolder(left);
        const auto compare = [](const auto& a, const auto& b) { return a < b ? -1 : b < a ? 1 : 0; };
        int order = 0;
        switch (list.sort)
        {
        case 1: case 5: order = compare(left->GetSizeLogical(), right->GetSizeLogical()); break;
        case 2: order = compare(std::bit_cast<std::uint64_t>(left->GetLastChange()), std::bit_cast<std::uint64_t>(right->GetLastChange())); break;
        case 3: order = compare(left->GetFilesCount(), right->GetFilesCount()); break;
        case 4: order = compare(left->GetFoldersCount(), right->GetFoldersCount()); break;
        case 6: order = TextOrder(Extension(*left), Extension(*right)); break;
        case 7: order = TextOrder(Category(*left), Category(*right)); break;
        case 8: order = compare(Backup(*left), Backup(*right)); break;
        case 9: order = left->ComparePath(right); break;
        }
        if (!order) order = TextOrder(left->GetNameView(), right->GetNameView());
        return list.descending ? order > 0 : order < 0;
    });

    const auto header = ListView_GetHeader(list.window);
    for (int i = 0; i < Header_GetItemCount(header); ++i)
    {
        HDITEMW field{HDI_FORMAT};
        if (Header_GetItem(header, i, &field))
        {
            field.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
            if (i == list.sort) field.fmt |= list.descending ? HDF_SORTDOWN : HDF_SORTUP;
            Header_SetItem(header, i, &field);
        }
    }
}

void CExplorerPane::FocusSearch()
{
    ::SetFocus(m_search);
    ::SendMessageW(m_search, EM_SETSEL, 0, -1);
}

LRESULT CALLBACK CExplorerPane::AddressKeys(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR context)
{
    auto* pane = reinterpret_cast<CExplorerPane*>(context);
    if (message == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_ESCAPE))
    {
        pane->EndAddress(wParam == VK_RETURN);
        return 0;
    }
    if (message == WM_KILLFOCUS && pane->m_editingAddress)
        pane->EndAddress(false);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, AddressKeys, id);
    return DefSubclassProc(window, message, wParam, lParam);
}

void CExplorerPane::BeginAddress()
{
    if (!m_root && m_mode != 3) return;
    m_editingAddress = true;
    SetWindowTextW(m_addressEdit, (m_mode == 3 ? m_liveFolders[0] : Location(m_mainFolder)).c_str());
    Layout();
    ::SetFocus(m_addressEdit);
    ::SendMessageW(m_addressEdit, EM_SETSEL, 0, -1);
}

void CExplorerPane::EndAddress(bool navigate)
{
    if (!m_editingAddress) return;
    const auto path = Text(m_addressEdit);
    m_editingAddress = false;
    Layout();
    if (!navigate) return;
    if (m_mode == 3) { QueueLive(path, 0); ::SetFocus(m_main.window); return; }
    if (auto* item = m_root ? m_root->FindItemByPath(path, false, IT_DIRECTORY | IT_DRIVE) : nullptr)
        SetMain(item);
    else
        ShowMessageBox(Handle(), L"This folder is not in the open scan. Scan that folder first using AI review / open or Disk Analyzer.",
            L"Folder not in scan", MB_OK | MB_ICONINFORMATION);
    ::SetFocus(m_main.window);
}

void CExplorerPane::BrowseBreadcrumb(bool right)
{
    auto* folder = right ? m_peekFolder : m_mainFolder;
    std::vector<CItem*> crumbs;
    for (; folder; folder = folder->GetParent()) crumbs.push_back(folder);
    auto menu = CMenu::CreatePopup();
    for (size_t i = crumbs.size(); i > 0; --i)
        menu.Append(MF_STRING, static_cast<UINT_PTR>(i),
            crumbs[i - 1]->IsTypeOrFlag(IT_MYCOMPUTER) ? L"Scanned locations" : crumbs[i - 1]->GetName());
    constexpr UINT_PTR enterPath = 10001, toggleBookmark = 10002, firstRecent = 10100, firstBookmark = 10200;
    std::vector<CItem*> recentItems, bookmarkedItems;
    if (!right && m_root)
    {
        menu.Append(MF_SEPARATOR);
        menu.Append(MF_STRING, enterPath, L"Enter folder path…  Ctrl+L");
        const bool canBookmark = m_mainFolder && m_mainFolder->SupportsFilesystemApis() && !m_mainFolder->IsTypeOrFlag(IT_MYCOMPUTER);
        auto& bookmarks = COptions::ExplorerBookmarks.Obj();
        menu.Append(canBookmark ? MF_STRING : MF_STRING | MF_GRAYED, toggleBookmark,
            canBookmark && std::ranges::contains(bookmarks, m_mainFolder->GetPath()) ? L"Remove bookmark for this folder" : L"Bookmark this folder");
        const auto appendLocations = [&](const auto& paths, auto& items, UINT_PTR first, const wchar_t* heading)
        {
            bool added = false;
            for (const auto& path : paths)
            {
                if (items.size() >= 15) break;
                if (auto* target = m_root->FindItemByPath(path, false, IT_DIRECTORY | IT_DRIVE))
                {
                    if (!added) { menu.Append(MF_SEPARATOR); menu.Append(MF_STRING | MF_GRAYED, 0, heading); added = true; }
                    menu.Append(MF_STRING, first + items.size(), path);
                    items.push_back(target);
                }
            }
        };
        appendLocations(bookmarks, bookmarkedItems, firstBookmark, L"Bookmarks in this scan");
        appendLocations(COptions::ExplorerRecent.Obj(), recentItems, firstRecent, L"Recent folders in this scan");
    }
    const auto anchor = CRect(m_crumbButtons[right ? 8 : 0]);
    const auto action = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left, anchor.bottom}, this);
    if (!right && action == enterPath) { BeginAddress(); return; }
    if (!right && action == toggleBookmark && m_mainFolder)
    {
        auto& bookmarks = COptions::ExplorerBookmarks.Obj();
        const auto path = m_mainFolder->GetPath();
        if (!std::erase(bookmarks, path))
        {
            if (bookmarks.size() >= 15) bookmarks.pop_back();
            bookmarks.insert(bookmarks.begin(), path);
        }
        COptions::ExplorerBookmarks.WritePersistedProperty();
        return;
    }
    if (!right && action >= firstRecent && action < firstRecent + recentItems.size()) { SetMain(recentItems[action - firstRecent]); return; }
    if (!right && action >= firstBookmark && action < firstBookmark + bookmarkedItems.size()) { SetMain(bookmarkedItems[action - firstBookmark]); return; }
    if (action && action <= crumbs.size())
    {
        if (right) SetPeek(crumbs[action - 1], nullptr, true);
        else SetMain(crumbs[action - 1]);
    }
}

void CExplorerPane::ShowFilters()
{
    auto menu = CMenu::CreatePopup();
    constexpr std::array<const wchar_t*, 9> labels{L"All files", L"Documents", L"PDF files", L"Photos and images",
        L"Archives", L"Files over 100 MB", L"Files over 1 GB", L"Checked files", L"Unchecked files"};
    constexpr std::array<const wchar_t*, 9> queries{L"", L"type:document", L"ext:pdf", L"type:image",
        L"type:archive", L"min:100000000", L"min:1000000000", L"checked:yes", L"checked:no"};
    for (size_t i = 0; i < labels.size(); ++i)
        menu.Append(MF_STRING | (Text(m_search) == queries[i] ? MF_CHECKED : 0), i + 1, labels[i]);
    menu.Append(MF_SEPARATOR);
    menu.Append(MF_STRING, 20, L"Advanced search syntax…");
    const auto anchor = CRect(::GetDlgItem(Handle(), Filter));
    const auto action = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left, anchor.bottom}, this);
    if (action >= 1 && action <= queries.size())
        SetWindowTextW(m_search, queries[action - 1]);
    else if (action == 20)
    {
        ShowMessageBox(Handle(), L"Combine filters in the search field: ext:pdf, type:document, min:1024, max:5000000, after:2025-01-01, before:2026-01-01, checked:yes, folder:Archive, backup:verified. Sizes are bytes.",
            L"Advanced search", MB_OK | MB_ICONINFORMATION);
        FocusSearch();
    }
}

void CExplorerPane::ShowColumns()
{
    auto menu = CMenu::CreatePopup();
    if (IsGraph())
    {
        menu.Append(MF_STRING, 1, L"Fit graph");
        menu.Append(MF_STRING, 2, L"Expand one layer");
        menu.Append(MF_STRING, 3, L"Collapse one layer");
        menu.Append(MF_STRING, 4, L"Reveal all branches");
        menu.Append(MF_STRING, 5, L"Hide checked folders from graph");
        menu.Append(MF_STRING, 6, L"Restore hidden branches");
    }
    else
    {
        menu.Append(MF_STRING | (m_autoColumns ? MF_CHECKED : 0), 100, L"Fit columns automatically");
        menu.Append(MF_SEPARATOR);
        for (size_t i = 1; i < columns.size(); ++i)
            menu.Append(MF_STRING | (ListView_GetColumnWidth(m_main.window, static_cast<int>(i)) ? MF_CHECKED : 0), i, columns[i]);
    }
    const auto anchor = CRect(::GetDlgItem(Handle(), Columns));
    const auto choice = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left, anchor.bottom}, this);
    if (IsGraph())
    {
        switch (choice)
        {
            case 1: m_graph.ResetViewport(); break;
            case 2: m_graph.ChangeLayer(true); break;
            case 3: m_graph.ChangeLayer(false); break;
            case 4: m_graph.ExpandAll(); break;
            case 5: m_graph.HideSelection(); break;
            case 6: m_graph.RestoreHidden(); break;
        }
        return;
    }
    if (choice == 100)
    {
        m_autoColumns = true;
        COptions::ExplorerColumns = std::vector<int>{};
        COptions::ExplorerColumnOrder = std::vector<int>{};
        COptions::ExplorerColumns.WritePersistedProperty();
        COptions::ExplorerColumnOrder.WritePersistedProperty();
        std::array<int, columns.size()> order{};
        std::iota(order.begin(), order.end(), 0);
        ListView_SetColumnOrderArray(m_main.window, static_cast<int>(order.size()), order.data());
        Layout();
        return;
    }
    if (!choice || choice >= columns.size()) return;
    const int index = static_cast<int>(choice);
    const int width = ListView_GetColumnWidth(m_main.window, index) ? 0 :
        ScaleForDpi(index == 9 ? 280 : std::max(initialWidths[index], 85));
    ListView_SetColumnWidth(m_main.window, index, width);
    SaveColumns();
}

void CExplorerPane::SaveBasket()
{
    if (!m_root) return;
    const auto selected = m_graph.Selection();
    if (selected.empty()) return;
    const auto file = CDialog::PickFile(CDialog::FilePickerMode::Save,
        L"DriveToolkit selection basket (*.dtbasket)|*.dtbasket||", this, L"dtbasket");
    if (!file) return;
    std::wstring error;
    bool complete = false;
    CProgressDlg dialog(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try
        {
            std::ofstream out(std::filesystem::path(*file), std::ios::binary | std::ios::noreplace);
            out.exceptions(std::ios::failbit | std::ios::badbit);
            out << "DriveToolkit Selection Basket v1\nroot\t" << DriveToolkit::EncodeFilingPath(CWinDirStatModel::Get()->GetScanPathSpec()) << '\n';
            for (const auto* item : selected)
            {
                if (progress->IsCancelled()) return;
                const auto path = DriveToolkit::EncodeFilingPath(item->GetPath());
                if (path.find_first_of("\r\n\t") != path.npos) throw std::runtime_error("Unsupported path in basket");
                out << (IsFolder(item) ? "D\t" : "F\t") << path << '\n';
            }
            out << "DriveToolkit Selection Basket End\n";
            out.close();
            complete = true;
        }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    dialog.ShowModal();
    if (!error.empty()) ShowMessageBox(Handle(), error, L"Save selection failed", MB_OK | MB_ICONERROR);
    else if (complete) ShowMessageBox(Handle(), L"Selection saved. Open this basket with the corresponding inventory.", L"Selection saved", MB_OK);
}

void CExplorerPane::LoadBasket()
{
    if (!m_root) return;
    const auto file = CDialog::PickFile(CDialog::FilePickerMode::Open,
        L"DriveToolkit selection basket (*.dtbasket)|*.dtbasket||", this, L"dtbasket");
    if (!file) return;
    std::vector<CItem*> matched;
    std::wstring error;
    bool complete = false;
    CProgressDlg dialog(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try
        {
            std::ifstream in(std::filesystem::path(*file), std::ios::binary);
            if (!in) throw std::runtime_error("Cannot open basket");
            const auto read = [&](std::string& line)
            {
                line.clear();
                for (int ch; (ch = in.get()) != EOF;)
                {
                    if (ch == '\n') return true;
                    if (line.size() >= 131072) throw std::runtime_error("Basket row is too long");
                    line.push_back(static_cast<char>(ch));
                }
                return !line.empty();
            };
            std::string line;
            if (!read(line) || line != "DriveToolkit Selection Basket v1" || !read(line) ||
                line != "root\t" + DriveToolkit::EncodeFilingPath(CWinDirStatModel::Get()->GetScanPathSpec()))
                throw std::runtime_error("Basket does not match the open inventory root");
            CItem::ChildNameIndex childNames;
            while (!progress->IsCancelled() && read(line))
            {
                if (line == "DriveToolkit Selection Basket End")
                {
                    if (read(line)) throw std::runtime_error("Unexpected data after basket completion");
                    complete = true;
                    break;
                }
                if (!line.starts_with("F\t") && !line.starts_with("D\t"))
                    throw std::runtime_error("Invalid basket row");
                const auto path = Localization::ConvertToWideString(std::string_view(line).substr(2));
                auto* item = m_root->FindItemByPath(path, false, IT_DIRECTORY | IT_DRIVE | IT_FILE, &childNames);
                if (!item || (line.front() == 'D') != IsFolder(item) || item->GetPath() != path)
                    throw std::runtime_error("A basket entry is missing or different in the open scan");
                matched.push_back(item);
            }
            if (!complete && !progress->IsCancelled()) throw std::runtime_error("Incomplete basket");
        }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    dialog.ShowModal();
    if (!error.empty()) { ShowMessageBox(Handle(), error, L"Open selection failed", MB_OK | MB_ICONERROR); return; }
    if (!complete) return;
    if (ShowMessageBox(Handle(), std::format(L"Replace the current selection with {} matched entries? Saved folder entries include the descendants in the current scan. Review before transferring.", matched.size()),
        L"Open selection basket", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    m_graph.CheckpointExtraction();
    m_graph.ClearExtraction();
    for (const auto* item : matched) m_graph.SetExtraction(*item, true);
    RefreshSelection();
    ShowSelection();
}

int CExplorerPane::FileIcon(std::wstring_view name, bool large) const
{
    const auto images = large ? m_largeIcons : m_icons;
    auto& icons = large ? m_largeFileIcons : m_fileIcons;
    auto& documentGlyphs = large ? m_largeDocumentGlyphs : m_documentGlyphs;
    const auto dot = name.rfind(L'.');
    if (!images || dot == name.npos || dot + 1 == name.size() || name.size() - dot > 24) return 1;
    auto extension = std::wstring(name.substr(dot));
    for (auto& c : std::span<wchar_t>(extension.data() + 1, extension.size() - 1))
    {
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'+' || c == L'-' || c == L'_'))
            return 1;
    }
    if (const auto found = icons.find(extension); found != icons.end()) return found->second;

    const auto glyph = GlyphFor(extension);
    const auto slot = [glyph] { return glyph == FileGlyph::Image ? 2 : 1; };
    const bool common = glyph != FileGlyph::None;
    // Cap arbitrary associations without starving standard document formats.
    if (!common && icons.size() >= (large ? 32u : 128u)) return slot();

    // Resolve extension only: never hand a source path to a shell icon or thumbnail handler.
    constexpr UINT flags = SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX;
    static const auto genericIndices = []
    {
        SHFILEINFOW unknown{};
        const int unregistered = SHGetFileInfoW(L"File.drivetoolkit-no-association", FILE_ATTRIBUTE_NORMAL,
            &unknown, sizeof(unknown), flags | SHGFI_SMALLICON) ? unknown.iIcon : -1;
        const auto stockIndex = [](SHSTOCKICONID kind)
        {
            SHSTOCKICONINFO stock{ sizeof(stock) };
            return SUCCEEDED(SHGetStockIconInfo(kind, SHGSI_SYSICONINDEX | SHGSI_SMALLICON, &stock)) ? stock.iSysImageIndex : -1;
        };
        return std::array{unregistered, stockIndex(SIID_DOCNOASSOC), stockIndex(SIID_DOCASSOC)};
    }();
    SHFILEINFOW associated{};
    const auto nameForShell = L"File" + extension;
    const auto shellList = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(nameForShell.c_str(), FILE_ATTRIBUTE_NORMAL,
        &associated, sizeof(associated), flags | (large ? SHGFI_LARGEICON : SHGFI_SMALLICON)));
    int icon = -1;
    if (shellList && !std::ranges::contains(genericIndices, associated.iIcon))
        if (const auto native = ImageList_GetIcon(shellList, associated.iIcon, ILD_TRANSPARENT))
        {
            icon = ImageList_AddIcon(images, native);
            DestroyIcon(native);
        }
    if (icon < 0 && common && glyph != FileGlyph::Image)
    {
        const auto index = static_cast<size_t>(glyph) - 1;
        if (documentGlyphs[index] < 0)
        {
            int width = 0, height = 0;
            if (ImageList_GetIconSize(images, &width, &height) && width == height && width > 0)
                documentGlyphs[index] = PutDocumentGlyph(images, width, glyph);
        }
        icon = documentGlyphs[index];
    }
    if (icon < 0) icon = slot();
    icons.emplace(std::move(extension), icon);
    return icon;
}

void CExplorerPane::PopulatePreview(HWND tree, const std::vector<std::filesystem::path>& paths, const wchar_t* emptyText,
    std::map<HTREEITEM,std::wstring>* details, const std::vector<std::uint64_t>* sizes) const
{
    if (details) details->clear();
    struct PreviewNode
    {
        HTREEITEM node;
        size_t parent;
        size_t files = 0, children = 0;
        std::uint64_t bytes=0, unknown=0;
    };
    std::vector<PreviewNode> nodes{{TVI_ROOT,0}};
    const bool visible = (::GetWindowLongPtrW(tree,GWL_STYLE) & WS_VISIBLE) != 0;
    if (visible) ::SendMessageW(tree,WM_SETREDRAW,FALSE,0);
    TreeView_DeleteAllItems(tree);
    TreeView_SetImageList(tree, m_icons, TVSIL_NORMAL);
    TreeView_SetItemHeight(tree, ScaleForDpi(24));
    std::map<std::filesystem::path,size_t> folders;
    const auto insert = [&](HTREEITEM parent, const std::wstring& name, int icon) {
        TVINSERTSTRUCTW item{};
        item.hParent = parent;
        item.hInsertAfter = TVI_FIRST;
        item.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
        item.item.iImage = item.item.iSelectedImage = icon;
        item.item.pszText = const_cast<wchar_t*>(name.c_str());
        return TreeView_InsertItem(tree,&item);
    };
    if (paths.empty()) insert(TVI_ROOT,emptyText,I_IMAGENONE);
    size_t index=paths.size();
    for (const auto& path : paths | std::views::reverse)
    {
        --index;
        std::filesystem::path key;
        size_t parent = 0;
        for (const auto& part : path)
        {
            if (part.empty()) continue;
            key /= part;
            if (key == path && path.has_filename())
            {
                const auto ext = part.extension().wstring();
                const auto file = insert(nodes[parent].node,part.native(),FileIcon(part.native()));
                if (details)
                {
                    auto type = ext.empty() ? std::wstring(L"File") : ext.substr(1);
                    if (!ext.empty()) for (auto& c : type) c = static_cast<wchar_t>(towupper(c));
                    const auto bytes=sizes&&index<sizes->size()?(*sizes)[index]:UINT64_MAX;
                    (*details)[file]=sizes?(bytes==UINT64_MAX?L"Size unknown":FormatBytes(bytes)):std::move(type);
                    ++nodes[parent].files;
                    if(bytes==UINT64_MAX) ++nodes[parent].unknown;
                    else nodes[parent].bytes+=std::min(bytes,UINT64_MAX-nodes[parent].bytes);
                }
                break;
            }
            auto [it,created] = folders.try_emplace(key);
            if (created)
            {
                it->second = nodes.size();
                nodes.push_back({insert(nodes[parent].node,part.native(),0),parent});
            }
            parent = it->second;
        }
    }
    // Parents precede children. Roll up each folder once without querying the UI per ancestor.
    if (details) for (size_t i = nodes.size()-1; i > 0; --i)
    {
        const auto& folder = nodes[i];
        auto& parent = nodes[folder.parent];
        parent.files += folder.files;
        parent.children += folder.children+1;
        (*details)[folder.node] = std::format(L"{} {} · {} {}",FormatCount(folder.files),
            folder.files == 1 ? L"file" : L"files",FormatCount(folder.children),
            folder.children == 1 ? L"folder" : L"folders");
        parent.bytes+=std::min(folder.bytes,UINT64_MAX-parent.bytes);
        parent.unknown+=folder.unknown;
        if(sizes) (*details)[folder.node]+=L" · "+(folder.unknown?L"≥ "+FormatBytes(folder.bytes)+L" (partial)":FormatBytes(folder.bytes));
    }
    for (size_t i=1; i<nodes.size(); ++i)
        if (paths.size() <= 500 || !nodes[i].parent) TreeView_Expand(tree,nodes[i].node,TVE_EXPAND);
    TreeView_SelectSetFirstVisible(tree,TreeView_GetRoot(tree));
    if (visible) ::SendMessageW(tree,WM_SETREDRAW,TRUE,0);
    ::InvalidateRect(tree,nullptr,TRUE);
}

void CExplorerPane::ShowSelection()
{
    if (!m_root) return;
    std::vector<std::filesystem::path> paths;
    for (auto* selected : m_graph.Selection())
    {
        auto* root = selected;
        while (root->GetParent() && !root->GetParent()->IsTypeOrFlag(IT_MYCOMPUTER)) root = root->GetParent();
        const std::filesystem::path base(root->GetPath());
        std::vector<CItem*> pending{selected};
        while (!pending.empty())
        {
            auto* item = pending.back();
            pending.pop_back();
            if (!IsEntry(item)) continue;
            auto relative = std::filesystem::path(item->GetPath()).lexically_relative(base);
            if (IsFolder(item))
            {
                pending.append_range(item->GetChildren());
                relative /= L"";
            }
            if (item != root) paths.push_back(std::move(relative));
        }
    }
    std::ranges::sort(paths);
    paths.erase(std::unique(paths.begin(),paths.end()),paths.end());
    m_reviewing = true;
    ::KillTimer(Handle(), SearchTimer);
    m_searching = m_searchDebounced = false;
    m_searchStack.clear();
    PopulatePreview(m_checkedTree,paths,L"No files checked");
    Layout();
    ::SetFocus(m_checkedTree);
    if (m_action) m_action(Action::Layout);
}

void CExplorerPane::UpdateLayerCheck()
{
    int state = 0;
    if (!m_main.rows.empty())
    {
        const auto initial = m_graph.ExtractionState(*m_main.rows.front());
        state = initial - 1;
        for (const auto* item : m_main.rows)
            if (m_graph.ExtractionState(*item) != initial) { state = 2; break; }
    }
    if (state != std::exchange(m_layerState,state))
        ::InvalidateRect(ListView_GetHeader(m_main.window),nullptr,FALSE);
}

LRESULT CALLBACK CExplorerPane::HeaderClick(HWND window, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR context)
{
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(window,HeaderClick,id);
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK)
    {
        RECT name{};
        const int x = static_cast<short>(LOWORD(lp));
        if (Header_GetItemRect(window,0,&name) && x >= name.left && x < name.left + ::ScaleForDpi(21,window))
        {
            auto* pane = reinterpret_cast<CExplorerPane*>(context);
            if (msg == WM_LBUTTONDOWN) pane->OnCommand(MAKEWPARAM(SelectResults,BN_CLICKED),0);
            return 0;
        }
    }
    return DefSubclassProc(window,msg,wp,lp);
}

void CExplorerPane::RefreshSelection()
{
    if (!Handle()) return;
    if (m_mode == 3)
    {
        SetWindowTextW(m_summary, L"Open a folder, then scan it to choose files for export.");
        return;
    }
    UpdateLayerCheck();
    std::uint64_t files = 0, folders = 0, bytes = 0;
    for (const auto* entry : m_graph.Selection())
    {
        if (IsFolder(entry))
        {
            files += entry->GetFilesCount();
            folders += std::uint64_t{1} + entry->GetFoldersCount();
        }
        else ++files;
        bytes += entry->GetSizeLogical();
    }
    const auto summary = files || folders ? std::format(L"Checked: {} {}  ·  {} {}  ·  {}",
        FormatCount(files), files == 1 ? L"file" : L"files", FormatCount(folders), folders == 1 ? L"folder" : L"folders",
        FormatBytes(bytes)) : L"Click to peek. Check to include.";
    SetWindowTextW(m_summary, summary.c_str());
    for (const auto id : {Review, Clear, Export, Transfer, Audit})
        ::EnableWindow(::GetDlgItem(Handle(), id), files != 0 || folders != 0);
    if (m_reviewing) { ::EnableWindow(::GetDlgItem(Handle(), Review), TRUE); ShowSelection(); }
    else if (m_filter.selected) StartSearch();
    for (auto window : {m_main.window, m_gallery, m_peek.window, m_graph.Handle(), m_peekGraph.Handle()})
        if (window) InvalidateRect(window, nullptr, FALSE);
}

LRESULT CALLBACK CExplorerPane::CheckClick(HWND window, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR context)
{
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK)
    {
        LVHITTESTINFO hit{};
        hit.pt = {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        ListView_HitTest(window, &hit);
        if (hit.flags & LVHT_ONITEMSTATEICON)
        {
            auto* pane = reinterpret_cast<CExplorerPane*>(context);
            if (msg == WM_LBUTTONDOWN) pane->ToggleCheck(pane->m_main, hit.iItem);
            return 0;
        }
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(window, CheckClick, id);
    return DefSubclassProc(window, msg, wp, lp);
}

void CExplorerPane::ToggleCheck(FileList& list, int index)
{
    if (index < 0 || static_cast<size_t>(index) >= list.rows.size()) return;
    const auto* item = list.rows[index];
    if (!item || item->IsTypeOrFlag(IT_MYCOMPUTER)) return;
    m_graph.CheckpointExtraction();
    const bool include = m_graph.ExtractionState(*item) != 2;
    if (ListView_GetItemState(list.window, index, LVIS_SELECTED) && ListView_GetSelectedCount(list.window) > 1)
    {
        for (int row = -1; (row = ListView_GetNextItem(list.window, row, LVNI_SELECTED)) >= 0;)
            if (size_t(row) < list.rows.size()) m_graph.SetExtraction(*list.rows[row], include);
    }
    else m_graph.SetExtraction(*item, include);
    RefreshSelection();
}

int CExplorerPane::GalleryImage(const CItem& item)
{
    if (IsFolder(&item)) return 0;
    const auto generic = FileIcon(item.GetNameView(), true);
    if (!CFolderGraph::IsPicture(item) ||
        !item.SupportsFilesystemApis() || (item.GetAttributes() & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_REPARSE_POINT)))
        return generic;
    const auto path = item.GetPath();
    if (const auto found = m_galleryImages.find(path); found != m_galleryImages.end()) return found->second;
    if (const auto image = m_peekGraph.Thumbnail(path))
    {
        HBITMAP bitmap = nullptr;
        if (image->GetHBITMAP(Gdiplus::Color(255, 255, 255), &bitmap) == Gdiplus::Ok)
        {
            int index = -1;
            if (m_galleryImages.size() < 128)
                index = ImageList_Add(m_largeIcons, bitmap, nullptr);
            else
            {
                const auto previous = m_galleryImages.find(m_galleryOrder.front());
                if (ImageList_Replace(m_largeIcons, previous->second, bitmap, nullptr))
                {
                    index = previous->second;
                    m_galleryImages.erase(previous);
                    m_galleryOrder.pop_front();
                }
            }
            DeleteObject(bitmap);
            if (index >= 0)
            {
                m_galleryImages.emplace(path, index);
                m_galleryOrder.push_back(path);
                return index;
            }
        }
    }
    if (m_galleryRequests.size() >= 512 && !m_galleryRequests.contains(path))
        m_galleryRequests.erase(m_galleryRequests.begin());
    if (++m_galleryRequests[path] <= 8) m_galleryPending = true;
    if (m_galleryPending) ::SetTimer(Handle(), GalleryTimer, 180, nullptr);
    return generic;
}

void CExplorerPane::OnTimer(UINT_PTR timer)
{
    if (timer == LiveTimer) { PollLive(); return; }
    if (m_mode == 3 && (timer == SearchTimer || timer == PeekTimer || timer == GalleryTimer || timer == ImagePreviewTimer))
    { ::KillTimer(Handle(), timer); return; }
    if (timer == SearchTimer)
    {
        if (std::exchange(m_searchDebounced, false)) StartSearch();
        else SearchBatch();
        return;
    }
    if (timer == ImagePreviewTimer) { PollImagePreview(); return; }
    if (timer == ColumnsTimer) { ::KillTimer(Handle(), ColumnsTimer); SaveColumns(); return; }
    if (timer == GalleryTimer)
    {
        ::KillTimer(Handle(), GalleryTimer);
        if (m_active && m_mode == 2 && std::exchange(m_galleryPending, false))
            InvalidateRect(m_gallery, nullptr, FALSE);
        return;
    }
    if (timer != PeekTimer) return;
    ::KillTimer(Handle(), PeekTimer);
    if (!m_peekDirty || !m_root || !CWinDirStatModel::Get()->IsScanSettled()) return;
    if (m_peek.folder != m_peekFolder && !m_peekFile)
    {
        if (m_peekBuilding != m_peekFolder || m_peekNext == 0)
        {
            m_peekBuilding = m_peekFolder;
            m_peek.folder = nullptr;
            m_peekNext = 0;
            m_peek.rows.clear();
            m_peekBreakdown.clear();
            DisplayRows(m_peek);
            m_peekGraph.SetScope(m_peekFolder);
            ShowPeekSummary();
            Layout();
        }
        if (m_peekFolder)
        {
            const auto& children = m_peekFolder->GetChildren();
            const auto next = std::min(children.size(), m_peekNext + 2200);
            for (; m_peekNext < next; ++m_peekNext)
            {
                auto* item = children[m_peekNext];
                if (!IsEntry(item)) continue;
                m_peek.rows.push_back(item);
                if (item->IsTypeOrFlag(IT_FILE)) ++m_peekBreakdown[Category(*item)];
            }
            if (m_peekNext < children.size())
            {
                ::SetTimer(Handle(), PeekTimer, 12, nullptr);
                return;
            }
        }
        m_peek.folder = m_peekFolder;
        m_peekBuilding = nullptr;
        m_peekNext = 0;
        Sort(m_peek);
        DisplayRows(m_peek);
    }
    m_peekDirty = false;
    ShowPeekSummary();
    Layout();
}

bool CExplorerPane::OnCommand(WPARAM wParam, LPARAM lParam)
{
    const auto id = LOWORD(wParam), notification = HIWORD(wParam);
    if (id >= 33310 && id < 33326)
    {
        const bool peek = id >= 33318;
        auto* folder = m_crumbFolders[id - 33310];
        if (!folder) BrowseBreadcrumb(peek);
        else if (peek) SetPeek(folder,nullptr,true);
        else SetMain(folder);
        return true;
    }
    if (id == SelectResults)
    {
        if (m_searching || m_searchDebounced || m_main.rows.empty()) return true;
        m_graph.CheckpointExtraction();
        const bool check = m_layerState != 1;
        for (const auto* item : m_main.rows) m_graph.SetExtraction(*item,check);
        RefreshSelection();
        return true;
    }
    if (id == Filter || id == Columns || id == View || id == Transfer || id == Audit) return true;
    if (id == Search && notification == EN_CHANGE)
        ::ShowWindow(::GetDlgItem(Handle(), ClearSearch), Text(m_search).empty() ? SW_HIDE : SW_SHOWNA);
    if (m_mode == 3 && id == Search && notification == EN_CHANGE) { FilterLive(); return true; }
    if (id == Search && notification == EN_CHANGE)
    {
        m_reviewing = false;
        SetWindowTextW(m_address, Breadcrumb(m_mainFolder).c_str());
        // A new query replaces the old timer and traversal state.
        m_searchStack.clear();
        m_searching = false;
        ::SetTimer(Handle(), SearchTimer, 125, nullptr);
        m_searchDebounced = true;
        return true;
    }
    if (notification == CBN_SELCHANGE)
    {
        if (id == Scope) { m_reviewing = false; StartSearch(); return true; }
        if (id == View)
        {
            const int next = static_cast<int>(::SendMessageW(m_view, CB_GETCURSEL, 0, 0));
            if (next == 3) { BrowseLive(); return true; }
            if (m_mode == 3) LeaveLive();
            m_mode = next;
            if (m_mainFolder) SetMain(m_mainFolder, false);
            else StartSearch();
            RefreshSelection();
            if (m_reviewing) { m_reviewing = false; SetMain(m_mainFolder, false); }
            RefreshGraphScope();
            if (m_action) m_action(Action::Layout);
            Layout();
            return true;
        }
        if (id == PeekMode)
        {
            m_rightMode = static_cast<int>(::SendMessageW(m_peekMode, CB_GETCURSEL, 0, 0));
            ShowPeekSummary();
            Layout();
            return true;
        }
    }
    if (notification != BN_CLICKED) return CWnd::OnCommand(wParam, lParam);
    if (id == ClearSearch) { SetWindowTextW(m_search, L""); FocusSearch(); return true; }
    if (m_mode == 3 && LiveCommand(id)) return true;
    switch (id)
    {
    case Back:
        if (m_reviewing) { SetMain(m_mainFolder, false); RefreshSelection(); break; }
        if (!m_mainBack.empty())
        {
            auto* folder = m_mainBack.back();
            m_mainBack.pop_back();
            if (m_mainFolder) m_mainForward.push_back(m_mainFolder);
            SetMain(folder, false);
        }
        break;
    case Forward:
        if (!m_mainForward.empty())
        {
            auto* folder = m_mainForward.back();
            m_mainForward.pop_back();
            if (m_mainFolder) m_mainBack.push_back(m_mainFolder);
            SetMain(folder, false);
        }
        break;
    case Up:
        if (m_mainFolder && m_mainFolder->GetParent()) SetMain(m_mainFolder->GetParent());
        break;
    case Address:
        if (m_reviewing) { SetMain(m_mainFolder, false); RefreshSelection(); }
        else BrowseBreadcrumb(false);
        break;
    case PeekAddress: BrowseBreadcrumb(true); break;
    case PeekBack:
        if (!m_peekBack.empty())
        {
            auto* folder = m_peekBack.back();
            m_peekBack.pop_back();
            SetPeek(folder);
        }
        break;
    case PeekUp: if (m_peekFolder && m_peekFolder->GetParent()) SetPeek(m_peekFolder->GetParent(), nullptr, true); break;
    case Pin:
        m_pinned = !m_pinned;
        SetWindowTextW(::GetDlgItem(Handle(), Pin), m_pinned ? L"Unpin" : L"Pin");
        if (!m_pinned)
        {
            auto* from = Focused(m_mode == 2 ? m_gallery : m_main.window, m_main);
            FollowMain(from ? from : m_mainFolder);
        }
        break;
    case OpenMain: if (m_peekFolder) SetMain(m_peekFolder); break;
    case ToggleTree:
        COptions::ExplorerTreeVisible = !static_cast<bool>(COptions::ExplorerTreeVisible);
        COptions::ExplorerTreeVisible.WritePersistedProperty();
        Layout();
        break;
    case TogglePeek: case ClosePeek:
        COptions::ExplorerPeekVisible = id == TogglePeek && !static_cast<bool>(COptions::ExplorerPeekVisible);
        COptions::ExplorerPeekVisible.WritePersistedProperty();
        Layout();
        break;
    case Filter: ShowFilters(); break;
    case PreviewFile: PreviewFileContents(); break;
    case Columns: ShowColumns(); break;
    case Review: if (m_reviewing) { SetMain(m_mainFolder, false); ::SetFocus(m_main.window); } else ShowSelection(); break;
    case Clear: m_graph.CheckpointExtraction(); m_graph.ClearExtraction(); RefreshSelection(); break;
    case Export: case Transfer: case Audit:
        if (m_action) m_action(id == Export ? Action::Export : id == Transfer ? Action::Transfer : Action::Audit);
        break;
    default: return CWnd::OnCommand(wParam, lParam);
    }
    return true;
}

MessageResult CExplorerPane::OnNotify(WPARAM wParam, LPARAM lParam)
{
    if (!lParam) return {};
    const auto* info = reinterpret_cast<NMHDR*>(lParam);
    if (info->code == NM_CUSTOMDRAW && info->idFrom >= 33310 && info->idFrom < 33326 &&
        !DarkMode::IsHighContrastActive())
    {
        const auto& draw = *reinterpret_cast<const NMCUSTOMDRAW*>(lParam);
        if (draw.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
        const bool hot = (draw.uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0;
        const bool dark = DarkMode::IsDarkModeActive();
        const CBrush face(hot ? (dark ? RGB(42,79,112) : RGB(210,231,250)) :
            (dark ? RGB(43,46,51) : RGB(242,246,250)));
        RECT box = draw.rc;
        FillRect(draw.hdc,&box,face);
        const auto saved = SaveDC(draw.hdc);
        const GdiObjectSelection font(draw.hdc,GetAppFont(info->hwndFrom));
        SetBkMode(draw.hdc,TRANSPARENT);
        SetTextColor(draw.hdc,DarkMode::Color(DarkMode::ColorRole::WindowText));
        if (draw.uItemState & CDIS_FOCUS) DrawFocusRect(draw.hdc,&box);
        InflateRect(&box,-ScaleForDpi(5),0);
        DrawTextW(draw.hdc,Text(info->hwndFrom).c_str(),-1,&box,
            DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS | DT_HIDEPREFIX);
        RestoreDC(draw.hdc,saved);
        return CDRF_SKIPDEFAULT;
    }
    if (info->hwndFrom == ListView_GetHeader(m_main.window))
    {
        if (info->code == HDN_ENDTRACKW || info->code == HDN_ENDDRAG)
            ::SetTimer(Handle(), ColumnsTimer, 24, nullptr);
        return {};
    }
    if (info->idFrom == Tree)
    {
        const auto* change = reinterpret_cast<NMTREEVIEWW*>(lParam);
        if (info->code == TVN_ITEMEXPANDINGW && change->action == TVE_EXPAND) PopulateTree(change->itemNew.hItem);
        if (info->code == TVN_SELCHANGEDW && !m_syncing) SetMain(reinterpret_cast<CItem*>(change->itemNew.lParam));
        return {};
    }
    const auto window = info->hwndFrom;
    if (window != m_main.window && window != m_peek.window && window != m_gallery)
        return CWnd::OnNotify(wParam, lParam);
    if (m_mode == 3) return LiveNotify(info, lParam);
    const bool right = window == m_peek.window;
    auto& list = right ? m_peek : m_main;
    if (info->code == NM_CUSTOMDRAW && window != m_gallery && !DarkMode::IsHighContrastActive())
    {
        const auto& draw = *reinterpret_cast<const NMCUSTOMDRAW*>(lParam);
        if (draw.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYPOSTPAINT;
        if (draw.dwDrawStage != CDDS_POSTPAINT || !list.folder || !list.folder->GetSizeLogical())
            return CDRF_DODEFAULT;
        // Paint just the visible size cells after the themed list has filled its rows.
        const int first = ListView_GetTopIndex(window);
        const int stop = std::min(static_cast<int>(list.rows.size()), first + ListView_GetCountPerPage(window) + 1);
        const auto dc = draw.hdc;
        const auto saved = SaveDC(dc);
        const GdiObjectSelection font(dc,GetAppFont(window));
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,DarkMode::Color(DarkMode::ColorRole::WindowText));
        const CBrush background(DarkMode::Color(DarkMode::ColorRole::Window));
        const CBrush fill(DarkMode::IsDarkModeActive() ? RGB(35,78,121) : RGB(195,224,250));
        for (int index = first; index >= 0 && index < stop; ++index)
        {
            if (ListView_GetItemState(window,index,LVIS_SELECTED)) continue;
            RECT box{};
            if (!ListView_GetSubItemRect(window,index,1,LVIR_BOUNDS,&box) || box.right <= box.left) continue;
            const auto size = list.rows[index]->GetSizeLogical();
            const double share = std::clamp(static_cast<double>(size) / list.folder->GetSizeLogical(),0.0,1.0);
            FillRect(dc,&box,background);
            InflateRect(&box,-3,-2);
            auto bar = box;
            bar.right = bar.left + static_cast<LONG>((box.right-box.left)*share);
            if (bar.right > bar.left) FillRect(dc,&bar,fill);
            box.right -= ScaleForDpi(3);
            DrawTextW(dc,FileSizeLabel(size).c_str(),-1,&box,DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        }
        RestoreDC(dc,saved);
        return CDRF_DODEFAULT;
    }
    if (info->code == LVN_GETDISPINFOW)
    {
        auto& cell = reinterpret_cast<NMLVDISPINFOW*>(lParam)->item;
        if (cell.iItem < 0 || static_cast<size_t>(cell.iItem) >= list.rows.size()) return 0;
        const auto& item = *list.rows[cell.iItem];
        if (cell.mask & LVIF_STATE)
        {
            cell.stateMask = LVIS_STATEIMAGEMASK;
            cell.state = item.IsTypeOrFlag(IT_MYCOMPUTER) ? 0 : INDEXTOSTATEIMAGEMASK(m_graph.ExtractionState(item));
        }
        if (cell.mask & LVIF_IMAGE) cell.iImage = window == m_gallery ? GalleryImage(item) : IsFolder(&item) ? 0 : FileIcon(item.GetNameView());
        if ((cell.mask & LVIF_TEXT) && cell.pszText && cell.cchTextMax > 0)
        {
            std::wstring value;
            switch (cell.iSubItem)
            {
            case 0: value = item.GetName(); break;
            case 1: value = FileSizeLabel(item.GetSizeLogical()); break;
            case 2: value = Modified(item).substr(0, 10); break;
            case 3: if (IsFolder(&item)) value = FormatCount(item.GetFilesCount()); break;
            case 4: if (IsFolder(&item)) value = FormatCount(item.GetFoldersCount()); break;
            case 5:
                if (list.folder && list.folder->GetSizeLogical())
                    value = std::format(L"{:.1f}%", 100.0 * item.GetSizeLogical() / list.folder->GetSizeLogical());
                break;
            case 6: value = IsFolder(&item) ? L"Folder" : Extension(item); break;
            case 7: if (!IsFolder(&item) && Category(item) != L"Other") value = L"Suggested"; break;
            case 8: if (!IsFolder(&item)) value = backupLabels[static_cast<size_t>(Backup(item))]; break;
            case 9: value = item.GetPath(); break;
            }
            wcsncpy_s(cell.pszText, static_cast<size_t>(cell.cchTextMax), value.c_str(), _TRUNCATE);
        }
        return 0;
    }
    if (info->code == LVN_COLUMNCLICK)
    {
        const int column = reinterpret_cast<NMLISTVIEW*>(lParam)->iSubItem;
        list.descending = column == list.sort ? !list.descending : column == 1 || column == 2;
        list.sort = column;
        Sort(list);
        DisplayRows(list);
    }
    if (info->code == LVN_ITEMCHANGED && !m_syncing && !right && !m_pinned)
    {
        const auto& change = *reinterpret_cast<NMLISTVIEW*>(lParam);
        if ((change.uNewState & LVIS_FOCUSED) && !(change.uOldState & LVIS_FOCUSED) &&
            change.iItem >= 0 && static_cast<size_t>(change.iItem) < list.rows.size())
        {
            auto* item = list.rows[change.iItem];
            FollowMain(item);
        }
    }
    if (info->code == NM_CLICK)
    {
        const auto* click = reinterpret_cast<NMITEMACTIVATE*>(lParam);
        LVHITTESTINFO hit{};
        hit.pt = click->ptAction;
        ListView_HitTest(window, &hit);
        if (hit.flags & LVHT_ONITEMSTATEICON)
        { if (right) ToggleCheck(list, hit.iItem); }
        else if (!right && !m_pinned && click->iItem >= 0 && static_cast<size_t>(click->iItem) < list.rows.size())
        {
            auto* item = list.rows[click->iItem];
            FollowMain(item);
        }
    }
    if (info->code == LVN_KEYDOWN)
    {
        const auto key = reinterpret_cast<NMLVKEYDOWN*>(lParam)->wVKey;
        if (key == VK_F5) { if (m_reviewing) ShowSelection(); else StartSearch(); return 1; }
        if (key == VK_SPACE)
        {
            ToggleCheck(list, ListView_GetNextItem(window, -1, LVNI_FOCUSED));
            return 1;
        }
        if (key == VK_BACK)
        {
            auto* folder = right ? m_peekFolder : m_mainFolder;
            if (folder && folder->GetParent())
            {
                if (right) SetPeek(folder->GetParent(), nullptr, true);
                else SetMain(folder->GetParent());
            }
            return 1;
        }
        if (key == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) { FocusSearch(); return 1; }
        if (key == 'L' && (GetKeyState(VK_CONTROL) & 0x8000)) { BeginAddress(); return 1; }
        if (key == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000)) { if (m_graph.UndoExtraction()) RefreshSelection(); return 1; }
        if ((GetKeyState(VK_MENU) & 0x8000) && !right && (key == VK_LEFT || key == VK_RIGHT))
        {
            OnCommand(MAKEWPARAM(key == VK_LEFT ? Back : Forward, BN_CLICKED), 0);
            return 1;
        }
    }
    if (info->code == NM_DBLCLK || info->code == LVN_ITEMACTIVATE)
    {
        if (info->code == NM_DBLCLK) return 0; // The activation notification handles the same gesture.
        const auto* activation = reinterpret_cast<NMITEMACTIVATE*>(lParam);
        LVHITTESTINFO hit{};
        hit.pt = activation->ptAction;
        ListView_HitTest(window, &hit);
        if (hit.flags & LVHT_ONITEMSTATEICON) return 0;
        const int row = activation->iItem;
        if (row >= 0 && static_cast<size_t>(row) < list.rows.size())
        {
            auto* target = list.rows[row];
            if (IsFolder(target))
            {
                if (right) SetPeek(target, nullptr, true);
                else SetMain(target);
            }
            else if (right || !m_pinned) SetPeek(target->GetParent(), target);
        }
    }
    return {};
}


void CExplorerPane::BrowseLive()
{
    // Only a deserialized scan can populate Explorer.
}

void CExplorerPane::LeaveLive()
{
    ::KillTimer(Handle(), LiveTimer);
    {
        std::scoped_lock lock(m_liveMutex);
        for (size_t i = 0; i < 2; ++i)
        {
            ++m_liveGeneration[i];
            m_livePending[i].reset();
            m_liveFinished[i].reset();
        }
    }
    ListView_SetImageList(m_main.window, m_states, LVSIL_STATE);
    ListView_SetImageList(m_peek.window, m_states, LVSIL_STATE);
    m_liveRows[0].clear(); m_liveRows[1].clear(); m_liveAll.clear();
    m_livePinned = false;
    SetWindowTextW(::GetDlgItem(Handle(), Pin), m_pinned ? L"Unpin" : L"Pin");
    SetWindowTextW(m_peekAddress, Breadcrumb(m_peekFolder).c_str());
    DisplayRows(m_peek);
}

void CExplorerPane::QueueLive(std::wstring path, size_t pane, bool remember)
{
    if (pane >= 2) return;
    if (!path.empty())
    {
        std::ranges::replace(path, L'/', L'\\');
        if (path.size() == 2 && path[1] == L':') path += L'\\';
        if (!DriveToolkit::IsFilingListPath(path))
        {
            ShowMessageBox(Handle(), L"Enter an absolute Windows drive or folder path.", L"Live browse", MB_OK | MB_ICONWARNING);
            return;
        }
    }
    if (remember && m_liveFolders[pane] != path)
    {
        m_liveBack[pane].push_back(m_liveFolders[pane]);
        if (m_liveBack[pane].size() > 64) m_liveBack[pane].erase(m_liveBack[pane].begin());
        m_liveForward[pane].clear();
    }
    m_liveFolders[pane] = path;
    m_liveErrors[pane] = 0;
    m_liveLimited[pane] = false;
    m_liveRows[pane].clear();
    if (!pane) m_liveAll.clear();
    m_liveSync = true;
    SetCount(pane ? m_peek.window : m_main.window, 0);
    m_liveSync = false;
    SetWindowTextW(pane ? m_peekAddress : m_address, path.empty() ? L"Connected drives" : path.c_str());
    SetWindowTextW(pane ? m_peekText : m_matches, L"Loading…");
    {
        std::scoped_lock lock(m_liveMutex);
        const auto generation = ++m_liveGeneration[pane];
        m_livePending[pane] = LiveRequest{std::move(path), pane, generation};
        m_liveFinished[pane].reset();
    }
    m_liveReady.notify_one();
    if (!pane && !m_livePinned)
    {
        m_liveBack[1].clear(); m_liveForward[1].clear();
        QueueLive(m_liveFolders[0], 1, false);
    }
    Layout();
}

void CExplorerPane::LiveWorker(std::stop_token stop)
{
    while (!stop.stop_requested())
    {
        LiveRequest request;
        {
            std::unique_lock lock(m_liveMutex);
            if (!m_liveReady.wait(lock, stop, [this] { return m_livePending[0].has_value() || m_livePending[1].has_value(); })) return;
            const size_t pane = m_livePending[0] ? 0 : 1;
            request = std::move(*m_livePending[pane]);
            m_livePending[pane].reset();
        }
        LiveResult result{request};
        const auto cancelled = [&] { return stop.stop_requested() || m_liveGeneration[request.pane].load() != request.generation; };
        if (request.path.empty())
        {
            const auto drives = GetLogicalDrives();
            for (unsigned i = 0; i < 26 && !cancelled(); ++i)
                if (drives & (DWORD{1} << i))
                {
                    std::wstring path{static_cast<wchar_t>(L'A' + i), L':', L'\\'};
                    result.rows.push_back({path, path, true});
                }
        }
        else
        {
            // Directory enumeration reads metadata only; never opens a file stream.
            std::wstring search = request.path;
            if (!search.starts_with(L"\\\\?\\"))
                search = search.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + search.substr(2) : L"\\\\?\\" + search;
            if (!search.ends_with(L'\\')) search += L'\\';
            search += L'*';
            WIN32_FIND_DATAW data{};
            const auto find = FindFirstFileExW(search.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
            if (find == INVALID_HANDLE_VALUE)
            {
                result.error = GetLastError();
                if (result.error == ERROR_FILE_NOT_FOUND) result.error = 0;
            }
            else
            {
                do
                {
                    if (cancelled()) break;
                    const std::wstring_view name = data.cFileName;
                    if (name == L"." || name == L"..") continue;
                    std::wstring child = request.path;
                    if (!child.ends_with(L'\\')) child += L'\\';
                    child += name;
                    result.rows.push_back({std::wstring(name), std::move(child),
                        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                        (data.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)) != 0,
                        (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow,
                        data.ftLastWriteTime});
                    if (result.rows.size() >= 200000) { result.limited = true; break; }
                } while (FindNextFileW(find, &data));
                const auto failure = GetLastError();
                if (!result.limited && !cancelled() && failure != ERROR_NO_MORE_FILES) result.error = failure;
                FindClose(find);
            }
        }
        if (cancelled()) continue;
        std::ranges::sort(result.rows, [](const LiveEntry& a, const LiveEntry& b)
        {
            return a.folder != b.folder ? a.folder : TextOrder(a.name, b.name) < 0;
        });
        std::scoped_lock lock(m_liveMutex);
        if (!cancelled()) m_liveFinished[request.pane] = std::move(result);
    }
}

void CExplorerPane::SortLive(size_t pane)
{
    const auto column = m_liveSort[pane];
    const bool descending = m_liveDescending[pane];
    std::ranges::sort(m_liveRows[pane], [=](const LiveEntry& a, const LiveEntry& b)
    {
        if (a.folder != b.folder) return a.folder;
        int comparison = 0;
        if (column == 1 && !a.folder) comparison = a.bytes < b.bytes ? -1 : a.bytes > b.bytes ? 1 : 0;
        else if (column == 2) comparison = CompareFileTime(&a.modified, &b.modified);
        if (!comparison) comparison = TextOrder(a.name, b.name);
        return descending ? comparison > 0 : comparison < 0;
    });
}

void CExplorerPane::ShowLiveCount(size_t pane)
{
    auto message = std::format(L"{} items", FormatCount(m_liveRows[pane].size()));
    if (m_liveLimited[pane]) message += L" · partial list";
    if (m_liveErrors[pane])
        message += m_liveErrors[pane] == ERROR_ACCESS_DENIED ? L" · Access denied" :
            std::format(L" · Cannot open ({})", m_liveErrors[pane]);
    SetWindowTextW(pane ? m_peekText : m_matches, message.c_str());
}

void CExplorerPane::FilterLive()
{
    if (m_mode != 3) return;
    const auto query = MakeLower(Text(m_search));
    m_liveRows[0].clear();
    for (const auto& entry : m_liveAll)
        if (query.empty() || MakeLower(entry.name).find(query) != std::wstring::npos)
            m_liveRows[0].push_back(entry);
    SortLive(0);
    m_liveSync = true;
    ListView_SetItemState(m_main.window, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    SetCount(m_main.window, m_liveRows[0].size());
    m_liveSync = false;
    InvalidateRect(m_main.window, nullptr, FALSE);
    ShowLiveCount(0);
}

void CExplorerPane::PollLive()
{
    if (m_mode != 3) return;
    std::array<std::optional<LiveResult>, 2> finished;
    {
        std::scoped_lock lock(m_liveMutex);
        finished.swap(m_liveFinished);
    }
    for (size_t i = 0; i < 2; ++i)
        if (finished[i] && finished[i]->request.generation == m_liveGeneration[i])
        {
            auto& result = *finished[i];
            m_liveErrors[i] = result.error;
            m_liveLimited[i] = result.limited;
            if (!i)
            {
                m_liveAll = std::move(result.rows);
                FilterLive();
            }
            else
            {
                m_liveRows[1] = std::move(result.rows);
                SortLive(1);
                m_liveSync = true;
                SetCount(m_peek.window, m_liveRows[1].size());
                m_liveSync = false;
                InvalidateRect(m_peek.window, nullptr, FALSE);
            }
            ShowLiveCount(i);
        }
}

bool CExplorerPane::LiveCommand(UINT id)
{
    const auto parent = [](const std::wstring& path)
    {
        const auto p = std::filesystem::path(path);
        return p == p.root_path() ? std::wstring{} : p.parent_path().wstring();
    };
    switch (id)
    {
        case Back: case Forward: case PeekBack:
        {
            const size_t pane = id == PeekBack ? 1 : 0;
            auto& from = id == Forward ? m_liveForward[pane] : m_liveBack[pane];
            auto& to = id == Forward ? m_liveBack[pane] : m_liveForward[pane];
            if (!from.empty())
            {
                auto next = std::move(from.back()); from.pop_back();
                to.push_back(m_liveFolders[pane]);
                QueueLive(std::move(next), pane, false);
            }
            return true;
        }
        case Up: QueueLive(parent(m_liveFolders[0]), 0); return true;
        case PeekUp: QueueLive(parent(m_liveFolders[1]), 1); return true;
        case Address: BeginAddress(); return true;
        case PeekAddress:
        {
            auto menu = CMenu::CreatePopup();
            menu.Append(MF_STRING, 1, L"Parent folder");
            menu.Append(MF_STRING, 2, L"Open in main view");
            const auto anchor = CRect(m_peekAddress);
            const auto action = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left, anchor.bottom}, this);
            if (action == 1) QueueLive(parent(m_liveFolders[1]), 1);
            else if (action == 2) QueueLive(m_liveFolders[1], 0);
            return true;
        }
        case Pin:
            m_livePinned = !m_livePinned;
            SetWindowTextW(::GetDlgItem(Handle(), Pin), m_livePinned ? L"Unpin" : L"Pin");
            if (!m_livePinned) QueueLive(m_liveFolders[0], 1, false);
            return true;
        case OpenMain: QueueLive(m_liveFolders[1], 0); return true;
        case SelectResults:
            if (m_liveFolders[0].empty()) ShowMessageBox(Handle(), L"Open a drive or folder first.", L"Scan folder", MB_OK);
            else if (m_action) m_action(Action::ScanLive);
            return true;
        case Review: case Clear: case Export: case Transfer: case Audit: return true;
        default: return false;
    }
}

MessageResult CExplorerPane::LiveNotify(const NMHDR* info, LPARAM lParam)
{
    const bool right = info->hwndFrom == m_peek.window;
    const size_t pane = right ? 1 : 0;
    const auto& rows = m_liveRows[pane];
    if (info->code == LVN_GETDISPINFOW)
    {
        auto& cell = reinterpret_cast<NMLVDISPINFOW*>(lParam)->item;
        if (cell.iItem < 0 || static_cast<size_t>(cell.iItem) >= rows.size()) return 0;
        const auto& item = rows[cell.iItem];
        if (cell.mask & LVIF_STATE) { cell.stateMask = LVIS_STATEIMAGEMASK; cell.state = 0; }
        if (cell.mask & LVIF_IMAGE) cell.iImage = item.folder ? 0 : FileIcon(item.name);
        if ((cell.mask & LVIF_TEXT) && cell.pszText && cell.cchTextMax > 0)
        {
            std::wstring value;
            if (cell.iSubItem == 0) value = item.name;
            else if (cell.iSubItem == 1) value = item.folder ? L"—" : FormatBytes(item.bytes);
            else if (cell.iSubItem == 2)
            {
                FILETIME local{}; SYSTEMTIME date{};
                if (FileTimeToLocalFileTime(&item.modified, &local) && FileTimeToSystemTime(&local, &date) && date.wYear >= 1900)
                    value = std::format(L"{:04}-{:02}-{:02} {:02}:{:02}", date.wYear, date.wMonth, date.wDay, date.wHour, date.wMinute);
            }
            else if (cell.iSubItem == 6) value = item.folder ? L"Folder" : L"File";
            else if (cell.iSubItem == 9) value = item.path;
            wcsncpy_s(cell.pszText, static_cast<size_t>(cell.cchTextMax), value.c_str(), _TRUNCATE);
        }
        return 0;
    }
    if (info->code == LVN_ITEMCHANGED && !right && !m_livePinned && !m_liveSync)
    {
        const auto& change = *reinterpret_cast<const NMLISTVIEW*>(lParam);
        if ((change.uNewState & LVIS_FOCUSED) && !(change.uOldState & LVIS_FOCUSED) &&
            change.iItem >= 0 && static_cast<size_t>(change.iItem) < rows.size())
        {
            const auto entry = rows[change.iItem];
            m_liveBack[1].clear(); m_liveForward[1].clear();
            if (entry.folder && !entry.reparse) QueueLive(entry.path, 1, false);
            else
            {
                {
                    std::scoped_lock lock(m_liveMutex);
                    ++m_liveGeneration[1]; m_livePending[1].reset(); m_liveFinished[1].reset();
                }
                m_liveRows[1].clear(); SetCount(m_peek.window, 0);
                m_liveFolders[1] = entry.folder ? entry.path : std::filesystem::path(entry.path).parent_path().wstring();
                SetWindowTextW(m_peekAddress, entry.name.c_str());
                SetWindowTextW(m_peekText, entry.folder ? L"Linked or offline folder. Open explicitly to inspect." : FormatBytes(entry.bytes).c_str());
            }
        }
        return 0;
    }
    if (info->code == LVN_COLUMNCLICK)
    {
        const auto column = reinterpret_cast<const NMLISTVIEW*>(lParam)->iSubItem;
        if (column < 0 || column > 2) return 0;
        m_liveDescending[pane] = column == m_liveSort[pane] ? !m_liveDescending[pane] : column != 0;
        m_liveSort[pane] = column;
        m_liveSync = true;
        SortLive(pane);
        ListView_SetItemState(info->hwndFrom, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        InvalidateRect(info->hwndFrom, nullptr, FALSE);
        m_liveSync = false;
        return 0;
    }
    if (info->code == LVN_ITEMACTIVATE)
    {
        const int row = reinterpret_cast<const NMITEMACTIVATE*>(lParam)->iItem;
        if (row >= 0 && static_cast<size_t>(row) < rows.size() && rows[row].folder)
            QueueLive(rows[row].path, pane);
        return 0;
    }
    if (info->code == LVN_KEYDOWN)
    {
        const auto key = reinterpret_cast<const NMLVKEYDOWN*>(lParam)->wVKey;
        if (key == VK_F5) { QueueLive(m_liveFolders[pane], pane, false); return 1; }
        if (key == VK_BACK) { LiveCommand(right ? PeekUp : Up); return 1; }
        if ((GetKeyState(VK_CONTROL) & 0x8000) && key == 'L') { BeginAddress(); return 1; }
        if ((GetKeyState(VK_CONTROL) & 0x8000) && key == 'F') { FocusSearch(); return 1; }
        return 0;
    }
    return {};
}
