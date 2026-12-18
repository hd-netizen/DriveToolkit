// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ProgressDlg.h"
#include <ctime>

CProgressDlg::CProgressDlg(const ULONGLONG total, const Flags flags, CWnd* pParent,
    std::function<void(CProgressDlg*)> task)
    : MessageTarget(IDD, pParent)
    , m_message(Localization::Lookup(IDS_PROGRESS))
    , m_task(std::move(task))
    , m_total(total)
    , m_flags(flags)
{
}

void CProgressDlg::ConfigureCopy(std::wstring source, std::wstring destination, std::wstring method)
{
    m_source = std::move(source);
    m_destination = std::move(destination);
    m_method = std::move(method);
}

void CProgressDlg::LayoutCopy()
{
    ModifyStyle(WS_BORDER,WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,SWP_FRAMECHANGED);
    ::SetWindowLongPtrW(Handle(),GWL_EXSTYLE,(::GetWindowLongPtrW(Handle(),GWL_EXSTYLE)&~WS_EX_TOOLWINDOW)|WS_EX_APPWINDOW);
    ::SetWindowPos(Handle(),nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED);
    RECT frame{0,0,ScaleForDpi(606),ScaleForDpi(370)};
    AdjustWindowRectEx(&frame,GetStyle(),FALSE,::GetWindowLongW(Handle(),GWL_EXSTYLE));
    SetWindowPos(nullptr,0,0,frame.right-frame.left,frame.bottom-frame.top,SWP_NOMOVE|SWP_NOZORDER);
    const auto field = [&](int id,int x,int y,int width,const std::wstring& caption,DWORD style) {
        const auto control = CreateWindowExW(0,WC_STATICW,caption.c_str(),WS_CHILD|WS_VISIBLE|SS_NOPREFIX|style,
            ScaleForDpi(x),ScaleForDpi(y),ScaleForDpi(width),ScaleForDpi(24),Handle(),
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetAppInstance(),nullptr);
        ::SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(GetAppFont(Handle())),0);
    };
    field(33400,20,17,566,L"Checking the transfer plan…",SS_ENDELLIPSIS);
    field(33401,20,52,90,L"From",0);
    field(33402,112,52,474,m_source,SS_PATHELLIPSIS);
    field(33403,20,80,90,L"To",0);
    field(33404,112,80,474,m_destination,SS_PATHELLIPSIS);
    field(33405,20,108,90,L"Method",0);
    field(33406,112,108,474,m_method,SS_PATHELLIPSIS);
    field(33407,20,138,566,L"Checking destination space…",SS_ENDELLIPSIS);
    field(33408,20,267,566,L"",SS_CENTER);
    field(33409,20,292,566,L"Originals are preserved. Each new copy is verified with SHA-256.",SS_CENTER);
    const auto control=[&](const wchar_t* klass,const wchar_t* label,DWORD style,int id,int x,int y,int w,int h)
    {
        const auto window=CreateWindowExW(0,klass,label,WS_CHILD|WS_TABSTOP|style,
            ScaleForDpi(x),ScaleForDpi(y),ScaleForDpi(w),ScaleForDpi(h),Handle(),
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetAppInstance(),nullptr);
        if(window) ::SendMessageW(window,WM_SETFONT,reinterpret_cast<WPARAM>(GetAppFont(window)),0);
        return window;
    };
    const auto list=control(WC_LISTVIEWW,L"",LVS_REPORT|LVS_SHOWSELALWAYS|WS_BORDER,33410,20,170,566,110);
    if(list)
    {
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_CHECKBOXES|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        int index=0;
        for(const auto& [label,width]:std::array<std::pair<const wchar_t*,int>,3>{{{L"Replace / status",145},{L"Source file",205},{L"Existing destination",215}}})
        {
            LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.pszText=const_cast<wchar_t*>(label);col.cx=ScaleForDpi(width);
            ListView_InsertColumn(list,index++,&col);
        }
    }
    control(WC_BUTTONW,L"Select all replacements",BS_PUSHBUTTON,33411,20,282,180,26);
    control(WC_BUTTONW,L"Ignore all",BS_PUSHBUTTON,33412,208,282,105,26);
    const auto place = [&](int id,int x,int y,int w,int h) {
        ::SetWindowPos(::GetDlgItem(Handle(),id),nullptr,ScaleForDpi(x),ScaleForDpi(y),ScaleForDpi(w),ScaleForDpi(h),
            SWP_NOZORDER|SWP_NOACTIVATE);
    };
    place(IDC_PROGRESS_MESSAGE,20,175,566,23);
    place(IDC_PROGRESS_BAR,20,201,566,18);
    place(IDC_TOOLKIT_TRANSFER_OVERALL,20,231,566,24);
    place(IDC_TOOLKIT_TRANSFER_PAUSE,326,324,126,32);
    place(IDCANCEL,462,324,124,32);
    auto start = GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE);
    start.SetText(L"Start copy");
    start.EnableWindow(false);
    m_cancelButton.SetText(L"Cancel");
    DarkMode::AdjustControls(Handle());
}

