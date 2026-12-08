#include "MainWindow.h"
#include "Backdrop.h"
#include "Lang.h"
#include "DWriteText.h"
#include "LayoutProbe.h"

namespace
{
constexpr UINT_PTR kCueSubclass = 0xFF31;

// The edit's own placeholder is drawn in the system gray text color whatever the theme (unreadable on the dark
// field): an empty edit draws it again in Files' PlaceholderForeground (TextFillColorSecondary = muted)
LRESULT CALLBACK CueProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref)
{
    const LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
    if (msg == WM_PAINT && GetWindowTextLengthW(hwnd) == 0)
    {
        wchar_t cue[256]{};
        if (SendMessageW(hwnd, EM_GETCUEBANNER, reinterpret_cast<WPARAM>(cue), ARRAYSIZE(cue)) && cue[0])
        {
            const Theme& t = *reinterpret_cast<const Theme*>(ref);
            RECT rc{};
            SendMessageW(hwnd, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rc));
            RECT client{};
            GetClientRect(hwnd, &client);
            HideCaret(hwnd);
            HDC hdc = GetDC(hwnd);
            FillSolid(hdc, client, t.field);
            HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
            if (DWriteText::Available())
                DWriteText::DrawLabel(hdc, font, cue, rc, t.muted, DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
            else
            {
                HGDIOBJ old = SelectObject(hdc, font);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, t.muted);
                DrawTextW(hdc, cue, -1, &rc, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT | DT_TOP);
                SelectObject(hdc, old);
            }
            ReleaseDC(hwnd, hdc);
            ShowCaret(hwnd);
        }
    }
    else if (msg == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, CueProc, kCueSubclass);
    return r;
}

HWND MakeEdit(HWND parent, int id, const Theme* theme)
{
    HWND edit = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | ES_AUTOHSCROLL,
        0, 0, 0, 0, parent, MenuId(id), GetModuleHandleW(nullptr), nullptr);
    if (edit)
        SetWindowSubclass(edit, CueProc, kCueSubclass, reinterpret_cast<DWORD_PTR>(theme));
    return edit;
}

// Apply the main window's child positions together, so adjoining controls don't show different sizes mid-layout.
class ChildLayout
{
public:
    explicit ChildLayout(HWND parent) : m_parent(parent) { m_moves.reserve(14); }

    void Place(HWND w, int x, int y, int width, int height, std::optional<bool> visible = {})
    {
        if (!w)
            return;
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
        if (visible && ((GetWindowLongPtrW(w, GWL_STYLE) & WS_VISIBLE) != 0) != *visible)
            flags |= *visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        width = std::max(0, width);
        height = std::max(0, height);
        RECT old{};
        GetWindowRect(w, &old);
        MapWindowPoints(nullptr, m_parent, reinterpret_cast<POINT*>(&old), 2);
        if (visible == false || (old.left == x && old.top == y))
            flags |= SWP_NOMOVE;
        if (visible == false || (old.right - old.left == width && old.bottom - old.top == height))
            flags |= SWP_NOSIZE;
        else
            flags |= SWP_NOCOPYBITS; // the right-aligned controls must paint at their new position
        if ((flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)) || (flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE))
            m_moves.push_back({ w, x, y, width, height, flags });
    }

    void Apply() const
    {
        if (m_moves.empty())
            return;
        HDWP batch = BeginDeferWindowPos(static_cast<int>(m_moves.size()));
        for (const auto& [w, x, y, width, height, flags] : m_moves)
        {
            if (!batch)
                break;
            batch = DeferWindowPos(batch, w, nullptr, x, y, width, height, flags);
        }
        if (batch && EndDeferWindowPos(batch))
            return;
        for (const auto& [w, x, y, width, height, flags] : m_moves)
            SetWindowPos(w, nullptr, x, y, width, height, flags);
    }

private:
    struct Placement { HWND hwnd; int x, y, width, height; UINT flags; };
    HWND m_parent;
    std::vector<Placement> m_moves;
};
}

