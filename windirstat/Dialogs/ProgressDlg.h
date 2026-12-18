// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include <condition_variable>
#include "TransferFiles.h"
class CWdsProgressCtrl final : public MessageTarget<CWdsProgressCtrl, CProgressCtrl>
{
public:
    CWdsProgressCtrl() = default;
    void SetCompleted(bool completed) { m_completed=completed; }
private:
    bool m_completed=false;

protected:
    void OnPaint();
    bool OnEraseBkgnd(CDC*) { return true; }
public:
    static std::span<const RouteEntry> Routes();

};

//
// CProgressDlg - Modal progress dialog for long-running operations
// Shows progress bar and allows cancellation
//
class CProgressDlg final : public MessageTarget<CProgressDlg, CDialog>
{
public:
    enum class Flags : std::uint8_t { None = 0, NoCancel = 1, PercentageOnly = 2, Pausable = 4 };
    friend constexpr Flags operator|(const Flags lhs, const Flags rhs) noexcept
    {
        return static_cast<Flags>(std::to_underlying(lhs) | std::to_underlying(rhs));
    }

    CProgressDlg(ULONGLONG total, Flags flags, CWnd* pParent, std::function<void(CProgressDlg*)> task);
    ~CProgressDlg() override = default;

    INT_PTR ShowModal() override;
    // Run the task without blocking the owner, starting hidden for the task to show; when it ends, `again` decides on
    // the UI thread whether to run it once more, and `closed` runs after the dialog closes
    bool ShowModeless(std::function<bool()> again, std::function<void()> closed);
    bool WasCancelled() const noexcept { return m_cancelRequested.load(); }

    // Methods for task lambda to interact with the dialog
    bool IsCancelled() const noexcept { return m_cancelRequested.load(); }
    void Increment() noexcept { ++m_current; }
    void SetWorkProgress(std::wstring phase, ULONGLONG done, ULONGLONG total);
    // Queued work joins the total at once; starting the next batch keeps the count of the one before it
    void SetFileProgress(bool verifying, ULONGLONG done, ULONGLONG size);
    bool TransferCheckpoint();
    void ConfigureCopy(std::wstring source, std::wstring destination, std::wstring method);
    bool ConfirmCopy(std::wstring plan, std::wstring space, bool skipExisting = false, bool conflictChoice = false, bool resume = false, std::vector<DriveToolkit::CopyConflict> conflicts = {});
    const std::vector<DriveToolkit::CopyConflict>& ReviewedConflicts() const {return m_conflicts;}
    void FinishCopy(std::wstring result, bool success);
    bool CopyStarted() const { return m_startedAt != 0; }
    void SetTransferOverall(ULONGLONG attempted, ULONGLONG files, ULONGLONG bytes, ULONGLONG verified);
    void Queue(ULONGLONG estimate);
    void NextBatch(ULONGLONG estimate);
    bool HasFlag(const Flags flag) const noexcept
    {
        return (std::to_underlying(m_flags) & std::to_underlying(flag)) != 0;
    }

protected:
    enum : std::uint8_t { IDD = IDD_PROGRESS };

    bool OnInitDialog() override;
    void OnOK() override;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnTimer(UINT_PTR nIDEvent);
    void OnCancel() override;
    void OnPause();
    void OnConflictSelection(UINT id);

private:
    void StartWorkerThread();
    void UpdateDisplay();
    void CloseModeless();

    void LayoutCopy();
    void LayoutStatusProgress();
    void CloseStatusProgress();
    HWND m_dimWindow = nullptr;
    bool m_docked = false;
    ULONGLONG m_statusStarted = 0;
    void UpdateCopyClock(ULONGLONG paused, double fraction);
    std::wstring m_source, m_destination, m_method, m_plan, m_space, m_result;
    bool m_waiting = false, m_readyShown = false, m_finished = false, m_success = false;
    bool m_skipExisting = false,m_conflictChoice=false,m_resumeCopy=false;
    std::vector<DriveToolkit::CopyConflict> m_conflicts;
    std::atomic<bool> m_workerEnded = false;
    ULONGLONG m_startedAt = 0, m_pausedMs = 0;
    std::wstring m_message;
    std::function<void(CProgressDlg*)> m_task;

    CStatic m_messageCtrl;
    CWdsProgressCtrl m_progressCtrl;
    CButton m_cancelButton;

    std::atomic<bool> m_cancelRequested = false;
    std::mutex m_progressMutex;
    std::optional<bool> m_verifying;
    std::condition_variable m_transferReady;
    ULONGLONG m_fileStarted = 0, m_pauseStarted = 0;
    ULONGLONG m_attemptedFiles = 0, m_plannedFiles = 0, m_plannedBytes = 0, m_verifiedBytes = 0;
    std::atomic<ULONGLONG> m_current = 0;
    ULONGLONG m_total = 0;
    ULONGLONG m_done = 0;
    ULONGLONG m_queued = 0;
    const Flags m_flags = Flags::None;
    std::function<bool()> m_again;
    std::function<void()> m_closed;

    std::jthread m_workerThread;
    static constexpr UINT_PTR TIMER_ID = 1;
    static constexpr UINT TIMER_INTERVAL = 50; // Update every 50ms
};

inline std::span<const RouteEntry> CProgressDlg::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Control<&OnCancel>(BN_CLICKED, IDCANCEL),
        Route::Control<&OnPause>(BN_CLICKED, IDC_TOOLKIT_TRANSFER_PAUSE),
        Route::Control<&OnConflictSelection>(BN_CLICKED,33411,33412),
    };
    return entries;
}

inline std::span<const RouteEntry> CWdsProgressCtrl::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}
