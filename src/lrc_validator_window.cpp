// lrc_validator_window.cpp - janela do LRC Validator
// Janela propria na moldura do WACUP (IPC_GET_EMBEDIF). Nunca altera o arquivo.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <wchar.h>
#include <vector>
#include "lrc_validator_window.h"
#include "lrc_validator.h"
#include "lrc_editor.h"
#include "wacup_embed.h"

#define WM_WA_IPC        WM_USER
#define IPC_GET_EMBEDIF  505

static const wchar_t kVClass[] = L"WACUP_LrcValidatorWnd";
static const wchar_t kVTitle[] = L"Validador LRC";
enum { IDV_LIST = 300, IDV_AGAIN, IDV_EDIT, IDV_CLOSE };

struct VButton { int id; const wchar_t* text; int width; };
static const VButton kButtons[] = {
    { IDV_AGAIN, L"Validar novamente", 140 },
    { IDV_EDIT,  L"Abrir no Editor",   130 },
    { IDV_CLOSE, L"Fechar",             80 },
};
static const int kButtonCount = sizeof(kButtons) / sizeof(kButtons[0]);

struct VColumn { const wchar_t* name; int width; };
static const VColumn kColumns[] = {
    { L"Tipo", 80 }, { L"Linha", 55 }, { L"Ocorrência", 400 }, { L"Sugestão", 340 },
};
static const int kColumnCount = sizeof(kColumns) / sizeof(kColumns[0]);

static ManagerContext    g_ctx;
static HWND              g_wnd = NULL, g_frame = NULL, g_list = NULL;
static embedWindowState* g_state = NULL;
static WNDPROC           g_oldFrameProc = NULL;
static HFONT             g_font = NULL;
static int               g_dpi = 96;
static std::wstring      g_path;
static LrcReport         g_report;
static bool              g_has = false;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

static COLORREF Blend(COLORREF a, COLORREF b, int pct)
{
    return RGB((GetRValue(a) * (100 - pct) + GetRValue(b) * pct) / 100,
               (GetGValue(a) * (100 - pct) + GetGValue(b) * pct) / 100,
               (GetBValue(a) * (100 - pct) + GetBValue(b) * pct) / 100);
}
static COLORREF Bg()  { return *g_ctx.colorBg; }
static COLORREF Txt() { return *g_ctx.colorText; }
static COLORREF Cur() { return *g_ctx.colorCurrent; }
static COLORREF Panel() { return Blend(Bg(), Txt(), 10); }
static COLORREF Line()  { return Blend(Bg(), Txt(), 30); }

// cores distintas para erro, aviso e informacao (legiveis em fundo escuro e claro)
static COLORREF SevColor(LrcSeverity s)
{
    bool dark = GetRValue(Bg()) + GetGValue(Bg()) + GetBValue(Bg()) < 384;
    if (s == LRC_SEV_ERROR)   return dark ? RGB(255, 120, 120) : RGB(190, 30, 30);
    if (s == LRC_SEV_WARNING) return dark ? RGB(255, 200, 90)  : RGB(160, 100, 0);
    return Txt();
}
static const wchar_t* SevText(LrcSeverity s)
{
    return s == LRC_SEV_ERROR ? L"■ Erro" : (s == LRC_SEV_WARNING ? L"▲ Aviso" : L"● Info");
}

static std::wstring Wide(const std::u16string& s) { return std::wstring((const wchar_t*)s.data(), s.size()); }
static std::wstring NameOf(const std::wstring& p)
{
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}
static HWND Owner() { return g_frame ? GetAncestor(g_frame, GA_ROOT) : g_ctx.hwndWA; }

