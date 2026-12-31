// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ReportSupport.h"
#include "FinderRemote.h"
#include "Filtering.h"
#include "TreeMap.h"
#include "VisualizationPane.h"
#include "FileTabbedView.h"
#include "FileTreeView.h"
#include "DrawTextCache.h"
#include "ExtensionView.h"
#include "ProgressDlg.h"
#include "ToolkitReports.h"
#include "UtilityTools.h"
#include "PdfTools.h"
#include "TransferFiles.h"
#include <random>
#include <future>
#include <map>
#include <sstream>
#include <shellapi.h>
#include <cstring>


namespace
{
constexpr UINT NavFirst = 33000;
enum Workspace : UINT { Analyzer = 1, Explorer, Transfer, Audit, Start, Pdf, Home, Downloads, PdfPages };
struct WorkspaceLabel { UINT id; const wchar_t* title; };
constexpr std::array Workspaces{
    WorkspaceLabel{ Analyzer, L"Analysis" }, WorkspaceLabel{ Explorer, L"Explorer" },
    WorkspaceLabel{ Transfer, L"Copy" }, WorkspaceLabel{ Audit, L"Photo Audit" }, WorkspaceLabel{ Start, L"Start" },
    WorkspaceLabel{ Pdf, L"Compress" }, WorkspaceLabel{ PdfPages, L"Merge & extract" }
};
constexpr UINT ScanButton = NavFirst + 10;
constexpr UINT ExportButton = ScanButton + 1;
constexpr UINT ExtraButton = ExportButton + 1;
constexpr UINT RunCopy = 33020, ImportInventory = 33021, FitGraph = 33022;
constexpr UINT QuickActions = 33023;
constexpr UINT LayoutButton = 33015, FolderOptions = 33016, FlattenFolders = 33017;

class NumberOptionDialog final : public CDialog
{
public:
    NumberOptionDialog(WindowRef parent, std::wstring title, std::wstring label, UINT initial, UINT minimum, UINT maximum)
        : CDialog(IDD_TOOLKIT_NUMBER, parent), value(initial), title(std::move(title)), label(std::move(label)),
          minimum(minimum), maximum(maximum) {}
    UINT value;

protected:
    bool OnInitDialog() override
    {
        DarkMode::AdjustControls(Handle());
        SetText(title);
        GetDlgItem(IDC_TOOLKIT_NUMBER_LABEL).SetText(label);
        GetDlgItem(IDC_TOOLKIT_PARAMETER).SetText(std::to_wstring(value));
        return CDialog::OnInitDialog();
    }

