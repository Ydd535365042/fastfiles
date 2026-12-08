#include "MainWindow.h"
#include "Backdrop.h"
#include "LayoutProbe.h"
#include "Sandbox.h"
#include "Share.h"
#include "SmoothScroll.h"
#include "resource.h"
#include <dwmapi.h>

namespace
{
constexpr wchar_t kWindowClass[] = L"FastFiles.MainWindow";
constexpr UINT_PTR kResizeEdgeSubclass = 0xFF32;

LRESULT CALLBACK ResizeEdgeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR root)
{
    if (msg == WM_NCHITTEST)
    {
        const LRESULT hit = SendMessageW(reinterpret_cast<HWND>(root), msg, wp, lp);
        if (hit >= HTLEFT && hit <= HTBOTTOMRIGHT)
            return HTTRANSPARENT;
    }
    else if (msg == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, ResizeEdgeProc, id);
    return DefSubclassProc(hwnd, msg, wp, lp);
}
}

bool MainWindow::Create(PCIDLIST_ABSOLUTE startup, bool restoreSession, PCUITEMID_CHILD select)
{
    m_startupSelect.reset(select ? reinterpret_cast<PIDLIST_ABSOLUTE>(ILClone(select)) : nullptr);
    m_restoreSession = restoreSession;
    m_settings = LoadSettings();
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClass;
    wc.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (!RegisterClassExW(&wc))
        return false;

    const UINT dpi = GetDpiForSystem();
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (m_hasStartPosition)
    {
        // Files (MainWindow OnActivated, "tab" with x/y): AppWindow.Move(dx - 100, dy - 16), the cursor over the new
        // window's tab row. Kept on the monitor so the title bar can still be grabbed.
        x = m_startPosition.x - 100;
        y = m_startPosition.y - 16;
        MONITORINFO mi{ sizeof(mi) };
        if (GetMonitorInfoW(MonitorFromPoint(m_startPosition, MONITOR_DEFAULTTONEAREST), &mi))
        {
            const RECT& work = mi.rcWork;
            x = std::clamp(x, static_cast<int>(work.left) - Scale(1200, dpi) + Scale(160, dpi), static_cast<int>(work.right) - Scale(160, dpi));
            y = std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - Scale(kTitleRow, dpi));
        }
    }
    m_hwnd = CreateWindowExW(0, kWindowClass, L"FastFiles", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        x, y, Scale(1200, dpi), Scale(760, dpi), nullptr, nullptr, instance, this);
    if (!m_hwnd)
        return false;

    if (m_primary)
    {
        SetPropW(m_hwnd, L"FastFiles.Primary", reinterpret_cast<HANDLE>(1));
        // Running as administrator (main.cpp): later launches come from normal-rights processes (Explorer opening a
        // folder, a shortcut), and Explorer announces a restart (the tray icon comes back) the same way. UIPI drops
        // those messages to an elevated window unless they're allowed; only these two are.
        ChangeWindowMessageFilterEx(m_hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        ChangeWindowMessageFilterEx(m_hwnd, RegisterWindowMessageW(L"TaskbarCreated"), MSGFLT_ALLOW, nullptr);
    }
    RestoreSession(startup);
    SetTimer(m_hwnd, kStatusTimer, 300, nullptr);
    SetTimer(m_hwnd, kUpdateTimer, 8000, nullptr); // Files: after the startup tabs loaded
    UpdateTray();
    return true;
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCCREATE)
    {
        auto* self = static_cast<MainWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT MainWindow::HitTestFrame(POINT screen)
{
    // Computed by hand: DefWindowProc still assumes the caption we removed in WM_NCCALCSIZE
    POINT pt = screen;
    ScreenToClient(m_hwnd, &pt);
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    const bool zoomed = IsZoomed(m_hwnd) || m_fullScreen;
    const int frame = GetSystemMetricsForDpi(SM_CYFRAME, m_dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, m_dpi);
    const int corner = frame * 2;
    if (!zoomed)
    {
        const int inset = m_round.Custom() ? frame : 0;
        const bool left = pt.x < inset, right = pt.x >= rc.right - inset, bottom = pt.y >= rc.bottom - inset;
        const bool top = pt.y < frame;
        if (bottom)
            return left || pt.x < corner ? HTBOTTOMLEFT : right || pt.x >= rc.right - corner ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left)
            return pt.y < corner ? HTTOPLEFT : pt.y >= rc.bottom - corner ? HTBOTTOMLEFT : HTLEFT;
        if (right)
            return pt.y < corner ? HTTOPRIGHT : pt.y >= rc.bottom - corner ? HTBOTTOMRIGHT : HTRIGHT;
        if (top)
            return pt.x < corner ? HTTOPLEFT : pt.x >= rc.right - corner ? HTTOPRIGHT : HTTOP;
    }
    else if (pt.x < 0 || pt.x >= rc.right || pt.y >= rc.bottom)
    {
        return HTNOWHERE;
    }
    return pt.y < Scale(kTitleRow, m_dpi) ? HTCAPTION : HTCLIENT;
}