static void Fill(HDC dc, const RECT& r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static void Label(HDC dc, const std::wstring& t, RECT r, COLORREF c, UINT flags)
{
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    HGDIOBJ old = SelectObject(dc, g_font);
    DrawTextW(dc, t.c_str(), -1, &r, flags | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, old);
}

// escreve um trecho e devolve onde o proximo comeca
static int Part(HDC dc, int x, int y, const std::wstring& t, COLORREF c)
{
    HGDIOBJ old = SelectObject(dc, g_font);
    SIZE sz;
    GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    TextOutW(dc, x, y, t.c_str(), (int)t.size());
    SelectObject(dc, old);
    return x + sz.cx;
}

// ---------------------------------------------------------------------------
// Resultado
// ---------------------------------------------------------------------------
static void SetCell(int row, int col, const std::wstring& text)
{
    LVITEMW it; ZeroMemory(&it, sizeof(it));
    it.iSubItem = col;
    it.pszText = const_cast<wchar_t*>(text.c_str());
    SendMessageW(g_list, LVM_SETITEMTEXTW, row, (LPARAM)&it);
}

static void UpdateTitle()
{
    std::wstring t = kVTitle;
    if (!g_path.empty()) t += L" - " + NameOf(g_path);
    if (g_frame) SetWindowTextW(g_frame, t.c_str());
}

static void FillList()
{
    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g_list, LVM_DELETEALLITEMS, 0, 0);
    for (size_t i = 0; i < g_report.issues.size(); i++)
    {
        const LrcIssue& is = g_report.issues[i];
        LVITEMW it; ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = (int)i;
        it.pszText = const_cast<wchar_t*>(SevText(is.severity));
        SendMessageW(g_list, LVM_INSERTITEMW, 0, (LPARAM)&it);
        wchar_t n[16] = L"-";
        if (is.line > 0) { _snwprintf(n, 16, L"%d", is.line); n[15] = 0; }
        SetCell((int)i, 1, n);
        SetCell((int)i, 2, Wide(is.message));
        SetCell((int)i, 3, Wide(is.suggestion));
    }
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_list, NULL, TRUE);
}

// le o arquivo do disco (somente leitura) e valida
static bool RunValidation()
{
    LrcDocument doc;
    LrcResult r = doc.Load(g_path);
    if (r != LRC_OK)
    {
        std::wstring m = L"Não foi possível ler o arquivo:\n" + g_path;
        if (r == LRC_ERR_TOO_BIG) m = L"O arquivo é maior que 8 MB e não pode ser validado.";
        MessageBoxW(Owner(), m.c_str(), kVTitle, MB_OK | MB_ICONWARNING);
        return false;
    }
    ValidateLrc(doc, g_report);
    g_has = true;
    FillList();
    UpdateTitle();
    InvalidateRect(g_wnd, NULL, TRUE);
    return true;
}

static void OpenIssue(int index)
{
    int line = 0;
    if (index >= 0 && index < (int)g_report.issues.size()) line = g_report.issues[index].line;
    EditorOpen(g_ctx, g_path, line);
}

// ---------------------------------------------------------------------------
// Visual
// ---------------------------------------------------------------------------
static int HeaderH() { return S(104); }
static int BottomH() { return S(42); }

static void PaintWindow(HDC dc)
{
    RECT rc; GetClientRect(g_wnd, &rc);
    Fill(dc, rc, Panel());
    RECT name = { S(10), S(4), rc.right - S(10), S(24) };
    Label(dc, NameOf(g_path), name, Cur(), DT_END_ELLIPSIS);
    RECT path = { S(10), S(24), rc.right - S(10), S(42) };
    Label(dc, g_path, path, Txt(), DT_PATH_ELLIPSIS);
    if (g_has)
    {
        LrcSeverity s = g_report.errors > 0 ? LRC_SEV_ERROR : (g_report.warnings > 0 ? LRC_SEV_WARNING : LRC_SEV_INFO);
        std::wstring result = s == LRC_SEV_ERROR ? L"■ Resultado: com erros"
                            : s == LRC_SEV_WARNING ? L"▲ Resultado: com avisos"
                            : L"● Resultado: nenhum problema encontrado";
        RECT res = { S(10), S(44), rc.right - S(10), S(64) };
        Label(dc, result, res, SevColor(s), DT_END_ELLIPSIS);

        wchar_t b[64];
        int x = S(10), y = S(68);
        _snwprintf(b, 64, L"Erros: %d", g_report.errors);   b[63] = 0;
        x = Part(dc, x, y, b, SevColor(LRC_SEV_ERROR)) + S(18);
        _snwprintf(b, 64, L"Avisos: %d", g_report.warnings); b[63] = 0;
        x = Part(dc, x, y, b, SevColor(LRC_SEV_WARNING)) + S(18);
        _snwprintf(b, 64, L"Informações: %d", g_report.infos); b[63] = 0;
        Part(dc, x, y, b, Txt());
    }
    if (EditorHasUnsaved(g_path))
    {
        RECT note = { S(10), S(84), rc.right - S(10), S(102) };
        Label(dc, L"Há alterações não salvas deste arquivo no editor; a validação usa a versão salva.",
              note, SevColor(LRC_SEV_WARNING), DT_END_ELLIPSIS);
    }
    RECT line = { 0, rc.bottom - BottomH(), rc.right, rc.bottom - BottomH() + 1 };
    Fill(dc, line, Line());
}