bool CProgressDlg::ConfirmCopy(std::wstring plan, std::wstring space, bool skipExisting, bool conflictChoice, bool resume, std::vector<DriveToolkit::CopyConflict> conflicts)
{
    std::unique_lock lock(m_progressMutex);
    m_plan = std::move(plan);
    m_skipExisting = skipExisting;
    m_conflictChoice=conflictChoice;
    m_conflicts=std::move(conflicts);
    m_resumeCopy=resume;
    m_space = std::move(space);
    m_waiting = true;
    m_transferReady.wait(lock,[this] { return !m_waiting || m_cancelRequested.load(); });
    return !m_cancelRequested;
}

void CProgressDlg::FinishCopy(std::wstring result, bool success)
{
    m_result = std::move(result);
    m_success = success;
}

void CProgressDlg::UpdateCopyClock(ULONGLONG paused, double fraction)
{
    const auto now = std::time(nullptr);
    const auto clock = [](std::time_t when) {
        std::tm local{};
        if (localtime_s(&local,&when)) return std::wstring(L"—");
        return std::format(L"{:02}:{:02}:{:02}",local.tm_hour,local.tm_min,local.tm_sec);
    };
    const auto elapsed = m_startedAt ? ((paused ? paused : GetTickCount64()) - m_startedAt - m_pausedMs)/1000 : 0;
    std::wstring finish = paused ? L"Paused" : m_startedAt ? L"Estimating…" : L"—";
    if (!paused && elapsed && fraction > 0 && fraction < 1)
    {
        const double seconds = std::ceil(elapsed*(1.0-fraction)/fraction);
        if (seconds < 365.0*86400)
        {
            const auto end = now+static_cast<std::time_t>(seconds);
            std::tm local{};
            if (!localtime_s(&local,&end))
                finish = std::format(L"{:02}/{:02} {}",local.tm_mon+1,local.tm_mday,clock(end));
        }
    }
    if (m_finished) finish = clock(now);
    const auto caption = std::format(L"Now  {}      Elapsed  {:02}:{:02}:{:02}      {}  {}",clock(now),
        elapsed/3600,elapsed/60%60,elapsed%60,m_finished ? L"Ended" : L"Est. finish",finish);
    auto field = GetDlgItem(33408);
    if (field.GetText() != caption) field.SetText(caption);
}

