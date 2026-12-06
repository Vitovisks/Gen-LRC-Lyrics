// lrc_editor.cpp - editor LRC integrado (moldura do WACUP, sem bloquear o player)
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
#include <commdlg.h>
#include <commctrl.h>
#include <stdio.h>
#include <wchar.h>
#include <vector>
#include "lrc_editor.h"
#include "lrc_session.h"
#include "lrc_files.h"
#include "wacup_embed.h"

#define WM_WA_IPC          WM_USER
#define IPC_GETOUTPUTTIME  105
#define IPC_GET_EMBEDIF    505

static const wchar_t kEdClass[] = L"WACUP_LrcEditorWnd";
static const wchar_t kTitle[]   = L"Editor LRC";
enum { IDE_TEXT = 200, IDE_SAVE, IDE_SAVEAS, IDE_TIME, IDE_CLOSE };
struct EdButton { int id; const wchar_t* text; int width; };
static const EdButton kButtons[] = {
    { IDE_SAVE,   L"Salvar",             90 },
    { IDE_SAVEAS, L"Salvar como...",    110 },
    { IDE_TIME,   L"Inserir tempo atual", 140 },
    { IDE_CLOSE,  L"Fechar",             80 },
};
static const int kButtonCount = sizeof(kButtons) / sizeof(kButtons[0]);

static ManagerContext    g_ctx;
static HWND              g_wnd = NULL, g_frame = NULL, g_edit = NULL, g_dialog = NULL;
static embedWindowState* g_state = NULL;
static WNDPROC           g_oldFrameProc = NULL;
static HHOOK             g_hook = NULL;
static HFONT             g_font = NULL, g_mono = NULL;
static HBRUSH            g_brush = NULL;
static int               g_dpi = 96;

static LrcSession        g_session;
static std::wstring      g_path;            // vazio = nenhum documento aberto
static std::u16string    g_text;            // copia do texto da caixa de edicao
static bool              g_dirty = false;
static bool              g_loading = false;
static bool              g_busy = false;    // pergunta aberta
static bool              g_recoveryPending = false;  // copia no disco ainda desatualizada

static int S(int v) { return MulDiv(v, g_dpi, 96); }

static COLORREF Blend(COLORREF a, COLORREF b, int pct)
{
    return RGB((GetRValue(a) * (100 - pct) + GetRValue(b) * pct) / 100,
               (GetGValue(a) * (100 - pct) + GetGValue(b) * pct) / 100,
               (GetBValue(a) * (100 - pct) + GetBValue(b) * pct) / 100);
}

static std::wstring NameOf(const std::wstring& p)
{
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

static HWND Owner() { return g_frame ? GetAncestor(g_frame, GA_ROOT) : g_ctx.hwndWA; }

static void Warn(const std::wstring& t)
{
    MessageBoxW(Owner(), t.c_str(), kTitle, MB_OK | MB_ICONWARNING);
}

static bool Confirm(const std::wstring& t)
{
    return MessageBoxW(Owner(), t.c_str(), kTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

// ---------------------------------------------------------------------------
// Pergunta com tres botoes (os rotulos do MessageBox nao podem ser trocados)
// ---------------------------------------------------------------------------
struct Choice { std::wstring text; const wchar_t* yes; const wchar_t* no; const wchar_t* cancel; };

static void DlgChild(HWND dlg, const wchar_t* cls, const wchar_t* text, DWORD style, int id,
                     int x, int y, int w, int h)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h),
                             dlg, (HMENU)(INT_PTR)id, g_ctx.hInst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
}

static INT_PTR CALLBACK ChoiceProc(HWND dlg, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INITDIALOG)
    {
        const Choice* c = (const Choice*)l;
        g_dialog = dlg;
        SetWindowTextW(dlg, kTitle);
        RECT r = { 0, 0, S(430), S(150) };
        AdjustWindowRectEx(&r, (DWORD)GetWindowLongPtrW(dlg, GWL_STYLE), FALSE,
                           (DWORD)GetWindowLongPtrW(dlg, GWL_EXSTYLE));
        RECT o; GetWindowRect(g_frame ? g_frame : g_ctx.hwndWA, &o);
        SetWindowPos(dlg, NULL, o.left + S(40), o.top + S(40), r.right - r.left, r.bottom - r.top, SWP_NOZORDER);
        DlgChild(dlg, L"STATIC", c->text.c_str(), SS_NOPREFIX, -1, 14, 12, 402, 88);
        DlgChild(dlg, L"BUTTON", c->yes, WS_TABSTOP | BS_DEFPUSHBUTTON, IDYES, 112, 112, 96, 26);
        DlgChild(dlg, L"BUTTON", c->no, WS_TABSTOP, IDNO, 216, 112, 96, 26);
        DlgChild(dlg, L"BUTTON", c->cancel, WS_TABSTOP, IDCANCEL, 320, 112, 96, 26);
        SetFocus(GetDlgItem(dlg, IDYES));
        return FALSE;
    }
    if (m == WM_COMMAND && (LOWORD(w) == IDYES || LOWORD(w) == IDNO || LOWORD(w) == IDCANCEL))
    {
        EndDialog(dlg, LOWORD(w));
        return TRUE;
    }
    if (m == WM_DESTROY) g_dialog = NULL;
    return FALSE;
}