void MainWindow::CreateChildren()
{
    m_theme.Build(m_dpi);
    m_prefs.theme = &m_theme; // home pages draw with the window's palette
    m_prefs.settings = this;  // ... and settings pages ask us for their content
    m_contentBrush = CreateSolidBrush(m_theme.field);

    m_strip.Create(m_hwnd, IdTabs, &m_theme, this);
    m_nav.Create(m_hwnd, IdNavBar, &m_theme, this, {
        { BtnSidebar, Glyph::Sidebar, L"", Tr(L"显示/隐藏侧边栏 (Ctrl+B)") },
        { IdBack, Glyph::Back, L"", Tr(L"后退 (Alt+←)") },
        { IdForward, Glyph::Forward, L"", Tr(L"前进 (Alt+→)") },
        { IdUp, Glyph::Up, L"", Tr(L"上一级 (Alt+↑)") },
        { IdRefresh, Glyph::Refresh, L"", Tr(L"刷新 (F5)") } }, &m_theme.layer);
    m_nav.SetButtonLook(true);
    // Files' UpdateAppButton (AddressToolbarButtonStyle), hidden until a newer release is found
    m_updateBar.Create(m_hwnd, IdUpdateBar, &m_theme, this, { { BtnUpdate, Glyph::Download, L"", Tr(L"更新 FastFiles") } }, &m_theme.layer);
    m_updateBar.SetButtonLook(true);
    ShowWindow(m_updateBar.Hwnd(), SW_HIDE);

    m_address = MakeEdit(m_hwnd, IdAddress, &m_theme);
    SHAutoComplete(m_address, SHACF_FILESYS_DIRS | SHACF_URLHISTORY | SHACF_AUTOSUGGEST_FORCE_ON | SHACF_AUTOAPPEND_FORCE_OFF);
    ShowWindow(m_address, SW_HIDE);
    m_crumb.Create(m_hwnd, IdCrumb, this);
    m_search = MakeEdit(m_hwnd, IdSearch, &m_theme);
    m_filter = MakeEdit(m_hwnd, IdFilter, &m_theme);
    ShowWindow(m_filter, SW_HIDE);
    SendMessageW(m_filter, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Tr(L"筛选：只显示名称包含输入内容的项目")));

    CreateCommandBar();
    m_status.Create(m_hwnd, IdStatus, &m_theme);
    m_center.Create(m_hwnd, IdStatusCenter, &m_theme, &m_ops);
    m_info = std::make_unique<InfoPane>(this);
    if (!m_info->Create(m_hwnd, IdInfoPane, &m_theme))
        m_info.reset();

    m_sidebar = new Sidebar(this);
    if (!m_sidebar->Create(m_hwnd, IdSidebar, &m_theme))
    {
        m_sidebar->Release();
        m_sidebar = nullptr;
    }
    m_sideFoot.Create(m_hwnd, IdSideFoot, &m_theme, this, { { BtnSettings, Glyph::Settings, Tr(L"设置"), Tr(L"设置 (Ctrl+,)") } }, &m_theme.layer);
    m_sideFoot.SetSidebarLook(true);
    m_palette.Create(m_hwnd, &m_theme);
    m_suggest.Create(m_hwnd, &m_theme);
    SendMessageW(m_address, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Tr(L"输入路径，或输入 > 运行命令")));

    UpdateFonts();
    ApplyTheme(true);
    ApplySettings();
}