void CProgressDlg::LayoutStatusProgress()
{
    const auto owner = GetDialogOwner(m_parent);
    if (!owner || !::IsWindow(owner)) return;
    const auto status = FindWindowExW(owner,nullptr,L"WdsStatusBar32",nullptr);
    RECT body{}, bar{};
    if (!status || !::IsWindowVisible(status) || !::GetWindowRect(status,&bar) || !::GetClientRect(owner,&body)) return;
    ::MapWindowPoints(owner,nullptr,reinterpret_cast<POINT*>(&body),2);
    if (bar.right <= bar.left || bar.bottom <= bar.top) return;
    m_docked = true;
    m_statusStarted = GetTickCount64();
    // An owner-bound blur (or translucent fallback) leaves the status strip sharp and interactive.
    m_dimWindow = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"STATIC",nullptr,WS_POPUP | SS_BLACKRECT,body.left,body.top,body.right-body.left,
        std::max(0L,bar.top-body.top),owner,nullptr,GetAppInstance(),nullptr);
    if (m_dimWindow)
    {
        bool blurred = false;
        const int width = body.right-body.left, height = bar.top-body.top;
        // Blur only the visible application client area, in memory. Never capture
        // the desktop or write a screenshot; use a shade if the app is obscured.
        const auto foreground = GetForegroundWindow();
        if ((foreground == owner || foreground == Handle()) && width > 0 && height > 0 &&
            static_cast<ULONGLONG>(width)*height <= 16000000)
        {
            if (const HDC source = ::GetDC(owner))
            {
                const HDC smallDc = ::CreateCompatibleDC(source), largeDc = ::CreateCompatibleDC(source);
                const int sw = std::max(1,width/18), sh = std::max(1,height/18);
                const HBITMAP tiny = ::CreateCompatibleBitmap(source,sw,sh);
                const HBITMAP full = ::CreateCompatibleBitmap(source,width,height);
                if (smallDc && largeDc && tiny && full)
                {
                    const auto oldSmall = ::SelectObject(smallDc,tiny), oldLarge = ::SelectObject(largeDc,full);
                    ::SetStretchBltMode(smallDc,HALFTONE);
                    ::SetBrushOrgEx(smallDc,0,0,nullptr);
                    ::SetStretchBltMode(largeDc,HALFTONE);
                    ::SetBrushOrgEx(largeDc,0,0,nullptr);
                    if (::StretchBlt(smallDc,0,0,sw,sh,source,0,0,width,height,SRCCOPY) &&
                        ::StretchBlt(largeDc,0,0,width,height,smallDc,0,0,sw,sh,SRCCOPY))
                    {
                        POINT origin{0,0}, position{body.left,body.top};
                        SIZE size{width,height};
                        BLENDFUNCTION blend{AC_SRC_OVER,0,235,0};
                        blurred = ::UpdateLayeredWindow(m_dimWindow,nullptr,&position,&size,largeDc,&origin,0,&blend,ULW_ALPHA) != FALSE;
                    }
                    ::SelectObject(smallDc,oldSmall);
                    ::SelectObject(largeDc,oldLarge);
                }
                if (tiny) ::DeleteObject(tiny);
                if (full) ::DeleteObject(full);
                if (smallDc) ::DeleteDC(smallDc);
                if (largeDc) ::DeleteDC(largeDc);
                ::ReleaseDC(owner,source);
            }
        }
        if (!blurred) SetLayeredWindowAttributes(m_dimWindow,0,DarkMode::IsDarkModeActive()?105:85,LWA_ALPHA);
        ::ShowWindow(m_dimWindow,SW_SHOWNOACTIVATE);
    }
    ModifyStyle(WS_BORDER | WS_CAPTION | WS_SYSMENU,0,SWP_FRAMECHANGED);
    SetWindowPos(nullptr,bar.left,bar.top,bar.right-bar.left,bar.bottom-bar.top,SWP_NOZORDER);
    const int width = bar.right-bar.left, height = bar.bottom-bar.top;
    const int gap = ScaleForDpi(5);
    const bool cancel = !HasFlag(Flags::NoCancel);
    const int cancelWidth = cancel ? ScaleForDpi(74) : 0;
    const int pauseWidth = HasFlag(Flags::Pausable) ? ScaleForDpi(76) : 0;
    const int controls = cancelWidth + pauseWidth + 4*gap;
    const int track = std::max(ScaleForDpi(48),std::min(ScaleForDpi(180),(width-controls)/4));
    const int textWidth = std::max(1,width-controls-track);
    const auto place = [&](int id,int x,int w) {
        ::SetWindowPos(::GetDlgItem(Handle(),id),nullptr,x,1,std::max(1,w),std::max(1,height-2),SWP_NOZORDER|SWP_NOACTIVATE);
    };
    place(IDC_PROGRESS_MESSAGE,gap,textWidth);
    place(IDC_PROGRESS_BAR,gap+textWidth+gap,track);
    place(IDC_TOOLKIT_TRANSFER_PAUSE,width-cancelWidth-pauseWidth-2*gap,pauseWidth);
    place(IDCANCEL,width-cancelWidth-gap,cancelWidth);
    GetDlgItem(IDC_TOOLKIT_TRANSFER_OVERALL).ShowWindow(SW_HIDE);
}