static int Ask3(const std::wstring& text, const wchar_t* yes, const wchar_t* no, const wchar_t* cancel)
{
    Choice c = { text, yes, no, cancel };
    alignas(4) WORD t[64];
    ZeroMemory(t, sizeof(t));
    *(DWORD*)t = DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    t[7] = 200; t[8] = 100;
    INT_PTR r = DialogBoxIndirectParamW(g_ctx.hInst, (LPCDLGTEMPLATEW)t, Owner(), ChoiceProc, (LPARAM)&c);
    return r == IDYES || r == IDNO ? (int)r : IDCANCEL;
}

// ---------------------------------------------------------------------------
// Copia de recuperacao (na pasta de configuracoes)
// ---------------------------------------------------------------------------
static std::wstring ConfigFile(const wchar_t* name)
{
    const std::wstring& ini = *g_ctx.iniPath;
    return ini.substr(0, ini.find_last_of(L"\\/") + 1) + name;
}
static std::wstring RecoveryData() { return ConfigFile(L"gen_lrclyrics_recuperacao.lrc"); }
static std::wstring RecoveryInfo() { return ConfigFile(L"gen_lrclyrics_recuperacao.txt"); }

static void DeleteRecovery()
{
    DeleteFileW(RecoveryInfo().c_str());
    DeleteFileW(RecoveryData().c_str());
    g_recoveryPending = false;
}

static void WriteRecovery()
{
    if (g_path.empty() || !g_dirty) return;
    LrcDocument out;
    LrcResult r = g_session.Build(g_text, false, out);
    if (r == LRC_ERR_ENCODING) r = g_session.Build(g_text, true, out);
    if (r != LRC_OK) return;
    LrcDocument info;
    info.ConvertTo(LRC_UTF16_LE);
    info.SetEditorText(std::u16string((const char16_t*)g_path.data(), g_path.size()));
    if (out.Save(RecoveryData()) == LRC_OK && info.Save(RecoveryInfo()) == LRC_OK)
        g_recoveryPending = false;
}

// ---------------------------------------------------------------------------
// Estado e desenho
// ---------------------------------------------------------------------------
static const wchar_t* EncodingName()
{
    switch (g_session.doc.Encoding())
    {
    case LRC_UTF8:     return L"UTF-8";
    case LRC_UTF8_BOM: return L"UTF-8 com BOM";
    case LRC_UTF16_LE: return L"UTF-16 LE";
    case LRC_UTF16_BE: return L"UTF-16 BE";
    case LRC_ANSI:     return L"ANSI";
    default:           return L"ANSI com BOM";
    }
}

static void UpdateTitle()
{
    std::wstring t = kTitle;
    if (!g_path.empty()) t += L" - " + NameOf(g_path) + (g_dirty ? L" *" : L"");
    if (g_frame) SetWindowTextW(g_frame, t.c_str());
    if (g_wnd)
    {
        EnableWindow(GetDlgItem(g_wnd, IDE_SAVE), g_dirty);
        InvalidateRect(g_wnd, NULL, TRUE);
        InvalidateRect(g_frame, NULL, TRUE);
    }
}