void MainWindow::UpdateFonts()
{
    m_theme.Build(m_dpi);
    for (HWND w : { m_address, m_search, m_filter })
    {
        SendMessageW(w, WM_SETFONT, reinterpret_cast<WPARAM>(m_theme.ui), TRUE);
        SendMessageW(w, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    }
    m_crumb.SetTheme(&m_theme);
    if (m_sidebar)
        m_sidebar->Relayout();
    if (m_info)
        m_info->Relayout();
    m_strip.Relayout();
    m_nav.Relayout();
    m_cmd.Relayout();
    if (m_sideFoot.Hwnd())
        m_sideFoot.Relayout();
    m_palette.Relayout();
    m_center.Relayout();
    ForEachPane([](Tab* tab) { tab->RelayoutHome(); }); // home and settings pages
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void MainWindow::Layout()
{
    if (!m_strip.Hwnd() || !m_status.Hwnd() || !m_cmd.Hwnd() || !m_crumb.Hwnd())
        return;
    const LayoutProbe::Scope probe(m_hwnd, L"layout");
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    const Theme& t = m_theme;
    const int width = rc.right;
    ChildLayout children(m_hwnd);
    m_statusShown = StatusWanted();
    const int title = t.S(kTitleRow), nav = t.S(kNavRow), status = m_statusShown ? t.S(kStatusRow) : 0;
    const int cmd = m_toolbarVisible ? t.S(kCmdRow) : 0;
    const int filter = m_filterVisible ? t.S(kFilterRow) : 0;
    const int line = std::max(1, t.S(1));

    children.Place(m_strip.Hwnd(), 0, 0, width, title);

    // Nav row: [sidebar back forward up refresh] [omnibar ........] [search] [status center]
    const int navW = m_nav.IdealWidth();
    children.Place(m_nav.Hwnd(), t.S(4), title, navW, nav - line);
    const int boxH = t.S(32), navMid = title + nav / 2;
    // Files' RightSideActionsStackPanel: the status center button (36x32) right of the omnibar, 4 apart
    const bool center = m_center.Button() && m_center.Wanted();
    int navRight = width - t.S(10);
    children.Place(m_center.Button(), navRight - t.S(36), navMid - boxH / 2, t.S(36), boxH, center);
    if (center)
        navRight -= t.S(36) + t.S(4);
    // Files' UpdateAppButton: in the same row, left of the status center
    const bool update = m_updateBar.Hwnd() && UpdateButtonShown();
    const int updateWidth = update ? m_updateBar.IdealWidth() : 0;
    children.Place(m_updateBar.Hwnd(), navRight - updateWidth, title, updateWidth, nav - line, update);
    if (update)
        navRight -= updateWidth + t.S(4);
    const int addressLeft = t.S(4) + navW + t.S(6);
    const int gap = t.S(8);
    const bool wrapNav = navRight - addressLeft < t.S(132 + 108) + gap;
    const int mid = navMid + (wrapNav ? nav : 0);
    const int searchRight = wrapNav ? width - t.S(10) : navRight;
    const int omniLeft = wrapNav ? t.S(10) : addressLeft;
    const int available = searchRight - omniLeft - gap;
    const int searchW = wrapNav ? std::min(t.S(160), available / 2)
        : std::min(std::clamp(width / 4, t.S(160), t.S(300)), available - t.S(132));
    m_searchFrame = { searchRight - searchW, mid - boxH / 2, searchRight, mid + boxH / 2 };
    m_omni = { omniLeft, m_searchFrame.top, m_searchFrame.left - gap, m_searchFrame.bottom };

    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ old = SelectObject(hdc, t.ui);
    TEXTMETRICW tm{};
    GetTextMetricsW(hdc, &tm);
    SelectObject(hdc, old);
    ReleaseDC(m_hwnd, hdc);
    const int editH = tm.tmHeight + t.S(2);

    const int inset = t.S(2);
    children.Place(m_crumb.Hwnd(), m_omni.left + inset, m_omni.top + inset, m_omni.right - m_omni.left - inset * 2, boxH - inset * 2);
    children.Place(m_address, m_omni.left + t.S(10), mid - editH / 2, m_omni.right - m_omni.left - t.S(20), editH);
    children.Place(m_search, m_searchFrame.left + t.S(34), mid - editH / 2, searchW - t.S(44), editH);

    // Body: sidebar | splitter | (command bar / file view / status bar)
    m_bodyTop = title + nav * (wrapNav ? 2 : 1);
    m_sidebarLimit = std::min(t.S(600), width - t.S(m_compact ? 132 : 300) - t.S(kSplitter) - t.S(kCardMargin) - 2 * t.S(kCardInset));
    const bool showSide = m_sidebar && (m_compact ? m_compactSidebarVisible : m_sidebarVisible) && m_sidebarLimit >= t.S(160);
    m_sidebarExtent = showSide ? std::min(t.S(m_sidebarWidth), m_sidebarLimit) : 0;
    const int innerLeft = showSide ? m_sidebarExtent + t.S(kSplitter) : 0;
    // Sidebar list, then the settings button pinned under it
    const int foot = t.S(kSideFoot);
    if (m_sidebar)
        children.Place(m_sidebar->Hwnd(), 0, m_bodyTop, m_sidebarExtent - line, rc.bottom - foot - m_bodyTop, showSide);
    children.Place(m_sideFoot.Hwnd(), t.S(4), rc.bottom - foot + line, m_sidebarExtent - line - t.S(8), foot - line, showSide);
    // Files' MainPage: the toolbar and the file area are rounded cards on the sidebar layer (8 right and bottom, 4 between);
    // children sit kCardInset inside so the parent's anti-aliased corners and stroke stay visible
    const int right = width - t.S(kCardMargin), bottom = static_cast<int>(rc.bottom) - t.S(kCardMargin);
    const int pad = std::max(1, t.S(kCardInset));
    m_cmdCard = cmd ? RECT{ innerLeft, m_bodyTop, right, m_bodyTop + cmd } : RECT{};
    children.Place(m_cmd.Hwnd(), m_cmdCard.left + pad, m_cmdCard.top + pad, m_cmdCard.right - m_cmdCard.left - 2 * pad, cmd - 2 * pad);
    const int cardTop = m_bodyTop + (cmd ? cmd + t.S(kCardGap) : 0);
    // Keep the current orientation near the breakpoint so small resize steps don't move the whole pane.
    // A short window can still use the right side when there is enough width for both cards.
    const int contentW = right - innerLeft;
    const int bottomSpace = bottom - cardTop - t.S(120) - t.S(kCardGap);
    const int rightSpace = contentW - t.S(300) - t.S(kCardGap);
    const int breakpoint = !m_infoVisible ? 700 : (m_infoPreferBottom ? 724 : 676);
    m_infoPreferBottom = contentW <= t.S(breakpoint);
    const bool canFitRight = rightSpace >= t.S(180);
    const bool canFitBottom = bottomSpace >= t.S(140);
    const bool moveBelow = m_infoPreferBottom && bottomSpace >= t.S(m_infoBottom || !m_infoVisible ? 140 : 156);
    m_infoBottom = !canFitRight || moveBelow;
    bool info = false;
    if (m_infoBottom)
    {
        const int fileMin = status + filter + pad * 2 + t.S(26);
        m_infoLimit = std::min(t.S(900), canFitBottom ? bottomSpace : bottom - cardTop - fileMin - t.S(kCardGap));
        const int infoH = std::min(t.S(m_infoHeight), m_infoLimit);
        info = m_info && m_infoVisible && infoH >= t.S(140);
        const int fileBottom = info ? bottom - infoH - t.S(kCardGap) : bottom;
        m_fileCard = { innerLeft, cardTop, right, std::max(cardTop, fileBottom) };
        m_infoCard = info ? RECT{ innerLeft, fileBottom + t.S(kCardGap), right, bottom } : RECT{};
    }
    else
    {
        m_infoLimit = std::min(t.S(900), rightSpace);
        const int infoW = std::min(t.S(m_infoWidth), m_infoLimit);
        info = m_info && m_infoVisible && infoW >= t.S(180);
        const int fileRight = info ? right - infoW - t.S(kCardGap) : right;
        m_fileCard = { innerLeft, cardTop, fileRight, std::max(cardTop, bottom) };
        m_infoCard = info ? RECT{ fileRight + t.S(kCardGap), cardTop, right, m_fileCard.bottom } : RECT{};
    }
    m_infoRect = info ? RECT{ m_infoCard.left + pad, m_infoCard.top + pad, m_infoCard.right - pad, m_infoCard.bottom - pad } : RECT{};
    if (m_info)
        children.Place(m_info->Hwnd(), m_infoRect.left, m_infoRect.top, m_infoRect.right - m_infoRect.left,
            m_infoRect.bottom - m_infoRect.top, info);
    const int innerL = m_fileCard.left + pad, innerR = m_fileCard.right - pad, innerB = m_fileCard.bottom - pad;
    children.Place(m_status.Hwnd(), innerL, innerB - status, innerR - innerL, status, m_statusShown);
    const int filterTop = m_fileCard.top + pad;
    m_filterFrame = filter ? RECT{ innerL + t.S(8), filterTop + t.S(4), innerR - t.S(8), filterTop + filter - t.S(4) } : RECT{};
    if (filter)
        children.Place(m_filter, m_filterFrame.left + t.S(34), (m_filterFrame.top + m_filterFrame.bottom - editH) / 2,
            m_filterFrame.right - m_filterFrame.left - t.S(44), editH);
    const int viewTop = filterTop + filter;
    m_viewRect = { innerL, viewTop, innerR, std::max(viewTop, innerB - status) };
    children.Apply();
    PositionSearchSuggest();
    PlacePanes();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool MainWindow::StatusWanted() const
{
    // Files hides the status bar on its own pages, unless another pane of a split tab is a folder
    const Tab* tab = Active();
    const TabSlot* slot = m_active >= 0 && m_active < static_cast<int>(m_tabList.size()) ? &m_tabList[m_active] : nullptr;
    return m_statusVisible && !(tab && tab->OnHome() && !(slot && slot->Split()));
}

void MainWindow::PaintUncovered(const RECT& was, RECT (&strips)[8])
{
    for (RECT& s : strips)
        s = {};
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    POINT origin{};
    ClientToScreen(m_hwnd, &origin);
    // What the old picture doesn't cover. Windows leaves it where it was on the screen: a size at once (WVR_REDRAW),
    // and a frame drag too (WM_NCCALCSIZE keeps it against the edges that don't move). Before the layout: only the
    // flat background there (the tab row's, the layer's, through the
    // material), the rest of the layout isn't known yet; over the children too (the grown side reaches the sidebar /
    // the tab row, which have that background). The strips are returned: after the layout everything there gets its
    // real paint from its own window.
    const RECT old{ was.left - origin.x, was.top - origin.y, was.right - origin.x, was.bottom - origin.y }; // (client)
    strips[0] = { 0, 0, std::max(0L, old.left), rc.bottom };
    strips[1] = { std::max(0L, old.right), 0, rc.right, rc.bottom };
    strips[2] = { 0, 0, rc.right, std::max(0L, old.top) };
    strips[3] = { 0, std::max(0L, old.bottom), rc.right, rc.bottom };
    // Windows 8 / 10: the old picture's rounded corners were never painted (outside the window's region then); only
    // what was outside it (corner) is filled, the rest of the corner box is the old picture
    HRGN corner = nullptr;
    if (m_round.Custom() && !IsRectEmpty(&m_sizeFromWindow) && m_round.Radius() > 0)
    {
        const RECT& w = m_sizeFromWindow;
        const int d = 2 * m_round.Radius();
        corner = CreateRectRgn(rc.left, rc.top, rc.right, rc.bottom);
        if (HRGN round = CreateRoundRectRgn(w.left - origin.x, w.top - origin.y, w.right - origin.x + 1, w.bottom - origin.y + 1, d, d))
        {
            if (corner)
                CombineRgn(corner, corner, round, RGN_DIFF);
            DeleteObject(round);
        }
        const LONG box = m_round.Radius() + 2;
        strips[4] = { old.left, old.top, old.left + box, old.top + box };
        strips[5] = { old.right - box, old.top, old.right, old.top + box };
        strips[6] = { old.left, old.bottom - box, old.left + box, old.bottom };
        strips[7] = { old.right - box, old.bottom - box, old.right, old.bottom };
        for (int i = 4; i < 8; ++i)
            IntersectRect(&strips[i], &strips[i], &rc);
    }
    RECT all{};
    for (RECT& s : strips)
    {
        if (s.right <= s.left || s.bottom <= s.top)
            s = {};
        UnionRect(&all, &all, &s);
    }
    HDC hdc = IsRectEmpty(&all) ? nullptr : GetDCEx(m_hwnd, nullptr, DCX_CACHE);
    if (!hdc)
    {
        if (corner)
            DeleteObject(corner);
        return;
    }
    {
        const Theme& t = m_theme;
        // Each strip is completely filled below. Their bounding rectangle can span the entire client area.
        PaintBuffer buffer(hdc, rc.right, rc.bottom, RECT{});
        const int title = t.S(kTitleRow);
        const bool material = buffer.bits && Backdrop::Active();
        for (int i = 0; i < 8; ++i)
        {
            const RECT& s = strips[i];
            if (IsRectEmpty(&s))
                continue;
            // Each strip on its own (their union spans the whole window once the corners are in): filled again
            // first, so where two overlap the material isn't laid over itself
            FillSolid(buffer.dc, { s.left, s.top, s.right, std::min<LONG>(s.bottom, title) }, t.chrome);
            FillSolid(buffer.dc, { s.left, std::max<LONG>(s.top, title), s.right, s.bottom }, t.layer);
            if (material)
                Backdrop::Compose(m_hwnd, buffer.bits, buffer.width, s);
            if (i >= 4 && corner)
                SelectClipRgn(hdc, corner);
            BitBlt(hdc, s.left, s.top, s.right - s.left, s.bottom - s.top, buffer.dc, s.left, s.top, SRCCOPY);
            if (i >= 4 && corner)
                SelectClipRgn(hdc, nullptr);
        }
    }
    if (corner)
        DeleteObject(corner);
    ReleaseDC(m_hwnd, hdc);
}

void MainWindow::PaintChrome(HDC hdc, const RECT& rc)
{
    const Theme& t = m_theme;
    const int line = std::max(1, t.S(1));
    const int title = t.S(kTitleRow);

    // Tab row on the window background; nav row, sidebar and the gutters around the cards on the layer
    FillSolid(hdc, { 0, 0, rc.right, title }, t.chrome);
    FillSolid(hdc, { 0, title, rc.right, rc.bottom }, t.layer);
    if (m_sidebarExtent)
    {
        const int foot = rc.bottom - t.S(kSideFoot);
        FillSolid(hdc, { t.S(8), foot, m_sidebarExtent - t.S(8), foot + line }, t.line);
    }
    // Cards: CornerRadius 8, CardStrokeColorDefault
    const int radius = t.S(kCardRadius);
    if (m_toolbarVisible && !IsRectEmpty(&m_cmdCard))
    {
        FillRound(hdc, m_cmdCard, radius, t.toolbar);
        FrameRound(hdc, m_cmdCard, radius, t.cardEdge);
    }
    FillRound(hdc, m_fileCard, radius, t.content);
    FrameRound(hdc, m_fileCard, radius, t.cardEdge);
    if (!IsRectEmpty(&m_infoCard))
    {
        FillRound(hdc, m_infoCard, radius, t.toolbar); // App.Theme.InfoPane: CardBackgroundFillColorSecondary
        FrameRound(hdc, m_infoCard, radius, t.cardEdge);
    }
    if (m_filterVisible)
    {
        FillRound(hdc, m_filterFrame, t.S(4), t.field);
        FrameRound(hdc, m_filterFrame, t.S(4), GetFocus() == m_filter ? t.accent : t.fieldStroke);
        DrawGlyph(hdc, t.iconsMid, Glyph::Filter, { m_filterFrame.left + t.S(8), m_filterFrame.top, m_filterFrame.left + t.S(30), m_filterFrame.bottom }, t.muted);
    }

    // Dual pane: accent bar over the focused pane, a faint one over the other, splitter line between them
    if (m_active >= 0 && m_active < static_cast<int>(m_tabList.size()) && m_tabList[m_active].Split())
    {
        const TabSlot& slot = m_tabList[m_active];
        RECT panes[2], split{};
        PaneRects(slot, panes, &split);
        const int bar = std::max(1, t.S(kPaneBar));
        for (int i = 0; i < 2; ++i)
            FillSolid(hdc, { panes[i].left, panes[i].top - bar, panes[i].right, panes[i].top }, i == slot.focus ? t.accent : t.line);
        FillSolid(hdc, split, t.content);
        if (slot.horizontal)
            FillSolid(hdc, { split.left, (split.top + split.bottom - line) / 2, split.right, (split.top + split.bottom + line) / 2 }, t.line);
        else
            FillSolid(hdc, { (split.left + split.right - line) / 2, split.top, (split.left + split.right + line) / 2, split.bottom }, t.line);
    }

    const HWND focus = GetFocus();
    FillRound(hdc, m_omni, t.S(6), t.field);
    FrameRound(hdc, m_omni, t.S(6), focus == m_address ? t.accent : t.fieldStroke);
    FillRound(hdc, m_searchFrame, t.S(6), t.field);
    FrameRound(hdc, m_searchFrame, t.S(6), focus == m_search ? t.accent : t.fieldStroke);
    DrawGlyph(hdc, t.iconsMid, Glyph::Search, { m_searchFrame.left + t.S(8), m_searchFrame.top, m_searchFrame.left + t.S(30), m_searchFrame.bottom }, t.muted);
}

bool MainWindow::OverInfoSplitter(int x, int y) const
{
    // The gap between the file card and the details card (beside it or under it)
    if (m_infoCard.right <= m_infoCard.left)
        return false;
    if (m_infoBottom)
        return x >= m_infoCard.left && x < m_infoCard.right && y >= m_fileCard.bottom - Scale(2, m_dpi) && y < m_infoCard.top + Scale(2, m_dpi);
    return y >= m_infoCard.top && y < m_infoCard.bottom && x >= m_fileCard.right - Scale(2, m_dpi) && x < m_infoCard.left + Scale(2, m_dpi);
}
bool MainWindow::OverSplitter(int x, int y) const
{
    const int left = m_sidebarExtent;
    return left > 0 && y >= m_bodyTop && x >= left - Scale(2, m_dpi) && x < left + Scale(kSplitter, m_dpi);
}

// WM_COMMAND from the nav bar / command bar / tests. Nav buttons hand the focus back to the file list.
void MainWindow::OnCommand(int id)
{
    if (const int command = CustomCommand(id))
        id = command; // a customized command bar button
    RunAction(id);
    if (id >= IdBack && id <= IdRefresh)
        if (Tab* active = Active())
            active->Focus();
}

void MainWindow::SetEditMode(bool editing)
{
    if (editing == m_editing)
        return;
    m_editing = editing;
    ShowWindow(m_address, editing ? SW_SHOW : SW_HIDE);
    ShowWindow(m_crumb.Hwnd(), editing ? SW_HIDE : SW_SHOW);
    InvalidateRect(m_hwnd, &m_omni, FALSE);
}

void MainWindow::OnDestroy()
{
    if (m_trayShown)
    {
        m_primary = false;
        m_hiddenToTray = false;
        m_settings.background = false;
        UpdateTray();
    }
    RemovePropW(m_hwnd, L"FastFiles.Primary");
    m_sizer.Cancel();
    if (m_moving)
        Backdrop::SetMoving(false); // (closed during a frame drag: no WM_EXITSIZEMOVE)
    KillTimer(m_hwnd, kStatusTimer);
    KillTimer(m_hwnd, kInfoTimer);
    m_info.reset();
    ForEachPane([](Tab* tab) { tab->Close(); });
    m_tabList.clear();
    m_active = -1;
    if (m_sidebar)
    {
        m_sidebar->Destroy();
        m_sidebar->Release();
        m_sidebar = nullptr;
    }
    if (m_contentBrush)
        DeleteObject(m_contentBrush);
    m_contentBrush = nullptr;
}