void MainWindow::RepaintMaterial()
{
    InvalidateRect(m_hwnd, nullptr, FALSE);
    EnumChildWindows(m_hwnd, [](HWND child, LPARAM) -> BOOL
        {
            wchar_t cls[32]{};
            GetClassNameW(child, cls, 32);
            if (wcsncmp(cls, L"FastFiles.", 10) == 0 && IsWindowVisible(child))
                InvalidateRect(child, nullptr, FALSE);
            return TRUE;
        }, 0);
}

void MainWindow::ConfigureCaptionFrame()
{
    // Extended captions can use white glyphs on Windows 10 even over an app-painted light background.
    // The existing palette-aware controls cover that case within the same system frame.
    if (!m_fullScreen && m_theme.dark && !m_round.Custom())
    {
        const MARGINS margins{ 0, 0, Scale(kTitleRow, m_dpi), 0 };
        if (SUCCEEDED(DwmExtendFrameIntoClientArea(m_hwnd, &margins)))
        {
            SetPropW(m_hwnd, L"FastFiles.NativeCaption", reinterpret_cast<HANDLE>(1));
            return;
        }
    }
    if (RemovePropW(m_hwnd, L"FastFiles.NativeCaption"))
    {
        const MARGINS margins{};
        DwmExtendFrameIntoClientArea(m_hwnd, &margins);
    }
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp)
{
    if (LRESULT result = 0; HandleTrayMessage(msg, wp, lp, result))
        return result;
    if (msg == Tags::ChangedMessage())
    {
        OnTagsChanged();
        return 0;
    }
    if (msg == SettingsChangedMessage())
    {
        if (wp == kShellFlagsChanged)
        {
            // Another FastFiles window changed an Explorer setting (no system broadcast reaches us)
            ShellSettingsChanged();
            ForEachPane([](Tab* tab) { tab->RebuildSettings(); });
            return 0;
        }
        // Another FastFiles window saved settings.txt
        m_settings = LoadSettings();
        ApplySettings();
        ForEachPane([](Tab* tab) { tab->RebuildSettings(); });
        return 0;
    }
    if (msg == DebugFrameCountMessage())
        // Test diagnostics only: how many frames SmoothFrame has paced out, process-wide, since startup. A test
        // samples this at high frequency during a wheel scroll to count the distinct frames per second actually
        // delivered (SmoothFrame::DebugFrameCount), instead of assuming the nominal refresh rate was hit.
        return Sandbox::Active() ? static_cast<LRESULT>(SmoothFrame::DebugFrameCount()) : 0;
    // The system New menu is owner-drawn and fills its submenu lazily; it needs these while tracked
    if (m_menuHandler && (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM || msg == WM_MEASUREITEM || msg == WM_MENUCHAR))
    {
        LRESULT result = 0;
        ComPtr<IContextMenu3> menu3;
        if (SUCCEEDED(m_menuHandler.As(&menu3)) ? SUCCEEDED(menu3->HandleMenuMsg2(msg, wp, lp, &result))
                                                 : SUCCEEDED(m_menuHandler->HandleMenuMsg(msg, wp, lp)))
            return msg == WM_MENUCHAR ? result : (msg == WM_INITMENUPOPUP ? 0 : TRUE);
    }
    switch (msg)
    {
    case WM_CREATE:
        m_dpi = GetDpiForWindow(m_hwnd);
        m_round.SetDpi(m_dpi);
        m_round.Attach(m_hwnd, true);
        ConfigureCaptionFrame();
        CreateChildren();
        // Re-run WM_NCCALCSIZE now that the client area extends over the caption
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    case WM_NCCALCSIZE:
        if (wp)
        {
            // Keep the standard frame on three sides; the caption and top border become client area (Files/Chrome style)
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
            // A frame drag keeps the old picture: throwing it away (WVR_REDRAW) had every window of the window painted
            // again on each step, and the whole window flashed while it was resized. Each size of a drag is painted
            // whole in WM_SIZE before the next one (m_moving). The picture is kept against the edges that don't move:
            // the top left for a right / bottom drag, the right (WVR_ALIGNRIGHT) / bottom (WVR_ALIGNBOTTOM) for a
            // left / top drag. Kept at the top left there, everything pinned to the right / bottom went one step out
            // with the dragged edge and came back after the paint: the whole window shook. Now on every edge what is
            // pinned to the still side stays put and what is next to the dragged edge follows it a step later.
            // A size change at once (maximize, restore, snap) is painted whole anyway: there the old picture at the
            // top left would show the page one size off (Home's centered cards) until then.
            LRESULT keep = WVR_REDRAW;
            if (m_moving)
            {
                const RECT& now = params->rgrc[0];
                const RECT& was = params->rgrc[1]; // (the window before the change, on entry)
                const bool right = now.left != was.left && now.right == was.right;
                const bool bottom = now.top != was.top && now.bottom == was.bottom;
                keep = right || bottom ? (right ? WVR_ALIGNRIGHT : WVR_ALIGNLEFT) | (bottom ? WVR_ALIGNBOTTOM : WVR_ALIGNTOP) : 0;
                if (now.right - now.left != was.right - was.left || now.bottom - now.top != was.bottom - was.top)
                    m_keptRightBottom = right || bottom;
            }
            // The clipping region supplies the frame on Windows 8 / 10. The resize targets are inside the client.
            if (m_round.Custom() && !IsZoomed(m_hwnd) && !m_fullScreen)
                return keep;
            const int top = params->rgrc[0].top;
            const LRESULT r = DefWindowProcW(m_hwnd, msg, wp, lp);
            params->rgrc[0].top = top;
            if (IsZoomed(m_hwnd) && !m_fullScreen)
            {
                const UINT dpi = GetDpiForWindow(m_hwnd);
                params->rgrc[0].top += GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            }
            return r | keep;
        }
        break;
    case WM_NCHITTEST:
        if (GetPropW(m_hwnd, L"FastFiles.NativeCaption"))
        {
            LRESULT result{};
            if (DwmDefWindowProc(m_hwnd, msg, wp, lp, &result))
                return result;
        }
        return HitTestFrame({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    case WM_PARENTNOTIFY:
        // In the clipped frame the resize band is in the client area. Child controls meeting that band
        // yield just those pixels to the main window's normal sizing hit test.
        if (LOWORD(wp) == WM_CREATE && m_round.Custom())
            SetWindowSubclass(reinterpret_cast<HWND>(lp), ResizeEdgeProc, kResizeEdgeSubclass,
                reinterpret_cast<DWORD_PTR>(m_hwnd));
        break;
    case WM_NCMOUSELEAVE:
    case WM_NCMOUSEMOVE:
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONUP:
    case WM_NCLBUTTONDBLCLK:
        if (GetPropW(m_hwnd, L"FastFiles.NativeCaption"))
        {
            LRESULT result{};
            if (DwmDefWindowProc(m_hwnd, msg, wp, lp, &result))
                return result;
        }
        break;
    case WM_WINDOWPOSCHANGING:
    {
        // Test mode: a size change is one layout step as well (LayoutProbe; nothing otherwise)
        // Only a real size change: an unchanged one gets no WM_WINDOWPOSCHANGED to finish it
        const auto* pos = reinterpret_cast<const WINDOWPOS*>(lp);
        RECT now{};
        GetWindowRect(m_hwnd, &now);
        const bool resized = !(pos->flags & SWP_NOSIZE) && (pos->cx != now.right - now.left || pos->cy != now.bottom - now.top);
        if (resized)
        {
            // (WM_SIZE paints what the new size uncovers: it needs where the old client area was)
            GetClientRect(m_hwnd, &m_sizeFrom);
            MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&m_sizeFrom), 2);
            GetWindowRect(m_hwnd, &m_sizeFromWindow);
        }
        m_probeSteps.push_back(resized && LayoutProbe::Start(m_hwnd, L"size"));
        break;
    }
    case WM_WINDOWPOSCHANGED:
    {
        // SetWindowRgn can send a nested SWP_NOSIZE notification. Only the actual resize prepares the new strips.
        const bool sizing = !(reinterpret_cast<const WINDOWPOS*>(lp)->flags & SWP_NOSIZE);
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const bool resized = sizing && !IsRectEmpty(&m_sizeFrom) &&
            (rc.right != m_sizeFrom.right - m_sizeFrom.left || rc.bottom != m_sizeFrom.bottom - m_sizeFrom.top);
        m_round.Update();
        if (sizing)
            for (RECT& s : m_uncovered)
                s = {};
        if (resized)
        {
            // Mark the preserved pixels in the resized DWM surface before laying out the child windows.
            if (HDC dc = GetDCEx(m_hwnd, nullptr, DCX_CACHE))
            {
                BitBlt(dc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
                ReleaseDC(m_hwnd, dc);
            }
            if (rc.right > m_sizeFrom.right - m_sizeFrom.left || rc.bottom > m_sizeFrom.bottom - m_sizeFrom.top)
                PaintUncovered(m_sizeFrom, m_uncovered);
            GdiFlush();
        }
        // (WM_SIZE and its Layout come from DefWindowProc here)
        const LRESULT r = DefWindowProcW(m_hwnd, msg, wp, lp);
        if (sizing)
            m_sizeFrom = {};
        if (!m_probeSteps.empty())
        {
            if (m_probeSteps.back())
                LayoutProbe::Finish();
            m_probeSteps.pop_back();
        }
        return r;
    }
    case WM_NCACTIVATE:
    {
        const bool active = wp != FALSE || m_center.KeepsWindowActive();
        m_strip.SetWindowActive(active);
        m_round.SetActive(active);
        // lParam -1 stops DefWindowProc from repainting a caption we no longer have
        return DefWindowProcW(m_hwnd, msg, active, -1);
    }
    case WM_SETTEXT:
    case WM_SETICON:
        // Rounded by a region (Windows 8 / 10) DWM no longer draws the frame, and DefWindowProc paints the classic caption
        // (title, icon, buttons) straight over the title bar when the text or icon changes: hidden while it updates them
        if (m_round.Custom())
        {
            const LONG_PTR style = GetWindowLongPtrW(m_hwnd, GWL_STYLE);
            if (style & WS_VISIBLE)
                SetWindowLongPtrW(m_hwnd, GWL_STYLE, style & ~WS_VISIBLE);
            const LRESULT r = DefWindowProcW(m_hwnd, msg, wp, lp);
            if (style & WS_VISIBLE)
            {
                SetWindowLongPtrW(m_hwnd, GWL_STYLE, style);
                // (hidden, the system may not have told the taskbar and screen readers about the new title)
                if (msg == WM_SETTEXT)
                    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, m_hwnd, OBJID_WINDOW, CHILDID_SELF);
            }
            return r;
        }
        break;
    case 0x00AE: // WM_NCUAHDRAWCAPTION: uxtheme's caption drawing (same classic caption)
    case 0x00AF: // WM_NCUAHDRAWFRAME
        if (m_round.Custom())
            return 0;
        break;
    case WM_SIZE:
    {
        m_strip.SetMaximized(wp == SIZE_MAXIMIZED || m_fullScreen);
        LayoutProbe::Uncovered(m_hwnd); // (test mode: what the new size shows before its layout)
        Layout();
        // (what was uncovered, a child included: the sidebar / the tab row a left / top edge's drag reaches, which the
        // layout doesn't touch when their size stays)
        InvalidateChildAreas(m_hwnd, m_uncovered, ARRAYSIZE(m_uncovered));
        for (RECT& s : m_uncovered)
            s = {};
        // Dragging the frame: each size is painted whole before the next one (see WM_MOUSEMOVE's splitter drags).
        // A left / top edge's drag keeps the old picture against the right / bottom (WM_NCCALCSIZE): everything pinned
        // to the dragged side shows one step off until it's painted, the file list most of it, so it goes first
        // (painted last it stayed off for the whole step)
        if (m_moving)
        {
            if (m_round.Custom())
                for (HWND footer : { m_sideFoot.Hwnd(), m_status.Hwnd() })
                    if (IsWindowVisible(footer))
                        InvalidateRect(footer, nullptr, FALSE);
            if (const TabSlot* slot = m_keptRightBottom ? ActiveSlot() : nullptr)
                for (const auto& pane : slot->panes)
                    if (pane)
                        pane->ForEachList([](FileList* list)
                        {
                            if (IsWindowVisible(list->Hwnd()))
                                RedrawWindow(list->Hwnd(), nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
                        });
            RedrawWindow(m_hwnd, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
            if (m_round.Custom())
                GdiFlush();
        }
        return 0;
    }
    case WM_DPICHANGED:
    {
        m_dpi = HIWORD(wp);
        m_round.SetDpi(m_dpi);
        ConfigureCaptionFrame();
        UpdateFonts();
        const RECT* rc = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(m_hwnd, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        return 0;
    }
    case WM_GETMINMAXINFO:
        // The compact overlay still needs room for the navigation controls and the file view.
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = m_compact ? POINT{ Scale(320, m_dpi), Scale(350, m_dpi) }
                                                                      : POINT{ Scale(560, m_dpi), Scale(360, m_dpi) };
        return 0;
    case WM_SYSCOMMAND:
        // A compact overlay presenter can't be maximized (caption double-click and the maximize button included)
        if (m_compact && (wp & 0xFFF0) == SC_MAXIMIZE)
            return 0;
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        // (visible only: the cards are big anti-aliased shapes the children cover almost all of; drawn whole, they cost
        // a good part of every size step of a frame drag)
        BufferedPaint paint(m_hwnd, true);
        PaintChrome(paint.dc(), paint.rect());
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wp), m_theme.ink);
        SetBkColor(reinterpret_cast<HDC>(wp), m_theme.field);
        return reinterpret_cast<LRESULT>(m_contentBrush); // the omnibar/search/filter field color
    case WM_COMMAND:
    {
        const HWND from = reinterpret_cast<HWND>(lp);
        const int code = HIWORD(wp);
        if (from == m_filter && code == EN_CHANGE)
        {
            // Debounced: re-filtering re-enumerates the folder
            SetTimer(m_hwnd, kFilterTimer, 180, nullptr);
        }
        else if (from == m_address && code == EN_CHANGE)
        {
            UpdatePalette(); // ">" turns the omnibar into the command palette
        }
        else if (from == m_search && code == EN_CHANGE && GetFocus() == m_search)
        {
            UpdateSearchSuggest(); // Files' Omnibar_TextChanged (user input only)
        }
        else if ((from == m_address || from == m_search || from == m_filter) && (code == EN_SETFOCUS || code == EN_KILLFOCUS))
        {
            // Focus ring on the omnibar / search / filter frame
            InvalidateRect(m_hwnd, from == m_search ? &m_searchFrame : from == m_filter ? &m_filterFrame : &m_omni, FALSE);
            // Files' search mode: the suggestions open with the focus (previous searches) and close without it
            if (from == m_search)
            {
                if (code == EN_SETFOCUS)
                    UpdateSearchSuggest();
                else
                    m_suggest.Hide();
            }
            if (from == m_address && code == EN_KILLFOCUS)
            {
                if (m_paletteOpen)
                    ClosePalette(false);
                SetEditMode(false);
                UpdateChrome();
            }
        }
        else if (LOWORD(wp) == IdStatus && code == StatusBar::kBranchClick)
        {
            ShowGitMenu();
        }
        else if (LOWORD(wp) == IdStatus && code == StatusBar::kSyncClick)
        {
            ShowGitSyncMenu();
        }
        else if (LOWORD(wp) == IdStatusCenter && from == m_center.Button() && code == StatusCenter::kVisibilityChanged)
        {
            Layout();
        }
        else if (LOWORD(wp) == IdStatusCenter && from == m_center.Button() && code == StatusCenter::kWindowInactive)
        {
            // The flyout lost the activation to another program: the look it kept goes now
            SetLooksActive(false);
            SendMessageW(m_hwnd, WM_NCACTIVATE, FALSE, 0);
        }
        else if (LOWORD(wp) == IdStatusCenter && from == m_center.Button() && code == StatusCenter::kTipShown)
        {
            // Files' ShowStatusCenterTeachingTip: once
            m_settings.statusCenterTip = false;
            SaveAndBroadcast();
        }
        else if (code == BN_CLICKED && lp)
        {
            OnCommand(LOWORD(wp));
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == kStatusTimer)
            UpdateStatus();
        else if (wp == kUpdateTimer)
        {
            SetTimer(m_hwnd, kUpdateTimer, 5 * 60 * 60 * 1000, nullptr); // Files' PeriodicallyCheckForUpdatesAsync: 5 hours
            AutoCheckForUpdates();
        }
        else if (wp == kInfoTimer)
            UpdateInfoPane();
        else if (wp == kMoveTimer)
        {
            // Held still while dragging: the material for where it is now
            KillTimer(m_hwnd, kMoveTimer);
            if (Backdrop::Live())
                RepaintMaterial();
        }
        else if (wp == kFilterTimer)
        {
            KillTimer(m_hwnd, kFilterTimer);
            std::wstring text(static_cast<size_t>(GetWindowTextLengthW(m_filter)) + 1, L'\0');
            text.resize(GetWindowTextW(m_filter, text.data(), static_cast<int>(text.size())));
            if (Tab* tab = Active())
                tab->SetFilter(text);
        }
        return 0;
    case Operations::kMsgDone:
        OnOperationDone(static_cast<unsigned>(wp));
        return 0;
    case Operations::kMsgAsk:
        OnOperationAsk(static_cast<unsigned>(wp));
        return 0;
    case WM_APP_DROPFILES:
        OnDroppedFiles(reinterpret_cast<DroppedFiles*>(lp));
        return 0;
    case kMsgGit:
        OnGitResult(reinterpret_cast<GitResult*>(lp));
        return 0;
    case kMsgGitDone:
        OnGitDone(reinterpret_cast<GitRunResult*>(lp));
        return 0;
    case Update::kMsgUpdate:
        OnUpdateResult(reinterpret_cast<Update::Result*>(lp));
        return 0;
    case Share::kMsgReady:
        Share::OnReady(m_hwnd, &m_theme, wp, lp);
        return 0;
    case SearchSuggest::kMsgItems:
        OnSuggestItems(static_cast<unsigned>(wp), reinterpret_cast<std::vector<SearchSuggest::Entry>*>(lp));
        return 0;
    case SearchSuggest::kMsgPick:
        PickSuggestion(static_cast<int>(wp));
        return 0;
    case WM_APP_NAVIGATE:
    {
        UniquePidl pidl(reinterpret_cast<ITEMIDLIST_ABSOLUTE*>(lp));
        switch (static_cast<OpenMode>(wp & 0xFF))
        {
        case OpenMode::NewTab: OpenInNewTab(pidl.get(), (wp & kNavigateActivate) != 0); break;
        case OpenMode::NewWindow: OpenNewWindow(pidl.get()); break;
        case OpenMode::OtherPane: OpenInOtherPane(pidl.get()); break;
        default:
            if (Tab* tab = Active())
                tab->Navigate(pidl.get());
            break;
        }
        return 0;
    }
    case kMsgRecent:
        OnRecentScanned(reinterpret_cast<std::vector<HomeItem>*>(lp));
        return 0;
    case kMsgTagged:
        OnTaggedScanned(reinterpret_cast<std::vector<HomeTagGroup>*>(lp));
        return 0;
    case CommandPalette::kMsgRun:
    {
        const int id = static_cast<int>(wp);
        ClosePalette(true);
        if (id)
            RunAction(id);
        return 0;
    }
    case Backdrop::kMsgReady:
        if (Backdrop::OnReady(wp, lp))
            ApplyTheme(false);
        return 0;
    case Backdrop::kMsgImage:
        if (Backdrop::OnImage(wp, lp))
            ApplyTheme(true);
        return 0;
    case WM_DISPLAYCHANGE:
        Backdrop::Reload(); // monitors moved: the material follows the wallpaper per monitor
        SmoothFrame::NotifyDisplayChange(); // the refresh rate a wheel animation paces to may have changed too
        break;
    case WM_EXITSIZEMOVE:
        m_moving = false;
        m_keptRightBottom = false;
        Backdrop::SetMoving(false);
        KillTimer(m_hwnd, kMoveTimer);
        if (Backdrop::Live())
        {
            ApplyTheme(false); // the palette follows the material's average where the window now is
            RepaintMaterial(); // (and the material exactly where it was dropped)
        }
        break;
    case WM_SETTINGCHANGE:
        // A new wallpaper: the material is made from it
        if (wp == SPI_SETDESKWALLPAPER)
            Backdrop::Reload();
        // Windows switched between light and dark apps (Settings > Personalization > Colors)
        if (lp && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0 && m_settings.theme == AppSettings::ThemeMode::System)
            ApplyTheme(false);
        // Explorer's hidden-items switch moved: our filter is needed when ours now differs from it
        if (lp && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ShellState") == 0)
            ApplyHiddenSettings();
        break;
    case WM_MOVE:
    case WM_ENTERSIZEMOVE:
        if (msg == WM_MOVE)
            PositionSearchSuggest();
        if (m_paletteOpen)
            ClosePalette(false);
        if (msg == WM_ENTERSIZEMOVE)
        {
            m_moving = true;
            Backdrop::SetMoving(true);
        }
        // The material is the wallpaper behind the window: our own surfaces repaint for where it now is (a background
        // image moves with the window: nothing to repaint). While it's dragged a repaint costs more than a frame and
        // the blurred material barely changes over a few pixels: the picture moves with the window, and is redone
        // once the window rests a moment (WM_TIMER) or is dropped (WM_EXITSIZEMOVE)
        if (msg == WM_MOVE && Backdrop::Live())
        {
            if (m_moving)
                SetTimer(m_hwnd, kMoveTimer, 120, nullptr); // (restarted by every move)
            else
                RepaintMaterial(); // moved some other way (SetWindowPos, snap, another monitor)
        }
        break;
    case WM_LBUTTONDBLCLK:
        if (OverPaneSplitter(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)))
        {
            if (TabSlot* slot = ActiveSlot())
                slot->ratio = 500;
            PlacePanes();
            return 0;
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN:
    {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (OverPaneSplitter(x, y))
        {
            const TabSlot* slot = ActiveSlot();
            m_splitterGrabOffset = slot && slot->horizontal ? y - m_paneSplit.top : x - m_paneSplit.left;
            m_paneDragging = true;
            SetCapture(m_hwnd);
        }
        else if (OverSplitter(x, y))
        {
            m_splitterGrabOffset = x - m_sidebarExtent;
            m_dragging = true;
            SetCapture(m_hwnd);
        }
        else if (OverInfoSplitter(x, y))
        {
            m_splitterGrabOffset = m_infoBottom ? y - m_infoCard.top : x - m_infoCard.left;
            m_infoDragging = true;
            SetCapture(m_hwnd);
        }
        else if (PtInRect(&m_searchFrame, { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }))
        {
            FocusSearch();
        }
        else if (m_filterVisible && PtInRect(&m_filterFrame, { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }))
        {
            SetFocus(m_filter);
        }
        else if (PtInRect(&m_omni, { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }) && !m_editing)
        {
            FocusAddress();
        }
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        // A splitter drag: every step is one whole frame. The children and the gaps between them are painted here and
        // now (RDW_UPDATENOW), not one by one as their WM_PAINT comes round between the next mouse moves (WM_PAINT is
        // the queue's lowest priority: during a fast drag the list, the details pane and the cards then showed
        // different steps, the "blocks" of a torn frame). A step that changes nothing doesn't lay anything out.
        bool moved = false;
        // Only moves with the button held drive a drag (Windows adds a move of its own whenever windows move under the
        // capture; it carries the real button state)
        if ((m_paneDragging || m_dragging || m_infoDragging) && !(wp & MK_LBUTTON))
            return 0;
        if (m_paneDragging)
        {
            if (TabSlot* slot = ActiveSlot())
            {
                const int gap = Scale(kPaneGap, m_dpi);
                const int span = slot->horizontal ? m_viewRect.bottom - m_viewRect.top - gap : m_viewRect.right - m_viewRect.left - gap;
                const int origin = slot->horizontal ? m_viewRect.top : m_viewRect.left;
                const int divider = slot->horizontal ? m_paneSplit.top : m_paneSplit.left;
                const int target = (slot->horizontal ? GET_Y_LPARAM(lp) : GET_X_LPARAM(lp)) - m_splitterGrabOffset - origin;
                const int ratio = span > 0 ? std::clamp(MulDiv(target, 1000, span), 150, 850) : slot->ratio;
                if (span > 0 && MulDiv(span, ratio, 1000) != divider - origin)
                {
                    slot->ratio = ratio;
                    PlacePanes();
                    moved = true;
                }
            }
        }
        else if (m_dragging)
        {
            const int minimum = Scale(160, m_dpi);
            if (m_sidebarLimit >= minimum)
            {
                const int target = std::clamp(GET_X_LPARAM(lp) - m_splitterGrabOffset, minimum, m_sidebarLimit);
                if (target != m_sidebarExtent)
                {
                    m_sidebarWidth = MulDiv(target, 96, m_dpi);
                    Layout();
                    moved = true;
                }
            }
        }
        else if (m_infoDragging)
        {
            RECT rc;
            GetClientRect(m_hwnd, &rc);
            const int minimum = Scale(m_infoBottom ? 140 : 180, m_dpi);
            if (!IsRectEmpty(&m_infoCard) && m_infoLimit >= minimum)
            {
                int& size = m_infoBottom ? m_infoHeight : m_infoWidth;
                const int extent = m_infoBottom ? m_infoCard.bottom - m_infoCard.top : m_infoCard.right - m_infoCard.left;
                const int end = m_infoBottom ? rc.bottom : rc.right;
                const int pos = m_infoBottom ? GET_Y_LPARAM(lp) : GET_X_LPARAM(lp);
                const int target = std::clamp(end - Scale(kCardMargin, m_dpi) - pos + m_splitterGrabOffset, minimum, m_infoLimit);
                if (target != extent)
                {
                    size = MulDiv(target, 96, m_dpi);
                    Layout();
                    moved = true;
                }
            }
        }
        if (moved)
            RedrawWindow(m_hwnd, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
        return 0;
    }
    case WM_LBUTTONUP:
        if (m_dragging || m_infoDragging || m_paneDragging)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        m_dragging = false;
        m_infoDragging = false;
        m_paneDragging = false;
        return 0;
    case WM_SETCURSOR:
    {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(m_hwnd, &pt);
        if (reinterpret_cast<HWND>(wp) == m_hwnd && LOWORD(lp) == HTCLIENT)
        {
            if (OverPaneSplitter(pt.x, pt.y))
            {
                const TabSlot* slot = ActiveSlot();
                SetCursor(LoadCursorW(nullptr, slot && slot->horizontal ? IDC_SIZENS : IDC_SIZEWE));
                return TRUE;
            }
            if (OverSplitter(pt.x, pt.y) || OverInfoSplitter(pt.x, pt.y))
            {
                SetCursor(LoadCursorW(nullptr, OverInfoSplitter(pt.x, pt.y) && m_infoBottom ? IDC_SIZENS : IDC_SIZEWE));
                return TRUE;
            }
            if (PtInRect(&m_searchFrame, pt) || PtInRect(&m_omni, pt) || (m_filterVisible && PtInRect(&m_filterFrame, pt)))
            {
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                return TRUE;
            }
        }
        break;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE)
            ConfigureCaptionFrame();
        // The status center's flyout taking the activation leaves the window's look as it is (Files' flyout is in the window)
        SetLooksActive(LOWORD(wp) != WA_INACTIVE || m_center.KeepsWindowActive());
        if (LOWORD(wp) == WA_INACTIVE && m_paletteOpen)
            ClosePalette(false);
        if (LOWORD(wp) == WA_INACTIVE)
            m_suggest.Hide();
        if (LOWORD(wp) == WA_INACTIVE)
            m_lastFocus = GetFocus();
        else if (m_lastFocus && IsWindow(m_lastFocus) && IsChild(m_hwnd, m_lastFocus))
            SetFocus(m_lastFocus);
        else if (Tab* tab = Active())
            tab->Focus();
        if (LOWORD(wp) != WA_INACTIVE)
        {
            if (Tab* tab = Active(); tab && tab->OnHome())
                EnsureHomeFresh(); // files opened elsewhere show up in Recent
            UpdateGit(true);       // the branch may have been switched in a terminal
        }
        return 0;
    case WM_CLOSE:
        if (!ConfirmCloseWithOperations())
            return 0;
        // Background mode: the primary window goes to the tray instead (tray > 退出 closes for real)
        if (m_primary && m_settings.background && !m_quitting)
        {
            HideToTray();
            return 0;
        }
        // Extra windows (Ctrl+N) don't own the session; only the main one saves it
        if (m_restoreSession)
            SaveSessionState();
        DestroyWindow(m_hwnd);
        return 0;
    case WM_DESTROY:
        RemovePropW(m_hwnd, L"FastFiles.NativeCaption");
        m_round.Detach();
        OnDestroy();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