static std::u16string ReadEdit()
{
    int n = GetWindowTextLengthW(g_edit);
    std::vector<wchar_t> b((size_t)n + 1, 0);
    int got = GetWindowTextW(g_edit, b.data(), n + 1);
    return std::u16string((const char16_t*)b.data(), (size_t)got);
}

static void ShowSession()
{
    g_loading = true;
    std::u16string t = g_session.doc.GetEditorText();
    SetWindowTextW(g_edit, (const wchar_t*)t.c_str());
    g_text = ReadEdit();
    g_session.saved = g_text;           // referencia = o que a caixa realmente mostra
    SendMessageW(g_edit, EM_EMPTYUNDOBUFFER, 0, 0);
    g_loading = false;
    g_dirty = g_session.forced;
    g_recoveryPending = false;
    UpdateTitle();
}

static void CloseDocument()
{
    g_path.clear();
    g_session = LrcSession();
    ShowSession();
}

static void OnTextChanged()
{
    if (g_loading || g_path.empty()) return;
    g_text = ReadEdit();
    bool d = g_session.Dirty(g_text);
    if (d != g_dirty) { g_dirty = d; UpdateTitle(); }
    if (d) g_recoveryPending = true;
    else DeleteRecovery();              // voltou ao conteudo salvo
}

// ---------------------------------------------------------------------------
// Salvar
// ---------------------------------------------------------------------------
// true = o conteudo esta salvo em 'target'
static bool SaveTo(const std::wstring& target, bool samePath)
{
    bool exists = GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (samePath)
    {
        if (!exists)
        {
            if (!Confirm(L"O arquivo não existe mais no local original.\n\nCriar novamente?\n" + target))
                return false;
        }
        else
        {
            LrcDocument now;
            if (now.Load(target) == LRC_OK && now.Serialize() != g_session.disk &&
                !Confirm(L"O arquivo foi alterado por outro programa depois de aberto.\n\nSobrescrever mesmo assim?"))
                return false;
        }
    }

    LrcDocument out;
    LrcResult r = g_session.Build(g_text, false, out);
    if (r == LRC_ERR_ENCODING)
    {
        if (!Confirm(L"Há caracteres que não cabem na codificação deste arquivo.\n\nConverter para UTF-8 e salvar?"))
            return false;
        r = g_session.Build(g_text, true, out);
    }
    if (r != LRC_OK) { Warn(L"O texto contém caracteres inválidos. Nada foi gravado."); return false; }

    r = out.Save(target);
    if (r != LRC_OK)
    {
        Warn(r == LRC_ERR_REPLACE
             ? L"Não foi possível substituir o arquivo (somente leitura ou em uso).\nUse \"Salvar como\". Suas alterações continuam no editor."
             : L"Não foi possível gravar nessa pasta.\nSuas alterações continuam no editor.");
        return false;
    }
    g_session.Commit(out);
    g_session.saved = g_text;
    g_path = target;
    g_dirty = false;
    DeleteRecovery();
    UpdateTitle();
    g_ctx.lyricsChanged();
    return true;
}

static bool SaveAs()
{
    wchar_t file[1024];
    lstrcpynW(file, g_path.c_str(), 1024);
    OPENFILENAMEW of;
    ZeroMemory(&of, sizeof(of));
    of.lStructSize = sizeof(of);
    of.hwndOwner = Owner();
    of.lpstrFilter = L"Letras (*.lrc)\0*.lrc\0Todos os arquivos\0*.*\0";
    of.lpstrFile = file;
    of.nMaxFile = 1024;
    of.lpstrDefExt = L"lrc";
    of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&of) || !g_wnd) return false;
    std::wstring t = file;
    return SaveTo(t, _wcsicmp(t.c_str(), g_path.c_str()) == 0);
}

static bool Save()
{
    if (g_path.empty()) return false;
    if (!g_dirty) return true;          // nada mudou: o arquivo nao e tocado
    return SaveTo(g_path, true);
}

// true = pode fechar ou trocar de documento
static bool ConfirmLeave()
{
    if (g_path.empty() || !g_dirty) return true;
    ShowWindow(g_frame, SW_SHOW);
    int r = Ask3(L"Há alterações não salvas em:\n" + NameOf(g_path),
                 L"Salvar", L"Descartar", L"Cancelar");
    if (!g_wnd) return false;
    if (r == IDYES) return Save();
    if (r == IDNO) { g_dirty = false; DeleteRecovery(); return true; }
    return false;
}