static void DrawButton(const DRAWITEMSTRUCT* d)
{
    bool down = (d->itemState & ODS_SELECTED) != 0;
    Fill(d->hDC, d->rcItem, Blend(Bg(), Txt(), down ? 35 : 20));
    HBRUSH b = CreateSolidBrush(Line());
    FrameRect(d->hDC, &d->rcItem, b);
    DeleteObject(b);
    wchar_t t[64] = L"";
    GetWindowTextW(d->hwndItem, t, 64);
    Label(d->hDC, t, d->rcItem, Cur(), DT_CENTER | DT_END_ELLIPSIS);
}

// cabecalho das colunas nas cores do plugin
static LRESULT CALLBACK ListProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    if (m == WM_NOTIFY)
    {
        NMHDR* nh = (NMHDR*)l;
        if (nh->code == (UINT)NM_CUSTOMDRAW && nh->hwndFrom == (HWND)SendMessageW(h, LVM_GETHEADER, 0, 0))
        {
            NMCUSTOMDRAW* cd = (NMCUSTOMDRAW*)l;
            if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
            if (cd->dwDrawStage == CDDS_ITEMPREPAINT)
            {
                int i = (int)cd->dwItemSpec;
                RECT r = cd->rc;
                Fill(cd->hdc, r, Panel());
                RECT sep = { r.right - 1, r.top, r.right, r.bottom };
                Fill(cd->hdc, sep, Line());
                r.left += S(6); r.right -= S(4);
                if (i >= 0 && i < kColumnCount)
                    Label(cd->hdc, kColumns[i].name, r, Cur(), DT_END_ELLIPSIS);
                return CDRF_SKIPDEFAULT;
            }
            if (cd->dwDrawStage == CDDS_POSTPAINT)
            {
                int n = (int)SendMessageW(nh->hwndFrom, HDM_GETITEMCOUNT, 0, 0);
                RECT last = { 0, 0, 0, 0 }, all;
                if (n > 0) SendMessageW(nh->hwndFrom, HDM_GETITEMRECT, n - 1, (LPARAM)&last);
                GetClientRect(nh->hwndFrom, &all);
                all.left = last.right;
                if (all.left < all.right) Fill(cd->hdc, all, Panel());
            }
            return CDRF_DODEFAULT;
        }
    }
    return DefSubclassProc(h, m, w, l);
}

static void ApplyColors()
{
    SendMessageW(g_list, LVM_SETBKCOLOR, 0, (LPARAM)Bg());
    SendMessageW(g_list, LVM_SETTEXTBKCOLOR, 0, (LPARAM)Bg());
    SendMessageW(g_list, LVM_SETTEXTCOLOR, 0, (LPARAM)Txt());
    bool dark = GetRValue(Bg()) + GetGValue(Bg()) + GetBValue(Bg()) < 384;
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (ux)
    {
        typedef HRESULT (WINAPI *PFN)(HWND, LPCWSTR, LPCWSTR);
        PFN fn = (PFN)GetProcAddress(ux, "SetWindowTheme");
        if (fn) fn(g_list, dark ? L"DarkMode_Explorer" : L"Explorer", NULL);
        FreeLibrary(ux);
    }
}