void CProgressDlg::CloseStatusProgress()
{
    if (m_dimWindow) { ::DestroyWindow(m_dimWindow); m_dimWindow = nullptr; }
}

void CProgressDlg::SetWorkProgress(std::wstring phase, ULONGLONG done, ULONGLONG total)
{
    const std::scoped_lock lock(m_progressMutex);
    m_message = std::move(phase);
    m_current = done;
    m_total = total;
    m_done = m_queued = 0;
}

bool CProgressDlg::OnInitDialog()
{
    CDialog::OnInitDialog();

    Localization::UpdateDialogs(*this);
    DarkMode::AdjustControls(Handle());

    m_messageCtrl.SubclassDlgItem(IDC_PROGRESS_MESSAGE, this);
    m_progressCtrl.SubclassDlgItem(IDC_PROGRESS_BAR, this);
    m_cancelButton.SubclassDlgItem(IDCANCEL, this);
    GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE).ShowWindow(HasFlag(Flags::Pausable) ? SW_SHOW : SW_HIDE);

    // Render the initial reading before the worker starts.
    SetText(HasFlag(Flags::Pausable) ? L"Copy and verify" : L"DriveToolkit");
    if (HasFlag(Flags::Pausable)) m_cancelButton.SetText(L"Stop");
    if (!m_source.empty()) LayoutCopy();
    UpdateDisplay();

    // Configure cancel button
    if (HasFlag(Flags::NoCancel)) m_cancelButton.ShowWindow(SW_HIDE);

    // Start timer for progress updates or marquee repaints.
    SetTimer(TIMER_ID, TIMER_INTERVAL);

    // A modeless dialog sits in the owner's corner, clear of the items the user can still select
    RECT owner{}, own{};
    if (!m_closed && m_source.empty()) LayoutStatusProgress();
    if(!m_docked&&m_source.empty())
    {
        ModifyStyle(0,WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,SWP_FRAMECHANGED);
        ::SetWindowLongPtrW(Handle(),GWL_EXSTYLE,(::GetWindowLongPtrW(Handle(),GWL_EXSTYLE)&~WS_EX_TOOLWINDOW)|WS_EX_APPWINDOW);
        ::SetWindowPos(Handle(),nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED);
    }
    if (m_docked) {}
    else if (!m_closed || !::GetWindowRect(GetDialogOwner(m_parent), &owner) || !::GetWindowRect(m_hWnd, &own))
        CenterWindow();
    else
    {
        const int margin = GetSystemMetrics(SM_CYCAPTION);
        ::SetWindowPos(m_hWnd, nullptr, owner.right - (own.right - own.left) - margin,
            owner.bottom - (own.bottom - own.top) - margin, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // Start worker thread
    StartWorkerThread();

    // A modeless dialog leaves the focus with its owner, where the user can keep working
    return !m_closed;
}

void CProgressDlg::StartWorkerThread()
{
    m_workerThread = std::jthread([this]
    {
        // Execute the task, passing the dialog pointer
        m_task(this);
        m_workerEnded = true;

        // Show the last reading before closing the dialog.
        if (!m_cancelRequested)
        {
            PostMessage(WM_TIMER, TIMER_ID);
            PostMessage(WM_COMMAND, IDOK);
        }
    });
}

void CProgressDlg::SetFileProgress(bool verifying, ULONGLONG done, ULONGLONG size)
{
    const std::scoped_lock lock(m_progressMutex);
    if (done == 0) m_fileStarted = GetTickCount64();
    m_verifying = verifying;
    m_total = size;
    m_current = done;
}

bool CProgressDlg::TransferCheckpoint()
{
    std::unique_lock lock(m_progressMutex);
    m_transferReady.wait(lock, [this] { return m_pauseStarted == 0 || m_cancelRequested.load(); });
    return m_cancelRequested.load();
}

void CProgressDlg::SetTransferOverall(ULONGLONG attempted, ULONGLONG files, ULONGLONG bytes, ULONGLONG verified)
{
    const std::scoped_lock lock(m_progressMutex);
    m_attemptedFiles = attempted;
    m_plannedFiles = files;
    m_plannedBytes = bytes;
    m_verifiedBytes = verified;
}

void CProgressDlg::OnConflictSelection(UINT id)
{
    const auto list=::GetDlgItem(Handle(),33410);
    if(!list||!m_readyShown||!m_waiting) return;
    ::SendMessageW(list,WM_SETREDRAW,FALSE,0);
    for(size_t i=0;i<m_conflicts.size();++i)
        ListView_SetCheckState(list,static_cast<int>(i),id==33411&&m_conflicts[i].replaceable);
    ::SendMessageW(list,WM_SETREDRAW,TRUE,0);
    ::InvalidateRect(list,nullptr,TRUE);
}

void CProgressDlg::OnPause()
{
    bool paused;
    {
        const std::scoped_lock lock(m_progressMutex);
        const auto now = GetTickCount64();
        if (m_waiting)
        {
            if (!m_readyShown || m_cancelRequested) return;
            const auto list=::GetDlgItem(Handle(),33410);
            for(size_t i=0;i<m_conflicts.size();++i)
                m_conflicts[i].replace=m_conflicts[i].replaceable&&list&&ListView_GetCheckState(list,static_cast<int>(i));
            for(int id:{33410,33411,33412}) ::ShowWindow(::GetDlgItem(Handle(),id),SW_HIDE);
            for(int id:{IDC_PROGRESS_MESSAGE,IDC_PROGRESS_BAR,IDC_TOOLKIT_TRANSFER_OVERALL,33408}) ::ShowWindow(::GetDlgItem(Handle(),id),SW_SHOWNA);
            m_startedAt = now;
            m_waiting = false;
            GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE).SetText(L"Pause");
            m_cancelButton.SetText(L"Stop");
            m_transferReady.notify_all();
            return;
        }
        if (!m_source.empty() && (!m_startedAt || m_finished)) return;
        paused = m_pauseStarted == 0;
        if (paused) m_pauseStarted = now;
        else
        {
            m_pausedMs += now - m_pauseStarted;
            if (m_fileStarted) m_fileStarted += now - m_pauseStarted;
            m_pauseStarted = 0;
        }
    }
    GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE).SetText(paused ? L"Continue" : L"Pause");
    if (!paused) m_transferReady.notify_all();
    UpdateDisplay();
}