static void RequestClose()
{
    if (g_busy) return;
    g_busy = true;
    if (ConfirmLeave() && g_wnd)
    {
        CloseDocument();
        ShowWindow(g_frame, SW_HIDE);
    }
    g_busy = false;
}

// insere [mm:ss.xx] da posicao atual no comeco da linha e desce uma linha
static void InsertTime()
{
    int ms = (int)SendMessageW(g_ctx.hwndWA, WM_WA_IPC, 0, IPC_GETOUTPUTTIME);
    if (ms < 0 || g_path.empty()) { MessageBeep(MB_ICONWARNING); return; }
    wchar_t tag[32];
    _snwprintf(tag, 32, L"[%02d:%02d.%02d]", ms / 60000, (ms / 1000) % 60, (ms / 10) % 100);
    tag[31] = 0;
    LRESULT line = SendMessageW(g_edit, EM_LINEFROMCHAR, (WPARAM)-1, 0);
    LRESULT start = SendMessageW(g_edit, EM_LINEINDEX, line, 0);
    SendMessageW(g_edit, EM_SETSEL, start, start);
    SendMessageW(g_edit, EM_REPLACESEL, TRUE, (LPARAM)tag);
    LRESULT next = SendMessageW(g_edit, EM_LINEINDEX, line + 1, 0);
    if (next >= 0) SendMessageW(g_edit, EM_SETSEL, next, next);
    SendMessageW(g_edit, EM_SCROLLCARET, 0, 0);
    SetFocus(g_edit);
}