static void Layout()
{
    RECT rc; GetClientRect(g_wnd, &rc);
    int W = rc.right, H = rc.bottom;
    int lh = H - HeaderH() - BottomH();
    MoveWindow(g_list, 0, HeaderH(), W, lh > 0 ? lh : 0, TRUE);
    int total = 0;
    for (int i = 0; i < kButtonCount; i++) total += S(kButtons[i].width + 6);
    int pct = (total > W - S(10) && total > 0) ? (W - S(10)) * 100 / total : 100;
    int x = S(8);
    for (int i = 0; i < kButtonCount; i++)
    {
        int w = S(kButtons[i].width) * pct / 100;
        MoveWindow(GetDlgItem(g_wnd, kButtons[i].id), x, H - S(32), w > 0 ? w : 0, S(25), TRUE);
        x += w + S(6) * pct / 100;
    }
}

// ---------------------------------------------------------------------------
// Janela
// ---------------------------------------------------------------------------
static LRESULT CALLBACK ValidatorProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_CLOSE:                          // X da moldura: so esconde
        ShowWindow(g_frame ? g_frame : h, SW_HIDE);
        return 0;
    case WM_SIZE:
        if (g_list) { Layout(); InvalidateRect(h, NULL, TRUE); }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        PaintWindow(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        DrawButton((const DRAWITEMSTRUCT*)l);
        return TRUE;
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED)
        {
            if (LOWORD(w) == IDV_AGAIN) RunValidation();
            else if (LOWORD(w) == IDV_EDIT)
                OpenIssue((int)SendMessageW(g_list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED));
            else if (LOWORD(w) == IDV_CLOSE) ShowWindow(g_frame, SW_HIDE);
        }
        return 0;
    case WM_NOTIFY:
    {
        NMHDR* nh = (NMHDR*)l;
        if (nh->hwndFrom == g_list)
        {
            if (nh->code == (UINT)LVN_ITEMACTIVATE)     // duplo clique ou Enter
            {
                OpenIssue(((NMITEMACTIVATE*)l)->iItem);
                return 0;
            }
            if (nh->code == (UINT)NM_CUSTOMDRAW)
            {
                NMLVCUSTOMDRAW* cd = (NMLVCUSTOMDRAW*)l;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
                {
                    size_t i = (size_t)cd->nmcd.dwItemSpec;
                    if (i < g_report.issues.size()) cd->clrText = SevColor(g_report.issues[i].severity);
                    return CDRF_DODEFAULT;
                }
            }
        }
        break;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK ValidatorFrameProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CLOSE) { ShowWindow(h, SW_HIDE); return 0; }
    return CallWindowProcW(g_oldFrameProc, h, m, w, l);
}

static int IniInt(const wchar_t* key, int def)
{
    return (int)GetPrivateProfileIntW(L"validator", key, def, g_ctx.iniPath->c_str());
}
static void PutIni(const wchar_t* key, int v)
{
    wchar_t b[32];
    _snwprintf(b, 32, L"%d", v);
    b[31] = 0;
    WritePrivateProfileStringW(L"validator", key, b, g_ctx.iniPath->c_str());
}