    void OnOK() override
    {
        BOOL translated = FALSE;
        const auto input = GetDlgItemInt(Handle(), IDC_TOOLKIT_PARAMETER, &translated, FALSE);
        if (!translated || input < minimum || input > maximum)
        {
            ShowMessageBox(Handle(), std::format(L"Enter a whole number from {} to {}.", minimum, maximum),
                title, MB_OK | MB_ICONWARNING);
            return;
        }
        value = input;
        CDialog::OnOK();
    }

private:
    std::wstring title, label;
    UINT minimum, maximum;
};

std::wstring PhotoFolders(std::wstring pattern, const FILETIME modified)
{
    SYSTEMTIME date{};
    const bool known = FileTimeToSystemTime(&modified, &date) && date.wYear > 1601;
    for (auto token : {std::wstring_view(L"{year}"), std::wstring_view(L"{month}")})
    {
        const auto value = !known ? std::wstring(L"Unknown") : token == L"{year}" ?
            std::format(L"{:04}", date.wYear) : std::format(L"{:02}", date.wMonth);
        for (auto pos = pattern.find(token); pos != pattern.npos; pos = pattern.find(token))
            pattern.replace(pos, token.size(), value);
    }
    std::ranges::replace(pattern, L'/', L'\\');
    return pattern;
}

class PhotoPatternDialog final : public CDialog
{
public:
    PhotoPatternDialog(WindowRef parent, std::wstring initial)
        : CDialog(IDD_TOOLKIT_PHOTO_PATTERN, parent), pattern(std::move(initial)) {}
    std::wstring pattern;
protected:
    bool OnInitDialog() override
    {
        DarkMode::AdjustControls(Handle());
        GetDlgItem(IDC_TOOLKIT_PARAMETER).SetText(pattern);
        return CDialog::OnInitDialog();
    }
    void OnOK() override
    {
        pattern = GetDlgItem(IDC_TOOLKIT_PARAMETER).GetText();
        const auto folders = PhotoFolders(pattern, {});
        if (folders.empty() || folders.find_first_of(L"{}") != folders.npos ||
            !DriveToolkit::IsFilingListPath(L"C:\\" + folders + L"\\photo.jpg"))
        {
            ShowMessageBox(Handle(), L"Enter relative folders, for example Photos/{year}/{month}.",
                L"Destination folders", MB_OK | MB_ICONWARNING);
            return;
        }
        CDialog::OnOK();
    }
};

class GeneralAuditDialog final : public CDialog
{
public:
    explicit GeneralAuditDialog(WindowRef parent) : CDialog(IDD_TOOLKIT_GENERAL_AUDIT, parent) {}
    std::vector<std::wstring> extensions;
    bool editing = false;
    std::uint64_t population = 0;
    DriveToolkit::GeneralAuditOptions options;

protected:
    bool OnInitDialog() override
    {
        DarkMode::AdjustControls(Handle());
        const auto add = [&](int id, std::initializer_list<const wchar_t*> labels)
        {
            const auto control = GetDlgItem(id);
            for (const auto label : labels) ::SendMessageW(control.Handle(), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            ::SendMessageW(control.Handle(), CB_SETCURSEL, 0, 0);
        };
        add(IDC_TOOLKIT_AUDIT_METHOD, {L"Random percentage", L"Random fixed count", L"Systematic percentage", L"Systematic fixed count"});
        add(IDC_TOOLKIT_AUDIT_GROUP, {L"No grouping", L"Parent folder", L"Modification year", L"File extension", L"Custom folders"});
        GetDlgItem(IDOK).SetText(L"Preview sample");
        ::SendMessageW(GetDlgItem(IDC_TOOLKIT_SEED).Handle(), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Optional: generated if blank"));
        const auto types = GetDlgItem(IDC_TOOLKIT_AUDIT_EXTENSIONS);
        for (const auto* label : {L"All files",L"pdf",L"doc docx",L"xls xlsx xlsm",L"dwg dxf",L"jpg jpeg png",L"pdf docx xlsx"})
            ::SendMessageW(types.Handle(),CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        types.SetText(L"All files");
        if (editing)
        {
            ::SendMessageW(GetDlgItem(IDC_TOOLKIT_AUDIT_METHOD).Handle(), CB_SETCURSEL, static_cast<WPARAM>(options.method), 0);
            ::SendMessageW(GetDlgItem(IDC_TOOLKIT_AUDIT_GROUP).Handle(), CB_SETCURSEL, static_cast<WPARAM>(options.grouping), 0);
            GetDlgItem(IDC_TOOLKIT_SEED).SetText(options.seed ? std::to_wstring(options.seed) : L"");
            std::wstring filter;
            for (const auto& ext : extensions) filter += ext + L" ";
            if (!filter.empty()) GetDlgItem(IDC_TOOLKIT_AUDIT_EXTENSIONS).SetText(filter);
            std::wstring folders;
            for (const auto& folder : options.folders) { if (!folders.empty()) folders += L"|"; folders += folder; }
            GetDlgItem(IDC_TOOLKIT_AUDIT_FOLDERS).SetText(folders);
        }
        UpdateChoices(true);
        return CDialog::OnInitDialog();
    }

    void UpdateChoices(bool initial)
    {
        const auto method = ::SendMessageW(GetDlgItem(IDC_TOOLKIT_AUDIT_METHOD).Handle(),CB_GETCURSEL,0,0);
        const bool percentage = method == 0 || method == 2;
        const auto control = GetDlgItem(IDC_TOOLKIT_PARAMETER);
        const auto previous = control.GetText();
        ::SendMessageW(control.Handle(),CB_RESETCONTENT,0,0);
        if (percentage)
        {
            for (const auto* label : {L"1",L"2",L"5",L"10",L"20",L"25",L"50",L"100"})
                ::SendMessageW(control.Handle(),CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        }
        else
        {
            for (const auto* label : {L"10",L"50",L"100",L"250",L"500",L"1000",L"5000",L"10000"})
                ::SendMessageW(control.Handle(),CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        }
        const auto fallback = percentage ? 20ull : std::max(1ull,std::min(1000ull,population));
        control.SetText(initial ? std::to_wstring(editing ? options.amount : fallback) :
            percentage == m_percentage && !previous.empty() ? previous : std::to_wstring(fallback));
        m_percentage = percentage;
        GetDlgItem(IDC_TOOLKIT_AUDIT_SIZE_HINT).SetText(percentage ?
            L"Suggested 1–20%; valid 1–100% per group." :
            L"Suggested 100–1,000 per group; capped by eligible files.");
        const auto grouping = ::SendMessageW(GetDlgItem(IDC_TOOLKIT_AUDIT_GROUP).Handle(),CB_GETCURSEL,0,0);
        GetDlgItem(IDC_TOOLKIT_AUDIT_FOLDERS).EnableWindow(grouping == 4);
    }

    bool OnCommand(WPARAM wParam, LPARAM lParam) override
    {
        const auto id = LOWORD(wParam);
        if (id == IDC_TOOLKIT_AUDIT_METHOD && HIWORD(wParam) == CBN_SELCHANGE)
        {
            UpdateChoices(false);
            return true;
        }
        if (id == IDC_TOOLKIT_AUDIT_GROUP && HIWORD(wParam) == CBN_SELCHANGE)
        {
            GetDlgItem(IDC_TOOLKIT_AUDIT_FOLDERS).EnableWindow(
                ::SendMessageW(GetDlgItem(IDC_TOOLKIT_AUDIT_GROUP).Handle(),CB_GETCURSEL,0,0) == 4);
            return true;
        }
        if (id == IDC_TOOLKIT_AUDIT_NEW_SEED && HIWORD(wParam) == BN_CLICKED)
        {
            std::random_device random;
            GetDlgItem(IDC_TOOLKIT_SEED).SetText(std::to_wstring((static_cast<std::uint64_t>(random()) << 32) | random()));
            return true;
        }
        return CDialog::OnCommand(wParam,lParam);
    }

    bool m_percentage = true;

    void OnOK() override
    {
        extensions.clear();
        auto filter = GetDlgItem(IDC_TOOLKIT_AUDIT_EXTENSIONS).GetText();
        if (filter == L"All files") filter.clear();
        for (auto& c : filter) c = c == L',' || c == L';' ? L' ' : static_cast<wchar_t>(towlower(c));
        std::wistringstream tokens(filter);
        for (std::wstring ext; tokens >> ext;) extensions.push_back(ext.starts_with(L".") ? ext : L"." + ext);
        const auto method = ::SendMessageW(GetDlgItem(IDC_TOOLKIT_AUDIT_METHOD).Handle(), CB_GETCURSEL, 0, 0);
        const auto grouping = ::SendMessageW(GetDlgItem(IDC_TOOLKIT_AUDIT_GROUP).Handle(), CB_GETCURSEL, 0, 0);
        const auto amountText = GetDlgItem(IDC_TOOLKIT_PARAMETER).GetText();
        unsigned amount = 0;
        bool valid = !amountText.empty();
        for (const auto digit : amountText)
        {
            if (digit < L'0' || digit > L'9' || amount > (UINT_MAX - (digit - L'0')) / 10)
            {
                valid = false;
                break;
            }
            amount = amount * 10 + (digit - L'0');
        }
        const bool percentage = method == 0 || method == 2;
        const auto seed = GetDlgItem(IDC_TOOLKIT_SEED).GetText();
        std::uint64_t value = 0;
        bool seedValid = true;
        for (const auto digit : seed)
        {
            if (digit < L'0' || digit > L'9' || value > (UINT64_MAX - (digit - L'0')) / 10)
            {
                seedValid = false;
                break;
            }
            value = value * 10 + (digit - L'0');
        }
        if (!valid || amount == 0 || (percentage && amount > 100) || !seedValid || method < 0 || grouping < 0)
        {
            ShowMessageBox(Handle(), L"Choose a positive count or a percentage from 1 to 100. Enter a whole-number seed or leave it blank.",
                L"General Audit", MB_OK | MB_ICONWARNING);
            return;
        }
        if (seed.empty())
        {
            std::random_device random;
            value = (static_cast<std::uint64_t>(random()) << 32) | random();
        }
        options.method = static_cast<DriveToolkit::AuditMethod>(method);
        options.grouping = static_cast<DriveToolkit::AuditGrouping>(grouping);
        options.amount = amount;
        options.seed = value;
        options.folders.clear();
        if (options.grouping == DriveToolkit::AuditGrouping::CustomFolders)
        {
            const auto paths = GetDlgItem(IDC_TOOLKIT_AUDIT_FOLDERS).GetText();
            for (auto part : paths | std::views::split(L'|'))
            {
                std::wstring_view folder(part.begin(), part.end());
                const auto from = folder.find_first_not_of(L" ");
                if (from == folder.npos) continue;
                folder = folder.substr(from, folder.find_last_not_of(L" ") - from + 1);
                options.folders.emplace_back(folder);
            }
            if (options.folders.empty())
            {
                ShowMessageBox(Handle(),L"Enter at least one relative folder for custom groups.",L"General Audit",MB_OK | MB_ICONWARNING);
                return;
            }
        }
        CDialog::OnOK();
    }
};

COLORREF Surface(bool sidebar)
{
    if (DarkMode::IsHighContrastActive()) return DarkMode::Color(DarkMode::ColorRole::Window);
    if (DarkMode::IsDarkModeActive()) return sidebar ? RGB(33, 40, 51) : RGB(22, 28, 36);
    return sidebar ? RGB(233, 240, 247) : RGB(248, 250, 253);
}

COLORREF Accent()
{
    return DarkMode::IsHighContrastActive() ? GetSysColor(COLOR_HIGHLIGHT) : RGB(13, 94, 146);
}

void DrawWorkspaceText(HDC dc, CRect bounds, const std::wstring& text, COLORREF color)
{
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

// Track transitions only on the launcher tiles. No animation timer or background repaint.
LRESULT CALLBACK TileFeedback(HWND window, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR)
{
    constexpr auto key = L"DriveToolkit.TileHot";
    if (msg == WM_MOUSEMOVE && !GetPropW(window,key))
    {
        TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT),TME_LEAVE,window,0};
        if (TrackMouseEvent(&tracking))
        {
            SetPropW(window,key,reinterpret_cast<HANDLE>(1));
            InvalidateRect(window,nullptr,FALSE);
        }
    }
    if (msg == WM_MOUSELEAVE || msg == WM_SHOWWINDOW || msg == WM_NCDESTROY)
    {
        if (RemovePropW(window,key) && msg == WM_MOUSELEAVE) InvalidateRect(window,nullptr,FALSE);
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(window,TileFeedback,id);
    }
    return DefSubclassProc(window,msg,wp,lp);
}
}

void CWorkspaceButton::DrawItem(LPDRAWITEMSTRUCT item)
{
    const bool focused = (item->itemState & ODS_FOCUS) != 0;
    if (moduleIcon >= 0)
    {
        const HDC dc = item->hDC;
        CRect face(item->rcItem); face.Deflate(ScaleForDpi(3), ScaleForDpi(3));
        const bool high = DarkMode::IsHighContrastActive();
        const bool dark = DarkMode::IsDarkModeActive();
        const bool pressed = (item->itemState & ODS_SELECTED) != 0;
        const bool hot = focused || pressed || GetPropW(Handle(),L"DriveToolkit.TileHot");
        const auto ink = high ? GetSysColor(COLOR_WINDOWTEXT) : dark ? RGB(134,201,251) : Accent();
        const auto tint = dark ? (pressed ? RGB(34,72,106) : RGB(37,56,76)) :
            (pressed ? RGB(211,230,248) : RGB(234,244,254));
        const CBrush surface(Surface(false)), fill(hot && !high ? tint : DarkMode::Color(DarkMode::ColorRole::Window));
        FillRect(dc, &item->rcItem, surface); FillRect(dc, &face, fill);
        const CBrush outline(hot ? ink : DarkMode::Color(DarkMode::ColorRole::Edge)); FrameRect(dc, &face, outline);
        const int side = std::min(ScaleForDpi(52), face.Height()/3), cx = (face.left + face.right)/2, cy = face.top + face.Height()/3;
        const CPen pen(PS_SOLID, std::max(2,ScaleForDpi(2)), ink);
        const GdiObjectSelection p(dc, &pen), b(dc, GetStockObject(NULL_BRUSH));
        const int l = cx-side/2, r = cx+side/2, t = cy-side/2, bot = cy+side/2;
        if (moduleIcon == 0) { RoundRect(dc,l,t+side/5,r,bot-side/5,6,6); MoveToEx(dc,l+side/8,cy+side/8,nullptr); LineTo(dc,r-side/8,cy+side/8); Ellipse(dc,r-side/4,cy-side/8,r-side/8,cy); }
        else if (moduleIcon == 1) { Rectangle(dc,l+side/8,t,r-side/8,bot); for (int i=1;i<4;++i) { MoveToEx(dc,l+side/4,t+i*side/5,nullptr); LineTo(dc,r-side/4,t+i*side/5); } }
        else if (moduleIcon == 2) { POINT folder[]{{l,t+side/4},{cx,t+side/4},{cx+side/8,t+side/3},{r,t+side/3},{r,bot},{l,bot},{l,t+side/4}}; Polyline(dc,folder,7); MoveToEx(dc,cx,cy,nullptr); LineTo(dc,cx,bot-side/8); MoveToEx(dc,cx-side/8,bot-side/4,nullptr); LineTo(dc,cx,bot-side/8); LineTo(dc,cx+side/8,bot-side/4); }
        else if (moduleIcon == 5)
        {
            for (int y : {t+side/5,cy,bot-side/5})
            {
                Rectangle(dc,l,y-side/12,l+side/6,y+side/12);
                MoveToEx(dc,l+side/3,y,nullptr);
                LineTo(dc,r,y);
            }
        }
        else if (moduleIcon == 4) { Rectangle(dc,l,t,r,bot); MoveToEx(dc,l+side/6,cy+side/6,nullptr); LineTo(dc,l+side/6,cy-side/6); LineTo(dc,l+side/3,cy); LineTo(dc,cx,cy-side/6); LineTo(dc,cx,cy+side/6); MoveToEx(dc,r-side/4,cy-side/6,nullptr); LineTo(dc,r-side/4,cy+side/6); MoveToEx(dc,r-side/3,cy+side/12,nullptr); LineTo(dc,r-side/4,cy+side/6); LineTo(dc,r-side/6,cy+side/12); }
        else { Ellipse(dc,l,t,r,bot); MoveToEx(dc,cx,t+side/4,nullptr); LineTo(dc,cx,bot-side/4); MoveToEx(dc,l+side/4,cy,nullptr); LineTo(dc,r-side/4,cy); }
        const CFont font(-ScaleForDpi(18), FW_SEMIBOLD, wds::strFontSegoeUI); const GdiObjectSelection tf(dc,&font);
        SetBkMode(dc,TRANSPARENT); SetTextColor(dc,DarkMode::Color(DarkMode::ColorRole::WindowText));
        CRect label(face.left+4,cy+side/2+ScaleForDpi(10),face.right-4,face.bottom-ScaleForDpi(8)); const auto title=GetText();
        DrawTextW(dc,title.c_str(),-1,&label,DT_CENTER|DT_VCENTER|DT_WORDBREAK|DT_END_ELLIPSIS|DT_NOPREFIX);
        if (focused) DrawFocusRect(dc,&face);
        return;
    }
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const bool selected = !disabled && (active || (item->itemState & ODS_SELECTED) != 0);
    const auto back = selected && !nav ? Accent() :
        selected && !DarkMode::IsHighContrastActive() ? (DarkMode::IsDarkModeActive() ? RGB(36,59,80) : RGB(219,235,249)) : Surface(nav);
    const auto fore = disabled ? DarkMode::Color(DarkMode::ColorRole::DisabledText) :
        selected && !nav ? (DarkMode::IsHighContrastActive() ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(255, 255, 255)) :
        DarkMode::Color(DarkMode::ColorRole::WindowText);
    const HBRUSH brush = CreateSolidBrush(back);
    const CBrush surface(Surface(nav));
    FillRect(item->hDC, &item->rcItem, surface);
    CRect face(item->rcItem);
    face.Deflate(ScaleForDpi(2), ScaleForDpi(2));
    {
        const GdiObjectSelection fill(item->hDC, brush);
        const CPen outline(PS_SOLID, 1, DarkMode::Color(DarkMode::ColorRole::Shadow));
        const GdiObjectSelection border(item->hDC, !nav && !selected ? outline.Handle() : GetStockObject(NULL_PEN));
        RoundRect(item->hDC, face.left, face.top, face.right, face.bottom, ScaleForDpi(7), ScaleForDpi(7));
    }
    if (nav && selected)
    {
        const CBrush indicator(DarkMode::IsDarkModeActive() && !DarkMode::IsHighContrastActive() ? RGB(134,201,251) : Accent());
        const RECT line{face.left + ScaleForDpi(8), face.bottom - ScaleForDpi(3), face.right - ScaleForDpi(8), face.bottom};
        FillRect(item->hDC, &line, indicator);
    }
    DeleteObject(brush);
    CRect bounds(item->rcItem);
    bounds.Deflate(ScaleForDpi(5), 0);
    const GdiObjectSelection font(item->hDC, GetAppFont(Handle()));
    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, fore);
    const auto title = GetText();
    DrawTextW(item->hDC, title.c_str(), -1, &bounds, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (focused) DrawFocusRect(item->hDC, &item->rcItem);
}

bool CMainFrame::CreateWorkspace()
{
    constexpr DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW;
    for (size_t i = 0; i < Workspaces.size(); ++i)
    {
        auto& button = m_navigation[i];
        button.nav = true;
        button.active = Workspaces[i].id == m_workspacePage;
        if (!button.Create(Workspaces[i].title, style, CRect(), this, NavFirst + Workspaces[i].id))
            return false;
    }
    constexpr std::array<const wchar_t*,6> modules{L"Drive Analysis",L"Compress PDF",L"Pack Downloads",L"Merge & extract PDFs",L"Convert to Markdown",L"Flat Explorer"};
    for (size_t i=0;i<modules.size();++i)
    {
        m_moduleTiles[i].moduleIcon=static_cast<int>(i);
        if (!m_moduleTiles[i].Create(modules[i],style,CRect(),this,(i>=4?33504u:33500u)+static_cast<UINT>(i))) return false;
        SetWindowSubclass(m_moduleTiles[i].Handle(),TileFeedback,1,0);
    }
    if (!m_homeButton.Create(L"← Home",style,CRect(),this,33504) ||
        !m_pdfZoomButton.Create(L"Fit width",style,CRect(),this,33505) ||
        !m_pdfOpenButton.Create(L"Open PDF",style,CRect(),this,33506) ||
        !m_pdfSaveButton.Create(L"Save PDF…",style,CRect(),this,33507)) return false;
    m_pageList=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTBOXW,L"",WS_CHILD|WS_TABSTOP|WS_VSCROLL|LBS_NOINTEGRALHEIGHT|LBS_NOTIFY,
        0,0,0,0,Handle(),reinterpret_cast<HMENU>(33520),GetAppInstance(),nullptr);
    m_pageRange=CreateWindowExW(WS_EX_CLIENTEDGE,WC_EDITW,L"",WS_CHILD|WS_TABSTOP|ES_AUTOHSCROLL,
        0,0,0,0,Handle(),reinterpret_cast<HMENU>(33521),GetAppInstance(),nullptr);
    if (!m_pageList || !m_pageRange) return false;
    for (auto window : {m_pageList,m_pageRange}) ::SendMessageW(window,WM_SETFONT,reinterpret_cast<WPARAM>(GetAppFont(window)),0);
    ::SendMessageW(m_pageRange,EM_SETLIMITTEXT,1024,0);
    ::SendMessageW(m_pageRange,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Example: 1-3, 5, 8-10"));
    CreatePdfSettings();
    m_navigation[1].EnableWindow(false);
    m_navigation[3].EnableWindow(false);
    if (!m_copyPreview.CreateEx(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"Destination preview", WS_CHILD | WS_TABSTOP | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, CRect(), this, 33190)) return false;
    if (!m_copySourcePreview.CreateEx(WS_EX_CLIENTEDGE,WC_TREEVIEWW,L"Source preview",WS_CHILD|WS_TABSTOP|TVS_HASLINES|TVS_LINESATROOT|TVS_HASBUTTONS|TVS_SHOWSELALWAYS,CRect(),this,33193)) return false;
    for(size_t i=0;i<m_copyDepth.size();++i)
    {
        auto control=CreateWindowExW(0,WC_BUTTONW,i%2?L"+":L"−",WS_CHILD|WS_TABSTOP|BS_PUSHBUTTON,
            0,0,0,0,Handle(),reinterpret_cast<HMENU>(static_cast<INT_PTR>(33530+i)),GetAppInstance(),nullptr);
        if(!control) return false;
        m_copyDepth[i]=control;
        ::SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(GetAppFont(control)),0);
    }
    if (!m_beforeTree.CreateEx(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"Before sampling", WS_CHILD | WS_TABSTOP | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, CRect(), this, 33191)) return false;
    if (!m_afterTree.CreateEx(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"After sampling", WS_CHILD | WS_TABSTOP | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, CRect(), this, 33192)) return false;
    m_scanButton.active = true;
    m_copyButton.active = true;
    if (!m_watcherFilter.Create(WS_CHILD | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, CRect(), this, ID_WATCHER_FILTER))
        return false;
    m_watcherFilter.SendNativeMessage(EM_SETCUEBANNER, true, Localization::Lookup(IDS_WATCHER_FILTER).c_str());
    return m_scanButton.Create(L"Scan", style, CRect(), this, ScanButton) &&
        m_exportButton.Create(L"Export", style | WS_DISABLED, CRect(), this, ExportButton) &&
        m_extraButton.Create(L"Extra action", style & ~WS_VISIBLE, CRect(), this, ExtraButton) &&
        m_importButton.Create(L"Open saved scan", style & ~WS_VISIBLE, CRect(), this, ImportInventory) &&
        m_copyButton.Create(L"Start verified copy", style & ~WS_VISIBLE, CRect(), this, RunCopy) &&
        m_layoutButton.Create(L"View", style, CRect(), this, LayoutButton) &&
        m_folderOptions.Create(L"Folder actions", style, CRect(), this, FolderOptions) &&
        m_flattenButton.Create(L"Flatten folders: Off ▾", style, CRect(), this, FlattenFolders) &&
        m_fitGraph.Create(L"Fit graph", style, CRect(), this, FitGraph) &&
        m_advancedButton.Create(L"More  ▾", style, CRect(), this, ID_WORKSPACE_ADVANCED) &&
        m_quickButton.Create(L"Actions", style & ~WS_VISIBLE, CRect(), this, QuickActions) &&
        m_folderGraph.Create(nullptr, L"Folder map", WS_CHILD | WS_CLIPSIBLINGS,
            CRect(), this, 33019) &&
        m_explorer.Create(this, [this](CExplorerPane::Action action)
        {
            switch (action)
            {
                case CExplorerPane::Action::Export: ExportFilingList(); break;
                case CExplorerPane::Action::Transfer:
                case CExplorerPane::Action::Audit: break;
                case CExplorerPane::Action::Layout: UpdateLayout(); break;
                case CExplorerPane::Action::ScanLive:
                {
                    const auto path = m_explorer.LiveFolder();
                    if (!path.empty() && !CWinDirStatModel::Get()->IsScanRunning())
                    {
                        if (CWinDirStatModel::Get()->HasRootItem() && ShowMessageBox(Handle(), L"Replace the current inventory with a scan of this folder? Save any needed scan and selection first.", L"Scan live folder", MB_YESNO | MB_ICONQUESTION) != IDYES) break;
                        CWinDirStatModel::Get()->StartScan(path);
                    }
                    break;
                }
            }
        });
}

bool CMainFrame::ShowsExplorer() const
{
    return m_workspacePage == Explorer;
}

void CMainFrame::LayoutClient(const CRect& client)
{
    if (!m_explorer.Handle()) return CFrameWnd::LayoutClient(client);
    m_workspace = client;
    const int pad = ScaleForDpi(20), gap = ScaleForDpi(8), row = ScaleForDpi(32);
    const int x = client.left + pad, top = client.top, right = int(client.right) - pad;
    const int available = std::max(1, right - x);
    constexpr UINT position = SWP_NOZORDER | SWP_NOACTIVATE;
    const auto put = [&](CWorkspaceButton& button, int px, int py, int w, bool show)
    {
        button.SetWindowPos(nullptr, px, py, std::max(1, w), row, position);
        button.ShowWindow(show ? SW_SHOWNA : SW_HIDE);
    };
    const bool scan = m_workspacePage == Analyzer, files = ShowsExplorer();
    const bool photos = m_workspacePage == Audit, copy = m_workspacePage == Transfer;
    const auto* model = CWinDirStatModel::Get();
    const bool ready = model && model->IsScanSettled();
    const bool drive = m_workspacePage >= Analyzer && m_workspacePage <= Start;
    const bool home = m_workspacePage == Home;
    const int homeWidth=ScaleForDpi(85);
    const int tab = std::max(1, std::min(ScaleForDpi(116), (available - homeWidth - 5 * gap) / 5));
    put(m_homeButton,x,top+gap,homeWidth,!home);
    constexpr std::array order{4,0,1,2,3};
    for (int i = 0; i < 5; ++i) put(m_navigation[order[i]], x+homeWidth+gap+i*(tab+gap), top+gap,tab,drive);
    const bool pages=m_workspacePage==PdfPages;
    put(m_navigation[5],x+homeWidth+gap,top+gap,ScaleForDpi(116),m_workspacePage==Pdf || pages);
    put(m_navigation[6],x+homeWidth+2*gap+ScaleForDpi(116),top+gap,ScaleForDpi(148),m_workspacePage==Pdf || pages);
    const int columns=available>=ScaleForDpi(660)?3:2;
    const int tileW=std::max(1,std::min(ScaleForDpi(340),(available-(columns-1)*gap)/columns));
    const int rows=(static_cast<int>(m_moduleTiles.size())+columns-1)/columns;
    const int tileH=std::max(1,std::min(ScaleForDpi(168),(client.Height()-ScaleForDpi(120)-(rows-1)*gap)/rows));
    const int tileX=x+(available-columns*tileW-(columns-1)*gap)/2;
    for(int i=0;i<static_cast<int>(m_moduleTiles.size());++i)
    {
        auto& tile=m_moduleTiles[i];
        tile.SetWindowPos(nullptr,tileX+(i%columns)*(tileW+gap),top+ScaleForDpi(100)+(i/columns)*(tileH+gap),tileW,tileH,position);
        tile.ShowWindow(home?SW_SHOWNA:SW_HIDE);
    }
    LayoutPdfSettings(right-std::min(ScaleForDpi(330),available/2),top+ScaleForDpi(128),std::min(ScaleForDpi(330),available/2),m_workspacePage==Pdf);
    m_pdfZoomButton.ShowWindow(SW_HIDE); m_pdfOpenButton.ShowWindow(SW_HIDE); m_pdfSaveButton.ShowWindow(SW_HIDE);
    ::ShowWindow(m_pdfScrollBar,SW_HIDE);
    const int y = top + ScaleForDpi(112);
    const int w = std::min(ScaleForDpi(165), (available - 3 * gap) / 4);
    for (auto* button : {&m_layoutButton, &m_flattenButton, &m_fitGraph, &m_advancedButton,
        &m_scanButton, &m_importButton, &m_exportButton, &m_extraButton, &m_copyButton, &m_folderOptions, &m_quickButton})
        button->ShowWindow(SW_HIDE);
    if (scan)
    {
        const int width = std::min(ScaleForDpi(175),(available-3*gap)/4);
        const int buttons = top+ScaleForDpi(139);
        put(m_scanButton,x,buttons,width,true);
        put(m_importButton,x+width+gap,buttons,width,true);
        put(m_exportButton,x+2*(width+gap),buttons,width,ready);
        put(m_fitGraph,x+3*(width+gap),buttons,width,ready);
    }
    if (m_workspacePage == Start)
    {
        const int width = std::min(ScaleForDpi(185),(available-gap)/2);
        put(m_scanButton,x,top+ScaleForDpi(91),width,true);
        put(m_importButton,x+width+gap,top+ScaleForDpi(91),width,true);
    }
    if (m_workspacePage == Pdf)
    {
        const int side=std::min(ScaleForDpi(330),available/2), panel=right-side;
        put(m_scanButton,x,top+ScaleForDpi(91),ScaleForDpi(145),true);
        put(m_importButton,x,top+ScaleForDpi(128),ScaleForDpi(68),true);
        put(m_extraButton,x+ScaleForDpi(76),top+ScaleForDpi(128),ScaleForDpi(68),true);
        put(m_quickButton,x+ScaleForDpi(152),top+ScaleForDpi(128),std::max(1,std::min(ScaleForDpi(128),panel-x-ScaleForDpi(160))),true);
        const int footer=std::max(top+ScaleForDpi(310),int(client.bottom)-pad-row);
        const int previewRight=panel-ScaleForDpi(14),previewTop=top+ScaleForDpi(166);
        const int previewBottom=std::max(previewTop+ScaleForDpi(2),int(client.bottom)-pad-ScaleForDpi(78));
        ::SetWindowPos(m_pdfScrollBar,nullptr,previewRight-ScaleForDpi(15),previewTop,ScaleForDpi(15),
            previewBottom-previewTop,SWP_NOACTIVATE|SWP_NOZORDER|(!m_pdfPreview.empty()?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
        const int buttonWidth=(side-gap)/2;
        put(m_copyButton,panel,footer,buttonWidth,true);
        put(m_pdfSaveButton,panel+buttonWidth+gap,footer,side-buttonWidth-gap,true);
        put(m_pdfZoomButton,x,footer,ScaleForDpi(86),true);
        put(m_pdfOpenButton,x+ScaleForDpi(94),footer,ScaleForDpi(90),true);
    }
    ::ShowWindow(m_pageList,pages?SW_SHOWNA:SW_HIDE);
    ::ShowWindow(m_pageRange,pages && m_pageInputs.size()==1?SW_SHOWNA:SW_HIDE);
    if (pages)
    {
        const int side=std::min(ScaleForDpi(185),available/3);
        const int listWidth=available-side-2*gap;
        const int first=top+ScaleForDpi(136), foot=int(client.bottom)-pad-row;
        const int actions=right-side;
        ::SetWindowPos(m_pageList,nullptr,x,first,listWidth,std::max(1,foot-first-2*gap),position);
        ::SetWindowPos(m_pageRange,nullptr,x+ScaleForDpi(66),foot,listWidth-ScaleForDpi(66),row,position);
        put(m_scanButton,actions,first,side,true);
        put(m_importButton,actions,first+row+2*gap,side,true);
        put(m_extraButton,actions,first+2*row+3*gap,side,true);
        put(m_layoutButton,actions,first+3*row+5*gap,side,true);
        put(m_quickButton,actions,first+4*row+6*gap,side,true);
        put(m_copyButton,actions,foot,side,true);
    }
    if (m_workspacePage == Downloads)
        put(m_extraButton,x,top+ScaleForDpi(139),std::min(ScaleForDpi(230),available),true);
    if (photos)
    {
        put(m_layoutButton, x, y, w, true);
        put(m_quickButton, x + (w + gap), y, w, true);
        put(m_exportButton, x + 2 * (w + gap), y, w, true);
        put(m_folderOptions, x + 3 * (w + gap), y, w, true);
    }
    if (files) put(m_importButton, right - ScaleForDpi(135), top + ScaleForDpi(65), ScaleForDpi(135), true);
    const int half = (available-gap)/2, treeTop = top + ScaleForDpi(254);
    const auto treeFlags = position | (photos && m_comparePhotos ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
    const int height = std::max(1,int(client.bottom)-treeTop-pad);
    m_beforeTree.SetWindowPos(nullptr,x,treeTop,half,height,treeFlags);
    m_afterTree.SetWindowPos(nullptr,x+half+gap,treeTop,half,height,treeFlags);
    const int col = (available - 2 * gap) / 3;
    if (copy)
    {
        put(m_exportButton, x, top + ScaleForDpi(145), col, true);
        put(m_extraButton, x + col + gap, top + ScaleForDpi(145), col, true);
        put(m_importButton, x + 2*(col + gap), top + ScaleForDpi(145), col, true);
        put(m_scanButton, right - col, top + ScaleForDpi(52), col, m_copyPreviewReady && !m_sourceFromList);
        put(m_fitGraph,x,top+ScaleForDpi(187),col,true);
        put(m_layoutButton,x+col+gap,top+ScaleForDpi(187),col,true);
        put(m_flattenButton,x+2*(col+gap),top+ScaleForDpi(187),col,true);
        put(m_copyButton,right-col,int(client.bottom)-pad-row,col,true);
    }
    const int paneWidth=(available-gap)/2, paneTop=top+ScaleForDpi(286);
    const int paneHeight=std::max(1,int(client.bottom)-pad-row-gap-paneTop);
    const auto copyFlags=position|(copy?SWP_SHOWWINDOW:SWP_HIDEWINDOW);
    m_copySourcePreview.SetWindowPos(nullptr,x,paneTop,paneWidth,paneHeight,copyFlags);
    m_copyPreview.SetWindowPos(nullptr,x+paneWidth+gap,paneTop,paneWidth,paneHeight,copyFlags);
    for(size_t i=0;i<m_copyDepth.size();++i)
        ::SetWindowPos(m_copyDepth[i],nullptr,x+static_cast<int>(i/2)*(paneWidth+gap)+paneWidth-ScaleForDpi(i%2?28:58),
            top+ScaleForDpi(247),ScaleForDpi(26),ScaleForDpi(24),copyFlags);
    m_splitter.ShowWindow(SW_HIDE);
    m_watcherFilter.ShowWindow(SW_HIDE);
    const int body = files ? y : y + row + gap + ScaleForDpi(27);
    m_explorer.Activate(files);
    m_explorer.SetWindowPos(nullptr, x, body, available, std::max(1, int(client.bottom) - body - pad),
        position | (files ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    const int graphTop = top + ScaleForDpi(scan ? 187 : 155);
    m_folderGraph.SetWindowPos(nullptr, x, graphTop, available, std::max(1, int(client.bottom) - graphTop - pad),
        position | ((scan && ready) || (photos && !m_comparePhotos) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    Invalidate(false);
}

void CMainFrame::SelectWorkspace(UINT page)
{
    if ((page == Explorer || page == Audit) && !CWinDirStatModel::Get()->IsScanSettled()) return;
    if (page == Audit && m_workspacePage != Audit)
    {
        auto* folder = CWinDirStatModel::Get()->GetRootItem();
        m_folderGraph.SetScope(folder);
        m_folderGraph.SetAuditSelectionOnly(false);
    }
    if (page == Transfer && m_filingList.empty())
    {
        m_filingList = COptions::LastFilingList.Obj();
        m_transferSource = COptions::LastFilingRoot.Obj();
    }
    if (page == Transfer && m_transferTarget.empty())
    {
        m_transferTarget = COptions::LastTransferDestination.Obj();
    }
    m_workspacePage = page;
    if (page == Pdf) m_pdfEngineAvailable = DriveToolkit::PdfTools::Available(DriveToolkit::PdfTools::GhostscriptPath());
    if (page == Transfer) RefreshCopyPreview();
    m_folderGraph.SetExplorerInteractions(page == Explorer);
    m_folderGraph.SetAnalysis(page == Analyzer);
    m_comparePhotos = false;
    m_folderGraph.SetPhotoMode(page == Audit);
    m_explorerDetails = false;
    for (size_t i = 0; i < Workspaces.size(); ++i)
    {
        m_navigation[i].active = Workspaces[i].id == page;
        m_navigation[i].Invalidate(false);
    }
    if (ShowsExplorer()) m_fileTabbedView->SetActiveTab(FileTab::Tree);
    ApplyPaneVisibility();
    RefreshWorkspace();
    UpdateLayout();
}

void CMainFrame::ShowQuickActions()
{
    const auto* model = CWinDirStatModel::Get();
    const bool ready = model && model->IsScanSettled();
    const bool running = model && model->IsScanRunning();
    if (m_workspacePage == Audit)
    {
        if (ready) ExportPhotoFilingList(true);
        else if (!running)
        {
            if (const auto folder = CDialog::PickFolder(this))
                if (CWinDirStatModel::Get()->StartScan(*folder)) SelectWorkspace(Audit);
        }
        return;
    }
    auto menu = CMenu::CreatePopup();
    const UINT enabled = ready ? MF_STRING : MF_STRING | MF_GRAYED;
    if (m_workspacePage == Transfer)
    {
        const auto history = COptions::LastTransferHistory.Obj();
        const auto jobs = COptions::RecentTransferJobs.Obj();
        menu.Append(history.empty() ? MF_STRING | MF_GRAYED : MF_STRING, 1, L"Resume last saved job…");
        menu.Append(m_transferSource.empty() || m_transferTarget.empty() ? MF_STRING | MF_GRAYED : MF_STRING, 5, L"Open another saved job…");
        menu.Append(m_filingList.empty() || m_transferSource.empty() || m_transferTarget.empty() ?
            MF_STRING | MF_GRAYED : MF_STRING, 2, L"Verify backup…");
        menu.Append(MF_STRING, 3, L"Open transfer log");
        menu.Append(m_transferTarget.empty() ? MF_STRING | MF_GRAYED : MF_STRING, 4, L"Open destination folder");
        if (!jobs.empty()) menu.Append(MF_SEPARATOR);
        for (size_t i = 0; i + 3 < jobs.size() && i < 60; i += 4)
            menu.Append(MF_STRING, 100 + i, jobs[i + 3] + L" · " + std::filesystem::path(jobs[i]).filename().wstring());
        const auto anchor = m_quickButton.GetWindowRect();
        const auto command = menu.ShowPopup(TPM_RETURNCMD | TPM_RIGHTALIGN, POINT{anchor.right, anchor.bottom}, this);
        if (command == 1 && !history.empty())
        {
            if (m_transferSource.empty() || m_transferTarget.empty())
                ShowMessageBox(Handle(), L"Choose the original source and destination first.", L"Resume copy", MB_OK | MB_ICONINFORMATION);
            else {auto job=std::filesystem::path(history).parent_path();if(job.filename()==L".DriveToolkit-state")job=job.parent_path();RunTransfer(false,job.wstring());}
        }
        else if (command >= 100 && command - 100 + 3 < jobs.size() && (command - 100) % 4 == 0)
        {
            const size_t index = command - 100;
            const auto answer = ShowMessageBox(Handle(), L"Source: " + jobs[index + 1] + L"\nDestination: " + jobs[index + 2] +
                L"\nJob: " + jobs[index] + L"\n" + jobs[index + 3] + L"\n\nResume or recheck this saved job?", L"Saved transfer job", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (answer == IDYES)
            {
                m_transferSource = jobs[index + 1]; m_transferTarget = jobs[index + 2];
                RefreshWorkspace(); RunTransfer(false, jobs[index]);
            }
            else if (answer == IDNO)
                ShellExecuteW(Handle(), L"open", jobs[index].c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (command == 5)
        {
            if (const auto job = CDialog::PickFolder(this, m_transferTarget)) RunTransfer(false, *job);
        }
        else if (command == 2) RunTransfer(true);
        else if (command == 3 || command == 4)
        {
            const auto path = command == 3 ? GetAppFileName(L"log") : m_transferTarget;
            const auto opened = reinterpret_cast<INT_PTR>(ShellExecuteW(Handle(), L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
            if (opened <= 32) ShowMessageBox(Handle(), L"The selected location could not be opened.", L"Transfer", MB_OK | MB_ICONWARNING);
        }
        return;
    }
    // Analyze and Explore already provide scan/open/browse through their main controls.
    menu.Append(enabled, 12, L"Export inventory for AI review…");
    menu.Append(enabled, 13, L"Export AI selection template…");
    menu.Append(enabled, 14, L"Import AI-selected files…");
    menu.Append(enabled, 15, L"Export detailed review reports…");
    menu.Append(MF_STRING, 16, L"Copy AI review instructions");
    const auto anchor = m_quickButton.GetWindowRect();
    const auto command = menu.ShowPopup(TPM_RETURNCMD | TPM_RIGHTALIGN, POINT{anchor.right, anchor.bottom}, this);
    if (command == 17)
    {
        SelectWorkspace(Explorer);
        m_explorer.BrowseLive();
    }
    else if (command == 10 || command == 11 || command == 12)
    {
        SelectWorkspace(Analyzer);
        SendMessage(WM_COMMAND, command == 10 ? ID_FILE_SELECT : command == 11 ? ID_LOAD_RESULTS : ID_SAVE_RESULTS, 0);
    }
    else if (command == 13) RunRetirementAssistant(RetirementAction::ExportTemplate);
    else if (command == 14) RunRetirementAssistant(RetirementAction::ImportSelection);
    else if (command == 15) RunRetirementAssistant(RetirementAction::ExportReports);
    else if (command == 16)
    {
        constexpr wchar_t prompt[] = L"Review this inventory for files worth keeping. Return a DriveToolkit Recovery Selection v1 UTF-8 TSV. Keep the template header, root line and footer unchanged. Use exact relative file paths from the scan, one F row per file. Do not invent paths. List uncertain choices separately.";
        if (!OpenClipboard(Handle())) return;
        if (EmptyClipboard())
        {
            if (const auto memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(prompt)))
            {
                if (auto* data = GlobalLock(memory))
                {
                    std::memcpy(data, prompt, sizeof(prompt));
                    GlobalUnlock(memory);
                    if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
                }
                else GlobalFree(memory);
            }
        }
        CloseClipboard();
    }
}

void CMainFrame::ShowAdvancedMenu()
{
    auto resource = CMenu::LoadResource(IDR_WORKSPACE_ADVANCED);
    const auto menu = resource.GetSubMenu(0);
    if (menu == nullptr) return;
    constexpr UINT exportReview = 33401, importReview = 33402, chooseRules = 33403, clearRules = 33404, backupStatus = 33406, compactNav = 33407;
    Localization::UpdateMenu(menu);
    const auto update = [this](this const auto& walk, MenuRef node) -> void
    {
        UpdateMenuCommands(node);
        for (int i = 0; i < node.GetItemCount(); ++i)
            if (const auto submenu = node.GetSubMenu(i); submenu != nullptr) walk(submenu);
    };
    update(menu);
    const UINT enabled = CWinDirStatModel::Get()->IsScanSettled() ? MF_STRING : MF_STRING | MF_GRAYED;
    menu.Append(MF_SEPARATOR, 0, nullptr);
    if ((m_workspacePage != Analyzer && m_workspacePage != Explorer) || !::IsWindowVisible(m_quickButton.Handle()))
    {
        menu.Append(enabled, ID_TOOLKIT_RECOVERY_TEMPLATE, L"Export recovery selection template…");
        menu.Append(enabled, importReview, L"Import recovery selection…");
        menu.Append(enabled, exportReview, L"AI review · Export detailed reports…");
    }
    menu.Append(MF_STRING, chooseRules, L"AI review · Choose classification rules…");
    if (!COptions::ReviewRulesPath.Obj().empty()) menu.Append(MF_STRING, clearRules, L"AI review · Use built-in rules");
    menu.Append(enabled, ID_TOOLKIT_COMPARE_SNAPSHOT, L"Compare with a saved snapshot…");
    menu.Append(enabled, backupStatus, L"Explorer · Load backup status report…");
    // Navigation is always compact; no separate layout setting is necessary.
    const auto anchor = m_advancedButton.GetWindowRect();
    const auto command = menu.ShowPopup(TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON,
        POINT{ anchor.right, anchor.bottom }, this);
    if (command == backupStatus)
    {
        const auto report = CDialog::PickFile(CDialog::FilePickerMode::Open, L"Backup reports (*.csv)|*.csv||", this);
        if (report) LoadExplorerBackupStatus(*report);
        return;
    }
    if (command == chooseRules || command == clearRules)
    {
        if (command == clearRules) COptions::ReviewRulesPath = std::wstring{};
        else
        {
            const auto rules = CDialog::PickFile(CDialog::FilePickerMode::Open,
                L"Recovery rules (*.tsv;*.txt)|*.tsv;*.txt||", this);
            if (!rules) return;
            COptions::ReviewRulesPath = *rules;
        }
        COptions::ReviewRulesPath.WritePersistedProperty();
        return;
    }
    if (command == exportReview || command == importReview)
    {
        RunRetirementAssistant(command == importReview ? RetirementAction::ImportSelection : RetirementAction::ExportReports);
        return;
    }
    if (command == ID_FILE_SELECT || command == ID_LOAD_RESULTS || command == ID_REFRESH_ALL)
        SelectWorkspace(Analyzer);
    else if (command == ID_TOOLKIT_INVENTORY) SelectWorkspace(Analyzer);
    if (command != 0) SendMessage(WM_COMMAND, command, 0);
}

void CMainFrame::OpenWorkspaceSearch()
{
    if (!ShowsExplorer() || m_explorerDetails) SelectWorkspace(Explorer);
    m_explorer.FocusSearch();
}

bool CMainFrame::ShowsFolderGraph() const
{
    return m_workspacePage == Audit || (ShowsExplorer() && !m_explorerDetails && m_explorer.IsGraph());
}

void CMainFrame::ShowAnalyzerLayout()
{
    auto menu = CMenu::CreatePopup();
    constexpr UINT categoryMap = 1, treeMap = 2, flame = 3, sunburst = 4, arrangement = 5;
    const auto* model = CWinDirStatModel::Get();
    const bool categories = m_visualizationPane->ShowsStorageCategories();
    const bool ready = !model->IsScanRunning();
    const UINT enabled = ready ? MF_STRING : MF_STRING | MF_GRAYED;
    menu.Append(enabled | (categories ? MF_CHECKED : 0), categoryMap, L"Category map");
    menu.Append(enabled | (!categories && GetGraphPaneType() == GraphPane::TreeMap ? MF_CHECKED : 0), treeMap, L"File treemap");
    menu.Append(enabled | (!categories && GetGraphPaneType() == GraphPane::FlameGraph ? MF_CHECKED : 0), flame, L"Flame graph");
    menu.Append(enabled | (!categories && GetGraphPaneType() == GraphPane::Sunburst ? MF_CHECKED : 0), sunburst, L"Sunburst");
    menu.Append(MF_SEPARATOR, 0, nullptr);
    menu.Append(enabled, arrangement, L"Pane arrangement…");
    const auto anchor = m_layoutButton.GetWindowRect();
    switch (menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, POINT{ anchor.left, anchor.bottom }, this))
    {
        case categoryMap:
            m_visualizationPane->ShowStorageCategories(true);
            ShowVisualization(true);
            ApplyPaneVisibility();
            break;
        case treeMap: SelectGraphPane(GraphPane::TreeMap); break;
        case flame: SelectGraphPane(GraphPane::FlameGraph); break;
        case sunburst: SelectGraphPane(GraphPane::Sunburst); break;
        case arrangement: m_layoutPopup.ShowAtButton(anchor); break;
    }
    RefreshWorkspace();
}

void CMainFrame::ShowFolderOptions()
{
    auto menu = CMenu::CreatePopup();
    menu.Append(MF_STRING, 1, L"Choose sample folder…");
    menu.Append(MF_STRING | (m_photoKeepCompanions ? MF_CHECKED : 0), 2, L"Keep files from the same photo together");
    menu.Append(MF_STRING | (m_photoKeepSingletons ? MF_CHECKED : 0), 3, L"Always include folders with one photo");
    menu.Append(MF_SEPARATOR);
    menu.Append(MF_STRING | (m_photoPattern.empty() && m_flattenDepth < 0 ? MF_CHECKED : 0), 8, L"Keep original folders in filing list");
    menu.Append(MF_STRING | (m_photoPattern.empty() && m_flattenDepth == 0 ? MF_CHECKED : 0), 21, L"Flatten into one folder in filing list");
    menu.Append(MF_STRING | (m_photoPattern.empty() && m_flattenDepth > 0 ? MF_CHECKED : 0), 9, L"Keep a number of folder layers…");
    menu.Append(MF_STRING | (!m_photoPattern.empty() ? MF_CHECKED : 0), 22, L"Custom folders by year or month…");
    const auto anchor = m_folderOptions.GetWindowRect();
    const auto action = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, POINT{ anchor.left, anchor.bottom }, this);
    switch (action)
    {
        case 0: return;
        case 1:
        {
            const auto* root = CWinDirStatModel::Get()->GetRootItem();
            const CItem* scope = m_folderGraph.Scope();
            if (!scope) scope = root;
            while (scope)
            {
                auto folders = CMenu::CreatePopup();
                const bool valid = DriveToolkit::IsFilingListPath(scope->GetPath()) && !scope->IsTypeOrFlag(IT_MYCOMPUTER);
                folders.Append(valid ? MF_STRING : MF_GRAYED, 1, L"Use this folder: " + scope->GetPath());
                if (scope != root) folders.Append(MF_STRING, 2, L"Go to parent");
                std::vector<const CItem*> children;
                for (const auto* child : scope->GetChildren())
                    if (child->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE) &&
                        !(child->GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT))
                    {
                        children.push_back(child);
                        folders.Append(MF_STRING, children.size() + 2, child->GetName());
                    }
                const auto choice = folders.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left, anchor.bottom}, this);
                if (choice == 1 && valid)
                {
                    m_folderGraph.SetScope(scope);
                    m_folderGraph.SetAuditSelectionOnly(false);
                    break;
                }
                if (choice == 2) scope = scope->GetParent();
                else if (choice >= 3 && choice - 3 < children.size()) scope = children[choice - 3];
                else return;
            }
            break;
        }
        case 2: m_photoKeepCompanions = !m_photoKeepCompanions; break;
        case 3: m_photoKeepSingletons = !m_photoKeepSingletons; break;
        case 21: m_photoPattern.clear(); m_flattenDepth = 0; break;
        case 22:
        {
            PhotoPatternDialog dialog(this, m_photoPattern.empty() ? L"{year}/{month}" : m_photoPattern);
            if (dialog.ShowModal() == IDOK) m_photoPattern = dialog.pattern;
            break;
        }
        case 8: m_photoPattern.clear(); m_flattenDepth = -1; break;
        case 9:
        {
            NumberOptionDialog dialog(this, L"Photo copy layout", L"Folder layers to keep (0 for a flat folder)",
                static_cast<UINT>(std::max(0, m_flattenDepth)), 0, 32767);
            if (dialog.ShowModal() == IDOK) { m_photoPattern.clear(); m_flattenDepth = static_cast<int>(dialog.value); }
            break;
        }
    }
    m_comparePhotos = false;
    RefreshWorkspace();
    UpdateLayout();
}

namespace
{
std::wstring TimestampedPath(const std::wstring& destination, std::wstring_view prefix, std::wstring_view suffix)
{
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    return (std::filesystem::path(destination) /
        std::format(L"{}{:04}{:02}{:02}_{:02}{:02}{:02}_{:03}Z{}",
        prefix, utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds, suffix)).wstring();
}
}

void CMainFrame::RememberFilingList(const std::wstring& root, const std::wstring& path)
{
    m_transferSource = root;
    m_filingList = path;
    m_randomPercent = 0;
    COptions::LastFilingRoot = root;
    COptions::LastFilingList = path;
    COptions::LastFilingRoot.WritePersistedProperty();
    COptions::LastFilingList.WritePersistedProperty();
}

namespace
{
const CItem* CommonScannedSource(const std::vector<CItem*>& selection)
{
    const CItem* common = nullptr;
    for (const auto* item : selection)
    {
        while (item->GetParent() && !item->GetParent()->IsTypeOrFlag(IT_MYCOMPUTER))
            item = item->GetParent();
        if (item->IsTypeOrFlag(IT_MYCOMPUTER) || (common && common != item)) return nullptr;
        common = item;
    }
    return common;
}
}

void CMainFrame::SendExplorerSelectionToAudit()
{
    const auto selected = m_folderGraph.Selection();
    const auto* source = CommonScannedSource(selected);
    if (!source || !DriveToolkit::IsFilingListPath(source->GetPath()))
    {
        ShowMessageBox(Handle(), L"Tick files or folders within one scanned source to send them to Audit.",
            L"Send to Audit", MB_OK | MB_ICONINFORMATION);
        return;
    }
    SelectWorkspace(Audit);
    m_folderGraph.SetScope(source);
    m_folderGraph.SetAuditSelectionOnly(true);
    RefreshWorkspace();
    UpdateLayout();
}

void CMainFrame::ExportFilingList(bool transfer)
{
    auto selected = m_folderGraph.Selection(); // Never export ordinary row highlights.
    if (selected.empty())
    {
        ShowMessageBox(Handle(), L"Tick the checkboxes beside files or folders. Highlighted rows alone are not exported.",
            L"Export filing list", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const auto* scope = CommonScannedSource(selected);
    if (!scope || !DriveToolkit::IsFilingListPath(scope->GetPath()))
    {
        ShowMessageBox(Handle(), L"Select files from one scanned drive or folder at a time.",
            L"Export filing list", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const auto root = scope->GetPath();
    const auto previousList = std::filesystem::path(COptions::LastFilingList.Obj());
    std::wstring path;
    if (transfer)
    {
        // A copy action should not require a separate user-facing file-list export.
        const auto local = std::filesystem::path(GetAppFileName(L"log")).parent_path() / L"DriveToolkit-Selections";
        std::error_code failure;
        std::filesystem::create_directories(local, failure);
        if (failure)
        {
            ShowMessageBox(Handle(), L"Could not prepare the local selection list. Use Selection → Export selected file list to choose another location.",
                L"Copy selection", MB_OK | MB_ICONERROR);
            return;
        }
        path = TimestampedPath(local.wstring(), L"Selection_", L".tsv");
    }
    else
    {
        const auto destination = CDialog::PickFolder(this, previousList.parent_path().wstring());
        if (!destination) return;
        path = TimestampedPath(*destination, L"Filing_List_", L".tsv");
    }
    auto status = DriveToolkit::ReportResult::Cancelled;
    std::wstring error;
    CProgressDlg(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try { status = DriveToolkit::ExportFilingList(std::move(selected), root, path, progress, CWinDirStatModel::Get()->IsLoadedInventory()); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    }).ShowModal();
    if (!error.empty()) ShowMessageBox(Handle(), error, L"Filing list failed", MB_OK | MB_ICONERROR);
    else if (status != DriveToolkit::ReportResult::Cancelled)
    {
        if (transfer && status == DriveToolkit::ReportResult::Partial &&
            ShowMessageBox(Handle(), L"Some entries could not be included. Continue to Copy with the available selection?", L"Incomplete selection", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        RememberFilingList(root, path);
        if (transfer)
        {
            SelectWorkspace(Transfer);
            return;
        }
        if (status == DriveToolkit::ReportResult::Partial)
            ShowMessageBox(Handle(),path + L"\n\nSome entries were excluded. Review the scan before relying on this list.",
                L"Incomplete filing list",MB_OK | MB_ICONWARNING);
        else
        {
            m_savedListStatus = L"Saved " + std::filesystem::path(path).filename().wstring();
            m_savedListUntil = GetTickCount64() + 10000;
            UpdatePaneText();
        }
    }
}

void CMainFrame::RunRetirementAssistant(RetirementAction action)
{
    const auto* model = CWinDirStatModel::Get();
    if (!model->IsScanSettled()) return;
    const auto* root = ShowsExplorer() && !m_explorerDetails ? m_explorer.Folder() : m_folderGraph.Scope();
    if (!root || !root->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY) || !DriveToolkit::IsFilingListPath(root->GetPath()))
    {
        ShowMessageBox(Handle(), L"Open a saved inventory or scan a filesystem folder. For several scanned drives, "
            L"focus one folder in Explorer first.", L"PC Retirement", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const auto scope = root->GetPath();
    std::wstring error;
    if (action == RetirementAction::ExportTemplate)
    {
        const auto lastList = std::filesystem::path(COptions::LastFilingList.Obj());
        const auto folder = CDialog::PickFolder(this, lastList.parent_path().wstring());
        if (!folder) return;
        const auto output = TimestampedPath(*folder, L"Recovery_Selection_Template_", L".tsv");
        CProgressDlg(0, CProgressDlg::Flags::None, this, [&](auto*)
        {
            try { DriveToolkit::ExportRecoveryTemplate(scope, output); }
            catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
        }).ShowModal();
        if (!error.empty())
            ShowMessageBox(Handle(), error, L"Recovery template failed", MB_OK | MB_ICONERROR);
        else
            ShowMessageBox(Handle(), output + L"\n\nSend this template with your saved inventory. Add the selected relative file paths before importing it here.",
                L"Recovery template saved", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (action == RetirementAction::ExportReports)
    {
        const auto prompt = std::format(L"Inventory folder\n{}\n\nExport a review package with file and folder paths. "
            L"The package contains suggestions based on inventory metadata. Review it before sharing.", scope);
        if (ShowMessageBox(Handle(), prompt, L"Export AI Review Package", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return;
        const auto destination = CDialog::PickFolder(this);
        if (!destination) return;
        const auto path = TimestampedPath(*destination, L"AI-Review-", L"");
        auto status = DriveToolkit::ReportResult::Cancelled;
        CProgressDlg(root->GetItemsCount() + 1, CProgressDlg::Flags::None, this, [&](auto* progress)
        {
            try { status = DriveToolkit::ExportInventory(*root, path, {.aiReview = true}, progress); }
            catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
        }).ShowModal();
        if (!error.empty())
            ShowMessageBox(Handle(), error, L"AI Review Package failed", MB_OK | MB_ICONERROR);
        else if (status == DriveToolkit::ReportResult::Cancelled)
            ShowMessageBox(Handle(), L"Export cancelled. Use the package only after it has a completed export manifest.",
                L"AI Review Package", MB_OK | MB_ICONINFORMATION);
        else
            ShowMessageBox(Handle(), path + L"\n\nStart with AI_Summary.md and the recovery selection template." +
                (status == DriveToolkit::ReportResult::Partial ? L"\nReview Scan_Errors.txt for gaps." : L""),
                L"AI Review Package saved", MB_OK | MB_ICONINFORMATION);
        return;
    }

    const auto selection = CDialog::PickFile(CDialog::FilePickerMode::Open,
        L"Recovery selections (*.tsv;*.txt)|*.tsv;*.txt||", this);
    if (!selection) return;
    DriveToolkit::RecoveryPreview preview;
    CProgressDlg scan(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try { preview = DriveToolkit::PreviewRecoverySelection(*root, *selection, progress); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    scan.ShowModal();
    if (scan.WasCancelled()) return;
    if (!error.empty())
    {
        ShowMessageBox(Handle(), error, L"Recovery selection rejected", MB_OK | MB_ICONERROR);
        return;
    }
    const auto review = std::format(L"Inventory folder\n{}\n\nMatched {} files ({} logical bytes)\n"
        L"Unmatched {}\nDuplicate rows {}\n\nLive metadata · {} unchanged · {} changed · {} missing · {} unavailable{}{}{}{}",
        scope, preview.matched.size(), preview.bytes, preview.unmatched, preview.duplicates,
        preview.live.unchanged, preview.live.changed, preview.live.missing, preview.live.unavailable,
        preview.matchedExamples.empty() ? L"" : L"\n\nMatched examples",
        preview.matchedExamples, preview.unmatchedExamples.empty() ? L"" : L"\n\nUnmatched examples",
        preview.unmatchedExamples);
    if (preview.matched.empty())
    {
        ShowMessageBox(Handle(), review, L"Recovery selection preview", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (ShowMessageBox(Handle(), review + L"\n\nSave the matched files as a filing list and open Transfer?",
        L"Recovery selection preview", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) return;
    const auto destination = CDialog::PickFolder(this);
    if (!destination) return;
    const auto path = TimestampedPath(*destination, L"Filing_List_", L".tsv");
    CProgressDlg save(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try { DriveToolkit::WriteRelativeFilingList(scope, path, preview.matched, [progress] { return progress->IsCancelled(); }); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    save.ShowModal();
    if (save.WasCancelled()) return;
    if (!error.empty())
    {
        ShowMessageBox(Handle(), error, L"Filing list failed", MB_OK | MB_ICONERROR);
        return;
    }
    RememberFilingList(scope, path);
    SelectWorkspace(Transfer);
}

bool CMainFrame::IsAuditReady() const
{
    const auto* model = CWinDirStatModel::Get();
    return model && model->IsScanSettled();
}

void CMainFrame::ChooseTransferMethod()
{
    auto menu = CMenu::CreatePopup();
    menu.Append(MF_STRING, 1, L"Copy all");
    menu.Append(MF_STRING, 2, L"Import a file list…");
    menu.Append(MF_STRING, 101, L"Random percentage…");
    if (!::IsWindowVisible(m_quickButton.Handle()))
        menu.Append(m_filingList.empty() || m_transferSource.empty() || m_transferTarget.empty() ?
            MF_STRING | MF_GRAYED : MF_STRING, 102, L"Verify backup and export report…");
    if (!::IsWindowVisible(m_quickButton.Handle()))
        menu.Append(m_transferSource.empty() || m_transferTarget.empty() ? MF_STRING | MF_GRAYED : MF_STRING,
            103, L"Resume a saved transfer job…");
    menu.Append(m_transferSource.empty() || m_filingList.empty() ? MF_STRING | MF_GRAYED : MF_STRING,
        104, L"Copy the file list to several destinations…");
    const auto bounds = m_exportButton.GetWindowRect();
    const auto method = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
        POINT{bounds.left, bounds.bottom}, this);
    if (!method) return;
    if (method == 102) { RunTransfer(true); return; }
    if (method == 104) { RunMultiDestinationTransfer(); return; }
    if (method == 103)
    {
        if (const auto job = CDialog::PickFolder(this, m_transferTarget)) RunTransfer(false, *job);
        return;
    }
    if (method == 2)
    {
        if (!ImportFilingLists()) return;
    }
    else
    {
        unsigned percentage = method >= 10 ? method : 0;
        if (method == 101)
        {
            NumberOptionDialog dialog(this, L"Random sampling", L"Approximate percentage of files to copy",
                m_randomPercent ? m_randomPercent : 20, 1, 100);
            if (dialog.ShowModal() != IDOK) return;
            percentage = dialog.value;
        }
        m_filingList.clear();
        m_randomPercent = percentage;
    }
    COptions::LastFilingRoot = m_transferSource;
    COptions::LastFilingList = m_filingList;
    COptions::LastFilingRoot.WritePersistedProperty();
    COptions::LastFilingList.WritePersistedProperty();
    RefreshWorkspace();
}

void CMainFrame::LoadExplorerBackupStatus(const std::wstring& report)
{
    DriveToolkit::BackupStatuses statuses;
    std::wstring error;
    CProgressDlg read(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try { statuses = DriveToolkit::ReadBackupStatuses(report, progress); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    read.ShowModal();
    if (read.WasCancelled()) return;
    if (!error.empty())
        ShowMessageBox(Handle(), error, L"Load backup status failed", MB_OK | MB_ICONERROR);
    else
    {
        SelectWorkspace(Explorer);
        m_explorer.SetBackupStatuses(std::move(statuses));
        ShowMessageBox(Handle(), L"Use the Backup column or the backup: filter to see the recorded results.",
            L"Backup status loaded", MB_OK | MB_ICONINFORMATION);
    }
}

void CMainFrame::RunSnapshotComparison()
{
    const auto* current = ShowsExplorer() && !m_explorerDetails ? m_explorer.Folder() : m_folderGraph.Scope();
    if (!current || !current->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY) || !DriveToolkit::IsFilingListPath(current->GetPath()))
    {
        ShowMessageBox(Handle(), L"Open or browse to one scanned filesystem folder first.", L"Compare snapshots",
            MB_OK | MB_ICONINFORMATION);
        return;
    }
    const auto baseline = CDialog::PickFile(CDialog::FilePickerMode::Open,
        L"DriveToolkit snapshots (*.tsv;*.txt)|*.tsv;*.txt||", this, nullptr, COptions::LastSnapshotBaseline.Obj());
    if (!baseline) return;
    if (_wcsicmp(std::filesystem::path(*baseline).extension().c_str(), L".tsv") != 0 &&
        _wcsicmp(std::filesystem::path(*baseline).extension().c_str(), L".txt") != 0)
    {
        ShowMessageBox(Handle(), L"Choose a DriveToolkit TSV snapshot with a completion record.", L"Compare snapshots", MB_OK);
        return;
    }
    const auto priorList = std::filesystem::path(COptions::LastFilingList.Obj());
    const auto folder = CDialog::PickFolder(this, priorList.parent_path().wstring());
    if (!folder) return;
    const auto output = TimestampedPath(*folder, L"Snapshot-Comparison-", L"");
    std::wstring error;
    bool complete = false;
    CProgressDlg(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try { complete = DriveToolkit::ExportSnapshotComparison(*current, *baseline, output, progress); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    }).ShowModal();
    if (!error.empty()) ShowMessageBox(Handle(), error, L"Snapshot comparison failed", MB_OK | MB_ICONERROR);
    else if (complete)
    {
        COptions::LastSnapshotBaseline = *baseline;
        COptions::LastSnapshotBaseline.WritePersistedProperty();
        ShowMessageBox(Handle(), output, L"Snapshot comparison saved", MB_OK | MB_ICONINFORMATION);
    }
}

void CMainFrame::OpenPhotoAudit()
{
    SelectWorkspace(Audit);
}

void CMainFrame::RunGeneralAudit()
{
    const auto* root = IsAuditReady() ? m_folderGraph.Scope() : nullptr;
    if (root && root->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        auto menu = CMenu::CreatePopup();
        std::vector<const CItem*> choices;
        for (const auto* child : root->GetChildren())
            if (child->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY) && DriveToolkit::IsFilingListPath(child->GetPath()))
            {
                choices.push_back(child);
                menu.Append(MF_STRING, choices.size(), child->GetPath());
            }
        if (!choices.empty())
        {
            const auto anchor = m_quickButton.GetWindowRect();
            const auto picked = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left, anchor.bottom}, this);
            if (!picked || picked > choices.size()) return;
            root = choices[picked - 1];
            m_folderGraph.SetScope(root);
        }
    }
    if (!root || !root->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY) || !DriveToolkit::IsFilingListPath(root->GetPath()))
    {
        ShowMessageBox(Handle(), L"Focus one scanned filesystem folder in Audit first.",
            L"General Audit", MB_OK | MB_ICONINFORMATION);
        return;
    }
    GeneralAuditDialog dialog(this);
    dialog.options = m_settings;
    dialog.population = root->GetFilesCount();
    dialog.extensions = m_extensions;
    dialog.editing = true;
    if (dialog.ShowModal() != IDOK) return;
    m_settings = dialog.options;
    m_extensions = dialog.extensions;
    m_auditConfigured = true;
    RefreshSample();
}

namespace
{
constexpr size_t AuditPreviewLimit = 1000;
constexpr std::uint64_t AuditAutomaticLimit = 20000;
}

void CMainFrame::CompareSample(std::vector<std::filesystem::path>& before, std::vector<std::filesystem::path>& after,
    uint64_t sourceBytes, uint64_t sampledBytes, std::optional<std::uint64_t> population, std::optional<std::uint64_t> selected)
{
    const auto beforeCount = population.value_or(before.size()), afterCount = selected.value_or(after.size());
    if (before.size() > AuditPreviewLimit) before.resize(AuditPreviewLimit);
    if (after.size() > AuditPreviewLimit) after.resize(AuditPreviewLimit);
    const auto label = [](const wchar_t* title, std::uint64_t count, std::uint64_t bytes, size_t shown) {
        auto result = std::format(L"{}    {} {}   ·   {}",title,FormatCount(count),count == 1 ? L"file" : L"files",FormatBytes(bytes));
        if (count > shown) result += std::format(L"   ·   preview {}",FormatCount(shown));
        return result;
    };
    m_beforeLabel = label(L"Before",beforeCount,sourceBytes,before.size());
    m_afterLabel = label(L"After",afterCount,sampledBytes,after.size());
    // Only a bounded preview goes into the native tree controls. The full plan
    // and exact counts remain available for export, independent of this display.
    std::ranges::sort(before);
    std::ranges::sort(after);
    m_explorer.PopulatePreview(m_beforeTree.Handle(),before,L"No matching files");
    m_explorer.PopulatePreview(m_afterTree.Handle(),after,L"No files sampled");
    RefreshWorkspace();
    UpdateLayout();
}

void CMainFrame::RefreshSample(bool automatic)
{
    const auto* root = IsAuditReady() ? m_folderGraph.Scope() : nullptr;
    m_sample = {};
    std::vector<std::filesystem::path> before, after;
    uint64_t sourceBytes = 0, sampledBytes = 0;
    std::wstring error;
    if (root && root->IsTypeOrFlag(IT_DIRECTORY,IT_DRIVE) && DriveToolkit::IsFilingListPath(root->GetPath()))
    {
        if (!m_auditConfigured)
        {
            const bool large = root->GetFilesCount() > AuditAutomaticLimit;
            m_settings.method = large ? DriveToolkit::AuditMethod::RandomCount : DriveToolkit::AuditMethod::RandomPercentage;
            m_settings.amount = large ? 1000 : 20;
        }
        if (automatic && root->GetFilesCount() > AuditAutomaticLimit)
        {
            m_beforeLabel = std::format(L"Inventory    {} files · {}",FormatCount(root->GetFilesCount()),FormatBytes(root->GetSizeLogical()));
            m_afterLabel = L"Choose Sampling… to preview a sample";
            m_explorer.PopulatePreview(m_beforeTree.Handle(),before,L"Large inventory — preview on request");
            m_explorer.PopulatePreview(m_afterTree.Handle(),after,L"No sample yet");
            RefreshWorkspace();
            UpdateLayout();
            return;
        }
        CProgressDlg preview(root->GetFilesCount(), CProgressDlg::Flags::None, this, [&](auto* progress)
        {
            try
            {
                m_sample = DriveToolkit::PlanGeneralAudit(*root, m_settings,
                    [this,progress](const CItem& item) {
                        progress->Increment();
                        return m_folderGraph.IncludesInAudit(item) &&
                            (m_extensions.empty() || std::ranges::contains(m_extensions,item.GetExtension()));
                    }, progress);
                // Gather only preview paths on the worker while computing complete totals.
                progress->SetWorkProgress(L"Preparing preview",0,m_sample.population);
                for (const auto& group : m_sample.groups)
                {
                    for (const auto& file : group.second)
                    {
                        if (progress->IsCancelled()) return;
                        progress->Increment();
                        if (before.size() < AuditPreviewLimit) before.emplace_back(file.relative);
                        sourceBytes += file.bytes;
                        if (file.selected)
                        {
                            if (after.size() < AuditPreviewLimit) after.emplace_back(file.relative);
                            sampledBytes += file.bytes;
                        }
                    }
                }
            }
            catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
        });
        preview.ShowModal();
        if (preview.WasCancelled() || !error.empty())
        {
            m_sample = {};
            before.clear();
            after.clear();
            sourceBytes = sampledBytes = 0;
        }
        if (!error.empty()) ShowMessageBox(Handle(),error,L"Sampling failed",MB_OK | MB_ICONERROR);
    }
    CompareSample(before,after,sourceBytes,sampledBytes,m_sample.population,m_sample.selected);
}

void CMainFrame::SaveSample()
{
    const auto* root = IsAuditReady() ? m_folderGraph.Scope() : nullptr;
    if (!root || !m_sample.selected) return;
    std::wstring error;
    const auto lastList = std::filesystem::path(COptions::LastFilingList.Obj());
    const auto parent = CDialog::PickFolder(this, lastList.parent_path().wstring());
    if (!parent) return;
    const auto output = TimestampedPath(*parent, L"General-Audit-", L"");
    bool complete = false;
    CProgressDlg(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try { complete = DriveToolkit::ExportGeneralAudit(*root, output, m_settings, m_sample, progress, CWinDirStatModel::Get()->IsLoadedInventory()); }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    }).ShowModal();
    if (!error.empty())
        ShowMessageBox(Handle(), error, L"General Audit export failed", MB_OK | MB_ICONERROR);
    if (!complete) return;
    RememberFilingList(root->GetPath(), (std::filesystem::path(output) / L"Sample_Filing_List.tsv").wstring());
    if (ShowMessageBox(Handle(), output + L"\n\nOpen Copy with this exact sample?", L"General Audit saved",
        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) SelectWorkspace(Transfer);
}

void CMainFrame::ExportPhotoFilingList(bool preview)
{
    const auto* auditRoot = IsAuditReady() ? m_folderGraph.Scope() : nullptr;
    if (!auditRoot) return;
    const auto folder = auditRoot->GetPath();
    if (auditRoot->IsTypeOrFlag(IT_MYCOMPUTER) || !DriveToolkit::IsFilingListPath(folder))
    {
        ShowMessageBox(Handle(), L"Choose one scanned drive or folder under Advanced settings.",
            L"Photo Audit", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::vector<std::wstring> originals, sampled;
    std::wstring path;
    std::vector<std::filesystem::path> before, after;
    uint64_t sourceBytes = 0, sampledBytes = 0, sourceFiles = 0, sampledFiles = 0;
    if (!preview)
    {
        const auto destination = CDialog::PickFolder(this);
        if (!destination) return;
        path = TimestampedPath(*destination, L"Filing_List_", L".tsv");
    }
    std::wstring error;
    CProgressDlg dialog(0, CProgressDlg::Flags::None, this, [&](auto* progress)
    {
        try
        {
            std::vector<DriveToolkit::PlannedCopy> plan;
            if (auditRoot)
            {
                namespace fs = std::filesystem;
                struct PhotoGroup
                {
                    std::vector<const CItem*> files;
                    bool alwaysInclude;
                };
                std::vector<PhotoGroup> groups;
                std::vector<const CItem*> pending{auditRoot};
                while (!pending.empty() && !progress->IsCancelled())
                {
                    const auto* current = pending.back();
                    pending.pop_back();
                    std::vector<const CItem*> folderFiles;
                    std::vector<DriveToolkit::PhotoAuditFile> metadata;
                    for (const auto* child : current->GetChildren())
                    {
                        if (child->GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                        if (child->IsTypeOrFlag(IT_DIRECTORY)) pending.push_back(child);
                        else if (child->IsTypeOrFlag(IT_FILE))
                        {
                            const auto name = child->GetName();
                            const auto kind = DriveToolkit::ClassifyPhotoAuditFile(name);
                            if (kind == DriveToolkit::PhotoAuditKind::Other) continue;
                            folderFiles.push_back(child);
                            metadata.push_back({name, kind, m_folderGraph.IncludesInAudit(*child)});
                        }
                    }
                    auto folderGroups = DriveToolkit::GroupPhotoAuditFiles(metadata, m_photoKeepCompanions);
                    const bool singleton = m_photoKeepSingletons && folderGroups.size() == 1;
                    for (const auto& members : folderGroups)
                    {
                        PhotoGroup group{{}, singleton};
                        for (const auto index : members) group.files.push_back(folderFiles[index]);
                        groups.push_back(std::move(group));
                    }
                }
                if (progress->IsCancelled()) return;
                std::ranges::sort(groups, [](const auto& left, const auto& right)
                {
                    return left.files.front()->GetPath() < right.files.front()->GetPath();
                });
                std::vector<bool> forced;
                forced.reserve(groups.size());
                for (const auto& group : groups) forced.push_back(group.alwaysInclude);
                const auto seedPath = fs::path(folder).u8string();
                const auto selected = DriveToolkit::SelectPhotoAuditGroups(forced, m_photoAuditPercent,
                    {reinterpret_cast<const char*>(seedPath.data()), seedPath.size()});
                if (preview)
                    for (const auto& group : groups)
                    {
                        if (originals.size() < 8) originals.push_back(group.files.front()->GetPath());
                        for (const auto* file : group.files)
                        {
                            ++sourceFiles;
                            sourceBytes += file->GetSizeLogical();
                            if (before.size() < AuditPreviewLimit)
                                before.emplace_back(fs::path(file->GetPath()).lexically_relative(folder));
                        }
                    }
                for (const auto index : selected)
                {
                    if (progress->IsCancelled()) return;
                    const auto& group = groups[index];
                    const auto* primary = group.files.front();
                    if (preview && sampled.size() < 8) sampled.push_back(primary->GetPath());
                    for (const auto* file : group.files)
                    {
                        sampledBytes += file->GetSizeLogical();
                        const auto relative = fs::path(file->GetPath()).lexically_relative(folder);
                        fs::path output;
                        int kept = 0;
                        if (!m_photoPattern.empty()) output = PhotoFolders(m_photoPattern, primary->GetLastChange());
                        else for (const auto& part : relative.parent_path())
                        {
                            if (m_flattenDepth >= 0 && kept >= m_flattenDepth) break;
                            output /= part;
                            ++kept;
                        }
                        output /= relative.filename();
                        plan.push_back({file->GetPath(), output.native()});
                    }
                }
                if (progress->IsCancelled()) return;
                if (!preview && plan.empty()) { error = L"No eligible photos were found in the chosen scope."; return; }
                std::ranges::sort(plan, {}, &DriveToolkit::PlannedCopy::source);
                // Give flattened files a unique name before copying when their names collide.
                std::set<std::wstring> used;
                const auto foldCase = [](std::wstring key)
                {
                    _wcslwr_s(key.data(), key.size() + 1);
                    return key;
                };
                for (const auto& entry : plan)
                    for (auto parent = fs::path(entry.relativePath).parent_path(); !parent.empty(); parent = parent.parent_path())
                        used.insert(foldCase(parent.native()));
                for (auto& entry : plan)
                {
                    const fs::path original(entry.relativePath);
                    for (unsigned suffix = 2;; ++suffix)
                    {
                        if (used.insert(foldCase(entry.relativePath)).second) break;
                        entry.relativePath = (original.parent_path() /
                            std::format(L"{} ({}){}", original.stem().native(), suffix, original.extension().native())).native();
                    }
                }
            }
            if (preview)
            {
                sampledFiles = plan.size();
                for (const auto& entry : plan)
                    if (after.size() < AuditPreviewLimit) after.emplace_back(entry.relativePath);
                return;
            }
            DriveToolkit::WriteRelativeFilingList(folder, path, plan, [progress] { return progress->IsCancelled(); }, CWinDirStatModel::Get()->IsLoadedInventory());
        }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    dialog.ShowModal();
    if (dialog.WasCancelled()) return;
    if (!error.empty()) ShowMessageBox(Handle(), error, L"Photo filing list failed", MB_OK | MB_ICONERROR);
    else if (preview)
    {
        m_beforePhotos = std::move(originals);
        m_afterPhotos = std::move(sampled);
        m_comparePhotos = true;
        CompareSample(before,after,sourceBytes,sampledBytes,sourceFiles,sampledFiles);
    }
    else
    {
        RememberFilingList(folder, path);
        ShowMessageBox(Handle(), path, L"Photo filing list saved", MB_OK | MB_ICONINFORMATION);
    }
}

namespace
{
bool AppendTransferLog(const std::wstring& message)
{
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    const auto entry = DriveToolkit::EncodeFilingPath(std::format(
        L"{:04}-{:02}-{:02} {:02}:{:02}:{:02} UTC\r\n{}\r\n\r\n",
        utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond, message));
    const auto path = GetAppFileName(L"log");
    const SmartPointer log(CloseHandle, CreateFileW(path.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (log == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    return WriteFile(log, entry.data(), static_cast<DWORD>(entry.size()), &written, nullptr) &&
        written == entry.size();
}
}

void CMainFrame::RunMultiDestinationTransfer()
{
    if(m_filingList.empty()||m_transferSource.empty()) return;
    const auto choices=CDialog::PickFolders(this,true,m_transferTarget);
    if(choices.empty()) return;
    std::vector<DriveToolkit::TransferDestinationResult> results;
    std::wstring error;
    CProgressDlg dialog(0,CProgressDlg::Flags::Pausable,this,[&](auto* progress)
    {
        try
        {
            progress->SetWorkProgress(L"Reading filing list",0,0);
            const auto preview=DriveToolkit::PreviewFilingList(m_filingList,m_flattenThreshold,m_randomPercent,m_sampleSeed,
                m_transferSource,[progress]{return progress->IsCancelled();},m_adoptFilingLayout);
            std::vector<std::wstring> jobs;
            std::uint64_t identical=0,different=0,unavailable=0,resumes=0;
            std::vector<DriveToolkit::CopyConflict> reviewed;
            progress->SetWorkProgress(L"Checking destinations and interrupted jobs",0,choices.size());
            for(const auto& target:choices)
            {
                if(progress->IsCancelled()) return;
                auto matches=DriveToolkit::FindMatchingCopyJobs(m_transferSource,target,preview,[progress]{return progress->IsCancelled();});
                jobs.push_back(matches.empty()?L"":matches.front());
                if(!matches.empty()) ++resumes;
                else
                {
                    const auto found=DriveToolkit::CheckFilingListDestination(m_filingList,m_transferSource,target,
                        m_flattenThreshold,m_randomPercent,m_sampleSeed,m_adoptFilingLayout,[progress]{return progress->IsCancelled();});
                    identical+=found.identical;different+=found.different;unavailable+=found.unavailable;
                    reviewed.insert(reviewed.end(),found.conflicts.begin(),found.conflicts.end());
                }
                progress->Increment();
            }
            if(progress->IsCancelled()) return;
            const auto plan=std::format(L"{} files · {} per destination · {} destinations",
                FormatCount(preview.totals.plannedFiles),FormatBytes(preview.totals.bytes),choices.size());
            const auto conflicts=std::format(L"{} identical · {} different · {} unavailable · {} resumable jobs",
                FormatCount(identical),FormatCount(different),FormatCount(unavailable),FormatCount(resumes));
            if(!progress->ConfirmCopy(plan,conflicts,identical!=0,resumes<choices.size(),resumes==choices.size(),std::move(reviewed))) return;
            const auto policy=DriveToolkit::ExistingFilePolicy::Ignore;
            bool success=true;
            for(size_t i=0;i<choices.size()&&!progress->IsCancelled();++i)
            {
                DriveToolkit::TransferDestinationResult item;item.destination=choices[i];
                try
                {
                    DriveToolkit::TransferOptions options;
                    const bool resume=!jobs[i].empty();
                    options.sourceScope=resume?L"":m_transferSource;
                    options.resumeJob=jobs[i];
                    options.randomPercent=resume?0:m_randomPercent;
                    options.flattenThreshold=m_flattenThreshold;options.sampleSeed=m_sampleSeed;
                    options.adoptLayout=m_adoptFilingLayout;options.cleanCompletedJob=true;
                    options.existingPolicy=policy;
                    options.reviewedConflicts=&progress->ReviewedConflicts();
                    options.overall=[progress](const DriveToolkit::TransferTotals& totals){
                        progress->SetTransferOverall(totals.scannedFiles,totals.plannedFiles,totals.bytes,totals.verifiedBytes);};
                    item.transfer=DriveToolkit::CopySelection(resume?m_transferSource:m_filingList,choices[i],!resume,
                        [progress]{return progress->TransferCheckpoint();},
                        [progress](bool verifying,std::uint64_t done,std::uint64_t size){progress->SetFileProgress(verifying,done,size);},options);
                    success=success&&item.transfer.finalized&&item.transfer.cleanupComplete&&!item.transfer.failed&&!item.transfer.cancelled;
                }
                catch(const std::exception& failure) {item.error=failure.what();success=false;}
                results.push_back(std::move(item));
            }
            progress->FinishCopy(std::format(L"{} / {} destinations processed",results.size(),choices.size()),
                success&&results.size()==choices.size());
        }
        catch(const std::exception& failure) {error=Localization::ConvertToWideString(failure.what());}
    });
    dialog.ConfigureCopy(m_transferSource,std::format(L"{} selected destinations",choices.size()),L"Filing list · multi-destination");
    dialog.ShowModal();
    if(!dialog.CopyStarted()&&error.empty()) return;
    std::wstring summary = error;
    for (const auto& item : results)
    {
        if (!summary.empty()) summary += L"\r\n\r\n";
        summary += item.destination + L"\r\n";
        if (!item.error.empty()) summary += Localization::ConvertToWideString(item.error);
        else
        {
            const auto& run = item.transfer;
            summary += std::format(L"{} copied · {} replaced · {} ignored · {} already verified · {} failed{}",
                run.copied,run.replacedExisting,run.ignoredExisting,run.alreadyCopied,run.failed,run.cancelled ? L" · cancelled" : L"");
            if (!run.outputFolder.empty()) summary += L"\r\nJob: " + run.outputFolder;
            if (run.finalized) summary += L"\r\nNet filing list: " + run.copiedFilingListPath;
            else if (run.receiptComplete) summary += L"\r\nReceipt: " + run.receiptPath;
            if(!run.details.empty()) summary+=run.details;
        }
    }
    if (results.size() < choices.size() && dialog.WasCancelled())
        summary += std::format(L"\r\n\r\nCancelled. {} destinations were not reached.", choices.size() - results.size());
    const bool logged = AppendTransferLog(L"Multi-destination transfer\r\n" + summary);
    if (!logged) summary += L"\nThe portable log could not be written.";
    ShowMessageBox(Handle(), summary, L"Multi-destination copy results", MB_OK | (error.empty() ? MB_ICONINFORMATION : MB_ICONERROR));
}

MessageResult CMainFrame::OnNotify(WPARAM wp, LPARAM lp)
{
    const auto* info = reinterpret_cast<const NMHDR*>(lp);
    if (!info || info->code != NM_CUSTOMDRAW || (info->hwndFrom != m_copyPreview.Handle() && info->hwndFrom != m_copySourcePreview.Handle()))
        return CFrameWnd::OnNotify(wp,lp);
    const auto& draw = *reinterpret_cast<const NMCUSTOMDRAW*>(lp);
    if (draw.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYPOSTPAINT;
    if (draw.dwDrawStage != CDDS_ITEMPOSTPAINT) return CDRF_DODEFAULT;
    const auto& details=info->hwndFrom==m_copyPreview.Handle()?m_copyDetails:m_copySourceDetails;
    const auto it = details.find(reinterpret_cast<HTREEITEM>(draw.dwItemSpec));
    if (it == details.end()) return CDRF_DODEFAULT;
    const auto dc = draw.hdc;
    const auto saved = SaveDC(dc);
    RECT box{};
    ::GetClientRect(info->hwndFrom,&box);
    box.top = draw.rc.top;
    box.bottom = draw.rc.bottom;
    box.left = std::max<LONG>(box.right/2,box.right-ScaleForDpi(220));
    const CBrush face(Surface(true));
    FillRect(dc,&box,face);
    box.right -= ScaleForDpi(8);
    SetTextColor(dc,DarkMode::Color(DarkMode::ColorRole::WindowText));
    SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,it->second.c_str(),-1,&box,DT_RIGHT|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
    RestoreDC(dc,saved);
    return CDRF_DODEFAULT;
}

bool CMainFrame::ImportFilingLists()
{
    std::wstring buffer(1024*1024,L'\0');
    OPENFILENAMEW picker{.lStructSize=sizeof(OPENFILENAMEW)};
    picker.hwndOwner=Handle();
    picker.lpstrFilter=L"Filing lists (*.tsv;*.txt)\0*.tsv;*.txt\0\0";
    picker.lpstrFile=buffer.data();
    picker.nMaxFile=static_cast<DWORD>(buffer.size());
    picker.lpstrTitle=L"Select one or more filing lists";
    picker.Flags=OFN_EXPLORER|OFN_ALLOWMULTISELECT|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&picker)) return false;
    const std::wstring first(buffer.c_str());
    std::vector<std::wstring> lists;
    const auto* next=buffer.c_str()+first.size()+1;
    if (!*next) lists.push_back(first);
    else for (;*next;next+=wcslen(next)+1) lists.push_back((std::filesystem::path(first)/next).wstring());
    std::wstring list=lists.front(), error;
    if (lists.size()>1)
    {
        PWSTR downloads=nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads,KF_FLAG_CREATE,nullptr,&downloads)))
        {
            ShowMessageBox(Handle(),L"Downloads is unavailable for the combined list.",L"Import filing lists",MB_OK|MB_ICONWARNING);
            return false;
        }
        list=TimestampedPath(downloads,L"Net_Filing_List_",L".tsv");
        CoTaskMemFree(downloads);
        std::uint64_t duplicates=0;
        CProgressDlg progress(0,CProgressDlg::Flags::None,this,[&](auto* p) {
            p->SetWorkProgress(L"Combining filing lists",0,0);
            try { duplicates=DriveToolkit::MergeFilingLists(lists,list,[p]{return p->IsCancelled();}); }
            catch(const std::exception& failure) { error=Localization::ConvertToWideString(failure.what()); }
        });
        progress.ShowModal();
        if (progress.WasCancelled()) return false;
        if (!error.empty())
        {
            ShowMessageBox(Handle(),error,L"Cannot combine filing lists",MB_OK|MB_ICONWARNING);
            return false;
        }
        m_savedListStatus=std::format(L"{} lists combined · {} duplicate rows removed",FormatCount(lists.size()),FormatCount(duplicates));
        m_savedListUntil=GetTickCount64()+15000;
    }
    m_filingList=list;
    m_transferSource=list==COptions::LastFilingList.Obj()?COptions::LastFilingRoot.Obj():std::wstring{};
    m_randomPercent=0;
    m_flattenThreshold=0;
    m_adoptFilingLayout=true;
    return true;
}

void CMainFrame::OnCopyDepth(UINT id)
{
    if(m_workspacePage!=Transfer) return;
    const int index=(id-33530)/2;
    if(index<0||index>1) return;
    m_copyLayer[index]=std::max(0,m_copyLayer[index]+(id%2?1:-1));
    ApplyCopyDepth(index);Invalidate(false);
}

void CMainFrame::ApplyCopyDepth(int index)
{
    const HWND tree=index?m_copyPreview.Handle():m_copySourcePreview.Handle();
    const int limit=m_copyLayer[index];
    std::vector<std::pair<HTREEITEM,int>> pending;
    for(auto item=TreeView_GetRoot(tree);item;item=TreeView_GetNextSibling(tree,item))
        pending.emplace_back(item,0);
    ::SendMessageW(tree,WM_SETREDRAW,FALSE,0);
    while(!pending.empty())
    {
        const auto [item,depth]=pending.back();pending.pop_back();
        for(auto child=TreeView_GetChild(tree,item);child;child=TreeView_GetNextSibling(tree,child))
            pending.emplace_back(child,depth+1);
        TreeView_Expand(tree,item,depth<limit?TVE_EXPAND:TVE_COLLAPSE);
    }
    ::SendMessageW(tree,WM_SETREDRAW,TRUE,0);
    ::InvalidateRect(tree,nullptr,TRUE);
}

void CMainFrame::RefreshCopyPreview()
{
    m_copyPreviewReady = false;
    DriveToolkit::FilingPreview preview;
    std::wstring error;
    if (!m_filingList.empty()) CProgressDlg(0,CProgressDlg::Flags::NoCancel,this,[&](auto*) {
        try {
            preview=DriveToolkit::PreviewFilingList(m_filingList,m_flattenThreshold,m_randomPercent,m_sampleSeed,{},[]{return false;},m_adoptFilingLayout);
            const auto root=preview.root.empty()?m_transferSource:preview.root;
            if(!root.empty()&&!preview.paths.empty())
            {
                try {preview=DriveToolkit::PreviewFilingList(m_filingList,m_flattenThreshold,m_randomPercent,m_sampleSeed,root,[]{return false;},m_adoptFilingLayout);}
                catch(const std::system_error&) { /* offline source: paths remain visible, sizes unknown */ }
            }
        }
        catch (const std::exception& e) { error = Localization::ConvertToWideString(e.what()); }
    }).ShowModal();
    m_sourceFromList = !preview.root.empty();
    if (m_sourceFromList) m_transferSource = preview.root;
    else if (!error.empty() || m_filingList.empty()) m_transferSource.clear();
    m_copyPreviewReady = error.empty() && !preview.paths.empty();
    m_explorer.PopulatePreview(m_copyPreview.Handle(),preview.paths,!error.empty() ? error.c_str() :
        m_filingList.empty() ? L"Import a filing list from Explorer or Audit." :
        m_randomPercent ? L"No files in this sample. Try a larger percentage." : L"The filing list has no entries.",&m_copyDetails,&preview.sizes);
    m_explorer.PopulatePreview(m_copySourcePreview.Handle(),preview.sourcePaths,error.empty()?L"No selected source files":error.c_str(),&m_copySourceDetails,&preview.sizes);
    ApplyCopyDepth(0);ApplyCopyDepth(1);
    const auto files = preview.totals.plannedFiles;
    const auto folders = preview.paths.size() - files;
    m_copySelection = m_copyPreviewReady ? FormatCount(files) + (files == 1 ? L" file" : L" files") :
        m_randomPercent && error.empty() ? L"No matching files" : L"—";
    m_copyStatus = m_copyPreviewReady ? m_copySelection : std::wstring{};
    if (m_copyPreviewReady && GetTickCount64()<m_savedListUntil &&
        std::filesystem::path(m_filingList).filename().wstring().starts_with(L"Net_Filing_List_"))
        m_copyStatus += L" · "+m_savedListStatus;
    if (folders) m_copyStatus += L" · " + FormatCount(folders) + (folders==1 ? L" listed folder" : L" listed folders");
    m_fitGraph.active = m_adoptFilingLayout;
    m_layoutButton.active = !m_adoptFilingLayout;
    m_flattenButton.active = m_flattenThreshold != 0;
    for (auto* b : {&m_fitGraph,&m_layoutButton,&m_flattenButton}) b->Invalidate(false);
}

void CMainFrame::RunTransfer(bool verifyOnly, const std::wstring& resumeJob)
{
    const auto& folder = m_transferSource;
    const auto& destination = m_transferTarget;
    if (folder.empty() || destination.empty()) return;
    bool resuming = !resumeJob.empty();
    std::wstring chosenJob=resumeJob;
    bool fromFilingList = !resuming && !m_filingList.empty();
    const auto& source = fromFilingList ? m_filingList : folder;
    const auto method = resuming ? L"Resume job: " + resumeJob : fromFilingList ? L"Filing list: " + m_filingList :
        m_randomPercent ? std::format(L"Random sampling, about {}%", m_randomPercent) : L"Copy all";
    auto description = fromFilingList ? std::filesystem::path(m_filingList).filename().wstring() : method;
    if (fromFilingList && m_randomPercent) description = std::format(L"{}% sample · {}",m_randomPercent,description);
    if (fromFilingList)
    {
        const auto layout = m_adoptFilingLayout ? L"Filing list layout" : L"Original folders";
        const auto flatten = m_flattenThreshold ?
            std::format(L"Flatten ≤{} selected {}",m_flattenThreshold,m_flattenThreshold==1?L"file":L"files") :
            std::wstring(L"Flatten off");
        description = std::format(L"{} · {} · {}",layout,flatten,description);
    }
    std::wstring reconciliation;
    if (verifyOnly)
    {
        const auto output = CDialog::PickFolder(this);
        if (!output) return;
        reconciliation = TimestampedPath(*output, L"Backup_Reconciliation_", L".csv");
    }
    DriveToolkit::ExistingFilePolicy existingPolicy=DriveToolkit::ExistingFilePolicy::Ignore;
    DriveToolkit::DestinationPrecheck existing;
    DriveToolkit::TransferResult report;
    std::wstring error;
    CProgressDlg copy(0, CProgressDlg::Flags::Pausable, this, [&](auto* progress)
    {
        try {
            if (!verifyOnly)
            {
                std::wstring plan = resuming ? L"Resume and reverify the saved job" : L"Copy and verify the selected folder";
                std::vector<std::wstring> matchingJobs;
                if (fromFilingList)
                {
                    progress->SetWorkProgress(L"Reading filing list",0,0);
                    const auto preview = DriveToolkit::PreviewFilingList(source,m_flattenThreshold,m_randomPercent,
                        m_sampleSeed,folder,[progress] { return progress->IsCancelled(); },m_adoptFilingLayout);
                    if (progress->IsCancelled()) return;
                    const auto& totals = preview.totals;
                    plan = std::format(L"{} files    ·    {}",FormatCount(totals.plannedFiles),FormatBytes(totals.bytes));
                    if (totals.unknownSizes) plan += std::format(L" known    ·    {} sizes unavailable",FormatCount(totals.unknownSizes));
                    progress->SetWorkProgress(L"Checking for interrupted jobs",0,0);
                    matchingJobs=DriveToolkit::FindMatchingCopyJobs(folder,destination,preview,[progress]{return progress->IsCancelled();});
                    if(progress->IsCancelled()) return;
                    if(matchingJobs.empty())
                    {
                        progress->SetWorkProgress(L"Checking destination",0,totals.plannedFiles);
                        existing=DriveToolkit::CheckFilingListDestination(source,folder,destination,m_flattenThreshold,m_randomPercent,
                            m_sampleSeed,m_adoptFilingLayout,[progress]{return progress->IsCancelled();},[progress](auto){progress->Increment();});
                    }
                    if(progress->IsCancelled()) return;
                    plan += std::format(L"  |  {} identical (skip)",FormatCount(existing.identical));
                }
                ULARGE_INTEGER available{}, capacity{};
                auto space = GetDiskFreeSpaceExW(destination.c_str(), &available, &capacity, nullptr) ?
                    std::format(L"Destination    {} free of {}",FormatBytes(available.QuadPart),FormatBytes(capacity.QuadPart)) :
                    std::wstring(L"Free space unavailable. Capacity will be checked during planning.");
                if (fromFilingList)
                    space += std::format(L"  |  {} different · {} unavailable",FormatCount(existing.different),FormatCount(existing.unavailable));
                // If an exact paused plan is found, resume is the safe default.
                // New-copy selection would need a fresh duplicate precheck, so
                // cancel and choose a different plan/destination for a new job.
                if(!matchingJobs.empty())
                {
                    chosenJob=matchingJobs.front();
                    resuming=true;fromFilingList=false;
                    plan+=L" · Matching interrupted copy found";
                    space=L"Resume "+std::filesystem::path(chosenJob).filename().wstring()+L" · Reverify existing outputs";
                }
                if (!progress->ConfirmCopy(plan,space,existing.identical!=0,fromFilingList,resuming,std::move(existing.conflicts))) return;
            }
            report = DriveToolkit::CopySelection(resuming?folder:source, destination, fromFilingList,
                [progress] { return progress->TransferCheckpoint(); },
                [progress](bool verifying, std::uint64_t done, std::uint64_t size)
                { progress->SetFileProgress(verifying, done, size); },
                {fromFilingList ? folder : std::wstring{}, resuming ? 0u : m_randomPercent, nullptr, verifyOnly, reconciliation, chosenJob,
                    [progress](const DriveToolkit::TransferTotals& totals)
                    { progress->SetTransferOverall(totals.scannedFiles, totals.plannedFiles, totals.bytes, totals.verifiedBytes); }, m_flattenThreshold, m_sampleSeed, m_adoptFilingLayout, true,
                    fromFilingList?existingPolicy:DriveToolkit::ExistingFilePolicy::Separate,
                    fromFilingList&&!verifyOnly?&progress->ReviewedConflicts():nullptr});
            if (!verifyOnly)
                progress->FinishCopy(std::format(L"{} copied · {} replaced · {} ignored · {} identical · {} failed",
                    FormatCount(report.copied),FormatCount(report.replacedExisting),FormatCount(report.ignoredExisting),FormatCount(report.alreadyCopied),FormatCount(report.failed)),
                    !report.failed && !report.unverified && !report.capacityBlocked && !report.cancelled && report.finalized && report.cleanupComplete);
        }
        catch (const std::exception& failure) { error = Localization::ConvertToWideString(failure.what()); }
    });
    if (!verifyOnly) copy.ConfigureCopy(folder,destination,description);
    copy.ShowModal();
    if (!verifyOnly && !copy.CopyStarted() && error.empty()) return;

    const auto summary = error.empty() ? std::format(
        L"Copied {}    Replaced {}    Ignored {}    Failed {}    Already verified {}    Unverified {}{}\r\n{}",
        report.copied,report.replacedExisting,report.ignoredExisting,report.failed,report.alreadyCopied,report.unverified,
        report.cancelled ? L"    Cancelled" : L"", report.details) : error;
    const bool logged = AppendTransferLog(std::format(L"{}\r\nSource: {}\r\nDestination: {}\r\n{}\r\n{}",
        verifyOnly ? L"Destination check" : L"Transfer", folder, destination, method, summary));
    if (!verifyOnly && !report.outputFolder.empty())
    {
        COptions::LastTransferHistory = report.finalized ? std::wstring{} : report.historyPath;
        COptions::LastTransferSummary = std::format(L"Copied {}, failed {}, already verified {}{}",
            report.copied, report.failed, report.alreadyCopied, report.cancelled ? L", cancelled" : L"");
        COptions::LastTransferHistory.WritePersistedProperty();
        COptions::LastTransferSummary.WritePersistedProperty();
        auto& jobs = COptions::RecentTransferJobs.Obj();
        for (size_t i = 0; i + 3 < jobs.size(); i += 4)
            if (jobs[i] == report.outputFolder) { jobs.erase(jobs.begin() + i, jobs.begin() + i + 4); break; }
        if(!report.finalized) jobs.insert(jobs.begin(), { report.outputFolder, folder, destination, COptions::LastTransferSummary.Obj() });
        if (jobs.size() > 60) jobs.resize(60);
        COptions::RecentTransferJobs.WritePersistedProperty();
    }

    if (!error.empty())
    {
        ShowMessageBox(Handle(), error +
            (logged ? L"\n\nLog: " + GetAppFileName(L"log") : L"\n\nCould not write the portable log."),
            verifyOnly ? L"Destination check failed" : L"Copy failed", MB_OK | MB_ICONERROR);
        return;
    }
    if (verifyOnly)
    {
        ShowMessageBox(Handle(), std::format(L"{} verified · {} missing · {} changed · {} could not be checked.{}"
            L"\n\n{}{}", report.alreadyCopied, report.missing, report.changed, report.failed,
            report.cancelled ? L" Check cancelled." : L"",
            report.receiptComplete ? L"Report: " + reconciliation : L"The report could not be completed.",
            report.details), L"Backup reconciliation", MB_OK | MB_ICONINFORMATION);
        return;
    }
    auto text = std::format(L"{} files copied and SHA-256 verified. {} failed.{}\n\n{}{}",
        report.copied, report.failed, report.cancelled ? L" Copy cancelled." : L"",
        report.finalized ? L"Net filing list: " + report.copiedFilingListPath : report.receiptComplete ? L"Transfer receipt: " + report.receiptPath :
            report.outputFolder.empty() ? L"No job folder created." : L"Incomplete receipt in " + report.outputFolder,
        report.details);
    if (report.totals.plannedFiles)
        text += std::format(L"\n\nPlan: {} file rows · {} known size · {} unavailable sizes.",
            FormatCount(report.totals.plannedFiles), FormatBytes(report.totals.bytes), FormatCount(report.totals.unknownSizes));
    if (report.capacityBlocked)
        text += L"\nThe destination lacked space for the plan, so file copying did not start. Free space and resume the job.";
    if (report.alreadyCopied)
        text += std::format(L"\n\nSkipped {} identical files already present in the destination or earlier copy jobs.", report.alreadyCopied);
    if (!report.samplePlanPath.empty()) text += L"\n\nSaved sample plan: " + report.samplePlanPath;
    if ((report.cancelled || report.capacityBlocked) && !report.transferPlanPath.empty())
        text += L"\n\nResume using Copy → Copy history.\n" + report.outputFolder;
    text += L"\n\nVerification covers the main file stream. Copies preserve file creation and modification times. "
        L"Other streams, security permissions and attributes are outside this copy mode.";
    if (!report.historyComplete) text += L"\n\nCopy history could not be fully saved.";
    if (report.retryListComplete)
        text += L"\n\nRetry failed files using Choose files → Import a file list:\n" + report.retryListPath;
    else if (!report.retryListPath.empty())
        text += L"\n\nThe retry list could not be completed.";
    if (!logged) text += L"\n\nCould not write the portable log.";
    RefreshWorkspace();
    if (!report.failed && !report.cancelled && !report.capacityBlocked && !report.unverified)
    {
        m_copyStatus = std::format(L"{} copied · {} replaced · {} ignored · {} identical",
            FormatCount(report.copied),FormatCount(report.replacedExisting),FormatCount(report.ignoredExisting),FormatCount(report.alreadyCopied));
        if (!logged) m_copyStatus += L" · Log unavailable";
        if (!report.receiptComplete || !report.historyComplete) m_copyStatus += L" · Incomplete records";
        if(report.finalized&&report.cleanupComplete) m_copyStatus+=L" · Net-filing-list.tsv saved";
        else if(!report.details.empty()||!report.finalized) {UpdatePaneText();ShowMessageBox(Handle(),text,L"Copy complete — records retained",MB_OK|MB_ICONWARNING);return;}
        UpdatePaneText();
        return;
    }
    ShowMessageBox(Handle(), text, L"Copy results", MB_OK | (report.failed || report.cancelled || report.capacityBlocked || report.unverified ? MB_ICONWARNING : MB_ICONINFORMATION));
}


void CMainFrame::CreatePdfSettings()
{
    constexpr std::array<const wchar_t*,2> checks{L"Flatten visible layers",L"Flatten annotations"};
    for(size_t i=0;i<m_pdfSettings.size();++i)
    {
        const bool checkbox=i>=6;
        auto hwnd=CreateWindowExW(0,checkbox?WC_BUTTONW:WC_COMBOBOXW,checkbox?checks[i-6]:L"",
            WS_CHILD|WS_TABSTOP|(checkbox?BS_AUTOCHECKBOX:(CBS_DROPDOWNLIST|WS_VSCROLL)),
            0,0,0,0,Handle(),reinterpret_cast<HMENU>(static_cast<INT_PTR>(33510+i)),GetAppInstance(),nullptr);
        m_pdfSettings[i]=hwnd;
        if(hwnd) ::SendMessageW(hwnd,WM_SETFONT,reinterpret_cast<WPARAM>(GetAppFont(hwnd)),0);
    }
    const auto combo=[&](int i,std::initializer_list<const wchar_t*> values,int initial)
    {
        for(auto* value:values) ::SendMessageW(m_pdfSettings[i],CB_ADDSTRING,0,reinterpret_cast<LPARAM>(value));
        ::SendMessageW(m_pdfSettings[i],CB_SETCURSEL,initial,0);
    };
    combo(0,{L"Lossless (QPDF)",L"Preserve vectors (auto)",L"Rasterize pages",L"Ghostscript rewrite"},(DriveToolkit::PdfTools::Available(DriveToolkit::PdfTools::ImageWorkerPath(DriveToolkit::Utilities::QpdfPath()))||DriveToolkit::PdfTools::Available(DriveToolkit::PdfTools::GhostscriptPath()))?1:0);
    combo(1,{L"150 DPI",L"200 DPI",L"250 DPI",L"300 DPI",L"400 DPI",L"600 DPI"},2);
    combo(2,{L"Very high",L"High",L"Good",L"Medium",L"Low",L"Very low"},1);
    combo(3,{L"300 DPI",L"600 DPI",L"1200 DPI"},1);
    combo(4,{L"Keep original",L"RGB colour",L"Grayscale"},0);
    combo(5,{L"JPEG (lossy)",L"Flate (lossless)"},0);
    m_pdfTarget=CreateWindowExW(WS_EX_CLIENTEDGE,WC_EDITW,L"",WS_CHILD|WS_TABSTOP|ES_AUTOHSCROLL,0,0,0,0,Handle(),reinterpret_cast<HMENU>(33518),GetAppInstance(),nullptr);
    const auto make=[&](const wchar_t* klass,const wchar_t* label,DWORD style,int id,DWORD ex=0) {
        auto control=CreateWindowExW(ex,klass,label,WS_CHILD|WS_TABSTOP|style,0,0,0,0,Handle(),
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetAppInstance(),nullptr);
        if(control) ::SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(GetAppFont(control)),0);
        return control;
    };
    if(m_pdfTarget) { ::SendMessageW(m_pdfTarget,WM_SETFONT,reinterpret_cast<WPARAM>(GetAppFont(m_pdfTarget)),0); ::SendMessageW(m_pdfTarget,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"MB")); ::SendMessageW(m_pdfTarget,EM_SETLIMITTEXT,12,0); }
    m_pdfPercent=make(WC_EDITW,L"",ES_AUTOHSCROLL,33522,WS_EX_CLIENTEDGE);
    ::SendMessageW(m_pdfPercent,EM_SETLIMITTEXT,12,0);
    m_pdfSlider=make(TRACKBAR_CLASSW,L"",TBS_HORZ|TBS_NOTICKS,33523);
    m_pdfScrollBar=make(L"SCROLLBAR",L"",SBS_VERT,33528);
    ::SendMessageW(m_pdfSlider,TBM_SETRANGE,TRUE,MAKELPARAM(0,1000));
    ::SendMessageW(m_pdfSlider,TBM_SETPAGESIZE,0,50);
    ::SendMessageW(m_pdfSlider,TBM_SETLINESIZE,0,5);
    m_pdfAdvancedToggle=make(WC_BUTTONW,L"Advanced settings  ▾",BS_PUSHBUTTON,33524);
    m_pdfPresets[0]=make(WC_BUTTONW,L"3 MB",BS_PUSHBUTTON,33525);
    m_pdfPresets[1]=make(WC_BUTTONW,L"25 MB",BS_PUSHBUTTON,33526);
    m_pdfPresets[2]=make(WC_BUTTONW,L"50%",BS_PUSHBUTTON,33527);
    DarkMode::AdjustControls(Handle());
}

void CMainFrame::LayoutPdfSettings(int x,int y,int width,bool show)
{
    const int footer=int(m_workspace.bottom)-ScaleForDpi(52);
    const int row=std::clamp((footer-y-ScaleForDpi(132))/8,ScaleForDpi(17),ScaleForDpi(24)),gap=ScaleForDpi(6),label=std::min(ScaleForDpi(126),width/2);
    const auto place=[&](HWND hwnd,int left,int top,int w,int height,bool visible) {
        if(hwnd) ::SetWindowPos(hwnd,nullptr,left,top,std::max(1,w),height,
            SWP_NOACTIVATE|SWP_NOZORDER|(visible?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
    };
    place(m_pdfSlider,x,y,width,ScaleForDpi(30),show);
    const int half=(width-gap)/2, suffix=ScaleForDpi(36);
    place(m_pdfTarget,x,y+ScaleForDpi(34),half-suffix,row,show);
    place(m_pdfPercent,x+half+gap,y+ScaleForDpi(34),width-half-gap-suffix,row,show);
    const int third=(width-2*gap)/3;
    for(int i=0;i<3;++i) place(m_pdfPresets[i],x+i*(third+gap),y+ScaleForDpi(65),third,row,show);
    place(m_pdfAdvancedToggle,x,y+ScaleForDpi(99),width,row,show);
    for(size_t i=0;i<m_pdfSettings.size();++i)
    {
        const bool checkbox=i>=6;
        place(m_pdfSettings[i],x+(checkbox?0:label),y+ScaleForDpi(130)+static_cast<int>(i)*row,
            width-(checkbox?0:label),checkbox?row:ScaleForDpi(220),show&&m_pdfAdvanced);
    }
    for(auto control:{m_pdfTarget,m_pdfPercent,m_pdfSlider,m_pdfPresets[0],m_pdfPresets[1],m_pdfPresets[2]})
        ::EnableWindow(control,m_pdfSourceMB>0);
}

void CMainFrame::SetPdfTarget(double mb,UINT editing)
{
    if(!std::isfinite(mb)||m_pdfSourceMB<=0) return;
    const auto floor=std::min(0.01,m_pdfSourceMB);
    m_pdfTargetMB=std::clamp(mb,floor,m_pdfSourceMB);
    m_pdfTargetValid=true;
    m_pdfTargetSync=true;
    if(editing!=33518) ::SetWindowTextW(m_pdfTarget,std::format(L"{:.3f}",m_pdfTargetMB).c_str());
    if(editing!=33522) ::SetWindowTextW(m_pdfPercent,std::format(L"{:.3f}",100*m_pdfTargetMB/m_pdfSourceMB).c_str());
    const double ratio=m_pdfSourceMB>floor?std::log(m_pdfTargetMB/floor)/std::log(m_pdfSourceMB/floor):1;
    ::SendMessageW(m_pdfSlider,TBM_SETPOS,TRUE,static_cast<LPARAM>(std::lround(1000*std::clamp(ratio,0.0,1.0))));
    m_pdfTargetSync=false;
    OnPdfSettingsChanged(editing?editing:33518);
}

void CMainFrame::OnPdfTargetChanged(UINT id)
{
    if(m_pdfTargetSync||m_pdfSourceMB<=0) return;
    m_pdfTargetValid=false;
    wchar_t input[64]{},*end=nullptr;
    GetWindowTextW(id==33518?m_pdfTarget:m_pdfPercent,input,static_cast<int>(std::size(input)));
    const double value=std::wcstod(input,&end);
    if(end!=input&&!*end&&std::isfinite(value)&&value>0)
    {
        const double mb=id==33518?value:value*m_pdfSourceMB/100;
        if(mb<=m_pdfSourceMB&&mb>=std::min(0.01,m_pdfSourceMB)) SetPdfTarget(mb,id);
        else OnPdfSettingsChanged(id);
    }
    else OnPdfSettingsChanged(id);
}

void CMainFrame::OnPdfTargetButton(UINT id)
{
    if(id==33524)
    {
        m_pdfAdvanced=!m_pdfAdvanced;
        ::SetWindowTextW(m_pdfAdvancedToggle,m_pdfAdvanced?L"Advanced settings  ▴":L"Advanced settings  ▾");
        UpdateLayout();Invalidate(false);
    }
    else if(id==33525) SetPdfTarget(3);
    else if(id==33526) SetPdfTarget(25);
    else if(id==33527) SetPdfTarget(m_pdfSourceMB*0.5);
}

LRESULT CMainFrame::OnPdfSlider(WPARAM,LPARAM control)
{
    if(reinterpret_cast<HWND>(control)!=m_pdfSlider||m_workspacePage!=Pdf||m_pdfSourceMB<=0) return 0;
    const double floor=std::min(0.01,m_pdfSourceMB);
    const double ratio=static_cast<double>(::SendMessageW(m_pdfSlider,TBM_GETPOS,0,0))/1000;
    SetPdfTarget(floor*std::pow(m_pdfSourceMB/floor,ratio));
    return 0;
}

void CMainFrame::OnPdfSettingsChanged(UINT id)
{
    const auto selected=[&](int i){return static_cast<int>(::SendMessageW(m_pdfSettings[i],CB_GETCURSEL,0,0));};
    const int mode=selected(0);
    const bool rewrite=mode==1||mode==2||mode==3;
    for(int i:{1,4,5}) ::EnableWindow(m_pdfSettings[i],rewrite);
    ::EnableWindow(m_pdfSettings[2],rewrite&&selected(5)==0);
    ::EnableWindow(m_pdfSettings[3],mode==1||mode==3);
    ::EnableWindow(m_pdfSettings[6],mode==1||mode==3);
    ::EnableWindow(m_pdfSettings[7],mode!=2);
    if(mode==2 && selected(4)==0) ::SendMessageW(m_pdfSettings[4],CB_SETCURSEL,1,0);
    if(id && m_pdfTrialReady)
    {
        m_pdfTrialReady=false;
        m_pdfResult=L"Settings changed. Try compression again.";
        // Keep the last preview available for comparison, but disable saving until a new trial.
        m_pdfSaveButton.EnableWindow(false);
    }
    if (id && m_workspacePage == Pdf)
    {
        m_pdfSaveButton.active = m_pdfTrialReady;
        UpdatePaneText();
        Invalidate(false);
    }
}

void CMainFrame::RefreshPageList(int selected)
{
    ::SendMessageW(m_pageList,WM_SETREDRAW,FALSE,0);
    ::SendMessageW(m_pageList,LB_RESETCONTENT,0,0);
    for (size_t i=0;i<m_pageInputs.size();++i)
    {
        const auto& path=m_pageInputs[i];
        const auto line=std::format(L"  {}.   {}    ·    {}",i+1,path.filename().wstring(),path.parent_path().wstring());
        ::SendMessageW(m_pageList,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(line.c_str()));
    }
    if (!m_pageInputs.empty())
        ::SendMessageW(m_pageList,LB_SETCURSEL,std::clamp(selected,0,static_cast<int>(m_pageInputs.size())-1),0);
    ::SendMessageW(m_pageList,WM_SETREDRAW,TRUE,0);
    ::InvalidateRect(m_pageList,nullptr,TRUE);
    if (m_pageInputs.size()!=1) ::SetWindowTextW(m_pageRange,L"");
    RefreshWorkspace();
    UpdateLayout();
}

void CMainFrame::EditPdfPages(UINT id)
{
    const int selected=static_cast<int>(::SendMessageW(m_pageList,LB_GETCURSEL,0,0));
    const int count=static_cast<int>(m_pageInputs.size());
    if (id==ScanButton)
    {
        CComPtr<IFileOpenDialog> dialog;
        DWORD options=0;
        const COMDLG_FILTERSPEC filter{L"PDF documents",L"*.pdf"};
        if (FAILED(dialog.CoCreateInstance(CLSID_FileOpenDialog)) || FAILED(dialog->GetOptions(&options)) ||
            FAILED(dialog->SetOptions(options|FOS_ALLOWMULTISELECT|FOS_FORCEFILESYSTEM|FOS_DONTADDTORECENT|FOS_FILEMUSTEXIST)) ||
            FAILED(dialog->SetFileTypes(1,&filter))) return;
        dialog->SetTitle(L"Add PDF files");
        if (FAILED(dialog->Show(Handle()))) return;
        CComPtr<IShellItemArray> items;
        DWORD n=0;
        if (FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&n))) return;
        std::vector<std::filesystem::path> added;
        for (DWORD i=0;i<n;++i)
        {
            CComPtr<IShellItem> item;
            CComHeapPtr<wchar_t> path;
            if (FAILED(items->GetItemAt(i,&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path)) || !path) return;
            added.emplace_back(static_cast<const wchar_t*>(path));
        }
        m_pageInputs.insert(m_pageInputs.end(),added.begin(),added.end());
        RefreshPageList(count);
    }
    else if (id==RunCopy && count)
    {
        wchar_t pages[1025]{};
        if (count==1) ::GetWindowTextW(m_pageRange,pages,static_cast<int>(std::size(pages)));
        if (count==1 && std::wstring_view(pages).find_first_not_of(L' ')==std::wstring_view::npos)
        {
            ShowMessageBox(Handle(),L"Enter the pages to extract or add another PDF to merge.",L"PDF pages",MB_OK);
            return;
        }
        const auto& first=m_pageInputs.front();
        const auto name=first.parent_path()/(first.stem().wstring()+(count==1?L"_pages_":L"_merged_")+
            DriveToolkit::Utilities::LocalStamp()+L".pdf");
        const auto output=CDialog::PickFile(CDialog::FilePickerMode::Save,L"PDF files (*.pdf)|*.pdf||",this,L"pdf",name.wstring());
        if (!output) return;
        std::wstring error;
        CProgressDlg progress(0,CProgressDlg::Flags::None,this,[&](auto* p) {
            try
            {
                error=DriveToolkit::PdfTools::AssemblePages(DriveToolkit::Utilities::QpdfPath(),
                    m_pageInputs,pages,*output,[p]{return p->IsCancelled();});
            }
            catch (const std::exception& e) { error=Localization::ConvertToWideString(e.what()); }
        });
        progress.ShowModal();
        if (!error.empty()) ShowMessageBox(Handle(),error,L"PDF not saved",MB_OK|MB_ICONWARNING);
        else if (ShowMessageBox(Handle(),*output+L"\n\nOpen the new PDF?",L"PDF saved",MB_YESNO|MB_ICONINFORMATION)==IDYES)
            ShellExecuteW(Handle(),L"open",output->c_str(),nullptr,nullptr,SW_SHOWNORMAL);
    }
    else if (id==QuickActions) { m_pageInputs.clear(); RefreshPageList(0); }
    else if (selected>=0 && selected<count)
    {
        if (id==LayoutButton) { m_pageInputs.erase(m_pageInputs.begin()+selected); RefreshPageList(selected); }
        else if ((id==ImportInventory && selected>0) || (id==ExtraButton && selected+1<count))
        {
            const int to=selected+(id==ImportInventory?-1:1);
            std::swap(m_pageInputs[selected],m_pageInputs[to]);
            RefreshPageList(to);
        }
    }
}

void CMainFrame::ChoosePdf()
{
    const auto chosen=CDialog::PickFile(CDialog::FilePickerMode::Open,L"PDF files (*.pdf)|*.pdf||",this,L"pdf");
    if(!chosen) return;
    m_pdfScratch.reset(); m_pdfTrialReady=false; m_pdfTargetMet=true;
    m_pdfSource=*chosen; m_pdfOutput.clear(); m_pdfPage=1; m_pdfPages=0; m_pdfCompare=false;
    m_pdfPreview.clear(); m_pdfPageOffsets.clear(); m_pdfScroll=m_pdfScrollMax=0; m_pdfResult.clear(); m_pdfInfo.clear(); m_pdfZoom=1; m_pdfPanX=m_pdfPanY=0;
    std::error_code sizeError;
    const auto bytes=std::filesystem::file_size(m_pdfSource,sizeError);
    m_pdfSourceMB=sizeError?0:static_cast<double>(bytes)/1000000.0;
    m_pdfTargetValid=false;
    SetPdfTarget(m_pdfSourceMB*0.5);
    m_pdfZoomButton.SetText(L"Fit width");
    PreviewPdf();
}

void CMainFrame::PreviewPdf()
{
    namespace pdf=DriveToolkit::PdfTools;
    if(m_pdfSource.empty()) return;
    const auto path=m_pdfCompare?m_pdfOutput:m_pdfSource;
    unsigned count=m_pdfPages;
    const auto oldPage=m_pdfPage;
    std::vector<std::vector<unsigned char>> images;
    CProgressDlg progress(0,CProgressDlg::Flags::None,this,[&](auto* p)
    {
        try
        {
            if(!count) count=pdf::PageCount(m_pdfSource,[p]{return p->IsCancelled();});
            const auto limit=std::min(10u,count);
            if(!limit) return;
            p->SetWorkProgress(L"Rendering first pages",0,0);
            images=pdf::RenderPreviewPages(path,limit,[p]{return p->IsCancelled();});
            if(images.empty()&&!p->IsCancelled())
            {
                p->SetWorkProgress(L"Rendering preview pages",0,limit);
                for(unsigned i=1;i<=limit&&!p->IsCancelled();++i)
                {
                    images.push_back(pdf::Render(path,i,[p]{return p->IsCancelled();},96));
                    p->Increment();
                }
            }
        }
        catch(...) {images.clear();}
    });
    progress.ShowModal();
    if(progress.WasCancelled()) return;
    m_pdfPreview.clear();m_pdfPageOffsets.clear();m_pdfScroll=m_pdfScrollMax=0;
    m_pdfPages=count;
    for(const auto& png:images)
    {
        std::unique_ptr<Gdiplus::Bitmap> bitmap;
        if(!png.empty())
        {
            CComPtr<IStream> stream;
            stream.Attach(SHCreateMemStream(png.data(),static_cast<UINT>(png.size())));
            if(stream)
            {
                std::unique_ptr<Gdiplus::Bitmap> decoded(Gdiplus::Bitmap::FromStream(stream));
                if(decoded&&decoded->GetLastStatus()==Gdiplus::Ok&&decoded->GetWidth()&&decoded->GetHeight()&&
                    static_cast<uint64_t>(decoded->GetWidth())*decoded->GetHeight()<=16000000)
                    bitmap.reset(decoded->Clone(0,0,static_cast<INT>(decoded->GetWidth()),static_cast<INT>(decoded->GetHeight()),PixelFormat32bppARGB));
            }
        }
        m_pdfPreview.push_back(std::move(bitmap));
    }
    m_pdfPage=std::clamp(oldPage,1u,std::max(1u,std::min(10u,count)));
    m_pdfInfo=count?std::format(L"{} · First {} of {} pages · Scroll to browse · Ctrl+scroll to zoom",
        m_pdfCompare?L"Compressed":L"Original",std::min(10u,count),count):L"Cannot read PDF page count";
    RefreshWorkspace();UpdateLayout();
    // The drawing pass computes the offsets; a requested page is restored there.
    Invalidate(false);
}

void CMainFrame::ScrollPdfToPage(unsigned page)
{
    if(m_pdfPageOffsets.empty()) return;
    m_pdfPage=std::clamp(page,1u,static_cast<unsigned>(m_pdfPageOffsets.size()));
    m_pdfScroll=std::clamp(m_pdfPageOffsets[m_pdfPage-1],0,m_pdfScrollMax);
    SyncPdfScrollBar();
    m_importButton.EnableWindow(m_pdfPage>1);
    m_extraButton.EnableWindow(m_pdfPage<std::min(10u,m_pdfPages));
    UpdatePaneText();
    ::InvalidateRect(Handle(),&m_pdfViewport,FALSE);
}

void CMainFrame::PaintPdf(HDC dc,const CRect& bounds)
{
    const int pad=ScaleForDpi(20),x=bounds.left+pad,right=int(bounds.right)-pad,top=bounds.top;
    const int side=std::min(ScaleForDpi(330),(right-x)/2),panel=right-side;
    const auto text=DarkMode::Color(DarkMode::ColorRole::WindowText);
    const auto muted=DarkMode::Color(DarkMode::ColorRole::DisabledText);
    DrawWorkspaceText(dc,CRect(x+ScaleForDpi(155),top+ScaleForDpi(91),panel-ScaleForDpi(6),top+ScaleForDpi(123)),
        m_pdfSource.empty()?L"Choose a local PDF":m_pdfSource.filename().wstring(),text);
    const int targetY=top+ScaleForDpi(128),gap=ScaleForDpi(6),half=(side-gap)/2;
    DrawWorkspaceText(dc,CRect(panel,top+ScaleForDpi(94),right,top+ScaleForDpi(123)),
        m_pdfSourceMB>0?std::format(L"Target size · Original {:.2f} MB",m_pdfSourceMB):std::wstring(L"Target size"),text);
    DrawWorkspaceText(dc,CRect(panel+half-ScaleForDpi(34),targetY+ScaleForDpi(34),panel+half,targetY+ScaleForDpi(58)),L"MB",text);
    DrawWorkspaceText(dc,CRect(right-ScaleForDpi(34),targetY+ScaleForDpi(34),right,targetY+ScaleForDpi(58)),L"%",text);
    if(m_pdfAdvanced)
    {
        constexpr std::array<const wchar_t*,6> labels{L"Method",L"Image / page DPI",L"Image quality",L"Mono image DPI",L"Colour",L"Image encoding"};
        for(size_t i=0;i<labels.size();++i)
        {
            const int advancedRow=std::clamp((int(bounds.bottom)-ScaleForDpi(52)-targetY-ScaleForDpi(132))/8,ScaleForDpi(17),ScaleForDpi(24));
            const int y=targetY+ScaleForDpi(130)+static_cast<int>(i)*advancedRow;
            DrawWorkspaceText(dc,CRect(panel,y,panel+std::min(ScaleForDpi(126),side/2),y+advancedRow),labels[i],text);
        }
    }
    else
        DrawWorkspaceText(dc,CRect(panel,targetY+ScaleForDpi(132),right,targetY+ScaleForDpi(157)),L"Target is approximate; preview before saving.",muted);
    const int bottom=int(bounds.bottom)-pad;
    const CRect preview(x,top+ScaleForDpi(166),panel-ScaleForDpi(14),std::max(top+ScaleForDpi(168),bottom-ScaleForDpi(78)));
    m_pdfViewport=preview;
    m_pdfViewport.right-=ScaleForDpi(15);
    const CBrush background(DarkMode::IsDarkModeActive()?RGB(35,39,45):RGB(230,234,239));
    FillRect(dc,&preview,background);
    if(!m_pdfPreview.empty()&&preview.Width()>0&&preview.Height()>0&&RectVisible(dc,&preview))
    {
        const int margin=ScaleForDpi(10),spacing=ScaleForDpi(28);
        const int pageWidth=std::max(1,m_pdfViewport.Width()-2*margin);
        const auto oldOffsets=m_pdfPageOffsets;
        m_pdfPageOffsets.clear();
        std::vector<int> heights;
        int total=margin;
        for(const auto& bitmap:m_pdfPreview)
        {
            m_pdfPageOffsets.push_back(total-margin);
            const int height=bitmap?std::max(1,static_cast<int>(pageWidth*m_pdfZoom*bitmap->GetHeight()/bitmap->GetWidth())):ScaleForDpi(100);
            heights.push_back(height);total+=height+spacing;
        }
        m_pdfScrollMax=std::max(0,total-preview.Height());
        if(oldOffsets.empty()&&m_pdfPage<=m_pdfPageOffsets.size()) m_pdfScroll=m_pdfPageOffsets[m_pdfPage-1];
        m_pdfScroll=std::clamp(m_pdfScroll,0,m_pdfScrollMax);
        Gdiplus::Graphics graphics(dc);
        graphics.SetClip(Gdiplus::Rect(m_pdfViewport.left,m_pdfViewport.top,m_pdfViewport.Width(),m_pdfViewport.Height()));
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        for(size_t i=0;i<m_pdfPreview.size();++i)
        {
            const int y=preview.top+margin+m_pdfPageOffsets[i]-m_pdfScroll;
            if(y+heights[i]+spacing<preview.top||y>preview.bottom) continue;
            const int width=static_cast<int>(pageWidth*m_pdfZoom);
            if(m_pdfPreview[i]) graphics.DrawImage(m_pdfPreview[i].get(),static_cast<int>(m_pdfViewport.left)+(m_pdfViewport.Width()-width)/2,y,width,heights[i]);
            Gdiplus::SolidBrush ink(Gdiplus::Color(255,DarkMode::IsDarkModeActive()?230:65,DarkMode::IsDarkModeActive()?230:65,DarkMode::IsDarkModeActive()?230:65));
            Gdiplus::Font font(L"Segoe UI",11.0f);
            const auto label=std::format(L"Page {}{}",i+1,m_pdfPreview[i]?L"":L" · Preview unavailable");
            graphics.DrawString(label.c_str(),-1,&font,Gdiplus::PointF(static_cast<float>(preview.left+margin),static_cast<float>(y+heights[i]+3)),&ink);
        }
        SyncPdfScrollBar();
    }
    else
    {
        auto rect=preview;
        const auto message=m_pdfSource.empty()?L"Select a PDF to preview its pages":L"Page preview unavailable";
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,text);
        DrawTextW(dc,message,-1,&rect,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
    }
    DrawWorkspaceText(dc,CRect(x,preview.bottom+ScaleForDpi(2),preview.right,bottom-ScaleForDpi(55)),m_pdfInfo,text);
    DrawWorkspaceText(dc,CRect(x,bottom-ScaleForDpi(55),preview.right,bottom-ScaleForDpi(34)),m_pdfResult,text);
    if(!m_pdfEngineAvailable)
        DrawWorkspaceText(dc,CRect(panel,bottom-ScaleForDpi(64),right,bottom-ScaleForDpi(36)),L"Ghostscript missing: use bundled image engine",muted);
}

void CMainFrame::SyncPdfScrollBar()
{
    if(!m_pdfScrollBar) return;
    const int height=std::max(1,m_pdfViewport.Height());
    SCROLLINFO info{sizeof(info),SIF_RANGE|SIF_PAGE|SIF_POS|SIF_DISABLENOSCROLL};
    info.nMin=0;info.nMax=m_pdfScrollMax+height-1;info.nPage=height;info.nPos=m_pdfScroll;
    ::SetScrollInfo(m_pdfScrollBar,SB_CTL,&info,TRUE);
}

LRESULT CMainFrame::OnPdfScrollBar(WPARAM action,LPARAM control)
{
    if(reinterpret_cast<HWND>(control)!=m_pdfScrollBar||m_workspacePage!=Pdf) return 0;
    int next=m_pdfScroll;
    SCROLLINFO info{sizeof(info),SIF_TRACKPOS};
    switch(LOWORD(action))
    {
    case SB_LINEUP: next-=ScaleForDpi(80);break;
    case SB_LINEDOWN: next+=ScaleForDpi(80);break;
    case SB_PAGEUP: next-=m_pdfViewport.Height();break;
    case SB_PAGEDOWN: next+=m_pdfViewport.Height();break;
    case SB_TOP: next=0;break;
    case SB_BOTTOM: next=m_pdfScrollMax;break;
    case SB_THUMBTRACK: case SB_THUMBPOSITION:
        if(::GetScrollInfo(m_pdfScrollBar,SB_CTL,&info)) next=info.nTrackPos;
        break;
    default:return 0;
    }
    m_pdfScroll=std::clamp(next,0,m_pdfScrollMax);
    if(!m_pdfPageOffsets.empty())
        m_pdfPage=std::max(1u,static_cast<unsigned>(std::upper_bound(m_pdfPageOffsets.begin(),m_pdfPageOffsets.end(),m_pdfScroll+ScaleForDpi(8))-m_pdfPageOffsets.begin()));
    SyncPdfScrollBar();
    m_importButton.EnableWindow(m_pdfPage>1);
    m_extraButton.EnableWindow(m_pdfPage<std::min(10u,m_pdfPages));
    UpdatePaneText();
    ::InvalidateRect(Handle(),&m_pdfViewport,FALSE);
    return 0;
}

bool CMainFrame::OnPdfWheel(UINT keys,short delta,CPoint screen)
{
    if(m_workspacePage!=Pdf||m_pdfPreview.empty()||!m_pdfViewport.Contains(ToClient(screen))) return false;
    if(keys&MK_CONTROL)
    {
        const double next=std::clamp(m_pdfZoom*std::pow(1.15,delta/120.0),0.5,3.0);
        if(next!=m_pdfZoom)
        {
            m_pdfZoom=next;m_pdfPageOffsets.clear();
            m_pdfZoomButton.SetText(std::format(L"Fit ({:.0f}%)",next*100));
        }
    }
    else
    {
        m_pdfScroll=std::clamp(m_pdfScroll-static_cast<int>(ScaleForDpi(105)*delta/120.0),0,m_pdfScrollMax);
        if(!m_pdfPageOffsets.empty())
        {
            const auto page=std::upper_bound(m_pdfPageOffsets.begin(),m_pdfPageOffsets.end(),m_pdfScroll+ScaleForDpi(8));
            m_pdfPage=std::max(1u,static_cast<unsigned>(page-m_pdfPageOffsets.begin()));
            m_importButton.EnableWindow(m_pdfPage>1);
            m_extraButton.EnableWindow(m_pdfPage<std::min(10u,m_pdfPages));
            UpdatePaneText();
        }
    }
    SyncPdfScrollBar();
    ::InvalidateRect(Handle(),&m_pdfViewport,FALSE);
    return true;
}

void CMainFrame::CompressLocalPdf()
{
    namespace pdf=DriveToolkit::PdfTools;
    if(m_pdfSource.empty()) return;
    const auto choice=[&](int i,int n){return std::clamp(static_cast<int>(::SendMessageW(m_pdfSettings[i],CB_GETCURSEL,0,0)),0,n-1);};
    constexpr int dpi[]{150,200,250,300,400,600},quality[]{95,90,85,75,60,40},mono[]{300,600,1200};
    pdf::Settings s;
    s.mode=choice(0,4); if(s.mode==3) s.mode=5; s.dpi=dpi[choice(1,6)]; s.quality=quality[choice(2,6)]; s.mono=mono[choice(3,3)];
    s.color=choice(4,3); s.encoding=choice(5,2);
    s.flattenLayers=(s.mode==1||s.mode==5)&&::SendMessageW(m_pdfSettings[6],BM_GETCHECK,0,0)==BST_CHECKED;
    s.flattenAnnotations=s.mode!=2&&::SendMessageW(m_pdfSettings[7],BM_GETCHECK,0,0)==BST_CHECKED;
    if(s.mode==2 && ShowMessageBox(Handle(),L"Rasterisation converts every page to an image. Searchable text, editable vector drawings, layers and annotations will no longer remain editable. Continue?",
        L"Rasterize pages",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES) return;
    if(!m_pdfTargetValid||m_pdfTargetMB<=0)
    {
        ShowMessageBox(Handle(),L"Enter a positive target size or percentage no greater than the original PDF size.",L"Target file size",MB_OK|MB_ICONWARNING);
        return;
    }
    const auto target=static_cast<ULONGLONG>(std::max(1.0,std::round(m_pdfTargetMB*1000000.0)));
    auto scratch=std::make_shared<pdf::Scratch>();
    pdf::TargetResult result;
    const auto trials=pdf::Trials(s,target);
    const auto possibleFallbacks=s.mode==1&&s.color==0&&s.encoding==0&&!s.flattenLayers&&!s.flattenAnnotations?(target?3:1):0;
    CProgressDlg progress(trials.size()+possibleFallbacks,CProgressDlg::Flags::None,this,[&](auto* p)
    {
        p->SetWorkProgress(L"Optimizing PDF (image and structure trials)",0,trials.size()+possibleFallbacks);
        try { result=pdf::Optimize(DriveToolkit::Utilities::QpdfPath(),pdf::GhostscriptPath(),m_pdfSource,s,target,*scratch,
            [p]{return p->IsCancelled();},[p]{p->Increment();}); }
        catch(const std::exception& e){result.pdf.error=Localization::ConvertToWideString(e.what());}
    });
    progress.ShowModal();
    if(!result.pdf.error.empty()||result.pdf.output.empty())
    {
        ShowMessageBox(Handle(),result.pdf.error.empty()?L"Preview cancelled.":result.pdf.error,L"PDF compression",MB_OK|MB_ICONWARNING);
        return;
    }
    m_pdfScratch=std::move(scratch);m_pdfOutput=result.pdf.output;m_pdfCompare=true;m_pdfTrialReady=true;m_pdfTargetMet=result.met;
    const auto saving=result.pdf.before?100.0*(1.0-static_cast<double>(result.pdf.after)/result.pdf.before):0.0;
    m_pdfResult=std::format(L"{} → {} · {}",FormatBytes(result.pdf.before),FormatBytes(result.pdf.after),
        saving<0?std::format(L"{:.1f}% larger",-saving):saving>0?std::format(L"{:.1f}% smaller",saving):std::wstring(L"Unchanged"));
    if(result.actual.mode==6) m_pdfResult+=std::format(L" · Rasterized · {} DPI · quality {}",result.actual.dpi,result.actual.quality);
    else if(result.actual.mode==4) m_pdfResult+=L" · Adaptive image-only · Vector drawing commands preserved";
    else if(result.actual.mode==3) m_pdfResult+=std::format(L" · QPDF photo fallback · quality {}",result.actual.quality);
    else if(result.actual.mode!=0) m_pdfResult+=std::format(L" · {} DPI",result.actual.dpi);
    if(result.repaired) m_pdfResult+=L" · Unresolved layer markers repaired in temporary copy";
    if(target) m_pdfResult+=result.met?L" · Target met":L" · Target not met";
    PreviewPdf();
    if(target&&!result.met)
    {
        const auto note=m_pdfResult+L"\n\nSmallest successful trial is shown. Review the appearance before saving.";
        if(s.mode==1&&ShowMessageBox(Handle(),note+L"\n\nTry a smaller rasterized PDF? This removes searchable text and editable drawing content.",
            L"Target not reached",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES)
        {
            m_pdfAdvanced=true;::SetWindowTextW(m_pdfAdvancedToggle,L"Advanced settings  ▴");
            ::SendMessageW(m_pdfSettings[0],CB_SETCURSEL,2,0);
            OnPdfSettingsChanged(0);UpdateLayout();
            CompressLocalPdf();
        }
        else if(s.mode!=1) ShowMessageBox(Handle(),note,L"Target not reached",MB_OK|MB_ICONINFORMATION);
    }
}

void CMainFrame::SavePdfPreview()
{
    if(!m_pdfTrialReady||m_pdfOutput.empty()||!m_pdfScratch) return;
    const auto warning=m_pdfTargetMet?L"Save this exact compressed preview beside the original?":
        L"Target size was not reached. Save this exact preview anyway?";
    if(ShowMessageBox(Handle(),std::wstring(warning)+L"\n\nOriginal unchanged. Rewriting can affect signatures, forms and searchable text.",
        L"Save compressed PDF",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
    std::wstring error;
    std::filesystem::path saved;
    CProgressDlg progress(0,CProgressDlg::Flags::NoCancel,this,[&](auto*) {
        try {saved=DriveToolkit::PdfTools::SavePreview(m_pdfOutput,m_pdfSource,error);}
        catch(const std::exception& e){error=Localization::ConvertToWideString(e.what());}
    });
    progress.ShowModal();
    if(saved.empty()) {ShowMessageBox(Handle(),error,L"Save compressed PDF",MB_OK|MB_ICONWARNING);return;}
    m_pdfOutput=saved;m_pdfScratch.reset();m_pdfTrialReady=false;m_pdfResult=L"Saved: "+saved.filename().wstring();
    RefreshWorkspace();UpdateLayout();
    ShowMessageBox(Handle(),saved.wstring(),L"PDF saved",MB_OK|MB_ICONINFORMATION);
}

void CMainFrame::PackLocalDownloads()
{
    namespace util = DriveToolkit::Utilities;
    PWSTR downloads = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &downloads)))
    {
        ShowMessageBox(Handle(), L"The current user's Downloads folder is unavailable.", L"Pack Downloads", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::filesystem::path root(downloads);
    CoTaskMemFree(downloads);
    // Protect active inputs, the portable app and its engine/settings/logs from relocation.
    const std::vector<std::filesystem::path> protectedPaths{util::ExecutablePath(), util::QpdfPath(), GetAppFileName(L"ini"),
        GetAppFileName(L"log"), CWinDirStatModel::Get()->SnapshotPath(), m_filingList, m_transferSource, m_transferTarget, m_pdfSource, m_pdfOutput};
    util::PackPlan plan;
    CProgressDlg preview(0, CProgressDlg::Flags::None, this, [&](auto* p)
    {
        try { plan = util::PlanDownloads(root, protectedPaths, [p] { return p->IsCancelled(); }); }
        catch (const std::exception& error) { plan.error = Localization::ConvertToWideString(error.what()); }
    });
    preview.ShowModal();
    if (!plan.error.empty() || preview.WasCancelled() || plan.entries.empty())
    {
        ShowMessageBox(Handle(), plan.error.empty() ? L"No eligible items to pack." : plan.error, L"Pack Downloads", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::vector<std::wstring> rows;
    for (const auto& item : plan.entries) rows.push_back(L"Move: " + item.path.filename().wstring());
    for (const auto& item : plan.skipped) rows.push_back(L"Keep: " + item);
    const auto message = std::format(L"From: {}\nTo: {}\n\nMove {} top-level items (including entire folders). Keep {} skipped items.\n"
        L"Files are moved, not copied. Existing archives and protected items stay in place. Other applications may need updated paths.\n"
        L"Review the list. Continue?", plan.root.wstring(), plan.destination.wstring(), plan.entries.size(), plan.skipped.size());
    if (CMessageBoxDlg::Show(message, rows, L"", false, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2,
        this, CSize(620, 440), L"Review Downloads packing").nID != IDYES) return;
    util::PackResult result;
    CProgressDlg progress(plan.entries.size(), CProgressDlg::Flags::None, this, [&](auto* p)
    {
        try { result = util::PackDownloads(plan, [p] { return p->IsCancelled(); }, [p] { p->Increment(); }); }
        catch (const std::exception& error) { result.error = Localization::ConvertToWideString(error.what()); }
    });
    progress.ShowModal();
    const auto report = std::format(L"Moved: {} of {}\nLeft in Downloads: {} skipped, {} failed or changed.\n{}\n\n{}",
        result.moved, plan.entries.size(), plan.skipped.size(), result.failed.size(),
        result.cancelled ? L"Stopped. Completed moves remain in the archive." : result.error, plan.destination.wstring());
    if (!result.failed.empty())
        CMessageBoxDlg::Show(report, result.failed, L"", false, MB_OK | MB_ICONWARNING, this, CSize(620, 380), L"Downloads packing results");
    else ShowMessageBox(Handle(), report, L"Downloads packing results", MB_OK |
        (result.error.empty() && !result.cancelled ? MB_ICONINFORMATION : MB_ICONWARNING));
    if (result.moved && ShowMessageBox(Handle(), L"Open the new archive folder?", L"Pack Downloads", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
        ShellExecuteW(Handle(), L"open", plan.destination.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}


void CMainFrame::ConvertLocalMarkdown()
{
    namespace fs=std::filesystem;
    namespace util=DriveToolkit::Utilities;
    const auto engine=util::ExecutablePath().parent_path()/L"tools"/L"markitdown"/L"markitdown.exe";
    if (!DriveToolkit::PdfTools::Available(engine))
    {
        ShowMessageBox(Handle(),L"Extract the full portable ZIP to use MarkItDown.",L"Convert to Markdown",MB_OK|MB_ICONWARNING);
        return;
    }
    CComPtr<IFileOpenDialog> dialog;
    DWORD options=0;
    const COMDLG_FILTERSPEC filter{L"Documents and data",
        L"*.pdf;*.docx;*.pptx;*.xlsx;*.xls;*.csv;*.html;*.htm;*.json;*.xml;*.txt;*.epub;*.msg"};
    if (FAILED(dialog.CoCreateInstance(CLSID_FileOpenDialog)) || FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options|FOS_ALLOWMULTISELECT|FOS_FORCEFILESYSTEM|FOS_DONTADDTORECENT|FOS_FILEMUSTEXIST)) ||
        FAILED(dialog->SetFileTypes(1,&filter))) return;
    dialog->SetTitle(L"Select documents to convert to Markdown");
    if (FAILED(dialog->Show(Handle()))) return;
    CComPtr<IShellItemArray> items;
    DWORD count=0;
    if (FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count)) || !count) return;
    if (count>1000) { ShowMessageBox(Handle(),L"Select at most 1,000 documents at a time.",L"Convert to Markdown",MB_OK); return; }
    std::vector<fs::path> inputs;
    std::vector<std::wstring> rows;
    for (DWORD i=0;i<count;++i)
    {
        CComPtr<IShellItem> item;
        CComHeapPtr<wchar_t> path;
        if (FAILED(items->GetItemAt(i,&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path)) || !path) return;
        inputs.emplace_back(static_cast<const wchar_t*>(path));
        rows.push_back(inputs.back().wstring());
    }
    const auto chosen=CDialog::PickFolder(this);
    if (!chosen) return;
    const auto dest=fs::path(*chosen)/(L"Markdown_"+util::LocalStamp());
    const auto review=std::format(L"Convert {} selected files to UTF-8 Markdown using Microsoft MarkItDown.\n\nSave to a new folder:\n{}\n\nLocal conversion only. Original files stay unchanged. Scanned PDFs may need OCR; visual layout is not retained.",inputs.size(),dest.wstring());
    if (CMessageBoxDlg::Show(review,rows,L"",false,MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2,
        this,CSize(660,440),L"Review Markdown conversion").nID!=IDYES) return;
    if (!CreateDirectoryW(dest.c_str(),nullptr))
    {
        ShowMessageBox(Handle(),util::ErrorText(GetLastError()),L"Cannot create output folder",MB_OK|MB_ICONWARNING);
        return;
    }
    size_t converted=0;
    std::vector<std::wstring> results;
    CProgressDlg progress(inputs.size(),CProgressDlg::Flags::None,this,[&](auto* p)
    {
        for (const auto& input:inputs)
        {
            if (p->IsCancelled()) break;
            std::wstring error;
            fs::path output;
            try
            {
                util::Handle source(CreateFileW(input.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_OPEN_NO_RECALL,nullptr));
                BY_HANDLE_FILE_INFORMATION info{};
                if (!input.is_absolute() || !source.Valid() || !GetFileInformationByHandle(source.value,&info) ||
                    (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE)))
                    error=L"Cannot open this local document.";
                else
                {
                    DriveToolkit::PdfTools::Scratch scratch;
                    if (scratch.folder.empty()) error=L"Cannot prepare a temporary folder.";
                    else
                    {
                        const auto trial=scratch.folder/L"document.md";
                        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
                        util::Handle file(CreateFileW(trial.c_str(),GENERIC_WRITE,FILE_SHARE_READ,&security,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
                        if (!file.Valid()) error=util::ErrorText(GetLastError());
                        else
                        {
                            const auto started=GetTickCount64();
                            std::wstring diagnostic;
                            const auto code=util::RunQpdf(engine,{input.wstring()},file.value,
                                [&]{return p->IsCancelled()||GetTickCount64()-started>300000;},&diagnostic);
                            const bool flushed=FlushFileBuffers(file.value)!=FALSE;
                            file.Close();
                            scratch.Track(trial);
                            if (p->IsCancelled()) break;
                            if (code==ERROR_CANCELLED) error=L"Conversion timed out.";
                            else if (code || !flushed) error=diagnostic.empty()?L"MarkItDown could not extract this document.":diagnostic;
                            else
                            {
                                std::error_code ec;
                                const auto bytes=fs::file_size(trial,ec);
                                if (ec||!bytes||bytes>32ULL*1024*1024) error=L"No usable Markdown output.";
                                else
                                {
                                    const auto stem=input.stem().wstring();
                                    for (unsigned suffix=1;suffix<=1000;++suffix)
                                    {
                                        const auto name=stem+(suffix==1?L"":L" ("+std::to_wstring(suffix)+L")");
                                        const auto candidate=dest/(name+L".md"), partial=dest/(name+L".md.partial");
                                        if (GetFileAttributesW(candidate.c_str())!=INVALID_FILE_ATTRIBUTES ||
                                            GetFileAttributesW(partial.c_str())!=INVALID_FILE_ATTRIBUTES) continue;
                                        if (p->IsCancelled()) break;
                                        if (!CopyFileW(trial.c_str(),partial.c_str(),TRUE))
                                        { error=util::ErrorText(GetLastError()); break; }
                                        if (!MoveFileExW(partial.c_str(),candidate.c_str(),0))
                                        { error=util::ErrorText(GetLastError())+L" — partial: "+partial.filename().wstring(); break; }
                                        output=candidate; break;
                                    }
                                    if (output.empty()&&error.empty()) error=L"No available output name.";
                                }
                            }
                        }
                    }
                }
            }
            catch (const std::exception& e) { error=Localization::ConvertToWideString(e.what()); }
            if (!output.empty()) { ++converted; results.push_back(L"Saved: "+output.filename().wstring()); }
            else results.push_back(L"Not converted: "+input.filename().wstring()+L" — "+error);
            p->Increment();
        }
    });
    progress.ShowModal();
    const auto report=std::format(L"Converted {} of {} documents.{}\n\n{}",converted,inputs.size(),
        progress.WasCancelled()?L" Stopped; completed files are retained.":L"",dest.wstring());
    CMessageBoxDlg::Show(report,results,L"",false,MB_OK|(converted==inputs.size()?MB_ICONINFORMATION:MB_ICONWARNING),
        this,CSize(680,440),L"Markdown conversion results");
    if (converted && ShowMessageBox(Handle(),L"Open the Markdown output folder?",L"Convert to Markdown",MB_YESNO|MB_ICONQUESTION)==IDYES)
        ShellExecuteW(Handle(),L"open",dest.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}

void CMainFrame::OnWorkspaceCommand(UINT id)
{
    const auto* model = CWinDirStatModel::Get();
    if (id == 33509)
    {
        const auto app=DriveToolkit::Utilities::ExecutablePath().parent_path()/L"tools"/L"flat-explorer"/L"flat-explorer.exe";
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        PROCESS_INFORMATION child{};
        if (!app.is_absolute() || !CreateProcessW(app.c_str(),nullptr,nullptr,nullptr,FALSE,0,nullptr,
            app.parent_path().c_str(),&startup,&child))
            ShowMessageBox(Handle(),L"Cannot start Flat Explorer. Extract the full portable ZIP.",L"Flat Explorer",MB_OK|MB_ICONWARNING);
        else { CloseHandle(child.hThread); CloseHandle(child.hProcess); }
        return;
    }
    if (id == 33508) { ConvertLocalMarkdown(); return; }
    if (id >= 33500 && id <= 33504)
    {
        constexpr std::array pages{Start,Pdf,Downloads,PdfPages,Home};
        SelectWorkspace(pages[id-33500]);
    }
    else if (id == 33505 && m_workspacePage==Pdf) { m_pdfZoom=1; m_pdfPageOffsets.clear(); m_pdfZoomButton.SetText(L"Fit width"); Invalidate(false); }
    else if (id == 33507 && m_workspacePage==Pdf) SavePdfPreview();
    else if (id == 33506 && m_workspacePage==Pdf)
    {
        const auto& path=m_pdfCompare?m_pdfOutput:m_pdfSource;
        if(!path.empty()) ShellExecuteW(Handle(),L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
    }
    else if (id >= NavFirst + Analyzer && id <= NavFirst + PdfPages)
        SelectWorkspace(id - NavFirst);
    else if (m_workspacePage == Pdf)
    {
        if (id == ScanButton) ChoosePdf();
        else if (id == ImportInventory && m_pdfPage>1) ScrollPdfToPage(m_pdfPage-1);
        else if (id == ExtraButton && m_pdfPage<std::min(10u,m_pdfPages)) ScrollPdfToPage(m_pdfPage+1);
        else if (id == QuickActions && !m_pdfOutput.empty()) { m_pdfCompare=!m_pdfCompare; PreviewPdf(); }
        else if (id == RunCopy) CompressLocalPdf();
    }
    else if (m_workspacePage == PdfPages) EditPdfPages(id);
    else if (m_workspacePage == Downloads && id == ExtraButton) PackLocalDownloads();
    else if (m_workspacePage == Analyzer || m_workspacePage == Start)
    {
        if (id == FitGraph && m_workspacePage == Analyzer) { m_folderGraph.ResetViewport(); return; }
        SelectWorkspace(Analyzer);
        if (id == ScanButton) SendMessage(WM_COMMAND, model->IsScanRunning() ? ID_SCAN_STOP : ID_FILE_SELECT, 0);
        if (id == ImportInventory && !model->IsScanRunning()) SendMessage(WM_COMMAND, ID_LOAD_RESULTS, 0);
        if (id == ExportButton && model->IsScanSettled()) SendMessage(WM_COMMAND, ID_SAVE_RESULTS, 0);
    }
    else if (m_workspacePage == Explorer && id == ImportInventory) CWinDirStatModel::Get()->VerifyInventory();
    else if (m_workspacePage == Audit && IsAuditReady())
    {
        if (id == LayoutButton)
        {
            if (m_comparePhotos)
            {
                m_comparePhotos = false;
                RefreshWorkspace();
                UpdateLayout();
            }
            else
            {
                NumberOptionDialog dialog(this, L"Photo Audit", L"Selection percentage", m_photoAuditPercent, 1, 100);
                if (dialog.ShowModal() != IDOK) return;
                m_photoAuditPercent = dialog.value;
                RefreshWorkspace();
                Invalidate(false);
            }
        }
        else if (id == FolderOptions) ShowFolderOptions();
        else if (id == QuickActions) ExportPhotoFilingList(true);
        else if (id == ExportButton) ExportPhotoFilingList();
    }
    else if (m_workspacePage == Transfer)
    {
        if (id == ImportInventory)
        {
            auto menu = CMenu::CreatePopup();
            menu.Append(MF_STRING | (m_randomPercent ? 0 : MF_CHECKED), 1, L"All listed files");
            menu.Append(MF_STRING | (m_randomPercent ? MF_CHECKED : 0), 2, L"Random percentage…");
            const auto anchor = m_importButton.GetWindowRect();
            const auto method = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left,anchor.bottom}, this);
            if (!method) return;
            if (method == 2)
            {
                NumberOptionDialog dialog(this, L"Random sample", L"Approximate percentage of listed files",
                    m_randomPercent ? m_randomPercent : 20, 1, 99);
                if (dialog.ShowModal() != IDOK) return;
                m_randomPercent = dialog.value;
                std::random_device entropy;
                m_sampleSeed = (static_cast<std::uint64_t>(entropy()) << 32) | entropy();
            }
            else if (!std::exchange(m_randomPercent,0u)) return;
            RefreshCopyPreview();
        }
        if (id == FitGraph || id == LayoutButton)
        {
            const bool adopt = id == FitGraph;
            if (m_copyPreviewReady && adopt == m_adoptFilingLayout) return;
            m_adoptFilingLayout = adopt;
            RefreshCopyPreview();
        }
        if (id == FlattenFolders)
        {
            auto menu = CMenu::CreatePopup();
            menu.Append(MF_STRING | (m_flattenThreshold == 0 ? MF_CHECKED : 0), 1, L"Off");
            menu.Append(MF_STRING | (m_flattenThreshold == 1 ? MF_CHECKED : 0), 2, L"Flatten folders with at most 1 selected file");
            menu.Append(MF_STRING | (m_flattenThreshold == 3 ? MF_CHECKED : 0), 3, L"Flatten folders with at most 3 selected files");
            const auto anchor = m_flattenButton.GetWindowRect();
            const auto choice = menu.ShowPopup(TPM_RETURNCMD | TPM_LEFTALIGN, POINT{anchor.left,anchor.bottom}, this);
            if (!choice || choice > 3) return;
            constexpr std::array thresholds{0u, 1u, 3u};
            const auto threshold = thresholds[choice - 1];
            if (m_copyPreviewReady && threshold == m_flattenThreshold) return;
            m_flattenThreshold = threshold;
            RefreshCopyPreview();
        }
        if (id == ExportButton)
        {
            if (ImportFilingLists())
            {
                RefreshCopyPreview();
                if (m_copyPreviewReady) RememberFilingList(m_transferSource,m_filingList);
                UpdateLayout();
            }
        }
        if (id == ScanButton && m_copyPreviewReady && !m_sourceFromList)
            if (auto source = CDialog::PickFolder(this, m_transferSource)) { m_transferSource = *source; RefreshCopyPreview(); }
        if (id == ExtraButton)
            if (auto target = CDialog::PickFolder(this, m_transferTarget)) { m_transferTarget = *target; m_copyStatus = m_copySelection; }
        if (id == RunCopy && m_copyPreviewReady && !m_filingList.empty()) RunTransfer();
        RefreshWorkspace();
    }
}

void CMainFrame::OnUpdateWorkspaceTreemap(CCmdUI* action) const
{
    action->Enable(CWinDirStatModel::Get()->IsScanSettled());
}

void CMainFrame::PollWorkspace()
{
    const auto* model = CWinDirStatModel::Get();
    if (!model || !m_workspaceReady || model->IsScanRunning() != m_workspaceRunning ||
        model->IsScanSettled() != m_workspaceScanSettled || model->HasRootItem() != m_workspaceHasRoot ||
        model->IsLoadedInventory() != m_workspaceLoaded || model->GetRootItem() != m_graphRoot)
    {
        RefreshWorkspace();
        return;
    }
    // The first visible tick may be the first opportunity to save a startup scan.
    if (m_workspaceScanSettled && !m_workspaceLoaded && ::IsWindowVisible(Handle()))
        CWinDirStatModel::Get()->AutoSaveInventory();
    if (m_workspacePage == Start && GetTickCount64() >= m_driveRefreshAt)
        ::InvalidateRect(Handle(),&m_workspace,FALSE);
    if (m_workspacePage == Start) UpdatePaneText();
    if (ShowsExplorer() && m_savedListUntil && GetTickCount64() >= m_savedListUntil)
    {
        m_savedListUntil = 0;
        UpdatePaneText();
    }
}

void CMainFrame::RefreshWorkspace()
{
    if (!m_advancedButton.Handle()) return;
    const auto* model = CWinDirStatModel::Get();
    if (model && model->IsScanSettled() && !model->IsLoadedInventory() && ::IsWindowVisible(Handle())) CWinDirStatModel::Get()->AutoSaveInventory();
    const bool settled = model && model->IsScanSettled();
    const bool running = model && model->IsScanRunning();
    m_workspaceReady = true;
    m_workspaceRunning = running;
    m_workspaceLoaded = model && model->IsLoadedInventory();
    const auto label = [](CWorkspaceButton& button, const wchar_t* text)
    {
        if (button.GetText() != text) button.SetText(text);
    };
    m_navigation[1].EnableWindow(settled && m_workspaceLoaded);
    m_navigation[3].EnableWindow(settled);
    m_scanButton.active = m_workspacePage == Start || m_workspacePage == Pdf ||
        (m_workspacePage == Analyzer && !running && !settled);
    m_extraButton.active = m_workspacePage == Downloads;
    m_exportButton.active = m_workspacePage == Audit ||
        (m_workspacePage == Transfer && !m_copyPreviewReady && !m_randomPercent);
    m_quickButton.active = false;
    m_scanButton.EnableWindow(m_workspacePage != Pdf || !running);
    m_extraButton.EnableWindow(m_workspacePage == Pdf ? !running && m_pdfPage < std::min(10u,m_pdfPages) :
        m_workspacePage != Downloads || !running);
    m_importButton.EnableWindow(m_workspacePage == Transfer ? (m_copyPreviewReady || m_randomPercent != 0) :
        !running && (m_workspacePage != Pdf || m_pdfPage > 1));
    m_exportButton.EnableWindow(m_workspacePage == Transfer || settled);
    m_layoutButton.EnableWindow(m_workspacePage != Audit || settled);
    m_quickButton.EnableWindow(m_workspacePage != Pdf || (!running && !m_pdfOutput.empty()));
    switch (m_workspacePage)
    {
    case Start:
    case Analyzer:
        label(m_scanButton,running ? L"Stop scan" : L"Scan drive or folder…");
        label(m_importButton,L"Open saved scan…");
        label(m_exportButton,L"Save scan as…");
        label(m_fitGraph,L"Fit all");
        m_fitGraph.EnableWindow(settled);
        m_fitGraph.active = false;
        break;
    case Explorer:
        label(m_importButton,L"Verify / update…");
        break;
    case Transfer:
    {
        const auto sample = m_randomPercent ? std::format(L"Random sample · {}% ▾",m_randomPercent) : std::wstring(L"All listed files ▾");
        for (auto* button : {&m_fitGraph,&m_layoutButton})
            button->EnableWindow(m_copyPreviewReady);
        m_flattenButton.EnableWindow(m_copyPreviewReady || m_flattenThreshold != 0);
        label(m_scanButton,L"Choose source…");
        label(m_importButton,sample.c_str());
        label(m_exportButton,L"Import filing lists…");
        label(m_extraButton,L"Set destination…");
        label(m_fitGraph,L"Use filing list layout");
        label(m_layoutButton,L"Keep source folders");
        const auto flatten = m_flattenThreshold ?
            std::format(L"Flatten folders: ≤{} {} ▾",m_flattenThreshold,m_flattenThreshold==1?L"file":L"files") :
            std::wstring(L"Flatten folders: Off ▾");
        label(m_flattenButton,flatten.c_str());
        label(m_copyButton,L"Review & copy…");
        m_copyButton.EnableWindow(m_copyPreviewReady && !m_filingList.empty() && !m_transferSource.empty() && !m_transferTarget.empty());
        break;
    }
    case Audit:
        label(m_exportButton,L"Export photo list…");
        label(m_layoutButton,m_comparePhotos ? L"Back to photos" : std::format(L"Selection: {}%", m_photoAuditPercent).c_str());
        label(m_quickButton,L"Preview sample");
        label(m_folderOptions,L"Advanced settings…");
        m_layoutButton.active = false;
        m_quickButton.EnableWindow(settled && !m_comparePhotos);
        break;
    case PdfPages:
    {
        const int count=static_cast<int>(m_pageInputs.size());
        const int selected=static_cast<int>(::SendMessageW(m_pageList,LB_GETCURSEL,0,0));
        m_scanButton.active=count==0;
        label(m_scanButton,L"Add PDFs…");
        label(m_importButton,L"Move up");
        label(m_extraButton,L"Move down");
        label(m_layoutButton,L"Remove from list");
        label(m_quickButton,L"Clear list");
        label(m_copyButton,count==1?L"Extract pages…":L"Merge PDFs…");
        m_importButton.EnableWindow(selected>0);
        m_extraButton.EnableWindow(selected>=0 && selected+1<count);
        m_layoutButton.EnableWindow(selected>=0);
        m_layoutButton.active=false;
        m_quickButton.EnableWindow(count>0);
        m_copyButton.EnableWindow(count>0);
        break;
    }
    case Downloads:
        label(m_extraButton,L"Pack Downloads…");
        break;
    case Pdf:
        label(m_scanButton,L"Choose PDF…");
        label(m_importButton,L"Previous");
        label(m_extraButton,L"Next");
        label(m_quickButton,m_pdfCompare ? L"Show original" : L"Show compressed");
        label(m_copyButton,L"Try compression");
        m_copyButton.EnableWindow(!running && !m_pdfSource.empty());
        m_pdfZoomButton.EnableWindow(!m_pdfPreview.empty());
        m_pdfOpenButton.EnableWindow(!m_pdfSource.empty());
        m_pdfSaveButton.EnableWindow(!running && m_pdfTrialReady);
        m_pdfSaveButton.active = m_pdfTrialReady;
        OnPdfSettingsChanged(0);
        break;
    }
    const auto* graphRoot = model && model->HasRootItem() ? model->GetRootItem() : nullptr;
    const bool hasRoot = model && model->HasRootItem();
    if (hasRoot != std::exchange(m_workspaceHasRoot, hasRoot))
    {
        if(hasRoot && m_workspacePage==Home) { SelectWorkspace(Analyzer); return; }
        UpdateLayout();
    }
    if (graphRoot != std::exchange(m_graphRoot, graphRoot)) m_folderGraph.Reset();
    if (ShowsExplorer() && !m_explorerDetails) m_explorer.RefreshInventory();
    if (settled != std::exchange(m_workspaceScanSettled, settled))
    {
        m_folderGraph.InvalidateInventory();
        UpdateLayout();
        m_visualizationPane->Invalidate(false);
        m_folderGraph.Invalidate(false);
    }
    UpdatePaneText();
    ::InvalidateRect(Handle(), &m_workspace, FALSE);
}

HBRUSH CMainFrame::OnWorkspaceColor(CDC* dc, WindowRef window, UINT type)
{
    if ((m_workspacePage == Pdf || m_workspacePage == PdfPages) && !DarkMode::IsHighContrastActive())
    {
        if (const auto brush = DarkMode::OnCtlColor(dc,type))
        {
            if (!::IsWindowEnabled(window.Handle()))
                dc->SetTextColor(DarkMode::Color(DarkMode::ColorRole::DisabledText));
            return brush;
        }
    }
    return reinterpret_cast<HBRUSH>(CallDefaultHandler());
}

void CMainFrame::OnWorkspacePaint()
{
    CPaintDC dc(this);
    if (!m_scanButton.Handle()) return;
    const auto bounds = m_workspace;
    const int pad = ScaleForDpi(20), gap = ScaleForDpi(8), top = bounds.top;
    const int x = bounds.left + pad, right = int(bounds.right) - pad;
    dc.FillSolidRect(bounds, Surface(false));
    dc.FillSolidRect(CRect(bounds.left, top, bounds.right, top + ScaleForDpi(40)), Surface(true));
    dc.FillSolidRect(CRect(bounds.left, top + ScaleForDpi(40), bounds.right, top + ScaleForDpi(41)),
        DarkMode::Color(DarkMode::ColorRole::Edge));
    if (right <= x) return;
    const HDC hdc = dc;
    const GdiObjectSelection font(hdc, GetAppFont(Handle()));
    const auto text = DarkMode::Color(DarkMode::ColorRole::WindowText);
    {
        const CFont heading(-ScaleForDpi(20), FW_SEMIBOLD, wds::strFontSegoeUI);
        const GdiObjectSelection titleFont(hdc, &heading);
        DrawWorkspaceText(hdc, CRect(x, top + ScaleForDpi(48), ShowsExplorer() ? right - ScaleForDpi(170) : right, top + ScaleForDpi(84)),
            m_workspacePage == Start ? L"Connected drives" : m_workspacePage == Analyzer ? L"Analysis" : m_workspacePage == Transfer ? L"Copy" :
            m_workspacePage == Audit ? L"Photo Audit" : m_workspacePage == Pdf ? L"PDF compression" : m_workspacePage == Downloads ? L"Pack Downloads" : m_workspacePage == Home ? L"DriveToolkit" : m_workspacePage == PdfPages ? L"Merge & extract PDFs" : L"Select files and folders", text);
    }
    if (m_workspacePage == Home) return;
    if (m_workspacePage == Pdf) { PaintPdf(hdc,bounds); return; }
    if (m_workspacePage == PdfPages)
    {
        DrawWorkspaceText(hdc,CRect(x,top+ScaleForDpi(87),right,top+ScaleForDpi(116)),
            m_pageInputs.empty()?L"Add one PDF to extract pages or several to merge in order.":
            m_pageInputs.size()==1?L"Enter the page numbers below or add another PDF to merge.":
            L"Files merge from top to bottom. Select a file to change its position.",text);
        const int foot=int(bounds.bottom)-pad;
        DrawWorkspaceText(hdc,CRect(x,foot-ScaleForDpi(32),right-ScaleForDpi(205),foot),
            m_pageInputs.size()==1?L"Pages":L"Save as a new PDF. Original files stay unchanged.",text);
        return;
    }
    if (m_workspacePage == Downloads)
    {
        DrawWorkspaceText(hdc,CRect(x,top+ScaleForDpi(91),right,top+ScaleForDpi(125)),
            L"Preview and move Downloads into a new timestamped folder.",text);
        return;
    }
    if (ShowsExplorer() && !m_explorerDetails)
    {
        const std::filesystem::path snapshot(CWinDirStatModel::Get()->SnapshotPath());
        DrawWorkspaceText(hdc, CRect(x, top + ScaleForDpi(80), right - ScaleForDpi(145), top + ScaleForDpi(106)),
            snapshot.filename().native() + L"    ·    " + snapshot.parent_path().native(), text);
        return;
    }
    if (m_workspacePage == Start)
    {
        struct Volume { std::wstring label; ULONGLONG size, free; };
        static std::vector<Volume> volumes;
        static std::future<std::vector<Volume>> reading;
        static ULONGLONG nextRead = 0;
        if (reading.valid() && reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            volumes = reading.get();
        if (!reading.valid() && GetTickCount64() >= nextRead)
        {
            nextRead = GetTickCount64() + 15000;
            reading = std::async(std::launch::async, [] {
                std::vector<Volume> result;
                const auto mask = GetLogicalDrives();
                for (unsigned i = 0; i < 26; ++i) if (mask & (1u << i))
                {
                    std::wstring path = L"A:\\";
                    path[0] += static_cast<wchar_t>(i);
                    ULARGE_INTEGER total{}, free{};
                    GetDiskFreeSpaceExW(path.c_str(), nullptr, &total, &free);
                    wchar_t label[MAX_PATH]{};
                    GetVolumeInformationW(path.c_str(),label,MAX_PATH,nullptr,nullptr,nullptr,nullptr,0);
                    const auto type = GetDriveTypeW(path.c_str());
                    const std::wstring name = *label ? label : type == DRIVE_REMOVABLE ? L"Removable drive" :
                        type == DRIVE_REMOTE ? L"Network drive" : type == DRIVE_CDROM ? L"Optical drive" : L"Local disk";
                    result.push_back({name + L" (" + path.substr(0,2) + L")", total.QuadPart, free.QuadPart});
                }
                return result;
            });
        }
        m_driveRefreshAt = reading.valid() ? 0 : nextRead;
        m_driveStatus = volumes.empty() && reading.valid() ? L"Checking drives…" :
            std::format(L"{} connected {}",FormatCount(volumes.size()),volumes.size()==1?L"drive":L"drives");
        const int columns = right-x >= ScaleForDpi(560) ? 2 : 1;
        const int width = std::min(ScaleForDpi(410),(right-x-gap*(columns-1))/columns);
        const int height = ScaleForDpi(86);
        const int first = top+ScaleForDpi(145);
        if (volumes.empty()) DrawWorkspaceText(hdc,CRect(x,first,right,first+ScaleForDpi(28)),
            reading.valid() ? L"Reading drive capacities…" : L"No connected drives found.",text);
        for (size_t i=0; i<volumes.size(); ++i)
        {
            const auto& drive = volumes[i];
            const int left = x+static_cast<int>(i%columns)*(width+gap), y = first+static_cast<int>(i/columns)*(height+gap);
            const CRect card(left,y,left+width,y+height);
            dc.FillSolidRect(card,DarkMode::Color(DarkMode::ColorRole::Window));
            const CBrush outline(DarkMode::Color(DarkMode::ColorRole::Shadow));
            FrameRect(hdc,&card,outline);
            const int inner = left+2*gap, end = left+width-2*gap;
            const int labelEnd = drive.size ? end-ScaleForDpi(98) : end;
            DrawWorkspaceText(hdc,CRect(inner,y+gap,labelEnd,y+ScaleForDpi(31)),drive.label,text);
            if (drive.size)
            {
                const auto usage = std::format(L"{:.0f}% used",100.0*(1.0-double(drive.free)/drive.size));
                CRect percent(labelEnd,y+gap,end,y+ScaleForDpi(31));
                DrawTextW(hdc,usage.c_str(),-1,&percent,DT_RIGHT|DT_SINGLELINE|DT_VCENTER);
            }
            const int bar = y+ScaleForDpi(39);
            dc.FillSolidRect(CRect(inner,bar,end,bar+ScaleForDpi(6)),DarkMode::Color(DarkMode::ColorRole::Control));
            if (drive.size) dc.FillSolidRect(CRect(inner,bar,inner+static_cast<int>((end-inner)*(1.0-double(drive.free)/drive.size)),bar+ScaleForDpi(6)),
                !DarkMode::IsHighContrastActive() && drive.free<drive.size/10 ?
                    (DarkMode::IsDarkModeActive()?RGB(248,173,83):RGB(184,92,15)) : Accent());
            DrawWorkspaceText(hdc,CRect(inner,bar+gap,end,y+height-gap),
                drive.size ? FormatBytes(drive.free)+L" free of "+FormatBytes(drive.size) : L"Capacity unavailable",text);
        }
        return;
    }
    const auto* model = CWinDirStatModel::Get();
    const auto* root = model ? model->GetRootItem() : nullptr;
    if (m_workspacePage == Transfer)
    {
        const int col = (right - x - 2*gap) / 3;
        const auto file = std::filesystem::path(m_filingList).filename().wstring();
        DrawWorkspaceText(hdc,CRect(x+ScaleForDpi(75),top+ScaleForDpi(50),
            right-(m_copyPreviewReady && !m_sourceFromList ? col+gap : 0),top+ScaleForDpi(84)),
            file.empty() ? L"Import a filing list to begin" : file,text);
        auto field = [&](int index,const wchar_t* caption,const std::wstring& value) {
            const int left = x + index*(col+gap);
            const CFont heading(-ScaleForDpi(14),FW_SEMIBOLD,wds::strFontSegoeUI);
            {
                const GdiObjectSelection title(hdc,&heading);
                DrawWorkspaceText(hdc, CRect(left,top+ScaleForDpi(91),left+col,top+ScaleForDpi(114)),caption,text);
            }
            CRect line(left,top+ScaleForDpi(114),left+col,top+ScaleForDpi(142));
            DrawTextW(hdc,value.c_str(),-1,&line,DT_PATH_ELLIPSIS|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX);
        };
        field(0,L"1   Source",m_transferSource.empty()?L"Choose a filing list":m_transferSource);
        field(1,L"2   Destination",m_transferTarget.empty()?L"Choose a folder":m_transferTarget);
        field(2,L"3   Sampling",m_copySelection);
        DrawWorkspaceText(hdc,CRect(x,top+ScaleForDpi(221),right,top+ScaleForDpi(243)),
            L"Flattening works with either layout and changes only the destination.",text);
        const int pane=(right-x-gap)/2;
        DrawWorkspaceText(hdc,CRect(x,top+ScaleForDpi(247),x+pane-ScaleForDpi(65),top+ScaleForDpi(274)),std::format(L"Source preview · L{}",m_copyLayer[0]),text);
        DrawWorkspaceText(hdc,CRect(x+pane+gap,top+ScaleForDpi(247),right-ScaleForDpi(65),top+ScaleForDpi(274)),std::format(L"Destination preview · L{}",m_copyLayer[1]),text);
        DrawWorkspaceText(hdc,CRect(x,top+ScaleForDpi(270),x+pane,top+ScaleForDpi(286)),L"Name",text);
        DrawWorkspaceText(hdc,CRect(x+pane+gap,top+ScaleForDpi(270),right,top+ScaleForDpi(286)),L"Name                          Files / folders / size",text);
        return;
    }
    if (m_workspacePage == Audit)
    {
        const auto* scope = m_folderGraph.Scope();
        if (scope) DrawWorkspaceText(hdc, CRect(x, top + ScaleForDpi(76), right, top + ScaleForDpi(105)), L"Sample folder    " + scope->GetPath(), text);
        if (m_comparePhotos)
        {
            const int half = (right-x-gap)/2;
            const auto strip = [&](int left,const std::vector<std::wstring>& photos) {
                const int size = ScaleForDpi(58);
                int offset = 0;
                for (const auto& path : photos)
                {
                    if (offset+size > half) break;
                    if (const auto picture = m_folderGraph.Thumbnail(path))
                    {
                        Gdiplus::Graphics graphics(hdc);
                        graphics.DrawImage(picture.get(),left+offset,top+ScaleForDpi(186),size,size);
                    }
                    offset += size+gap;
                }
            };
            strip(x,m_beforePhotos);
            strip(x+half+gap,m_afterPhotos);
            DrawWorkspaceText(hdc,CRect(x,top+ScaleForDpi(151),x+half,top+ScaleForDpi(184)),m_beforeLabel,text);
            DrawWorkspaceText(hdc,CRect(x+half+gap,top+ScaleForDpi(151),right,top+ScaleForDpi(184)),m_afterLabel,text);
        }
        return;
    }
    if (m_workspacePage != Analyzer) return;
    const auto title = model && model->IsScanRunning() ? L"Scanning…" : model && model->IsScanSettled() ?
        L"Scan ready. Open Explorer to select files." : L"Choose a drive or folder, or continue from a saved scan.";
    DrawWorkspaceText(hdc, CRect(x, top + ScaleForDpi(82), right, top + ScaleForDpi(108)), title, text);
    if (root)
        DrawWorkspaceText(hdc, CRect(x, top + ScaleForDpi(105), right, top + ScaleForDpi(133)),
            std::format(L"Root folder    {}    ·    {} files", root->GetPath(), FormatCount(root->GetFilesCount())), text);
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
    const auto* model = CWinDirStatModel::Get();
    const auto* root = model->IsScanSettled() ? model->GetRootItem() : nullptr;
    std::wstring status, summary;
    switch (m_workspacePage)
    {
    case Home: status=L"Choose a module"; break;
    case Pdf:
        status = L"Offline PDF compression";
        if (m_pdfPages) summary = std::format(L"Page {} of {}",m_pdfPage,m_pdfPages);
        break;
    case Downloads: status=L"Preview before moving downloads"; break;
    case PdfPages:
        status=L"Page copies may lose bookmarks, forms and digital signatures";
        summary=std::format(L"{} {}",m_pageInputs.size(),m_pageInputs.size()==1?L"PDF":L"PDFs");
        break;
    case Start:
        status = L"Choose a drive or open a saved scan";
        summary = m_driveStatus;
        break;
    case Analyzer:
        status = model->IsScanRunning() ? L"Scanning…" : root ? L"Drag to pan · Scroll to zoom · Ctrl+scroll faster · Hover for details · Fit all" : L"Ready to scan";
        if (root) summary = std::format(L"{} folders · {} files · {}",FormatCount(root->GetFoldersCount()),
            FormatCount(root->GetFilesCount()),FormatBytes(root->GetSizeLogical()));
        break;
    case Explorer:
        status = GetTickCount64() < m_savedListUntil ? m_savedListStatus : L"Saved scan";
        if (root) summary = std::format(L"Inventory · {} files · {}",FormatCount(root->GetFilesCount()),
            FormatBytes(root->GetSizeLogical()));
        break;
    case Transfer:
        status = !m_copyPreviewReady ? L"Choose a filing list" : m_transferSource.empty() ? L"Choose a source" :
            m_transferTarget.empty() ? L"Choose a destination" : L"Ready to review copy";
        summary = m_copyStatus;
        break;
    case Audit:
        status = m_comparePhotos ? m_beforeLabel : L"Choose a percentage, then preview or export the sample.";
        if (m_comparePhotos) summary = m_afterLabel;
        break;
    }
    CClientDC dc(this);
    const GdiObjectSelection selectFont(&dc,GetAppFont(m_hWnd));
    SetStatusPaneText(dc,CStatusBar::PaneId::Idle,status);
    SetStatusPaneText(dc,CStatusBar::PaneId::Size,summary,150);
    m_wndStatusBar.SetPaneText(CStatusBar::PaneId::Ram,L"",0);
    LayoutProgress();
}

void CMainFrame::OnSize(const UINT nType, const int cx, const int cy)
{
    CFrameWnd::OnSize(nType, cx, cy);
    LayoutProgress();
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
    SelectWorkspace(Analyzer);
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
}

void CMainFrame::OnUpdateWatcherAutoScroll(CCmdUI* pCmdUI)
{
    pCmdUI->Enable(true);
    pCmdUI->SetCheck(COptions::WatcherAutoScroll);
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
    ID_VIEW_FONT_SIZE_USE_WINDOWS - ID_VIEW_FONT_SIZE_100 == 5);

static constexpr int SizePercentFromCommand(const UINT commandId, const UINT firstCommand) noexcept
{
    const UINT index = commandId - firstCommand;
    assert(commandId >= firstCommand && std::cmp_less(index, sizePercents.size()));
    return sizePercents[index];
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
    // Menu item measurements remain cached until the menu closes.
    if (fontPercent != previousPercent) EndMenu();
    COptions::RescaleFontDependentState(previousPercent, fontPercent);
    SetFontSizePercent(fontPercent);
    DrawTextCache::Get().ClearCache();
    ApplyAppFont(m_hWnd, previousPercent);
    UpdatePaneText();
    RedrawWindow(RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE | RDW_ALLCHILDREN);
}

void CMainFrame::OnSysColorChange()
{
    // Redraw menus for dark mode
    if (DarkMode::SetAppDarkMode()) EndMenu();
    DrawTextCache::Get().ClearCache();
    if (m_explorer.Handle()) m_explorer.RefreshTheme();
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

    Localization::UpdateDialogs(*this);
    UpdateFrameTitleForScan();

    return true;
}

void CMainFrame::OnToolsWatcher()
{
    const bool visible = !GetFileTabbedView()->IsTabVisible(FileTab::Watcher);
    GetFileTabbedView()->SetTabVisible(FileTab::Watcher, visible);
    if (visible)
    {
        SelectWorkspace(Explorer);
        m_explorerDetails = true;
        UpdateLayout();
        GetFileTabbedView()->SetActiveTab(FileTab::Watcher);
    }
}

static FileTab ToolTabForCommand(const UINT commandId)
{
    return commandId == ID_TOOLS_PERMISSIONS ? FileTab::Permissions : FileTab::StorageAnalytics;
}

void CMainFrame::OnToolsTab(const UINT commandId)
{
    const FileTab tab = ToolTabForCommand(commandId);
    m_fileTabbedView->SetTabVisible(tab, !m_fileTabbedView->IsTabVisible(tab));
    // A canceled permissions scan leaves the tab hidden.
    if (m_fileTabbedView->IsTabVisible(tab))
    {
        SelectWorkspace(Explorer);
        m_explorerDetails = true;
        UpdateLayout();
        m_fileTabbedView->SetActiveTab(tab);
    }
}

void CMainFrame::OnUpdateToolsTab(CCmdUI* pCmdUI) const
{
    const bool visible = m_fileTabbedView->IsTabVisible(ToolTabForCommand(pCmdUI->m_nID));
    pCmdUI->SetCheck(visible);
    pCmdUI->Enable(visible || CWinDirStatModel::Get()->IsScanSettled());
}

void CMainFrame::ShowExplorerTab(FileTab tab)
{
    if (!m_fileTabbedView->IsTabVisible(tab))
    {
        if (tab == FileTab::Duplicates)
            ShowMessageBox(Handle(), L"Open Advanced → Scan and snapshots and enable duplicate detection for the next scan.",
                L"DriveToolkit", MB_OK | MB_ICONINFORMATION);
        return;
    }
    SelectWorkspace(Explorer);
    m_explorerDetails = true;
    UpdateLayout();
    m_fileTabbedView->SetActiveTab(tab);
}

void CMainFrame::OnViewWindowLayout()
{
    m_layoutPopup.ShowAtButton(m_advancedButton.GetWindowRect());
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