// ---------------------------------------------------------------------------
// Teclado: as teclas digitadas no editor nao passam pelos atalhos do player
// ---------------------------------------------------------------------------
static LRESULT CALLBACK KeyHook(int code, WPARAM wp, LPARAM lp)
{
    if (code >= 0 && wp == PM_REMOVE)
    {
        MSG* m = (MSG*)lp;
        if (g_edit && m->hwnd == g_edit &&
            (m->message == WM_KEYDOWN || m->message == WM_KEYUP ||
             m->message == WM_CHAR || m->message == WM_DEADCHAR))
        {
            TranslateMessage(m);
            DispatchMessageW(m);
            m->message = WM_NULL;
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    bool ctrl = GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0;   // AltGr fora
    if (m == WM_KEYDOWN && ctrl && w == 'S') { PostMessageW(g_wnd, WM_COMMAND, IDE_SAVE, 0); return 0; }
    if (m == WM_KEYDOWN && ctrl && w == 'A') { SendMessageW(h, EM_SETSEL, 0, -1); return 0; }
    if (m == WM_CHAR && (w == 1 || w == 19)) return 0;
    return DefSubclassProc(h, m, w, l);
}

// ---------------------------------------------------------------------------
// Janela
// ---------------------------------------------------------------------------
static void Text(HDC dc, const std::wstring& t, RECT r, COLORREF c, UINT flags)
{
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    HGDIOBJ old = SelectObject(dc, g_font);
    DrawTextW(dc, t.c_str(), -1, &r, flags | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER);
    SelectObject(dc, old);
}

static void Paint(HDC dc)
{
    RECT rc; GetClientRect(g_wnd, &rc);
    COLORREF bg = *g_ctx.colorBg, dim = *g_ctx.colorText, cur = *g_ctx.colorCurrent;
    HBRUSH b = CreateSolidBrush(Blend(bg, dim, 10));
    FillRect(dc, &rc, b);
    DeleteObject(b);
    RECT name = { S(8), S(4), rc.right - S(8), S(22) };
    Text(dc, g_path.empty() ? L"Nenhum arquivo aberto" : NameOf(g_path), name, cur, DT_END_ELLIPSIS);
    RECT path = { S(8), S(22), rc.right - S(8), S(40) };
    Text(dc, g_path, path, dim, DT_PATH_ELLIPSIS);
    RECT st = { S(8), rc.bottom - S(58), rc.right - S(8), rc.bottom - S(38) };
    std::wstring s = g_path.empty() ? L"" : std::wstring(EncodingName()) +
                     (g_dirty ? L"   ● Alterações não salvas" : L"   Salvo");
    Text(dc, s, st, g_dirty ? cur : dim, DT_END_ELLIPSIS);
}

static void DrawButton(const DRAWITEMSTRUCT* d)
{
    COLORREF bg = *g_ctx.colorBg, dim = *g_ctx.colorText;
    bool off = (d->itemState & ODS_DISABLED) != 0, down = (d->itemState & ODS_SELECTED) != 0;
    HBRUSH fill = CreateSolidBrush(Blend(bg, dim, down ? 35 : (off ? 8 : 20)));
    HBRUSH line = CreateSolidBrush(Blend(bg, dim, 30));
    FillRect(d->hDC, &d->rcItem, fill);
    FrameRect(d->hDC, &d->rcItem, line);
    DeleteObject(fill); DeleteObject(line);
    wchar_t t[64] = L"";
    GetWindowTextW(d->hwndItem, t, 64);
    Text(d->hDC, t, d->rcItem, off ? Blend(bg, dim, 45) : *g_ctx.colorCurrent, DT_CENTER | DT_END_ELLIPSIS);
}

static void Layout()
{
    RECT rc; GetClientRect(g_wnd, &rc);
    int W = rc.right, H = rc.bottom;
    int eh = H - S(44) - S(60);
    MoveWindow(g_edit, 0, S(44), W, eh > 0 ? eh : 0, TRUE);
    int total = 0;
    for (int i = 0; i < kButtonCount; i++) total += S(kButtons[i].width + 6);
    int pct = (total > W - S(10) && total > 0) ? (W - S(10)) * 100 / total : 100;   // janela estreita
    int x = S(8);
    for (int i = 0; i < kButtonCount; i++)
    {
        int w = S(kButtons[i].width) * pct / 100;
        MoveWindow(GetDlgItem(g_wnd, kButtons[i].id), x, H - S(32), w > 0 ? w : 0, S(25), TRUE);
        x += w + S(6) * pct / 100;
    }
}

static void Command(int id)
{
    if (id == IDE_CLOSE) { RequestClose(); return; }
    if (g_busy) return;
    g_busy = true;
    if (id == IDE_SAVE) Save();
    else if (id == IDE_SAVEAS && !g_path.empty()) SaveAs();
    else if (id == IDE_TIME) InsertTime();
    g_busy = false;
}

static LRESULT CALLBACK EditorProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_CLOSE:                          // X da moldura do WACUP
        RequestClose();
        return 0;
    case WM_SIZE:
        if (g_edit) { Layout(); InvalidateRect(h, NULL, TRUE); }
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        Paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        DrawButton((const DRAWITEMSTRUCT*)l);
        return TRUE;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)w, *g_ctx.colorCurrent);
        SetBkColor((HDC)w, *g_ctx.colorBg);
        return (LRESULT)g_brush;
    case WM_COMMAND:
        if ((HWND)l == g_edit && HIWORD(w) == EN_CHANGE) OnTextChanged();
        else if (HIWORD(w) == BN_CLICKED) Command(LOWORD(w));
        return 0;
    case WM_TIMER:                          // copia de recuperacao periodica
        if (g_recoveryPending && g_dirty) WriteRecovery();
        return 0;
    case WM_SETFOCUS:
        if (g_edit) SetFocus(g_edit);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK FrameProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CLOSE) { RequestClose(); return 0; }
    return CallWindowProcW(g_oldFrameProc, h, m, w, l);
}

static int IniInt(const wchar_t* key, int def)
{
    return (int)GetPrivateProfileIntW(L"editor", key, def, g_ctx.iniPath->c_str());
}
static void PutIni(const wchar_t* key, int v)
{
    wchar_t b[32];
    _snwprintf(b, 32, L"%d", v);
    b[31] = 0;
    WritePrivateProfileStringW(L"editor", key, b, g_ctx.iniPath->c_str());
}

