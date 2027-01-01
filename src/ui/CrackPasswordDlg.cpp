#include "CrackPasswordDlg.h"
#include "../../../common/AiOpenUpdater.h"

#include <commctrl.h>
#include <commdlg.h>
#include <uxtheme.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")
#include <shlwapi.h>
#include <stdlib.h>
#include "res/resource.h"
#include "WordlistManager.h"

#define WM_CRACK_DL_PROGRESS (WM_USER + 1)
#define WM_CRACK_UPDATE      (WM_USER + 2)
#define WM_CRACK_SETUP_DONE  (WM_USER + 3)
#define WM_CRACK_CHECK_DONE  (WM_USER + 4)
#define CRACK_TIMER_ID       1

namespace PassBk
{
    namespace
    {
        std::wstring FormatCount(uint64_t n)
        {
            wchar_t buf[64];
            if (n >= 1000000000ULL) swprintf_s(buf, L"%.2fB", n / 1e9);
            else if (n >= 1000000ULL) swprintf_s(buf, L"%.2fM", n / 1e6);
            else if (n >= 1000ULL) swprintf_s(buf, L"%.1fK", n / 1e3);
            else swprintf_s(buf, L"%llu", n);
            return buf;
        }

        std::wstring FormatTime(uint64_t sec)
        {
            wchar_t buf[64];
            if (sec >= 3600) swprintf_s(buf, L"%llu시간 %llu분 %llu초", sec / 3600, (sec % 3600) / 60, sec % 60);
            else if (sec >= 60) swprintf_s(buf, L"%llu분 %llu초", sec / 60, sec % 60);
            else swprintf_s(buf, L"%llu초", sec);
            return buf;
        }

        std::wstring FormatSpeed(double cps)
        {
            wchar_t buf[64];
            if (cps >= 1000000.0) swprintf_s(buf, L"%.2fM개/초", cps / 1e6);
            else if (cps >= 1000.0) swprintf_s(buf, L"%.1fK개/초", cps / 1e3);
            else swprintf_s(buf, L"%.0f개/초", cps);
            return buf;
        }