static bool Create()
{
    embedWindow_t embed = (embedWindow_t)SendMessageW(g_ctx.hwndWA, WM_WA_IPC, 0, IPC_GET_EMBEDIF);
    if (!embed) return false;

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);
    HDC dc = GetDC(NULL);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);
    g_font = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ValidatorProc;
    wc.hInstance = g_ctx.hInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = kVClass;
    RegisterClassExW(&wc);

    RECT pr; GetWindowRect(g_ctx.hwndWA, &pr);
    int x = IniInt(L"x", pr.left + 60), y = IniInt(L"y", pr.top + 60);
    int w = IniInt(L"w", S(760)), h = IniInt(L"h", S(460));
    if (w < 300 || w > 10000) w = S(760);
    if (h < 220 || h > 10000) h = S(460);
    RECT want = { x, y, x + w, y + h };
    if (!MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) { x = pr.left + 60; y = pr.top + 60; }

    g_state = (embedWindowState*)GlobalAlloc(GPTR, sizeof(embedWindowState));
    if (!g_state) return false;
    SetRect(&g_state->r, x, y, x + w, y + h);
    g_wnd = CreateWindowExW(0, kVClass, L"", WS_CHILD | WS_CLIPCHILDREN,
                            0, 0, w, h, g_ctx.hwndWA, NULL, g_ctx.hInst, NULL);
    if (!g_wnd) { ValidatorQuit(); return false; }
    g_state->me = g_wnd;
    g_frame = embed(g_state);
    if (!g_frame || !IsWindow(g_frame)) { g_frame = NULL; ValidatorQuit(); return false; }
    if (!IsChild(g_frame, g_wnd)) SetParent(g_wnd, g_frame);
    SetRect(&g_state->r, x, y, x + w, y + h);
    SetWindowPos(g_frame, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    g_oldFrameProc = (WNDPROC)SetWindowLongPtrW(g_frame, GWLP_WNDPROC, (LONG_PTR)ValidatorFrameProc);

    g_list = CreateWindowExW(0, WC_LISTVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                             0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)IDV_LIST, g_ctx.hInst, NULL);
    SendMessageW(g_list, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    for (int i = 0; i < kColumnCount; i++)
    {
        LVCOLUMNW c; ZeroMemory(&c, sizeof(c));
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.cx = S(kColumns[i].width);
        c.pszText = const_cast<wchar_t*>(kColumns[i].name);
        SendMessageW(g_list, LVM_INSERTCOLUMNW, i, (LPARAM)&c);
    }
    SetWindowSubclass(g_list, ListProc, 1, 0);
    for (int i = 0; i < kButtonCount; i++)
        CreateWindowExW(0, L"BUTTON", kButtons[i].text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                        0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)kButtons[i].id, g_ctx.hInst, NULL);
    ApplyColors();
    Layout();
    ShowWindow(g_wnd, SW_SHOW);
    return true;
}

void ValidatorShow(const ManagerContext& ctx, const std::wstring& path)
{
    g_ctx = ctx;
    if (g_frame && (!IsWindow(g_frame) || !IsWindow(g_wnd))) ValidatorQuit();
    if (!g_frame && !Create())
    {
        MessageBoxW(ctx.hwndWA, L"Não foi possível abrir o validador.", L"Gen LRC Lyrics", MB_OK | MB_ICONWARNING);
        return;
    }
    g_path = path;
    g_has = false;
    ApplyColors();
    ShowWindow(g_wnd, SW_SHOW);
    ShowWindow(g_frame, SW_SHOW);
    SetWindowPos(g_frame, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    UpdateTitle();
    RunValidation();
}

void ValidatorFileRenamed(const std::wstring& from, const std::wstring& to)
{
    if (g_path.empty() || _wcsicmp(g_path.c_str(), from.c_str()) != 0) return;
    g_path = to;
    UpdateTitle();
    if (g_wnd) InvalidateRect(g_wnd, NULL, TRUE);
}

void ValidatorQuit()
{
    if (g_frame && IsWindow(g_frame))
    {
        if (g_state && g_state->r.right > g_state->r.left)
        {
            PutIni(L"x", g_state->r.left);
            PutIni(L"y", g_state->r.top);
            PutIni(L"w", g_state->r.right - g_state->r.left);
            PutIni(L"h", g_state->r.bottom - g_state->r.top);
        }
        if (g_oldFrameProc) SetWindowLongPtrW(g_frame, GWLP_WNDPROC, (LONG_PTR)g_oldFrameProc);
    }
    g_oldFrameProc = NULL;
    if (g_wnd && IsWindow(g_wnd)) DestroyWindow(g_wnd);
    if (g_frame && IsWindow(g_frame)) DestroyWindow(g_frame);
    g_wnd = g_frame = g_list = NULL;
    if (g_state) { GlobalFree((HGLOBAL)g_state); g_state = NULL; }
    if (g_ctx.hInst) UnregisterClassW(kVClass, g_ctx.hInst);
    if (g_font) { DeleteObject(g_font); g_font = NULL; }
    g_has = false;
    g_report = LrcReport();
}