static void Destroy()
{
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = NULL; }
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
    g_loading = true;
    if (g_wnd && IsWindow(g_wnd)) DestroyWindow(g_wnd);
    if (g_frame && IsWindow(g_frame)) DestroyWindow(g_frame);
    g_wnd = g_frame = g_edit = NULL;
    g_loading = false;
    if (g_state) { GlobalFree((HGLOBAL)g_state); g_state = NULL; }
    if (g_ctx.hInst) UnregisterClassW(kEdClass, g_ctx.hInst);
    if (g_font)  { DeleteObject(g_font);  g_font = NULL; }
    if (g_mono)  { DeleteObject(g_mono);  g_mono = NULL; }
    if (g_brush) { DeleteObject(g_brush); g_brush = NULL; }
}

static HFONT NewFont(int pt, const wchar_t* face)
{
    return CreateFontW(-MulDiv(pt, g_dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

static void PrepareFonts()
{
    HDC dc = GetDC(NULL);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);
    if (!g_font) g_font = NewFont(9, L"Segoe UI");
    if (!g_mono) g_mono = NewFont(10, L"Consolas");
}

static bool Create()
{
    embedWindow_t embed = (embedWindow_t)SendMessageW(g_ctx.hwndWA, WM_WA_IPC, 0, IPC_GET_EMBEDIF);
    if (!embed) return false;
    PrepareFonts();

    WNDCLASSEXW wc; ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = EditorProc;
    wc.hInstance = g_ctx.hInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = kEdClass;
    RegisterClassExW(&wc);

    RECT pr; GetWindowRect(g_ctx.hwndWA, &pr);
    int x = IniInt(L"x", pr.left + 80), y = IniInt(L"y", pr.top + 80);
    int w = IniInt(L"w", S(620)), h = IniInt(L"h", S(480));
    if (w < 300 || w > 10000) w = S(620);
    if (h < 200 || h > 10000) h = S(480);
    RECT want = { x, y, x + w, y + h };
    if (!MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) { x = pr.left + 80; y = pr.top + 80; }

    g_state = (embedWindowState*)GlobalAlloc(GPTR, sizeof(embedWindowState));
    if (!g_state) return false;
    SetRect(&g_state->r, x, y, x + w, y + h);
    g_wnd = CreateWindowExW(0, kEdClass, L"", WS_CHILD | WS_CLIPCHILDREN,
                            0, 0, w, h, g_ctx.hwndWA, NULL, g_ctx.hInst, NULL);
    if (!g_wnd) { Destroy(); return false; }
    g_state->me = g_wnd;
    g_frame = embed(g_state);
    if (!g_frame || !IsWindow(g_frame)) { g_frame = NULL; Destroy(); return false; }
    if (!IsChild(g_frame, g_wnd)) SetParent(g_wnd, g_frame);
    SetRect(&g_state->r, x, y, x + w, y + h);
    SetWindowPos(g_frame, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    g_oldFrameProc = (WNDPROC)SetWindowLongPtrW(g_frame, GWLP_WNDPROC, (LONG_PTR)FrameProc);

    g_brush = CreateSolidBrush(*g_ctx.colorBg);
    g_edit = CreateWindowExW(0, L"EDIT", L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL |
                             ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
                             0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)IDE_TEXT, g_ctx.hInst, NULL);
    if (!g_edit) { Destroy(); return false; }
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_mono, TRUE);
    SendMessageW(g_edit, EM_SETLIMITTEXT, 0x7FFFFFFE, 0);
    SetWindowSubclass(g_edit, EditProc, 1, 0);
    for (int i = 0; i < kButtonCount; i++)
        CreateWindowExW(0, L"BUTTON", kButtons[i].text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                        0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)kButtons[i].id, g_ctx.hInst, NULL);
    g_hook = SetWindowsHookExW(WH_GETMESSAGE, KeyHook, NULL, GetCurrentThreadId());
    Layout();
    ShowWindow(g_wnd, SW_SHOW);
    SetTimer(g_wnd, 1, 2000, NULL);
    return true;
}

static bool EnsureWindow()
{
    if (g_frame && (!IsWindow(g_frame) || !IsWindow(g_wnd)))
    {
        WriteRecovery();
        Destroy();
        g_path.clear();
        g_dirty = false;
    }
    if (!g_frame && !Create()) { Warn(L"Não foi possível abrir o editor."); return false; }
    return true;
}