void CProgressDlg::Queue(const ULONGLONG estimate)
{
    const std::scoped_lock lock(m_progressMutex);
    m_queued += estimate;
}

void CProgressDlg::NextBatch(const ULONGLONG estimate)
{
    // Carry completed work forward when the next selection starts.
    const std::scoped_lock lock(m_progressMutex);
    m_done += std::max(m_current.load(), m_total);
    m_queued -= std::min(estimate, m_queued);
    m_current = 0;
    m_total = estimate;
}

void CProgressDlg::UpdateDisplay()
{
    ULONGLONG current, total, started, paused, attempted, files, bytes, verified;
    std::optional<bool> verifying;
    std::wstring message;
    {
        // Count earlier and queued batches around the current one, whose estimate can run short
        const std::scoped_lock lock(m_progressMutex);
        verifying = m_verifying;
        message = m_message;
        started = m_fileStarted;
        paused = m_pauseStarted;
        attempted = m_attemptedFiles;
        files = m_plannedFiles;
        bytes = m_plannedBytes;
        verified = m_verifiedBytes;
        total = m_total == 0 ? 0 : m_done + m_total + m_queued;
        current = m_done + (m_total ? std::min(m_current.load(), m_total) : m_current.load());
    }

    // Include a per-file cost for opens, timestamps and verification of tiny files.
    constexpr double fileCost = 65536.0;
    const double partial = verifying.has_value() ? (current + (*verifying ? double(total) : 0.0))/2 : 0;
    const auto fraction = files ? std::clamp((verified+partial+attempted*fileCost)/(bytes+files*fileCost),0.0,1.0) : 0.0;
    if (!m_source.empty())
    {
        bool ready;
        {
            const std::scoped_lock lock(m_progressMutex);
            ready = m_waiting;
        }
        if (ready && !m_readyShown && !m_cancelRequested)
        {
            m_readyShown = true;
            GetDlgItem(33400).SetText(m_plan);
            GetDlgItem(33407).SetText(m_space);
            GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE).SetText(m_resumeCopy?L"Resume copy":L"Start copy");
            if(m_conflictChoice&&!m_conflicts.empty())
            {
                const auto list=::GetDlgItem(Handle(),33410);
                if(list)
                {
                    ::SendMessageW(list,WM_SETREDRAW,FALSE,0);
                    for(size_t i=0;i<m_conflicts.size();++i)
                    {
                        const auto& row=m_conflicts[i];
                        std::wstring label=row.identical?L"Identical — skip":row.replaceable?L"Different":L"Unavailable — skip";
                        LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=static_cast<int>(i);item.pszText=label.data();
                        const auto n=ListView_InsertItem(list,&item);
                        if(n>=0)
                        {
                            ListView_SetItemText(list,n,1,const_cast<wchar_t*>(row.source.c_str()));
                            ListView_SetItemText(list,n,2,const_cast<wchar_t*>(row.destination.c_str()));
                            ListView_SetCheckState(list,n,FALSE);
                        }
                    }
                    ::SendMessageW(list,WM_SETREDRAW,TRUE,0);
                }
                for(int id:{IDC_PROGRESS_MESSAGE,IDC_PROGRESS_BAR,IDC_TOOLKIT_TRANSFER_OVERALL,33408}) ::ShowWindow(::GetDlgItem(Handle(),id),SW_HIDE);
                for(int id:{33410,33411,33412}) ::ShowWindow(::GetDlgItem(Handle(),id),SW_SHOWNA);
            }
            GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE).EnableWindow(true);
            GetDlgItem(33409).SetText(m_resumeCopy?L"Resume uses the saved plan; verified files are rechecked.":L"Check different files to replace; unchecked and identical files are skipped.");
        }
        UpdateCopyClock(paused,fraction);
        if (!m_startedAt)
        {
            const auto label = ready ? std::wstring(m_skipExisting ? L"Confirm skipping existing identical files" : L"Ready to copy and verify") :
                total ? std::format(L"{} · {} / {} ({}%)",message,FormatCount(current),FormatCount(total),
                    FormatDouble(static_cast<double>(current)*100/total)) : message;
            if (!ready && total)
            {
                if (m_progressCtrl.GetStyle() & PBS_MARQUEE)
                {
                    m_progressCtrl.SetMarquee(false,0);
                    m_progressCtrl.ModifyStyle(PBS_MARQUEE,0);
                }
                m_progressCtrl.SetPos(static_cast<int>(std::min(100.0,static_cast<double>(current)*100/total)));
            }
            if (m_messageCtrl.GetText() != label) m_messageCtrl.SetText(label);
            return;
        }
    }

    // Work without a total shows the generic message over a marquee
    std::wstring progressText;
    if (!m_source.empty() && files)
    {
        if (m_progressCtrl.GetStyle() & PBS_MARQUEE)
        {
            m_progressCtrl.SetMarquee(false,0);
            m_progressCtrl.ModifyStyle(PBS_MARQUEE,0);
        }
        const int percent = static_cast<int>(std::clamp(fraction*100,0.0,99.0));
        if (m_progressCtrl.GetPos() != percent) m_progressCtrl.SetPos(percent);
        progressText = L"Preparing files…";
    }
    else if (total == 0)
    {
        if (m_progressCtrl.ModifyStyle(0, PBS_MARQUEE)) m_progressCtrl.SetMarquee(true, 30);
        m_progressCtrl.Invalidate(false);
        progressText = current ? std::format(L"{} · {} processed",message,FormatCount(current)) : message;
    }
    else
    {
        // Switch to a determinate bar as soon as the total is known.
        if (m_progressCtrl.GetStyle() & PBS_MARQUEE)
        {
            m_progressCtrl.SetMarquee(false, 0);
            m_progressCtrl.ModifyStyle(PBS_MARQUEE, 0);
            m_progressCtrl.Invalidate(false);
        }
        const double percent = (static_cast<double>(current) * 100) / total;
        m_progressCtrl.SetPos(static_cast<int>(std::clamp(percent, 0.0, 100.0)));
        progressText = HasFlag(Flags::PercentageOnly) ?
            std::format(L"{}: {}%", message, FormatDouble(percent)) :
            std::format(L"{}: {}% ({} / {})", message, FormatDouble(percent), FormatCount(current),
                FormatCount(total));
    }

    if (verifying.has_value())
        progressText = std::format(L"{} file  ·  {} / {}", *verifying ? L"Verifying" : L"Copying",
            FormatBytes(current), FormatBytes(total));
    if (!m_source.empty() && verifying.has_value() && !total)
        progressText = *verifying ? L"Verifying empty file" : L"Copying empty file";
    if (paused) progressText = L"Paused · " + progressText;
    else if (HasFlag(Flags::Pausable) && verifying == false && started && current && current < total)
    {
        const auto elapsed = GetTickCount64() - started;
        if (elapsed >= 1000)
        {
            const auto speed = static_cast<double>(current) * 1000.0 / elapsed;
            const auto seconds = static_cast<ULONGLONG>(std::ceil((total - current) / speed));
            progressText += std::format(L" · {}/s · {} s", FormatBytes(static_cast<ULONGLONG>(speed)), seconds);
        }
    }
    if (HasFlag(Flags::Pausable) && files)
    {
        const auto overall = std::format(L"Processed {} / {} files · Verified {} / {}", FormatCount(attempted),
            FormatCount(files), FormatBytes(verified), FormatBytes(bytes));
        const auto caption = GetDlgItem(IDC_TOOLKIT_TRANSFER_OVERALL);
        if (caption.GetText() != overall) caption.SetText(overall);
    }
    if (m_docked && HasFlag(Flags::Pausable) && files)
    {
        progressText = std::format(L"{} · {} / {} files · {} / {} verified",
            paused ? L"Paused" : L"Copy / verify",FormatCount(attempted),FormatCount(files),FormatBytes(verified),FormatBytes(bytes));
        if (m_progressCtrl.GetStyle() & PBS_MARQUEE)
        {
            m_progressCtrl.SetMarquee(false,0);
            m_progressCtrl.ModifyStyle(PBS_MARQUEE,0);
        }
        m_progressCtrl.SetPos(static_cast<int>(std::clamp(fraction*100,0.0,99.0)));
    }
    if (m_docked && m_statusStarted)
    {
        const auto seconds = (GetTickCount64()-m_statusStarted)/1000;
        progressText += std::format(L" · {:02}:{:02}",seconds/60,seconds%60);
    }
    if (m_messageCtrl.GetText() == progressText) return;
    m_messageCtrl.SetRedraw(false);
    m_messageCtrl.SetText(progressText);
    m_messageCtrl.SetRedraw(true);
    m_messageCtrl.RedrawWindow(RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
}

