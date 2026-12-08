// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pch.h"

class CFolderGraph final : public MessageTarget<CFolderGraph, CWnd>
{
public:
    void Reset();
    void ChangeLayer(bool expand);
    void FocusSelection();
    void ClearFocus();
    void HideSelection();
    void RestoreHidden();
    CItem* Scope() const;
    std::vector<CItem*> Selection() const;
    bool HasFocusedFolder() const { return !m_scope.empty(); }
    static std::span<const RouteEntry> Routes();

private:
    struct Node
    {
        std::wstring path, label;
        int parent, column, y = 0;
        bool folder, more = false;
        size_t offset = 0;
        CRect hit;
    };
    std::wstring m_scope;
    std::unordered_set<std::wstring> m_selection, m_hidden;
    std::unordered_map<std::wstring, size_t> m_pageOffsets;
    std::vector<Node> m_nodes;
    int m_layers = 1;
    int m_scroll = 0, m_contentHeight = 0;

    int AddBranch(const CItem& item, int parent, int column, int& row);
    void OnPaint();
    bool OnEraseBkgnd(CDC*) { return true; }
    void OnLButtonDown(UINT keys, CPoint pt);
    bool OnMouseWheel(UINT keys, short delta, CPoint point);
    void OnVScroll(UINT code, UINT pos, WindowRef control);
    void ScrollTo(int position);
};