static void Present()
{
    DeleteObject(g_brush);
    g_brush = CreateSolidBrush(*g_ctx.colorBg);
    ShowWindow(g_wnd, SW_SHOW);
    ShowWindow(g_frame, SW_SHOW);
    SetWindowPos(g_frame, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    UpdateTitle();
    SetFocus(g_edit);
}

// pergunta sobre a copia de recuperacao; chamar com g_busy ligado
static bool HandleRecovery()
{
    if (!g_path.empty() && g_dirty) return true;        // a copia e da edicao em andamento
    if (GetFileAttributesW(RecoveryInfo().c_str()) == INVALID_FILE_ATTRIBUTES) return true;
    LrcDocument info, data;
    if (info.Load(RecoveryInfo()) != LRC_OK || info.LineCount() == 0 || data.Load(RecoveryData()) != LRC_OK)
        return true;
    std::u16string p = info.LineText(0);
    std::wstring path((const wchar_t*)p.data(), p.size());
    PrepareFonts();
    int r = Ask3(L"Existem alterações não salvas de uma sessão anterior:\n" + path,
                 L"Restaurar", L"Descartar", L"Agora não");
    if (r == IDNO) { DeleteRecovery(); return true; }
    if (r != IDYES || !EnsureWindow()) return false;
    LrcDocument disk;
    std::string bytes = disk.Load(path) == LRC_OK ? disk.Serialize() : std::string();
    g_session.Restore(data, bytes);
    g_path = path;
    ShowSession();
    Present();
    return true;
}

bool EditorCheckRecovery(const ManagerContext& ctx)
{
    if (g_busy) return false;
    g_ctx = ctx;
    g_busy = true;
    bool ok = HandleRecovery();
    g_busy = false;
    return ok;
}

static void GoToLine(int line)
{
    if (line <= 0 || !g_edit) return;
    LRESULT idx = SendMessageW(g_edit, EM_LINEINDEX, line - 1, 0);
    if (idx < 0) idx = GetWindowTextLengthW(g_edit);    // alem do fim: vai para o final
    SendMessageW(g_edit, EM_SETSEL, idx, idx);          // so o cursor; nada e selecionado
    SendMessageW(g_edit, EM_SCROLLCARET, 0, 0);
    SetFocus(g_edit);
}

static void OpenLocked(const std::wstring& path, int line)
{
    if (!HandleRecovery()) return;
    bool same = !g_path.empty() && _wcsicmp(path.c_str(), g_path.c_str()) == 0;
    if (same && g_dirty) { Present(); GoToLine(line); return; }   // mantem o que esta sendo editado

    LrcDocument d;
    LrcResult r = d.Load(path);
    if (r != LRC_OK)
    {
        Warn(r == LRC_ERR_TOO_BIG ? L"Arquivo maior que 8 MB." : L"Não foi possível ler o arquivo.");
        return;
    }
    if (d.HasNul()) { Warn(L"O arquivo contém bytes nulos e não pode ser editado sem perdas."); return; }
    if (!EnsureWindow() || !ConfirmLeave() || !g_wnd) return;
    g_session.Open(d);
    g_path = path;
    ShowSession();
    Present();
    GoToLine(line);
}

void EditorOpen(const ManagerContext& ctx, const std::wstring& path, int line)
{
    if (g_busy) { MessageBeep(MB_ICONWARNING); return; }
    g_ctx = ctx;
    g_busy = true;
    OpenLocked(path, line);
    g_busy = false;
}

bool EditorHasUnsaved(const std::wstring& path)
{
    return g_dirty && !g_path.empty() && _wcsicmp(g_path.c_str(), path.c_str()) == 0;
}

void EditorFileRenamed(const std::wstring& from, const std::wstring& to)
{
    if (g_path.empty() || _wcsicmp(g_path.c_str(), from.c_str()) != 0) return;
    g_path = to;
    if (g_dirty) g_recoveryPending = true;
    UpdateTitle();
}

void EditorQuit()
{
    // o WACUP nao permite cancelar a saida aqui: guarda uma copia de recuperacao
    WriteRecovery();
    if (g_dialog && IsWindow(g_dialog)) EndDialog(g_dialog, IDCANCEL);
    Destroy();
    g_path.clear();
    g_dirty = g_busy = g_recoveryPending = false;
}