void CProgressDlg::OnTimer(const UINT_PTR nIDEvent)
{
    if (nIDEvent == TIMER_ID && !m_cancelRequested) UpdateDisplay();
    CallDefaultHandler();
}

void CProgressDlg::OnCancel()
{
    if (m_finished) return CDialog::OnCancel();
    if (HasFlag(Flags::NoCancel)) return;
    // Request cancellation
    CWaitCursor wc;
    {
        const std::scoped_lock lock(m_progressMutex);
        m_cancelRequested = true;
    }
    m_transferReady.notify_all();
    GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE).EnableWindow(false);

    // Disable cancel button to prevent multiple clicks
    m_cancelButton.SetText(L"Stopping…");
    m_cancelButton.EnableWindow(false);

    // Wait for worker thread to complete
    if (m_workerThread.joinable())
    {
        CWinApp::WaitForHandleWithUiUpdates(m_workerThread.native_handle());
        m_workerThread.join();
        m_workerThread = {};
    }

    if (!m_closed) return CDialog::OnCancel();
    CloseModeless();
}

void CProgressDlg::OnOK()
{
    if (!m_source.empty())
    {
        if (m_finished) return CDialog::OnOK();
        if (!m_workerEnded || m_cancelRequested) return;
        if (m_result.empty()) return CDialog::OnOK();
        m_finished = true;
        ::KillTimer(Handle(),TIMER_ID);
        UpdateDisplay();
        m_progressCtrl.SetMarquee(false,0);
        m_progressCtrl.ModifyStyle(PBS_MARQUEE,0);
        m_progressCtrl.SetCompleted(m_success);
        m_progressCtrl.SetPos(m_success ? 100 : 0);
        m_progressCtrl.RedrawWindow(RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
        m_messageCtrl.SetText(m_success ? L"100% — Copy and verification complete · " + m_result : m_result);
        GetDlgItem(33409).SetText(m_success ? L"Copy and verification completed successfully." : L"Copy incomplete or verification failed. Review the result.");
        GetDlgItem(IDC_TOOLKIT_TRANSFER_PAUSE).ShowWindow(SW_HIDE);
        ::SetWindowLongPtrW(m_cancelButton.Handle(),GWLP_ID,IDOK);
        m_cancelButton.SetText(L"Close");
        return;
    }
    // A modeless dialog can take on work that arrived after its task ended
    if (!m_closed) return CDialog::OnOK();
    if (m_again && !m_cancelRequested && m_again()) return StartWorkerThread();
    CloseModeless();
}

void CProgressDlg::CloseModeless()
{
    // A completion that arrives while cancelling has already closed the dialog
    if (m_hWnd == nullptr) return;
    DestroyWindow();
    m_closed();
}

bool CProgressDlg::ShowModeless(std::function<bool()> again, std::function<void()> closed)
{
    m_again = std::move(again);
    m_closed = std::move(closed);
    return CreateDialogParamW(GetAppInstance(), MAKEINTRESOURCEW(m_nIDTemplate), GetDialogOwner(m_parent),
        FrameworkDialogProc, reinterpret_cast<LPARAM>(static_cast<CWnd*>(this))) != nullptr;
}

INT_PTR CProgressDlg::ShowModal()
{
    const INT_PTR result = CDialog::ShowModal();
    CloseStatusProgress();

    // Clean up worker thread if still running
    if (m_workerThread.joinable())
    {
        m_workerThread.join();
        m_workerThread = {};
    }

    return result;
}

void CWdsProgressCtrl::OnPaint()
{
    CPaintDC dc(this);
    const CRect rect = GetClientRect();

    // Draw track background and border
    {
        const COLORREF trackPenColor = DarkMode::IsDarkModeActive()
            ? DarkMode::SystemColor(COLOR_WINDOWFRAME) : GetSysColor(COLOR_3DSHADOW);
        const COLORREF trackBrushColor = DarkMode::IsDarkModeActive()
            ? DarkMode::SystemColor(COLOR_WINDOWFRAME) : GetSysColor(COLOR_WINDOW);
        const CPen trackPen(PS_SOLID, 1, trackPenColor);
        const CBrush trackBrush(trackBrushColor);
        const GdiObjectSelection soPen(&dc, &trackPen);
        const GdiObjectSelection soBrush(&dc, &trackBrush);
        dc.RoundRect(rect, CPoint(4, 4));
    }

    // Draw progress fill (square)
    const COLORREF progColor = m_completed ? RGB(22,163,74) : DarkMode::SystemColor(COLOR_HIGHLIGHT);
    CRect progRect = rect;
    progRect.Deflate(1, 1);

    CRgn clipRgn(rect.left + 2, rect.top + 2, rect.right - 1, rect.bottom - 1, 2, 2);
    dc.SelectClipRgn(&clipRgn);

    if (GetStyle() & PBS_MARQUEE)
    {
        const ULONGLONG tick = GetTickCount64();
        const float cycle = static_cast<float>(tick % 1500) / 1500.0f;
        const int blockWidth = std::max(10, progRect.Width() / 5);
        const int xOffset = static_cast<int>(cycle * (progRect.Width() + blockWidth)) - blockWidth;

        const int origLeft = progRect.left;
        const int origRight = progRect.right;

        progRect.left = std::clamp(origLeft + xOffset, origLeft, origRight);
        progRect.right = std::clamp(origLeft + xOffset + blockWidth, origLeft, origRight);

        if (progRect.left < progRect.right)
        {
            dc.FillSolidRect(progRect, progColor);
        }
    }
    else
    {
        const auto [lower, upper] = GetRange();
        if (const float percent = upper > lower
                ? std::clamp(static_cast<float>(GetPos() - lower) / (upper - lower), 0.0f, 1.0f)
                : 0.0f;
            percent > 0.0f)
        {
            progRect.right = std::max(progRect.left, progRect.left + static_cast<int>(progRect.Width() * percent));
            dc.FillSolidRect(progRect, progColor);
        }
    }

    dc.SelectClipRgn(nullptr);
}