        std::string WstrToUtf8(const std::wstring& s)
        {
            if (s.empty()) return {};
            int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, NULL, 0, NULL, NULL);
            std::string out((size_t)n - 1, '\0');
            WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, out.data(), n, NULL, NULL);
            return out;
        }

        // UTF-8 std::string -> std::wstring. NOTE (2026-12-02, v1.1.4):
        // NEVER widen byte-by-byte (std::wstring(s.begin(), s.end())) --
        // each UTF-8 byte becomes its own wchar_t, so Korean text shows as
        // mojibake ("현재 수준" label was garbled). Try UTF-8 first, fall
        // back to the system ANSI page (CP949 on Korean Windows) for bytes
        // that are not valid UTF-8 (e.g. a password from a CP949 wordlist).
        std::wstring Utf8ToWide(const std::string& s)
        {
            if (s.empty()) return {};
            int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, NULL, 0);
            if (n > 0)
            {
                std::wstring out((size_t)n - 1, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
                return out;
            }
            n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, NULL, 0);
            if (n <= 0) return {};
            std::wstring out((size_t)n - 1, L'\0');
            MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, out.data(), n);
            return out;
        }
    }

    CrackPasswordDlg::CrackPasswordDlg(HWND hParent, const std::wstring& archivePath,
        const FoundCallback& onFound)
        : m_hParent(hParent), m_archivePath(archivePath), m_onFound(onFound)
    {
    }

    CrackPasswordDlg::~CrackPasswordDlg()
    {
        Close();
    }

    void CrackPasswordDlg::Show()
    {
        if (m_hDlg)
        {
            BringToFront();
            return;
        }
        HINSTANCE hInst = m_hParent
            ? (HINSTANCE)GetWindowLongPtrW(m_hParent, GWLP_HINSTANCE)
            : GetModuleHandleW(NULL);
        m_hDlg = CreateDialogParamW(hInst, MAKEINTRESOURCEW(IDD_CRACK_PASSWORD),
            m_hParent, DlgProc, (LPARAM)this);
        if (m_hDlg) ShowWindow(m_hDlg, SW_SHOW);
    }

    void CrackPasswordDlg::BringToFront()
    {
        if (!m_hDlg) return;
        ShowWindow(m_hDlg, SW_RESTORE);
        SetForegroundWindow(m_hDlg);
    }

    void CrackPasswordDlg::Close()
    {
        if (m_downloadThread.joinable())
        {
            m_downloadCancel = true;
            m_downloadThread.join();
        }
        if (m_setupThread.joinable()) m_setupThread.join();
        if (m_checkThread.joinable()) m_checkThread.join();
        if (m_cracking)
        {
            ActiveStop();
            m_cracking = false;
        }
        if (m_hDlg)
        {
            KillTimer(m_hDlg, CRACK_TIMER_ID);
            DestroyWindow(m_hDlg);
            m_hDlg = NULL;
            // v1.3.3: without this, the process stays alive after the window
            // closes (GetMessageW never returns 0 for a modeless dialog),
            // so the next launch finds the mutex held, finds no window,
            // and exits silently -- user sees nothing. Post the quit
            // message explicitly so the main loop exits and the process ends.
            PostQuitMessage(0);
        }
        if (m_fontTitle) { DeleteObject(m_fontTitle); m_fontTitle = NULL; }
        if (m_fontCardTitle) { DeleteObject(m_fontCardTitle); m_fontCardTitle = NULL; }
        if (m_fontSemibold) { DeleteObject(m_fontSemibold); m_fontSemibold = NULL; }
        if (m_brushWhite) { DeleteObject(m_brushWhite); m_brushWhite = NULL; }
        if (m_brushField) { DeleteObject(m_brushField); m_brushField = NULL; }
        if (m_brushCombo) { DeleteObject(m_brushCombo); m_brushCombo = NULL; }
        if (m_gdiplusToken) { Gdiplus::GdiplusShutdown(m_gdiplusToken); m_gdiplusToken = 0; }
        if (!m_hashFile.empty())
        {
            DeleteFileW(m_hashFile.c_str());
            m_hashFile.clear();
        }
    }

    INT_PTR CALLBACK CrackPasswordDlg::DlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        CrackPasswordDlg* pThis = nullptr;
        if (msg == WM_INITDIALOG)
        {
            pThis = (CrackPasswordDlg*)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)pThis);
            pThis->m_hDlg = hDlg;
            pThis->OnInit();
            return TRUE;
        }
        pThis = (CrackPasswordDlg*)GetWindowLongPtrW(hDlg, DWLP_USER);
        if (!pThis) return FALSE;

        switch (msg)
        {
        case WM_COMMAND:
            pThis->OnCommand(wParam);
            return TRUE;
        case WM_TIMER:
            if (wParam == CRACK_TIMER_ID) pThis->OnTimer();
            return TRUE;
        case WM_CRACK_DL_PROGRESS:
            pThis->OnDownloadMessage(wParam, lParam);
            return TRUE;
        case WM_CRACK_UPDATE:
            pThis->OnCrackUpdate();
            return TRUE;
        case WM_CRACK_SETUP_DONE:
            EnableWindow(GetDlgItem(hDlg, IDC_CRACK_BTN_START), TRUE);
            EnableWindow(GetDlgItem(hDlg, IDC_CRACK_BTN_STOP), FALSE);
            return TRUE;
        case WM_CRACK_CHECK_DONE:
            pThis->OnCheckDone();
            return TRUE;
        case WM_ERASEBKGND:
            pThis->PaintBackground((HDC)wParam);
            return TRUE;
        case WM_DRAWITEM:
            pThis->DrawButtonItem((DRAWITEMSTRUCT*)lParam);
            return TRUE;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORLISTBOX:
            return (INT_PTR)pThis->OnCtlColor((HDC)wParam, (HWND)lParam, msg);
        case WM_CLOSE:
            pThis->Close();
            return TRUE;
        }
        return FALSE;
    }

    // ------------------------------------------------------------------
    // v1.4.3 design: clearMax v1.46 standard (white background, square
    // corners radius 0, no shadow, white cards with a light border,
    // body #1F2937, secondary #6B7280, small gray section titles, blue
    // primary button, white normal buttons, white inputs, combo
    // #F4F5F7). Design only -- no behavior/layout/click-area change.
    // Input boxes (the length edits) stay inset inside their frame.
    // ------------------------------------------------------------------
    namespace
    {
        const COLORREF kText = RGB(31, 41, 55);       // #1F2937
        const COLORREF kMuted = RGB(107, 114, 128);   // #6B7280
        const COLORREF kAccent = RGB(37, 99, 235);    // #2563EB
        const COLORREF kBorder = RGB(229, 231, 235);  // #E5E7EB
        const COLORREF kField = RGB(255, 255, 255);   // white inputs
        const COLORREF kFieldBorder = RGB(229, 231, 235);
        const COLORREF kCombo = RGB(244, 245, 247);   // #F4F5F7

        void RoundedPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius)
        {
            if (radius <= 0.01f) { path.Reset(); path.AddRectangle(r); return; }
            float d = radius * 2.0f;
            if (d > r.Width) d = r.Width;
            if (d > r.Height) d = r.Height;
            path.Reset();
            path.AddArc(r.X, r.Y, d, d, 180, 90);
            path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
            path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
            path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
            path.CloseFigure();
        }

        void FillRound(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
            Gdiplus::Brush& brush)
        {
            Gdiplus::GraphicsPath path;
            RoundedPath(path, r, radius);
            g.FillPath(&brush, &path);
        }

        void StrokeRound(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius,
            Gdiplus::Pen& pen)
        {
            Gdiplus::GraphicsPath path;
            RoundedPath(path, r, radius);
            g.DrawPath(&pen, &path);
        }

        Gdiplus::RectF DluRect(HWND hDlg, int l, int t, int r, int b)
        {
            RECT rc = { l, t, r, b };
            MapDialogRect(hDlg, &rc);
            // 0.5px inset: the 1px stroke sits inside the rect, aligned
            // to the pixel grid, so anti-aliased corners stay smooth.
            return Gdiplus::RectF((float)rc.left + 0.5f, (float)rc.top + 0.5f,
                (float)(rc.right - rc.left) - 1.0f,
                (float)(rc.bottom - rc.top) - 1.0f);
        }

        // kind 1 = owner-draw button (hover tracking + hand cursor),
        // kind 2 = input (repaint the parent frame on focus change).
        LRESULT CALLBACK StyleSubclassProc(HWND hWnd, UINT msg, WPARAM wParam,
            LPARAM lParam, UINT_PTR, DWORD_PTR refData)
        {
            if (refData == 1)
            {
                if (msg == WM_MOUSEMOVE && !GetPropW(hWnd, L"pbHover"))
                {
                    SetPropW(hWnd, L"pbHover", (HANDLE)1);
                    TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hWnd, 0 };
                    TrackMouseEvent(&tme);
                    InvalidateRect(hWnd, NULL, FALSE);
                }
                else if (msg == WM_MOUSELEAVE)
                {
                    RemovePropW(hWnd, L"pbHover");
                    InvalidateRect(hWnd, NULL, FALSE);
                }
                else if (msg == WM_SETCURSOR && IsWindowEnabled(hWnd))
                {
                    SetCursor(LoadCursorW(NULL, IDC_HAND));
                    return TRUE;
                }
            }
            else if (refData == 3 && msg == WM_MOUSEMOVE &&
                !GetPropW(hWnd, L"pbHover"))
            {
                SetPropW(hWnd, L"pbHover", (HANDLE)1);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&tme);
                InvalidateRect(hWnd, NULL, FALSE);
            }
            else if (refData == 3 && msg == WM_MOUSELEAVE)
            {
                RemovePropW(hWnd, L"pbHover");
                InvalidateRect(hWnd, NULL, FALSE);
            }
            else if ((refData == 2 || refData == 3) &&
                (msg == WM_SETFOCUS || msg == WM_KILLFOCUS))
            {
                HWND hParent = GetParent(hWnd);
                RECT rc;
                GetWindowRect(hWnd, &rc);
                MapWindowPoints(NULL, hParent, (POINT*)&rc, 2);
                InflateRect(&rc, 10, 8);
                InvalidateRect(hParent, &rc, TRUE);
            }
            LRESULT result = DefSubclassProc(hWnd, msg, wParam, lParam);
            if (refData == 3 && msg == WM_PAINT)
            {
                // The native closed combo ignores WM_CTLCOLOR and
                // paints white. Repaint the closed area square with
                // the clearMax combo fill #F4F5F7, its text, a
                // chevron and the border (accent while focused).
                // Geometry/click area are the native ones, unchanged.
                RECT rc;
                GetClientRect(hWnd, &rc);
                int itemH = (int)SendMessageW(hWnd, CB_GETITEMHEIGHT, 0, 0);
                int closedH = (itemH > 0 ? itemH : 15) + 8;
                if (closedH > rc.bottom) closedH = rc.bottom;
                UINT dpi = GetDpiForWindow(hWnd);
                float scale = (dpi ? dpi : 96) / 96.0f;
                bool enabled = IsWindowEnabled(hWnd) != FALSE;
                bool focused = GetFocus() == hWnd;
                bool hover = enabled && GetPropW(hWnd, L"pbHover") != NULL;
                HDC hdc = GetDC(hWnd);
                RECT closed = { 0, 0, rc.right, closedH };
                HBRUSH fill = CreateSolidBrush(hover
                    ? RGB(233, 235, 239) : kCombo);
                FillRect(hdc, &closed, fill);
                DeleteObject(fill);
                // Selected text, vertically centered.
                std::wstring text;
                int sel = (int)SendMessageW(hWnd, CB_GETCURSEL, 0, 0);
                if (sel >= 0)
                {
                    int len = (int)SendMessageW(hWnd, CB_GETLBTEXTLEN,
                        (WPARAM)sel, 0);
                    if (len > 0)
                    {
                        text.assign((size_t)len + 1, L'\0');
                        SendMessageW(hWnd, CB_GETLBTEXT, (WPARAM)sel,
                            (LPARAM)text.data());
                        text.resize((size_t)len);
                    }
                }
                int btnW = closedH;
                RECT textRc = { (int)(6.0f * scale), 0,
                    rc.right - btnW - (int)(2.0f * scale), closedH };
                HFONT hFont = (HFONT)SendMessageW(hWnd, WM_GETFONT, 0, 0);
                HGDIOBJ oldFont = hFont ? SelectObject(hdc, hFont) : NULL;
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, enabled ? kText : kMuted);
                DrawTextW(hdc, text.c_str(), -1, &textRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                if (oldFont) SelectObject(hdc, oldFont);
                // Chevron in the dropdown-button area.
                Gdiplus::Graphics g(hdc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                float cx = (float)rc.right - btnW / 2.0f;
                float cy = closedH / 2.0f;
                float hw = 4.0f * scale, hh = 2.5f * scale;
                Gdiplus::Pen chev(enabled
                        ? Gdiplus::Color(255, 107, 114, 128)
                        : Gdiplus::Color(255, 156, 163, 175),
                    1.4f * scale);
                chev.SetStartCap(Gdiplus::LineCapRound);
                chev.SetEndCap(Gdiplus::LineCapRound);
                Gdiplus::PointF pts[3] = {
                    { cx - hw, cy - hh }, { cx, cy + hh },
                    { cx + hw, cy - hh } };
                g.DrawLines(&chev, pts, 3);
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
                Gdiplus::RectF r(0.5f, 0.5f, (float)rc.right - 1.0f,
                    (float)closedH - 1.0f);
                Gdiplus::GraphicsPath square;
                RoundedPath(square, r, 0.0f);
                Gdiplus::Pen pen(focused && enabled
                        ? Gdiplus::Color(255, 37, 99, 235)
                        : Gdiplus::Color(255, 229, 231, 235),
                    focused && enabled ? 1.5f * scale : 1.0f);
                g.DrawPath(&pen, &square);
                if (focused && enabled)
                {
                    RECT fr = { 2, 2, rc.right - btnW - 1, closedH - 2 };
                    DrawFocusRect(hdc, &fr);
                }
                ReleaseDC(hWnd, hdc);
            }
            return result;
        }
    }


    // Blue square checkbox: native AUTOCHECKBOX behavior/state, custom
    // paint only (blue fill + white Segoe MDL2 Assets check glyph
    // U+E73E, indeterminate U+E73C, square corners, double-buffered).
    // Radio buttons stay native.
    LRESULT CALLBACK CheckboxSubclassProc(HWND hWnd, UINT msg, WPARAM wParam,
        LPARAM lParam, UINT_PTR, DWORD_PTR)
    {
        if (msg == WM_ERASEBKGND) return 1;
        if (msg == WM_MOUSEMOVE && !GetPropW(hWnd, L"pbHover"))
        {
            SetPropW(hWnd, L"pbHover", (HANDLE)1);
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hWnd, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hWnd, NULL, FALSE);
        }
        else if (msg == WM_MOUSELEAVE)
        {
            RemovePropW(hWnd, L"pbHover");
            InvalidateRect(hWnd, NULL, FALSE);
        }
        if (msg == WM_PAINT)
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            RECT rc;
            GetClientRect(hWnd, &rc);
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
            HBITMAP oldBmp = (HBITMAP)SelectObject(mem, bmp);
            HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
            FillRect(mem, &rc, bg);
            DeleteObject(bg);
            UINT dpi = GetDpiForWindow(hWnd);
            if (dpi == 0) dpi = 96;
            int box = MulDiv(16, (int)dpi, 96);
            int by = (rc.bottom - box) / 2;
            RECT brc = { 0, by, box, by + box };
            LRESULT state = SendMessageW(hWnd, BM_GETCHECK, 0, 0);
            bool checked = state == BST_CHECKED || state == BST_INDETERMINATE;
            bool enabled = IsWindowEnabled(hWnd) != FALSE;
            bool hover = enabled && GetPropW(hWnd, L"pbHover") != NULL;
            COLORREF fill = checked
                ? (enabled ? kAccent : RGB(165, 190, 235))
                : RGB(255, 255, 255);
            COLORREF border = checked ? fill
                : (hover ? RGB(156, 163, 175) : RGB(209, 213, 219));
            HBRUSH br = CreateSolidBrush(fill);
            HPEN pen = CreatePen(PS_SOLID, 1, border);
            HBRUSH oldBr = (HBRUSH)SelectObject(mem, br);
            HPEN oldPen = (HPEN)SelectObject(mem, pen);
            Rectangle(mem, brc.left, brc.top, brc.right, brc.bottom);
            SelectObject(mem, oldBr);
            SelectObject(mem, oldPen);
            DeleteObject(br);
            DeleteObject(pen);
            if (checked)
            {
                HFONT glyphFont = CreateFontW(-box, 0, 0, 0, FW_NORMAL,
                    FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                    L"Segoe MDL2 Assets");
                if (glyphFont)
                {
                    HGDIOBJ oldFont = SelectObject(mem, glyphFont);
                    int oldBk = SetBkMode(mem, TRANSPARENT);
                    COLORREF oldColor = SetTextColor(mem, RGB(255, 255, 255));
                    const wchar_t* glyph = state == BST_CHECKED
                        ? L"\uE73E" : L"\uE73C";
                    RECT glyphRc = brc;
                    DrawTextW(mem, glyph, 1, &glyphRc,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    SetTextColor(mem, oldColor);
                    SetBkMode(mem, oldBk);
                    SelectObject(mem, oldFont);
                    DeleteObject(glyphFont);
                }
            }
            wchar_t text[128] = {};
            GetWindowTextW(hWnd, text, 128);
            RECT tr = rc;
            tr.left = box + MulDiv(6, (int)dpi, 96);
            SetBkMode(mem, TRANSPARENT);
            SetTextColor(mem, enabled ? kText : kMuted);
            HFONT hFont = (HFONT)SendMessageW(hWnd, WM_GETFONT, 0, 0);
            HGDIOBJ oldFont = hFont ? SelectObject(mem, hFont) : NULL;
            DrawTextW(mem, text, -1, &tr,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (oldFont) SelectObject(mem, oldFont);
            if (GetFocus() == hWnd && enabled)
            {
                RECT fr = rc;
                fr.left = box + MulDiv(4, (int)dpi, 96);
                DrawFocusRect(mem, &fr);
            }
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hWnd, &ps);
            return 0;
        }
        LRESULT result = DefSubclassProc(hWnd, msg, wParam, lParam);
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
            msg == WM_KEYDOWN || msg == WM_KEYUP ||
            msg == WM_SETFOCUS || msg == WM_KILLFOCUS ||
            msg == WM_ENABLE || msg == BM_SETCHECK)
        {
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return result;
    }

    void CrackPasswordDlg::InitStyle()
    {
        Gdiplus::GdiplusStartupInput gdiplusInput;
        Gdiplus::GdiplusStartup(&m_gdiplusToken, &gdiplusInput, NULL);
        m_brushWhite = CreateSolidBrush(RGB(255, 255, 255));
        m_brushField = CreateSolidBrush(kField);
        m_brushCombo = CreateSolidBrush(kCombo);

        UINT dpi = GetDpiForWindow(m_hDlg);
        if (dpi == 0) dpi = 96;
        auto makeFont = [&](int pt, int weight, const wchar_t* face) {
            return CreateFontW(-MulDiv(pt, (int)dpi, 72), 0, 0, 0, weight,
                FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                face);
        };
        m_fontTitle = makeFont(14, FW_SEMIBOLD, L"Segoe UI Semibold");
        m_fontCardTitle = makeFont(9, FW_SEMIBOLD, L"Segoe UI Semibold");
        m_fontSemibold = makeFont(9, FW_SEMIBOLD, L"Segoe UI Semibold");
        SendDlgItemMessageW(m_hDlg, IDC_CRACK_LBL_TITLE, WM_SETFONT,
            (WPARAM)m_fontTitle, TRUE);
        SendDlgItemMessageW(m_hDlg, IDC_CRACK_LBL_CARD_METHOD, WM_SETFONT,
            (WPARAM)m_fontCardTitle, TRUE);
        SendDlgItemMessageW(m_hDlg, IDC_CRACK_LBL_CARD_PROGRESS, WM_SETFONT,
            (WPARAM)m_fontCardTitle, TRUE);
        const int semiboldIds[] = { IDC_CRACK_BTN_START, IDC_CRACK_BTN_EXTRACT,
            IDC_CRACK_BTN_UNLOCK_EXCEL, IDC_CRACK_BTN_UNLOCK_EZC,
            IDC_CRACK_LBL_FOUND };
        for (int id : semiboldIds)
            SendDlgItemMessageW(m_hDlg, id, WM_SETFONT,
                (WPARAM)m_fontSemibold, TRUE);

        const int buttonIds[] = { IDC_CRACK_BTN_BROWSE_FILE,
            IDC_CRACK_BTN_BROWSE_WORDLIST, IDC_CRACK_BTN_DOWNLOAD_CYCLONE,
            IDC_CRACK_BTN_DOWNLOAD_ROCKYOU, IDC_CRACK_BTN_EXTRACT,
            IDC_CRACK_BTN_UNLOCK_EXCEL, IDC_CRACK_BTN_UNLOCK_EZC,
            IDC_CRACK_BTN_CHECK_UPDATE, IDC_CRACK_BTN_UNPROTECT,
            IDC_CRACK_BTN_START,
            IDC_CRACK_BTN_STOP, IDC_CRACK_BTN_CLOSE };
        for (int id : buttonIds)
            SetWindowSubclass(GetDlgItem(m_hDlg, id), StyleSubclassProc, 1, 1);
        const int inputIds[] = { IDC_CRACK_EDT_MINLEN, IDC_CRACK_EDT_MAXLEN };
        for (int id : inputIds)
            SetWindowSubclass(GetDlgItem(m_hDlg, id), StyleSubclassProc, 1, 2);
        SetWindowSubclass(GetDlgItem(m_hDlg, IDC_CRACK_CMB_WORDLIST),
            StyleSubclassProc, 1, 3);
        const int checkIds[] = { IDC_CRACK_CHK_DIGITS, IDC_CRACK_CHK_LOWER,
            IDC_CRACK_CHK_UPPER, IDC_CRACK_CHK_SYMBOL };
        for (int id : checkIds)
            SetWindowSubclass(GetDlgItem(m_hDlg, id),
                CheckboxSubclassProc, 2, 0);

        // Length edits: no native border (the parent draws the square
        // frame around them with padding, see PaintBackground).
        for (int id : { IDC_CRACK_EDT_MINLEN, IDC_CRACK_EDT_MAXLEN })
            SendDlgItemMessageW(m_hDlg, id, EM_SETMARGINS,
                EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(2, 2));

        // Progress bar: unthemed so the accent color applies; it sits
        // inset inside the square track drawn by the parent.
        HWND hProg = GetDlgItem(m_hDlg, IDC_CRACK_PROG_BAR);
        SetWindowTheme(hProg, L"", L"");
        SendMessageW(hProg, PBM_SETBKCOLOR, 0, (LPARAM)kCombo);
        SendMessageW(hProg, PBM_SETBARCOLOR, 0, (LPARAM)kAccent);

        // Owner-draw buttons cannot carry BS_DEFPUSHBUTTON; keep Enter
        // mapped to Start exactly as before.
        SendMessageW(m_hDlg, DM_SETDEFID, IDC_CRACK_BTN_START, 0);
    }

    void CrackPasswordDlg::PaintBackground(HDC hdc)
    {
        RECT client;
        GetClientRect(m_hDlg, &client);
        FillRect(hdc, &client, m_brushWhite);

        UINT dpi = GetDpiForWindow(m_hDlg);
        if (dpi == 0) dpi = 96;
        float scale = dpi / 96.0f;

        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

        // Cards (DLU rects matching the .rc layout).
        const int cards[][4] = {
            { 16, 46, 436, 80 }, { 16, 88, 436, 228 }, { 16, 236, 436, 354 } };
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::Pen border(Gdiplus::Color(255, 229, 231, 235), 1.0f);
        for (auto& c : cards)
        {
            Gdiplus::RectF r = DluRect(m_hDlg, c[0], c[1], c[2], c[3]);
            FillRound(g, r, 0.0f, white);
            StrokeRound(g, r, 0.0f, border);
        }

        // Divider between wordlist and brute-force sections.
        RECT div = { 28, 177, 424, 177 };
        MapDialogRect(m_hDlg, &div);
        Gdiplus::Pen divider(Gdiplus::Color(255, 229, 231, 235), 1.0f);
        g.DrawLine(&divider, (float)div.left, (float)div.top + 0.5f,
            (float)div.right, (float)div.top + 0.5f);

        // Read-only fields behind the target path / found password.
        Gdiplus::SolidBrush field(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::Pen fieldBorder(Gdiplus::Color(255, 229, 231, 235), 1.0f);
        const int fields[][4] = { { 78, 53, 346, 73 }, { 82, 336, 284, 353 } };
        for (auto& f : fields)
        {
            Gdiplus::RectF r = DluRect(m_hDlg, f[0], f[1], f[2], f[3]);
            FillRound(g, r, 0.0f, field);
            StrokeRound(g, r, 0.0f, fieldBorder);
        }

        // Length edit frames. The EDIT windows (64..90 / 116..142 DLU,
        // 205..215 DLU) are inset 4 DLU horizontally and 3 DLU
        // vertically inside these frames, with white parent background
        // showing as padding around the square edit window.
        const int editFrames[][4] = { { 60, 202, 94, 218 }, { 112, 202, 146, 218 } };
        const int editIds[] = { IDC_CRACK_EDT_MINLEN, IDC_CRACK_EDT_MAXLEN };
        for (int i = 0; i < 2; ++i)
        {
            Gdiplus::RectF r = DluRect(m_hDlg, editFrames[i][0],
                editFrames[i][1], editFrames[i][2], editFrames[i][3]);
            FillRound(g, r, 0.0f, white);
            bool focused = GetFocus() == GetDlgItem(m_hDlg, editIds[i]);
            Gdiplus::Pen pen(focused
                    ? Gdiplus::Color(255, 37, 99, 235)
                    : Gdiplus::Color(255, 229, 231, 235),
                focused ? 1.5f * scale : 1.0f);
            StrokeRound(g, r, 0.0f, pen);
        }

        // Combo border: square frame exactly around the combo box,
        // accent while it has focus.
        {
            HWND hCmb = GetDlgItem(m_hDlg, IDC_CRACK_CMB_WORDLIST);
            RECT rc;
            GetWindowRect(hCmb, &rc);
            MapWindowPoints(NULL, m_hDlg, (POINT*)&rc, 2);
            int itemH = (int)SendMessageW(hCmb, CB_GETITEMHEIGHT, 0, 0);
            int closedH = (itemH > 0 ? itemH : 15) + 8;
            Gdiplus::RectF r((float)rc.left + 0.5f, (float)rc.top + 0.5f,
                (float)(rc.right - rc.left) - 1.0f,
                (float)closedH - 1.0f);
            bool focused = GetFocus() == hCmb;
            Gdiplus::Pen pen(focused
                    ? Gdiplus::Color(255, 37, 99, 235)
                    : Gdiplus::Color(255, 229, 231, 235),
                focused ? 1.5f * scale : 1.0f);
            StrokeRound(g, r, 0.0f, pen);
        }

        // Progress track (native bar inset inside it).
        Gdiplus::SolidBrush track(Gdiplus::Color(255, 244, 245, 247));
        Gdiplus::RectF tr = DluRect(m_hDlg, 28, 261, 424, 272);
        FillRound(g, tr, 0.0f, track);
    }

    void CrackPasswordDlg::DrawButtonItem(DRAWITEMSTRUCT* dis)
    {
        UINT dpi = GetDpiForWindow(m_hDlg);
        if (dpi == 0) dpi = 96;
        float scale = dpi / 96.0f;
        RECT rc = dis->rcItem;
        Gdiplus::RectF r((float)rc.left + 0.5f, (float)rc.top + 0.5f,
            (float)(rc.right - rc.left) - 1.0f,
            (float)(rc.bottom - rc.top) - 1.0f);
        float radius = 0.0f;

        bool disabled = (dis->itemState & ODS_DISABLED) != 0;
        bool pressed = (dis->itemState & ODS_SELECTED) != 0;
        bool hover = GetPropW(dis->hwndItem, L"pbHover") != NULL;
        bool primary = dis->CtlID == IDC_CRACK_BTN_START;

        Gdiplus::Graphics g(dis->hDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

        COLORREF textColor = kText;
        if (primary)
        {
            Gdiplus::Color fill = disabled ? Gdiplus::Color(255, 147, 178, 242)
                : pressed ? Gdiplus::Color(255, 29, 78, 216)   // #1D4ED8
                : hover ? Gdiplus::Color(255, 59, 118, 246)
                        : Gdiplus::Color(255, 37, 99, 235);    // #2563EB
            Gdiplus::SolidBrush brush(fill);
            FillRound(g, r, radius, brush);
            textColor = RGB(255, 255, 255);
        }
        else
        {
            Gdiplus::Color fill = disabled ? Gdiplus::Color(255, 244, 245, 247)
                : pressed ? Gdiplus::Color(255, 233, 235, 239)
                : hover ? Gdiplus::Color(255, 244, 245, 247)
                        : Gdiplus::Color(255, 255, 255, 255);
            Gdiplus::SolidBrush brush(fill);
            FillRound(g, r, radius, brush);
            Gdiplus::Pen pen(hover && !disabled
                    ? Gdiplus::Color(255, 209, 213, 219)
                    : Gdiplus::Color(255, 229, 231, 235),
                1.0f);
            StrokeRound(g, r, radius, pen);
            textColor = disabled ? RGB(156, 163, 175) : kText;
        }

        wchar_t text[128] = {};
        GetWindowTextW(dis->hwndItem, text, 128);
        HFONT hFont = (HFONT)SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0);
        HGDIOBJ oldFont = hFont ? SelectObject(dis->hDC, hFont) : NULL;
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, textColor);
        DrawTextW(dis->hDC, text, -1, &rc,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (oldFont) SelectObject(dis->hDC, oldFont);

        if ((dis->itemState & ODS_FOCUS) && !disabled)
        {
            Gdiplus::RectF fr = r;
            float inset = 3.0f * scale;
            fr.Inflate(-inset, -inset);
            Gdiplus::Pen focusPen(primary
                    ? Gdiplus::Color(255, 255, 255, 255)
                    : Gdiplus::Color(255, 37, 99, 235),
                1.0f);
            focusPen.SetDashStyle(Gdiplus::DashStyleDot);
            StrokeRound(g, fr, 0.0f, focusPen);
        }
    }

    HBRUSH CrackPasswordDlg::OnCtlColor(HDC hdc, HWND hCtrl, UINT msg)
    {
        int id = GetDlgCtrlID(hCtrl);
        bool inField = id == IDC_CRACK_LBL_TARGET || id == IDC_CRACK_LBL_FOUND;
        bool inCombo = id == IDC_CRACK_CMB_WORDLIST ||
            msg == WM_CTLCOLORLISTBOX;
        SetBkColor(hdc, inCombo ? kCombo
            : inField ? kField : RGB(255, 255, 255));
        bool muted = false;
        switch (id)
        {
        case IDC_CRACK_LBL_CARD_METHOD:
        case IDC_CRACK_LBL_CARD_PROGRESS:
        case IDC_CRACK_LBL_SUBTITLE:
        case IDC_CRACK_LBL_VERSION:
        case IDC_CRACK_LBL_TARGET_CAP:
        case IDC_CRACK_LBL_LENGTH_CAP:
        case IDC_CRACK_LBL_TILDE:
        case IDC_CRACK_LBL_JARI:
        case IDC_CRACK_LBL_LEVEL_CAP:
        case IDC_CRACK_LBL_GUESSES_CAP:
        case IDC_CRACK_LBL_SPEED_CAP:
        case IDC_CRACK_LBL_ELAPSED_CAP:
        case IDC_CRACK_LBL_ETA_CAP:
        case IDC_CRACK_LBL_FOUND_CAP:
        case IDC_CRACK_LBL_JTR_CAP:
        case IDC_CRACK_LBL_STATUS:
        case IDC_CRACK_LBL_JTR_VERSION:
            muted = true;
            break;
        default:
            break;
        }
        if (msg == WM_CTLCOLORBTN && !IsWindowEnabled(hCtrl))
            muted = true;
        SetTextColor(hdc, muted ? kMuted : kText);
        return inCombo ? m_brushCombo
            : inField ? m_brushField : m_brushWhite;
    }

    void CrackPasswordDlg::OnInit()
    {
        InitStyle();
        // 프로그램 아이콘: 창 제목 표시줄/작업 표시줄/Alt+Tab에 표시한다. (v1.1.2)
        HICON hIconBig = (HICON)LoadImageW(GetModuleHandleW(NULL),
            MAKEINTRESOURCEW(IDI_PASSBK_ICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        if (hIconBig) SendMessageW(m_hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIconBig);
        HICON hIconSmall = (HICON)LoadImageW(GetModuleHandleW(NULL),
            MAKEINTRESOURCEW(IDI_PASSBK_ICON), IMAGE_ICON, 16, 16, 0);
        if (hIconSmall) SendMessageW(m_hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIconSmall);
        SetWindowTextW(GetDlgItem(m_hDlg, IDC_CRACK_LBL_TARGET), m_archivePath.c_str());
        CheckDlgButton(m_hDlg, IDC_CRACK_RADIO_WORDLIST, BST_CHECKED);
        CheckDlgButton(m_hDlg, IDC_CRACK_CHK_DIGITS, BST_CHECKED);
        CheckDlgButton(m_hDlg, IDC_CRACK_CHK_LOWER, BST_CHECKED);
        SetDlgItemTextW(m_hDlg, IDC_CRACK_EDT_MINLEN, L"1");
        SetDlgItemTextW(m_hDlg, IDC_CRACK_EDT_MAXLEN, L"8");
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_STOP), FALSE);
        UpdateResultButtons();
        UpdateUnprotectButton();
        if (m_archivePath.empty())
        {
            SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_TARGET, L"파일을 선택하세요.");
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START), FALSE);
        }
        RefreshWordlistCombo();
        UpdateModeControls();
        UpdateJtrVersionLabel();
        SetTimer(m_hDlg, CRACK_TIMER_ID, 1000, NULL);
        SetStatusText((IsEzcFile() || IsOfficeFile())
            ? L"시작을 누르면 hashcat(GPU)을 준비합니다 (첫 사용 시 다운로드)."
            : L"시작을 누르면 John the Ripper를 준비합니다 (첫 사용 시 다운로드).");
        UpdateStatusUI();
    }

    void CrackPasswordDlg::RefreshWordlistCombo()
    {
        HWND hCmb = GetDlgItem(m_hDlg, IDC_CRACK_CMB_WORDLIST);
        SendMessageW(hCmb, CB_RESETCONTENT, 0, 0);
        auto lists = WordlistManager::ListWordlists();
        int sel = -1;
        for (size_t i = 0; i < lists.size(); ++i)
        {
            size_t slash = lists[i].find_last_of(L"\\/");
            std::wstring name = (slash == std::wstring::npos) ? lists[i] : lists[i].substr(slash + 1);
            int idx = (int)SendMessageW(hCmb, CB_ADDSTRING, 0, (LPARAM)name.c_str());
            SendMessageW(hCmb, CB_SETITEMDATA, idx, (LPARAM)i);
            if (sel < 0) sel = idx;
        }
        // Store full paths in window property via combo item data index into a member list.
        m_wordlistPaths = lists;
        if (sel >= 0) SendMessageW(hCmb, CB_SETCURSEL, sel, 0);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START),
            !m_archivePath.empty() &&
            (!lists.empty() || IsDlgButtonChecked(m_hDlg, IDC_CRACK_RADIO_BRUTE) == BST_CHECKED));
    }

    void CrackPasswordDlg::UpdateModeControls()
    {
        bool wordlist = IsDlgButtonChecked(m_hDlg, IDC_CRACK_RADIO_WORDLIST) == BST_CHECKED;
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_CMB_WORDLIST), wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_BROWSE_WORDLIST), wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_DOWNLOAD_CYCLONE), wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_DOWNLOAD_ROCKYOU), wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_CHK_DIGITS), !wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_CHK_LOWER), !wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_CHK_UPPER), !wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_CHK_SYMBOL), !wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_EDT_MINLEN), !wordlist);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_EDT_MAXLEN), !wordlist);
    }

    std::wstring CrackPasswordDlg::BuildCharset()
    {
        std::string cs;
        if (IsDlgButtonChecked(m_hDlg, IDC_CRACK_CHK_DIGITS) == BST_CHECKED)
            cs += "0123456789";
        if (IsDlgButtonChecked(m_hDlg, IDC_CRACK_CHK_LOWER) == BST_CHECKED)
            cs += "abcdefghijklmnopqrstuvwxyz";
        if (IsDlgButtonChecked(m_hDlg, IDC_CRACK_CHK_UPPER) == BST_CHECKED)
            cs += "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
        if (IsDlgButtonChecked(m_hDlg, IDC_CRACK_CHK_SYMBOL) == BST_CHECKED)
            cs += "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
        return std::wstring(cs.begin(), cs.end());
    }

    void CrackPasswordDlg::UpdateUnprotectButton()
    {
        // Enabled only for .xlsx files (the unzip trick needs a ZIP-based
        // Office file; .xls is a binary OLE document, not a ZIP).
        std::wstring ext;
        size_t dot = m_archivePath.find_last_of(L'.');
        if (dot != std::wstring::npos)
        {
            ext = m_archivePath.substr(dot);
            for (auto& c : ext) c = towlower(c);
        }
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNPROTECT),
            ext == L".xlsx" && !m_cracking);
    }

    bool CrackPasswordDlg::IsOfficeFile() const
    {
        std::wstring ext;
        size_t dot = m_archivePath.find_last_of(L'.');
        if (dot != std::wstring::npos)
        {
            ext = m_archivePath.substr(dot);
            for (auto& c : ext) c = towlower(c);
        }
        return ext == L".doc" || ext == L".xls" || ext == L".ppt" ||
               ext == L".docx" || ext == L".xlsx" || ext == L".pptx" ||
               ext == L".docm" || ext == L".xlsm" || ext == L".pptm" ||
               ext == L".xlsb";
    }

    bool CrackPasswordDlg::IsOdfFile() const
    {
        std::wstring ext;
        size_t dot = m_archivePath.find_last_of(L'.');
        if (dot != std::wstring::npos)
        {
            ext = m_archivePath.substr(dot);
            for (auto& c : ext) c = towlower(c);
        }
        return ext == L".odt" || ext == L".ods" || ext == L".odp";
    }

    bool CrackPasswordDlg::IsEzcFile() const
    {
        std::wstring ext;
        size_t dot = m_archivePath.find_last_of(L'.');
        if (dot != std::wstring::npos)
        {
            ext = m_archivePath.substr(dot);
            for (auto& c : ext) c = towlower(c);
        }
        return ext == L".ezc";
    }

    void CrackPasswordDlg::UpdateResultButtons()
    {
        // Result action depends on the file type: archives get
        // "extract with this password", Office files get "unlock the
        // password" (decrypt to an unprotected copy), EasyCrypt files
        // get "unlock" (decrypt back to the original file). Only one
        // of the three buttons is visible at a time, in the same slot.
        // (v1.3.5: an Excel file must never offer "extract".
        //  v1.3.7: same for EasyCrypt -- 7za cannot open .ezc.
        //  v1.3.9: PowerPoint/Word share the Excel unlock button,
        //  relabeled per file type.)
        bool excel = IsOfficeFile();
        {
            std::wstring ext;
            size_t dot = m_archivePath.find_last_of(L'.');
            if (dot != std::wstring::npos)
            {
                ext = m_archivePath.substr(dot);
                for (auto& c : ext) c = towlower(c);
            }
            const wchar_t* label = L"엑셀 암호 해제";
            if (ext == L".pptx" || ext == L".ppt" || ext == L".pptm")
                label = L"PPT 암호 해제";
            else if (ext == L".docx" || ext == L".doc" || ext == L".docm")
                label = L"Word 암호 해제";
            else if (ext == L".odt" || ext == L".ods" || ext == L".odp")
                label = L"ODF 암호 해제";
            SetWindowTextW(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNLOCK_EXCEL),
                label);
        }
        bool ezc = IsEzcFile();
        bool odf = IsOdfFile();
        ShowWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_EXTRACT),
            (!excel && !ezc && !odf) ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNLOCK_EXCEL),
            (excel || odf) ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNLOCK_EZC),
            ezc ? SW_SHOW : SW_HIDE);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_EXTRACT),
            !excel && !ezc && !odf && m_found);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNLOCK_EXCEL),
            (excel || odf) && m_found);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNLOCK_EZC),
            ezc && m_found);
    }

    void CrackPasswordDlg::OnCommand(WPARAM wParam)
    {
        int id = LOWORD(wParam);
        switch (id)
        {
        case IDC_CRACK_BTN_BROWSE_FILE:
        {
            if (m_cracking) break;
            wchar_t file[MAX_PATH] = {};
            OPENFILENAMEW ofn = { sizeof(ofn) };
            ofn.hwndOwner = m_hDlg;
            ofn.lpstrFilter = L"지원 파일 (*.zip;*.rar;*.7z;*.pdf;*.doc;*.xls;*.ppt;*.docx;*.xlsx;*.pptx;*.odt;*.ods;*.odp;*.ezc)\0*.zip;*.rar;*.7z;*.pdf;*.doc;*.xls;*.ppt;*.docx;*.xlsx;*.pptx;*.docm;*.xlsm;*.pptm;*.xlsb;*.odt;*.ods;*.odp;*.ezc\0ZIP (*.zip)\0*.zip\0RAR (*.rar)\0*.rar\07-Zip (*.7z)\0*.7z\0PDF (*.pdf)\0*.pdf\0Office 문서 (doc·xls·ppt·docx·xlsx·pptx)\0*.doc;*.xls;*.ppt;*.docx;*.xlsx;*.pptx;*.docm;*.xlsm;*.pptm;*.xlsb\0ODF 문서 (odt·ods·odp)\0*.odt;*.ods;*.odp\0EasyCrypt (*.ezc)\0*.ezc\0모든 파일 (*.*)\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn))
            {
                m_archivePath = file;
                m_hashReady = false;
                if (!m_hashFile.empty())
                {
                    DeleteFileW(m_hashFile.c_str());
                    m_hashFile.clear();
                }
                SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_TARGET, m_archivePath.c_str());
                SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_FOUND, L"");
                m_found = false;
                UpdateResultButtons();
                UpdateUnprotectButton();
                RefreshWordlistCombo();
                SetStatusText(L"파일을 선택했습니다. 시작을 누르세요.");
            }
            break;
        }
        case IDC_CRACK_RADIO_WORDLIST:
        case IDC_CRACK_RADIO_BRUTE:
            // 라디오 자동 전환에만 의존하지 않고 체크 상태를 직접 맞춘다.
            // (무차별 대입을 눌러도 옵션 활성화가 안 되던 보고 — 2026-12-02.
            //  코드는 정상으로 보였으나, 자동 전환이 안 먹히는 경우에도
            //  UpdateModeControls가 올바른 모드를 보게 보장한다.)
            CheckDlgButton(m_hDlg, IDC_CRACK_RADIO_WORDLIST,
                id == IDC_CRACK_RADIO_WORDLIST ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(m_hDlg, IDC_CRACK_RADIO_BRUTE,
                id == IDC_CRACK_RADIO_BRUTE ? BST_CHECKED : BST_UNCHECKED);
            UpdateModeControls();
            RefreshWordlistCombo();
            break;
        case IDC_CRACK_BTN_BROWSE_WORDLIST:
        {
            wchar_t file[MAX_PATH] = {};
            OPENFILENAMEW ofn = { sizeof(ofn) };
            ofn.hwndOwner = m_hDlg;
            ofn.lpstrFilter = L"텍스트 사전 (*.txt)\0*.txt\0모든 파일 (*.*)\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn))
            {
                m_wordlistPaths.push_back(file);
                HWND hCmb = GetDlgItem(m_hDlg, IDC_CRACK_CMB_WORDLIST);
                size_t slash = std::wstring(file).find_last_of(L"\\/");
                std::wstring name = (slash == std::wstring::npos)
                    ? file : std::wstring(file).substr(slash + 1);
                int idx = (int)SendMessageW(hCmb, CB_ADDSTRING, 0, (LPARAM)name.c_str());
                SendMessageW(hCmb, CB_SETCURSEL, idx, 0);
            }
            break;
        }
        case IDC_CRACK_BTN_DOWNLOAD_CYCLONE:
            StartDownload(0);
            break;
        case IDC_CRACK_BTN_DOWNLOAD_ROCKYOU:
            StartDownload(1);
            break;
        case IDC_CRACK_BTN_CHECK_UPDATE:
            CheckForJtrUpdate();
            break;
        case IDC_CRACK_BTN_START:
        {
            // Capture parameters on the UI thread (window reads are not
            // thread-safe); the setup thread uses these members.
            bool wordlist = IsDlgButtonChecked(m_hDlg, IDC_CRACK_RADIO_WORDLIST) == BST_CHECKED;
            m_startMode = wordlist ? JohnCracker::Mode::Wordlist : JohnCracker::Mode::BruteForce;
            m_setupWordlist.clear();
            if (wordlist)
            {
                HWND hCmb = GetDlgItem(m_hDlg, IDC_CRACK_CMB_WORDLIST);
                int sel = (int)SendMessageW(hCmb, CB_GETCURSEL, 0, 0);
                if (sel < 0 || (size_t)sel >= m_wordlistPaths.size())
                {
                    SetStatusText(L"사전 파일을 선택하세요.");
                    break;
                }
                m_setupWordlist = m_wordlistPaths[sel];
            }
            else
            {
                m_setupCharset = WstrToUtf8(BuildCharset());
                wchar_t buf[16] = {};
                GetDlgItemTextW(m_hDlg, IDC_CRACK_EDT_MINLEN, buf, 16);
                m_setupMinLen = _wtoi(buf);
                GetDlgItemTextW(m_hDlg, IDC_CRACK_EDT_MAXLEN, buf, 16);
                m_setupMaxLen = _wtoi(buf);
                if (m_setupMinLen < 1) m_setupMinLen = 1;
                if (m_setupMaxLen < m_setupMinLen) m_setupMaxLen = m_setupMinLen;
                if (m_setupMaxLen > 16) m_setupMaxLen = 16;
                if (m_setupCharset.empty())
                {
                    SetStatusText(L"문자 종류를 하나 이상 선택하세요.");
                    break;
                }
            }
            SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_FOUND, L"");
            m_found = false;
            UpdateResultButtons();
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START), FALSE);
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_STOP), TRUE);
            SetStatusText(L"준비 중...");
            if (m_setupThread.joinable()) m_setupThread.join();
            m_setupThread = std::thread(&CrackPasswordDlg::SetupThreadMain, this);
            break;
        }
        case IDC_CRACK_BTN_STOP:
            if (m_cracking)
            {
                ActiveStop();
                m_cracking = false;
                SetStatusText(L"중지했습니다. 다시 시작하면 이어서 계속합니다.");
                EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START), TRUE);
                EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_STOP), FALSE);
                UpdateStatusUI();
            }
            break;
        case IDC_CRACK_BTN_EXTRACT:
        {
            auto st = ActiveStatus();
            if (st.found && m_onFound)
            {
                std::string pw = st.foundPassword;
                Close();
                m_onFound(pw);
            }
            break;
        }
        case IDC_CRACK_BTN_UNLOCK_EXCEL:
        {
            // Office open-password removal (v1.3.5 Excel, v1.3.9
            // PowerPoint/Word): decrypt the file with the found
            // password and save "<stem>_암호해제<ext>".
            // .xls (legacy RC4) is not supported by DecryptOfficeFile.
            auto st = ActiveStatus();
            if (!st.found || !m_found || m_archivePath.empty()) break;
            std::string pw = st.foundPassword;
            std::wstring newPath, err;
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNLOCK_EXCEL), FALSE);
            SetStatusText(L"암호 해제 중...");
            bool ok = IsOdfFile()
                ? JohnCracker::DecryptOdfFile(m_archivePath, pw,
                      newPath, err)
                : JohnCracker::DecryptOfficeFile(m_archivePath, pw,
                      newPath, err);
            UpdateResultButtons();
            if (ok)
            {
                std::wstring msg = L"암호를 해제했습니다:\n" + newPath;
                SetStatusText(msg);
                MessageBoxW(m_hDlg, msg.c_str(), L"PassBk - 암호 해제",
                    MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                SetStatusText(err);
                MessageBoxW(m_hDlg, err.c_str(), L"PassBk - 암호 해제",
                    MB_OK | MB_ICONWARNING);
            }
            break;
        }
        case IDC_CRACK_BTN_UNLOCK_EZC:
        {
            // EasyCrypt password removal (v1.3.7): decrypt the .ezc
            // with the found password back to the original file.
            auto st = ActiveStatus();
            if (!st.found || !m_found || m_archivePath.empty()) break;
            std::string pw = st.foundPassword;
            std::wstring newPath, err;
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNLOCK_EZC), FALSE);
            SetStatusText(L"EasyCrypt 암호 해제 중...");
            bool ok = JohnCracker::DecryptEzcFile(m_archivePath, pw,
                newPath, err);
            UpdateResultButtons();
            if (ok)
            {
                std::wstring msg = L"암호를 해제했습니다:\n" + newPath;
                SetStatusText(msg);
                MessageBoxW(m_hDlg, msg.c_str(), L"PassBk - 암호 해제",
                    MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                SetStatusText(err);
                MessageBoxW(m_hDlg, err.c_str(), L"PassBk - 암호 해제",
                    MB_OK | MB_ICONWARNING);
            }
            break;
        }
        case IDC_CRACK_BTN_UNPROTECT:
        {
            // Excel sheet/workbook protection removal (the unzip trick).
            // Only for .xlsx (ZIP-based); an encrypted file cannot be
            // unzipped at all, so that case fails with a clear message.
            if (m_cracking) break;
            if (m_archivePath.empty())
            {
                SetStatusText(L"파일을 먼저 선택하세요.");
                break;
            }
            std::wstring newPath, err;
            int removed = 0;
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_UNPROTECT), FALSE);
            SetStatusText(L"엑셀 보호 해제 중...");
            bool ok = JohnCracker::RemoveXlsxProtection(m_archivePath,
                newPath, err, removed);
            UpdateUnprotectButton();
            if (ok)
            {
                std::wstring msg = L"보호를 해제했습니다 (" +
                    std::to_wstring(removed) + L"개 항목):\n" + newPath;
                SetStatusText(msg);
                MessageBoxW(m_hDlg, msg.c_str(), L"PassBk - 보호 해제",
                    MB_OK | MB_ICONINFORMATION);
            }
            else
            {
                SetStatusText(err);
                MessageBoxW(m_hDlg, err.c_str(), L"PassBk - 보호 해제",
                    MB_OK | MB_ICONWARNING);
            }
            break;
        }
        case IDC_CRACK_BTN_CLOSE:
        case IDCANCEL:
            if (m_cracking)
            {
                if (MessageBoxW(m_hDlg, L"암호 탐색이 진행 중입니다. 중지하고 닫을까요?",
                    L"PassBk", MB_YESNO | MB_ICONQUESTION) != IDYES)
                    break;
            }
            Close();
            break;
        }
    }

    void CrackPasswordDlg::SetupThreadMain()
    {
        auto postProgress = [&](uint64_t d, uint64_t t)
        {
            m_dlDownloaded = d;
            m_dlTotal = t;
            if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_DL_PROGRESS, 0, 0);
        };
        auto postStatus = [&](const std::wstring& s)
        {
            m_dlLabel = s;
            if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_DL_PROGRESS, 0, 0);
        };

        std::wstring err;
        // EasyCrypt (.ezc) needs neither John the Ripper (native hash
        // extraction) nor a JtR fallback (hashcat GPU only), so do not
        // download JtR for it.
        bool ezcFile = IsEzcFile();
        if (!ezcFile && !JohnCracker::IsJohnInstalled())
        {
            postStatus(L"John the Ripper 다운로드 중... (첫 사용 시 1회)");
            if (!JohnCracker::EnsureJohnInstalled(postProgress, err))
            {
                m_dlLabel = L"John the Ripper 준비 실패: " + err;
                if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_DL_PROGRESS, 0, 0);
                if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_SETUP_DONE, 0, 0);
                return;
            }
        }

        if (!m_hashReady)
        {
            postStatus(L"암호 해시 추출 중...");
            wchar_t tempPath[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, tempPath);
            m_hashFile = std::wstring(tempPath) + L"passbk_crack.hash";
            if (!JohnCracker::ExtractHash(m_archivePath, m_hashFile, err, postProgress))
            {
                m_dlLabel = L"해시 추출 실패: " + err;
                if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_DL_PROGRESS, 0, 0);
                if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_SETUP_DONE, 0, 0);
                return;
            }
            m_hashReady = true;
        }

        // Parameters were captured on the UI thread (see OnCommand).
        // PKZIP (ZipCrypto), Office ($office$/$oldoffice$) and EasyCrypt
        // ($ezc$) hashes run on the GPU via hashcat when it is available;
        // everything else stays on John the Ripper (CPU). If the hashcat
        // download fails, PKZIP/Office fall back to JtR (CPU), but
        // EasyCrypt has no JtR format (binary salt), so it stops with
        // an error instead of feeding JtR a hash it cannot parse.
        m_useHashcat = false;
        bool ezcHash = HashcatRunner::IsEzcHash(m_hashFile);
        bool gpuHash = HashcatRunner::IsPkzipHash(m_hashFile) ||
            HashcatRunner::IsOfficeHash(m_hashFile) ||
            HashcatRunner::IsOdfHash(m_hashFile) || ezcHash;
        if (gpuHash && !HashcatRunner::IsHashcatInstalled())
        {
            postStatus(L"hashcat (GPU) 다운로드 중... (첫 사용 시 1회, ~23MB)");
            std::wstring hcErr;
            if (HashcatRunner::EnsureHashcatInstalled(postProgress, hcErr))
                m_useHashcat = true;
            else if (ezcHash)
            {
                m_dlLabel = L"hashcat (GPU) 준비 실패: " + hcErr +
                    L" EasyCrypt 암호 찾기는 GPU(hashcat)가 필요합니다.";
                if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_DL_PROGRESS, 0, 0);
                if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_SETUP_DONE, 0, 0);
                return;
            }
        }
        else if (gpuHash)
        {
            m_useHashcat = true;
        }
        m_cracking = true;
        if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_UPDATE, 0, 0);
        auto onStatus = [&]() { if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_UPDATE, 0, 0); };
        if (m_useHashcat.load())
            m_hashcat.Start(m_hashFile, m_startMode, m_setupWordlist, m_setupCharset,
                m_setupMinLen, m_setupMaxLen, onStatus);
        else
            m_cracker.Start(m_hashFile, m_startMode, m_setupWordlist, m_setupCharset,
                m_setupMinLen, m_setupMaxLen, onStatus);
    }

    void CrackPasswordDlg::StartDownload(int which)
    {
        if (m_downloading) return;
        if (m_downloadThread.joinable()) m_downloadThread.join();
        m_downloadCancel = false;
        m_downloading = true;
        m_downloadWhich = which;
        m_dlLabel = (which == 0)
            ? L"Cyclone 사전 다운로드 중... (667MB)"
            : (which == 1)
                ? L"RockYou 사전 다운로드 중... (133MB)"
                : L"John the Ripper 업데이트 다운로드 중...";
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_DOWNLOAD_CYCLONE), FALSE);
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_DOWNLOAD_ROCKYOU), FALSE);
        if (which == 2)
        {
            // john.exe 교체 중에는 탐색 시작/업데이트 확인을 막는다.
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START), FALSE);
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_CHECK_UPDATE), FALSE);
        }
        m_downloadThread = std::thread(&CrackPasswordDlg::DownloadThreadMain, this, which);
    }

    void CrackPasswordDlg::DownloadThreadMain(int which)
    {
        auto progress = [&](uint64_t d, uint64_t t)
        {
            m_dlDownloaded = d;
            m_dlTotal = t;
            if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_DL_PROGRESS, 0, 0);
        };
        std::wstring err;
        bool ok = false;
        if (which == 0)
            ok = WordlistManager::DownloadCyclone(progress, err, &m_downloadCancel);
        else if (which == 1)
            ok = WordlistManager::DownloadRockYou(progress, err, &m_downloadCancel);
        else
            ok = JohnCracker::UpdateJohn(m_latestTag, m_updateUrl, progress, err,
                &m_downloadCancel);
        m_downloading = false;
        if (which == 2)
        {
            m_dlLabel = ok
                ? (L"John the Ripper 업데이트 완료 (" +
                    std::wstring(m_latestTag.begin(), m_latestTag.end()) + L").")
                : (L"업데이트 실패: " + err);
        }
        else
        {
            m_dlLabel = ok
                ? ((which == 0) ? L"Cyclone 사전 다운로드 완료." : L"RockYou 사전 다운로드 완료.")
                : (L"사전 다운로드 실패: " + err);
        }
        if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_DL_PROGRESS, 1, 0);
    }

    void CrackPasswordDlg::OnDownloadMessage(WPARAM wParam, LPARAM)
    {
        HWND hBar = GetDlgItem(m_hDlg, IDC_CRACK_PROG_BAR);
        if (m_dlTotal > 0)
        {
            int pct = (int)(m_dlDownloaded * 100 / m_dlTotal);
            SendMessageW(hBar, PBM_SETPOS, pct, 0);
            wchar_t buf[128];
            swprintf_s(buf, L"%s (%llu / %llu MB)",
                m_dlLabel.c_str(),
                m_dlDownloaded / (1024 * 1024),
                m_dlTotal / (1024 * 1024));
            SetStatusText(buf);
        }
        else
        {
            SendMessageW(hBar, PBM_SETPOS, 0, 0);
            SetStatusText(m_dlLabel);
        }
        if (wParam == 1) // download finished
        {
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_DOWNLOAD_CYCLONE), TRUE);
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_DOWNLOAD_ROCKYOU), TRUE);
            if (m_downloadWhich == 2)
            {
                UpdateJtrVersionLabel();
                EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_CHECK_UPDATE), TRUE);
                if (!m_archivePath.empty())
                    EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START), TRUE);
            }
            RefreshWordlistCombo();
        }
    }

    void CrackPasswordDlg::OnCrackUpdate()
    {
        auto st = ActiveStatus();
        if (st.running && !m_cracking)
        {
            m_cracking = true;
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START), FALSE);
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_STOP), TRUE);
        }
        UpdateStatusUI();
        if (st.finished)
        {
            m_cracking = false;
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_START), TRUE);
            EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_STOP), FALSE);
            if (st.found)
            {
                std::wstring foundW = Utf8ToWide(st.foundPassword);
                SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_FOUND, foundW.c_str());
                m_found = true;
                UpdateResultButtons();
                SetStatusText(L"암호를 찾았습니다!");
            }
            else if (!st.error.empty())
            {
                SetStatusText(L"오류: " + st.error);
            }
            else
            {
                SetStatusText(L"암호를 찾지 못했습니다. 다른 사전이나 더 긴 길이를 시도해 보세요.");
            }
        }
    }

    void CrackPasswordDlg::OnTimer()
    {
        if (m_cracking) UpdateStatusUI();
    }

    void CrackPasswordDlg::UpdateStatusUI()
    {
        auto st = ActiveStatus();
        std::wstring levelW = Utf8ToWide(st.levelText);
        SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_LEVEL, levelW.c_str());
        // Engine status text (e.g. hashcat "그래픽카드 데이터 로딩 중...").
        // Only when the engine sets one; otherwise keep the setup message.
        if (!st.statusText.empty())
            SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_STATUS,
                Utf8ToWide(st.statusText).c_str());

        std::wstring g = FormatCount(st.guesses) + L"개 시도";
        if (!st.currentTry.empty())
        {
            std::wstring t = Utf8ToWide(st.currentTry);
            g += L" (현재: " + t + L")";
        }
        SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_GUESSES, g.c_str());
        SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_SPEED, FormatSpeed(st.speedCps).c_str());
        SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_ELAPSED, FormatTime(st.elapsedSec).c_str());

        std::wstring eta = L"알 수 없음";
        if (m_startMode == JohnCracker::Mode::BruteForce && st.speedCps > 0)
        {
            uint64_t total = ActiveTotalGuesses();
            if (total > st.guesses)
            {
                uint64_t remain = total - st.guesses;
                eta = FormatTime((uint64_t)(remain / st.speedCps));
            }
            else eta = L"곧 완료";
        }
        SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_ETA, eta.c_str());
    }

    void CrackPasswordDlg::SetStatusText(const std::wstring& text)
    {
        if (m_hDlg) SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_STATUS, text.c_str());
    }

    void CrackPasswordDlg::UpdateJtrVersionLabel()
    {
        std::string ver = JohnCracker::GetInstalledVersion();
        std::wstring text;
        if (ver.empty())
            text = L"미설치 (시작을 누르면 다운로드합니다)";
        else
            text = L"v" + std::wstring(ver.begin() + (ver[0] == 'v' ? 1 : 0), ver.end()) +
                L" 설치됨";
        SetDlgItemTextW(m_hDlg, IDC_CRACK_LBL_JTR_VERSION, text.c_str());
    }

    void CrackPasswordDlg::CheckForJtrUpdate()
    {
        if (m_cracking)
        {
            SetStatusText(L"암호 탐색 중에는 업데이트할 수 없습니다.");
            return;
        }
        if (m_downloading || m_checkThread.joinable())
        {
            SetStatusText(L"이미 확인/다운로드 중입니다.");
            return;
        }
        m_unifiedUpdateCheck = true;
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_CHECK_UPDATE), FALSE);
        SetStatusText(L"업데이트 확인 중... (John the Ripper, PassBk)");
        m_checkThread = std::thread(&CrackPasswordDlg::CheckThreadMain, this);
    }

    void CrackPasswordDlg::CheckThreadMain()
    {
        m_latestTag.clear();
        m_updateUrl.clear();
        m_checkError.clear();
        m_updateAvailable = false;
        std::string latest;
        std::wstring url;
        std::wstring err;
        if (!JohnCracker::CheckForUpdate(latest, url, err))
        {
            m_checkError = err;
        }
        else
        {
            m_latestTag = latest;
            m_updateUrl = url;
            std::string installed = JohnCracker::GetInstalledVersion();
            m_updateAvailable = !installed.empty() && installed != latest;
            if (installed.empty())
                m_checkError = L"John the Ripper가 아직 설치되지 않았습니다. "
                    L"시작을 누르면 다운로드합니다.";
        }
        if (m_hDlg) PostMessageW(m_hDlg, WM_CRACK_CHECK_DONE, 0, 0);
    }

    void CrackPasswordDlg::OnCheckDone()
    {
        if (m_checkThread.joinable()) m_checkThread.join();
        EnableWindow(GetDlgItem(m_hDlg, IDC_CRACK_BTN_CHECK_UPDATE), TRUE);
        // The single update button checks JtR first and PassBk second.
        // Skipped only when the JtR update itself is about to start.
        bool checkApp = m_unifiedUpdateCheck;
        m_unifiedUpdateCheck = false;
        auto checkPassBk = [&]() {
            if (checkApp)
                AiOpenUpdater::CheckAndUpdateAsync(
                    m_hDlg, L"passbk", L"PassBk", L"1.4.4");
        };
        if (!m_checkError.empty())
        {
            SetStatusText(m_checkError);
            checkPassBk();
            return;
        }
        if (!m_updateAvailable)
        {
            std::wstring msg = L"John the Ripper는 이미 최신 버전입니다 (";
            msg += std::wstring(m_latestTag.begin(), m_latestTag.end());
            msg += L").";
            SetStatusText(msg);
            checkPassBk();
            return;
        }
        std::string installed = JohnCracker::GetInstalledVersion();
        std::wstring q = L"새 버전이 있습니다.\n\n현재: ";
        q += std::wstring(installed.begin(), installed.end());
        q += L"\n최신: ";
        q += std::wstring(m_latestTag.begin(), m_latestTag.end());
        q += L"\n\n지금 업데이트할까요? (찾은 암호 기록은 유지됩니다)";
        if (MessageBoxW(m_hDlg, q.c_str(), L"PassBk - John the Ripper 업데이트",
            MB_YESNO | MB_ICONQUESTION) != IDYES)
        {
            SetStatusText(L"John the Ripper 업데이트를 취소했습니다.");
            checkPassBk();
            return;
        }
        StartJtrUpdate();
    }

    void CrackPasswordDlg::StartJtrUpdate()
    {
        if (m_downloading) return;
        StartDownload(2);
    }
}
