// lrc_manager.cpp - LRC File Manager
//
// Janela propria dentro de uma moldura do WACUP (IPC_GET_EMBEDIF). Lista os
// .lrc da pasta da musica atual ou de uma pasta escolhida.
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
#include <shellapi.h>
#include <ole2.h>
#include <shlobj.h>
#include <stdio.h>
#include <wchar.h>
#include <vector>
#include <algorithm>
#include "lrc_manager.h"
#include "lrc_document.h"
#include "lrc_files.h"
#include "lrc_editor.h"
#include "lrc_validator_window.h"
#include "wacup_embed.h"

#define WM_WA_IPC        WM_USER
#define IPC_GET_EMBEDIF  505

static const wchar_t kMgrClass[] = L"WACUP_LrcManagerWnd";
enum { IDM_LIST = 100, IDM_FOLDER_CUR, IDM_FOLDER_PICK, IDM_SUBDIRS,
       IDM_OPEN, IDM_NEW, IDM_RENAME, IDM_DELETE, IDM_VALIDATE, IDM_EXPLORE, IDM_REFRESH };

struct MgrButton { int id; const wchar_t* text; bool enabled; };
static const MgrButton kSide[] = {
    { IDM_FOLDER_CUR,  L"Pasta da música atual", true  },
    { IDM_FOLDER_PICK, L"Escolher pasta...",          true  },
    { IDM_SUBDIRS,     L"\u2610 Incluir subpastas",    true  },
};
static const MgrButton kBottom[] = {
    { IDM_OPEN,     L"Abrir",       true  },
    { IDM_NEW,      L"Novo",        false },
    { IDM_RENAME,   L"Renomear",    false },
    { IDM_DELETE,   L"Excluir",     false },
    { IDM_VALIDATE, L"Validar LRC", true  },
    { IDM_EXPLORE,  L"Abrir pasta", false },
    { IDM_REFRESH,  L"Atualizar",   true  },
};
static const int kSideCount   = sizeof(kSide) / sizeof(kSide[0]);
static const int kBottomCount = sizeof(kBottom) / sizeof(kBottom[0]);

struct Column { const wchar_t* name; int width; };
static const Column kColumns[] = {
    { L"Arquivo", 190 }, { L"Artista", 120 }, { L"Título", 150 },
    { L"Tamanho", 70 },  { L"Modificado", 115 }, { L"Local", 260 },
};
static const int kColumnCount = sizeof(kColumns) / sizeof(kColumns[0]);

struct Entry
{
    std::wstring file, artist, title, size, date, folder;
    bool current;
};

static ManagerContext     g_ctx;
static HWND               g_wnd = NULL, g_frame = NULL, g_list = NULL;
static embedWindowState*  g_state = NULL;
static WNDPROC            g_oldFrameProc = NULL;
static HFONT              g_font = NULL;
static HBRUSH             g_brush = NULL;
static int                g_dpi = 96;
static std::vector<Entry> g_entries;
static std::wstring       g_folder, g_shownTrack, g_info;
static std::wstring       g_picked;                 // vazio = seguir a musica atual
static bool               g_subdirs = false;
static bool               g_truncated = false;
static bool               g_busy = false;           // dialogo aberto: nao recarregar
static HWND               g_dialog = NULL;
static HANDLE             g_watch = INVALID_HANDLE_VALUE;
static DWORD              g_changedAt = 0;          // mudanca na pasta aguardando recarga

static const size_t kMaxFiles = 3000;               // evita travar o WACUP em pastas enormes
static const int    kMaxDirs  = 5000;
static const DWORD  kMaxScanMs = 5000;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

static int IniInt(const wchar_t* key, int def)
{
    return (int)GetPrivateProfileIntW(L"manager", key, def, g_ctx.iniPath->c_str());
}

static void PutIni(const wchar_t* key, int v)
{
    wchar_t b[32];
    _snwprintf(b, 32, L"%d", v);
    b[31] = 0;
    WritePrivateProfileStringW(L"manager", key, b, g_ctx.iniPath->c_str());
}


static COLORREF Blend(COLORREF a, COLORREF b, int pct)      // pct = quanto de b
{
    return RGB((GetRValue(a) * (100 - pct) + GetRValue(b) * pct) / 100,
               (GetGValue(a) * (100 - pct) + GetGValue(b) * pct) / 100,
               (GetBValue(a) * (100 - pct) + GetBValue(b) * pct) / 100);
}
static COLORREF Bg()      { return *g_ctx.colorBg; }
static COLORREF Text()    { return *g_ctx.colorText; }
static COLORREF Current() { return *g_ctx.colorCurrent; }
static COLORREF Panel()   { return Blend(Bg(), Text(), 10); }
static COLORREF Line()    { return Blend(Bg(), Text(), 30); }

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
    DrawTextW(dc, t.c_str(), -1, &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

// ---------------------------------------------------------------------------
// Listagem
// ---------------------------------------------------------------------------
static std::wstring FolderOf(const std::wstring& file)
{
    if (file.find(L"://") != std::wstring::npos) return std::wstring();
    size_t s = file.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring() : file.substr(0, s);
}

static std::wstring StripExt(const std::wstring& name)
{
    size_t d = name.find_last_of(L'.');
    size_t s = name.find_last_of(L"\\/");
    if (d == std::wstring::npos || (s != std::wstring::npos && d < s)) return name;
    return name.substr(0, d);
}

static std::wstring Wide(const std::u16string& s)
{
    return std::wstring((const wchar_t*)s.data(), s.size());
}

static Entry MakeEntry(const WIN32_FIND_DATAW& fd, const std::wstring& folder)
{
    Entry e;
    e.file = fd.cFileName;
    e.folder = folder;
    std::wstring full = folder + L"\\" + e.file, base = StripExt(e.file);

    LrcDocument doc;
    if (doc.Load(full) == LRC_OK)
    {
        e.artist = Wide(doc.GetTag("ar"));
        e.title  = Wide(doc.GetTag("ti"));
    }
    // sem metadados: usa o nome do arquivo ("Artista - Titulo")
    size_t dash = base.find(L" - ");
    if (e.artist.empty() && dash != std::wstring::npos) e.artist = base.substr(0, dash);
    if (e.title.empty()) e.title = dash != std::wstring::npos ? base.substr(dash + 3) : base;

    wchar_t buf[64];
    unsigned long long bytes = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    _snwprintf(buf, 64, L"%.1f KB", bytes / 1024.0);
    buf[63] = 0;
    e.size = buf;

    FILETIME local; SYSTEMTIME st;
    if (FileTimeToLocalFileTime(&fd.ftLastWriteTime, &local) && FileTimeToSystemTime(&local, &st))
    {
        _snwprintf(buf, 64, L"%02d/%02d/%04d %02d:%02d", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
        buf[63] = 0;
        e.date = buf;
    }
    e.current = false;
    return e;
}

static void SetCell(int row, int col, const std::wstring& text)
{
    LVITEMW it; ZeroMemory(&it, sizeof(it));
    it.iSubItem = col;
    it.pszText = const_cast<wchar_t*>(text.c_str());
    SendMessageW(g_list, LVM_SETITEMTEXTW, row, (LPARAM)&it);
}

static std::wstring FullPath(const Entry& e) { return e.folder + L"\\" + e.file; }
static std::wstring FirstCell(const Entry& e) { return (e.current ? L"\u25B6 " : L"") + e.file; }

static void MarkCurrent()
{
    size_t s = g_shownTrack.find_last_of(L"\\/");
    std::wstring name = StripExt(s == std::wstring::npos ? g_shownTrack : g_shownTrack.substr(s + 1)) + L".lrc";
    for (size_t i = 0; i < g_entries.size(); i++)       // so abre o disco se o nome bater
        g_entries[i].current = _wcsicmp(g_entries[i].file.c_str(), name.c_str()) == 0 &&
                               IsLyricsOfTrack(FullPath(g_entries[i]), g_shownTrack);
}

static void Scan(const std::wstring& dir, int depth, int& dirs, DWORD start)
{
    if (g_truncated) return;
    if (++dirs > kMaxDirs || GetTickCount() - start > kMaxScanMs) { g_truncated = true; return; }
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> sub;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            // atalhos de pasta (reparse points) ficam de fora para nao entrar em ciclo
            if (g_subdirs && wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0 &&
                !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                sub.push_back(dir + L"\\" + fd.cFileName);
            continue;
        }
        size_t n = wcslen(fd.cFileName);
        if (n < 4 || _wcsicmp(fd.cFileName + n - 4, L".lrc") != 0) continue;
        if (g_entries.size() >= kMaxFiles || GetTickCount() - start > kMaxScanMs) { g_truncated = true; break; }
        g_entries.push_back(MakeEntry(fd, dir));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (depth < 16)
        for (size_t i = 0; i < sub.size(); i++) Scan(sub[i], depth + 1, dirs, start);
}

// "C:" sozinho significaria outra coisa para o Windows
static std::wstring AsDir(const std::wstring& f)
{
    return (!f.empty() && f[f.size() - 1] == L':') ? f + L"\\" : f;
}

static void StopWatch()
{
    if (g_watch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(g_watch);
    g_watch = INVALID_HANDLE_VALUE;
    g_changedAt = 0;
}

static void StartWatch()
{
    StopWatch();
    if (g_folder.empty()) return;
    g_watch = FindFirstChangeNotificationW(AsDir(g_folder).c_str(), g_subdirs,
                  FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                  FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE);
}

static int SelectedIndex()
{
    int i = (int)SendMessageW(g_list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    return (i >= 0 && i < (int)g_entries.size()) ? i : -1;
}

static void SelectRow(int i)
{
    LVITEMW it; ZeroMemory(&it, sizeof(it));
    it.stateMask = it.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(g_list, LVM_SETITEMSTATE, i, (LPARAM)&it);
}

static void UpdateButtons()
{
    bool sel = SelectedIndex() >= 0, folder = !g_folder.empty();
    EnableWindow(GetDlgItem(g_wnd, IDM_OPEN), sel);
    EnableWindow(GetDlgItem(g_wnd, IDM_NEW), folder);
    EnableWindow(GetDlgItem(g_wnd, IDM_EXPLORE), folder);
    EnableWindow(GetDlgItem(g_wnd, IDM_RENAME), sel);
    EnableWindow(GetDlgItem(g_wnd, IDM_DELETE), sel);
}

static void UpdateInfo()
{
    wchar_t n[64];
    _snwprintf(n, 64, L"%u arquivo(s) .lrc%ls", (unsigned)g_entries.size(),
               g_truncated ? L" (lista incompleta)" : L"");
    n[63] = 0;
    if (g_folder.empty()) g_info = L"Toque uma m\u00FAsica local ou escolha uma pasta.";
    else g_info = std::wstring(n) + (g_picked.empty() ? L"  -  " : L"  -  pasta escolhida: ") + g_folder;
    InvalidateRect(g_wnd, NULL, TRUE);
}

// recarrega a lista; 'select' = caminho a selecionar (vazio = manter a selecao)
static void RefreshList(std::wstring select = std::wstring())
{
    std::wstring oldFolder = g_folder;
    int sel = SelectedIndex();
    if (select.empty() && sel >= 0) select = FullPath(g_entries[sel]);
    int top = (int)SendMessageW(g_list, LVM_GETTOPINDEX, 0, 0);

    g_shownTrack = *g_ctx.currentTrack;
    g_folder = g_picked.empty() ? FolderOf(g_shownTrack) : g_picked;
    g_entries.clear();
    g_truncated = false;
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    StartWatch();               // antes de ler, para nao perder mudancas
    int dirs = 0;
    if (!g_folder.empty()) Scan(g_folder, 0, dirs, GetTickCount());
    SetCursor(old);
    std::sort(g_entries.begin(), g_entries.end(), [](const Entry& a, const Entry& b) {
        int c = _wcsicmp(a.folder.c_str(), b.folder.c_str());
        return c ? c < 0 : _wcsicmp(a.file.c_str(), b.file.c_str()) < 0; });
    MarkCurrent();

    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g_list, LVM_DELETEALLITEMS, 0, 0);
    int found = -1;
    for (size_t i = 0; i < g_entries.size(); i++)
    {
        const Entry& e = g_entries[i];
        std::wstring first = FirstCell(e);
        LVITEMW it; ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = (int)i;
        it.pszText = const_cast<wchar_t*>(first.c_str());
        SendMessageW(g_list, LVM_INSERTITEMW, 0, (LPARAM)&it);
        SetCell((int)i, 1, e.artist);
        SetCell((int)i, 2, e.title);
        SetCell((int)i, 3, e.size);
        SetCell((int)i, 4, e.date);
        SetCell((int)i, 5, e.folder);
        if (!select.empty() && _wcsicmp(FullPath(e).c_str(), select.c_str()) == 0) found = (int)i;
    }
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    if (g_folder == oldFolder && top > 0 && !g_entries.empty())      // mantem a rolagem
    {
        SendMessageW(g_list, LVM_ENSUREVISIBLE, g_entries.size() - 1, FALSE);
        SendMessageW(g_list, LVM_ENSUREVISIBLE, std::min<int>(top, (int)g_entries.size() - 1), FALSE);
    }
    if (found >= 0) { SelectRow(found); SendMessageW(g_list, LVM_ENSUREVISIBLE, found, FALSE); }
    InvalidateRect(g_list, NULL, TRUE);
    UpdateButtons();
    UpdateInfo();
}

// troca de faixa: so rele o disco se a pasta exibida mudar
static void OnTrackChanged()
{
    if (g_picked.empty() && FolderOf(*g_ctx.currentTrack) != g_folder) { RefreshList(); return; }
    g_shownTrack = *g_ctx.currentTrack;
    MarkCurrent();
    for (size_t i = 0; i < g_entries.size(); i++) SetCell((int)i, 0, FirstCell(g_entries[i]));
    InvalidateRect(g_list, NULL, TRUE);
}

// ---------------------------------------------------------------------------
// Dialogo para digitar um nome de arquivo
// ---------------------------------------------------------------------------
struct NameBox { const wchar_t* title; std::wstring prompt, value; };

static void DlgChild(HWND dlg, const wchar_t* cls, const wchar_t* text, DWORD style, DWORD ex,
                     int id, int x, int y, int w, int h)
{
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h),
                             dlg, (HMENU)(INT_PTR)id, g_ctx.hInst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
}

static INT_PTR CALLBACK NameProc(HWND dlg, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INITDIALOG)
    {
        NameBox* nb = (NameBox*)l;
        SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)nb);
        g_dialog = dlg;
        SetWindowTextW(dlg, nb->title);
        RECT r = { 0, 0, S(420), S(150) };
        AdjustWindowRectEx(&r, (DWORD)GetWindowLongPtrW(dlg, GWL_STYLE), FALSE,
                           (DWORD)GetWindowLongPtrW(dlg, GWL_EXSTYLE));
        RECT o; GetWindowRect(g_frame, &o);
        SetWindowPos(dlg, NULL, o.left + S(40), o.top + S(40), r.right - r.left, r.bottom - r.top, SWP_NOZORDER);
        DlgChild(dlg, L"STATIC", nb->prompt.c_str(), SS_NOPREFIX, 0, -1, 12, 10, 396, 56);
        DlgChild(dlg, L"EDIT", nb->value.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, 10, 12, 72, 396, 24);
        DlgChild(dlg, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, IDOK, 218, 112, 90, 26);
        DlgChild(dlg, L"BUTTON", L"Cancelar", WS_TABSTOP, 0, IDCANCEL, 318, 112, 90, 26);
        HWND e = GetDlgItem(dlg, 10);
        SendMessageW(e, EM_SETLIMITTEXT, 255, 0);
        SetFocus(e);
        size_t dot = nb->value.find_last_of(L'.');          // seleciona sem a extensao
        SendMessageW(e, EM_SETSEL, 0, dot == std::wstring::npos ? -1 : (LPARAM)dot);
        return FALSE;
    }
    if (m == WM_COMMAND && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL))
    {
        if (LOWORD(w) == IDOK)
        {
            wchar_t t[300] = L"";
            GetDlgItemTextW(dlg, 10, t, 300);
            ((NameBox*)GetWindowLongPtrW(dlg, GWLP_USERDATA))->value = t;
        }
        EndDialog(dlg, LOWORD(w));
        return TRUE;
    }
    if (m == WM_DESTROY) g_dialog = NULL;
    return FALSE;
}

static HWND Owner() { return GetAncestor(g_frame, GA_ROOT); }

static void Warn(const std::wstring& text)
{
    MessageBoxW(Owner(), text.c_str(), L"LRC File Manager", MB_OK | MB_ICONWARNING);
}

static void WarnError(const wchar_t* what, DWORD err)
{
    if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)
    {
        Warn(std::wstring(what) + L"\n\nJ\u00E1 existe um arquivo com esse nome. Nada foi sobrescrito.");
        return;
    }
    wchar_t sys[300] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, err, 0, sys, 300, NULL);
    Warn(std::wstring(what) + L"\n\n" + sys);
}

// pede um nome ate ser valido; false = cancelado
static bool AskName(const wchar_t* title, const std::wstring& prompt, std::wstring& name)
{
    NameBox nb = { title, prompt, name };
    for (;;)
    {
        alignas(4) WORD t[64];
        ZeroMemory(t, sizeof(t));
        DWORD style = DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU;
        *(DWORD*)t = style;                 // modelo vazio: controles criados em WM_INITDIALOG
        t[7] = 200; t[8] = 100;             // cx, cy (ajustados depois)
        INT_PTR r = DialogBoxIndirectParamW(g_ctx.hInst, (LPCDLGTEMPLATEW)t, Owner(), NameProc, (LPARAM)&nb);
        if (r != IDOK || !g_wnd) return false;
        std::wstring ok;
        LrcNameError e = NormalizeLrcName(nb.value, ok);
        if (e == NAME_OK) { name = ok; return true; }
        Warn(e == NAME_EMPTY    ? L"Digite um nome." :
             e == NAME_BAD_CHAR ? L"O nome n\u00E3o pode conter \\ / : * ? \" < > |" :
             e == NAME_RESERVED ? L"Esse nome \u00E9 reservado pelo Windows." : L"O nome \u00E9 longo demais.");
    }
}

// ---------------------------------------------------------------------------
// Acoes
// ---------------------------------------------------------------------------
static int CALLBACK BrowseProc(HWND h, UINT m, LPARAM, LPARAM data)
{
    if (m == BFFM_INITIALIZED && data) SendMessageW(h, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

static void PickFolder()
{
    HRESULT com = OleInitialize(NULL);
    std::wstring start = AsDir(g_folder);
    wchar_t name[MAX_PATH] = L"", path[MAX_PATH] = L"";
    BROWSEINFOW bi; ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = Owner();
    bi.pszDisplayName = name;
    bi.lpszTitle = L"Escolha a pasta com arquivos .lrc";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | (SUCCEEDED(com) ? BIF_NEWDIALOGSTYLE : 0);
    bi.lpfn = BrowseProc;
    bi.lParam = start.empty() ? 0 : (LPARAM)start.c_str();
    PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
    bool ok = id && SHGetPathFromIDListW(id, path);
    if (id) CoTaskMemFree(id);
    if (SUCCEEDED(com)) OleUninitialize();
    if (!ok || !g_wnd) return;
    std::wstring p = path;
    while (!p.empty() && p[p.size() - 1] == L'\\') p.erase(p.size() - 1);
    g_picked = p;
    RefreshList();
}

static void NewFile()
{
    if (g_folder.empty()) return;
    const std::wstring folder = g_folder, track = *g_ctx.currentTrack;
    std::wstring name = L"Nova letra.lrc";
    // na pasta da musica atual, sugere o nome que o plugin vai carregar
    if (!track.empty() && _wcsicmp(FolderOf(track).c_str(), folder.c_str()) == 0)
    {
        std::wstring suggestion = StripExt(track.substr(folder.size() + 1)) + L".lrc";
        if (GetFileAttributesW((folder + L"\\" + suggestion).c_str()) == INVALID_FILE_ATTRIBUTES)
            name = suggestion;
    }
    if (!AskName(L"Novo LRC", L"Nome do novo arquivo, criado em:\n" + folder, name)) return;

    std::wstring base = StripExt(name);
    LrcDocument doc;
    if (doc.SetEditorText(NewLrcText(std::u16string(base.begin(), base.end()))) != LRC_OK) return;
    std::wstring full = folder + L"\\" + name;
    DWORD err = CreateNewLrc(full, doc.Serialize());
    if (err) { WarnError(L"N\u00E3o foi poss\u00EDvel criar o arquivo.", err); return; }
    g_ctx.lyricsChanged();
    RefreshList(full);
}

static void RenameSelected()
{
    int i = SelectedIndex();
    if (i < 0) return;
    const Entry e = g_entries[i];           // copia: a lista pode mudar
    std::wstring name = e.file;
    std::wstring prompt = L"Novo nome para:\n" + e.file;
    // verificado antes do dialogo: a faixa pode mudar enquanto se digita
    bool wasCurrent = IsLyricsOfTrack(FullPath(e), *g_ctx.currentTrack);
    if (!AskName(L"Renomear", prompt, name) || name == e.file) return;
    // mudar so maiusculas/minusculas nao impede o plugin de achar a letra
    if (_wcsicmp(name.c_str(), e.file.c_str()) != 0 &&
        (wasCurrent || IsLyricsOfTrack(FullPath(e), *g_ctx.currentTrack)))
    {
        std::wstring q = L"Este arquivo \u00E9 a letra da m\u00FAsica atual:\n" + e.file +
                         L"\n\nSe renomear para:\n" + name +
                         L"\n\no plugin deixar\u00E1 de encontrar essa letra para a m\u00FAsica.\n\nRenomear mesmo assim?";
        if (MessageBoxW(Owner(), q.c_str(), L"Renomear", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES || !g_wnd)
            return;
    }
    std::wstring to = e.folder + L"\\" + name;
    DWORD err = RenameLrc(FullPath(e), to);
    if (err) { WarnError(L"N\u00E3o foi poss\u00EDvel renomear.", err); RefreshList(); return; }
    EditorFileRenamed(FullPath(e), to);
    ValidatorFileRenamed(FullPath(e), to);
    g_ctx.lyricsChanged();
    RefreshList(to);
}

static void DeleteSelected()
{
    int i = SelectedIndex();
    if (i < 0) return;
    const Entry e = g_entries[i];
    std::wstring full = FullPath(e);
    if (!HasRecycleBin(full))
    {
        Warn(L"Esta unidade (rede ou remov\u00EDvel) n\u00E3o garante Lixeira.\nO arquivo n\u00E3o foi exclu\u00EDdo.");
        return;
    }
    std::wstring q = L"Enviar para a Lixeira?\n\n" + e.file + L"\n" + e.folder;
    if (MessageBoxW(Owner(), q.c_str(), L"Excluir", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES || !g_wnd)
        return;
    if (!SendToRecycleBin(Owner(), full)) Warn(L"O arquivo n\u00E3o foi enviado para a Lixeira.");
    else g_ctx.lyricsChanged();
    RefreshList();
}

static void ValidateSelected()
{
    int i = SelectedIndex();
    if (i < 0) { Warn(L"Selecione um arquivo .lrc na lista para validar."); return; }
    ValidatorShow(g_ctx, FullPath(g_entries[i]));
}

static void OpenSelected()
{
    int i = SelectedIndex();
    if (i >= 0) EditorOpen(g_ctx, FullPath(g_entries[i]));
}

static void Explore()
{
    if (g_folder.empty()) return;
    int i = SelectedIndex();
    if (i >= 0)
    {
        std::wstring args = L"/select,\"" + FullPath(g_entries[i]) + L"\"";
        ShellExecuteW(NULL, L"open", L"explorer.exe", args.c_str(), NULL, SW_SHOWNORMAL);
    }
    else ShellExecuteW(NULL, L"open", AsDir(g_folder).c_str(), NULL, NULL, SW_SHOWNORMAL);
}

static void OnCommand(int id)
{
    if (g_busy) return;
    g_busy = true;
    switch (id)
    {
    case IDM_FOLDER_CUR:  g_picked.clear(); RefreshList(); break;
    case IDM_FOLDER_PICK: PickFolder(); break;
    case IDM_SUBDIRS:
        g_subdirs = !g_subdirs;
        SetWindowTextW(GetDlgItem(g_wnd, IDM_SUBDIRS),
                       g_subdirs ? L"\u2611 Incluir subpastas" : L"\u2610 Incluir subpastas");
        PutIni(L"subpastas", g_subdirs ? 1 : 0);
        RefreshList();
        break;
    case IDM_OPEN:    OpenSelected(); break;
    case IDM_VALIDATE: ValidateSelected(); break;
    case IDM_NEW:     NewFile(); break;
    case IDM_RENAME:  RenameSelected(); break;
    case IDM_DELETE:  DeleteSelected(); break;
    case IDM_EXPLORE: Explore(); break;
    case IDM_REFRESH: RefreshList(); break;
    }
    g_busy = false;
}

static void OnTimer()
{
    if (g_busy || !IsWindowVisible(g_wnd)) return;
    if (g_watch != INVALID_HANDLE_VALUE && WaitForSingleObject(g_watch, 0) == WAIT_OBJECT_0)
    {
        g_changedAt = GetTickCount() | 1;
        FindNextChangeNotification(g_watch);
        return;                             // espera as gravacoes terminarem
    }
    if (g_changedAt && GetTickCount() - g_changedAt >= 900) RefreshList();
    else if (*g_ctx.currentTrack != g_shownTrack) OnTrackChanged();
}

// ---------------------------------------------------------------------------
// Visual
// ---------------------------------------------------------------------------
// cabecalho das colunas desenhado com as cores do plugin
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
                    Label(cd->hdc, kColumns[i].name, r, Current(), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                return CDRF_SKIPDEFAULT;
            }
            if (cd->dwDrawStage == CDDS_POSTPAINT)      // sobra a direita das colunas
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
    SendMessageW(g_list, LVM_SETTEXTCOLOR, 0, (LPARAM)Text());
    if (g_brush) DeleteObject(g_brush);
    g_brush = CreateSolidBrush(Bg());

    bool dark = GetRValue(Bg()) + GetGValue(Bg()) + GetBValue(Bg()) < 384;
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");          // barras de rolagem
    if (ux)
    {
        typedef HRESULT (WINAPI *PFN)(HWND, LPCWSTR, LPCWSTR);
        PFN fn = (PFN)GetProcAddress(ux, "SetWindowTheme");
        if (fn) fn(g_list, dark ? L"DarkMode_Explorer" : L"Explorer", NULL);
        FreeLibrary(ux);
    }
}

static int SideW()   { return S(170); }
static int BottomH() { return S(62); }

static void LayoutControls()
{
    RECT rc; GetClientRect(g_wnd, &rc);
    int W = rc.right, H = rc.bottom;
    for (int i = 0; i < kSideCount; i++)
        MoveWindow(GetDlgItem(g_wnd, kSide[i].id), S(8), S(30) + i * S(30), SideW() - S(16), S(25), TRUE);

    int bw = (W - S(8)) / kBottomCount;
    if (bw > S(100)) bw = S(100);
    if (bw < S(20))  bw = S(20);
    for (int i = 0; i < kBottomCount; i++)
        MoveWindow(GetDlgItem(g_wnd, kBottom[i].id), S(8) + i * bw, H - S(32), bw - S(6), S(25), TRUE);

    int lw = W - SideW(), lh = H - BottomH();
    MoveWindow(g_list, SideW(), 0, lw > 0 ? lw : 0, lh > 0 ? lh : 0, TRUE);
}

static void PaintWindow(HDC dc)
{
    RECT rc; GetClientRect(g_wnd, &rc);
    Fill(dc, rc, Bg());
    RECT side = { 0, 0, SideW(), rc.bottom - BottomH() };
    Fill(dc, side, Panel());
    RECT head = { S(8), S(6), SideW() - S(8), S(26) };
    Label(dc, L"Local", head, Current(), DT_SINGLELINE | DT_VCENTER);
    RECT note = { S(8), S(126), SideW() - S(8), side.bottom - S(4) };
    Label(dc, L"Dois cliques abrem o arquivo no editor.", note,
          Blend(Bg(), Text(), 70), DT_WORDBREAK);
    RECT line = { 0, rc.bottom - BottomH(), rc.right, rc.bottom - BottomH() + 1 };
    Fill(dc, line, Line());
    RECT info = { S(8), rc.bottom - BottomH() + S(5), rc.right - S(8), rc.bottom - S(36) };
    Label(dc, g_info, info, Text(), DT_SINGLELINE | DT_VCENTER | DT_PATH_ELLIPSIS);
}

static void DrawButton(const DRAWITEMSTRUCT* d)
{
    bool off = (d->itemState & ODS_DISABLED) != 0;
    bool down = (d->itemState & ODS_SELECTED) != 0;
    Fill(d->hDC, d->rcItem, down ? Blend(Bg(), Text(), 35) : Blend(Bg(), Text(), off ? 8 : 20));
    HBRUSH b = CreateSolidBrush(Line());
    FrameRect(d->hDC, &d->rcItem, b);
    DeleteObject(b);
    wchar_t t[64] = L"";
    GetWindowTextW(d->hwndItem, t, 64);
    Label(d->hDC, t, d->rcItem, off ? Blend(Bg(), Text(), 45) : Current(),
          DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
}

// ---------------------------------------------------------------------------
// Janela
// ---------------------------------------------------------------------------
static void AddButton(const MgrButton& b)
{
    HWND h = CreateWindowExW(0, L"BUTTON", b.text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                             0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)b.id, g_ctx.hInst, NULL);
    if (!b.enabled) EnableWindow(h, FALSE);
}

static void CreateControls()
{
    g_list = CreateWindowExW(0, WC_LISTVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                             0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)IDM_LIST, g_ctx.hInst, NULL);
    SendMessageW(g_list, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    for (int i = 0; i < kColumnCount; i++)
    {
        LVCOLUMNW c; ZeroMemory(&c, sizeof(c));
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.cx = S(kColumns[i].width);
        c.pszText = const_cast<wchar_t*>(kColumns[i].name);
        SendMessageW(g_list, LVM_INSERTCOLUMNW, i, (LPARAM)&c);
    }
    SetWindowSubclass(g_list, ListProc, 1, 0);
    for (int i = 0; i < kSideCount; i++)   AddButton(kSide[i]);
    for (int i = 0; i < kBottomCount; i++) AddButton(kBottom[i]);
    ApplyColors();
}

static LRESULT CALLBACK ManagerProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_SIZE:
        if (g_list) { LayoutControls(); InvalidateRect(h, NULL, TRUE); }
        return 0;
    case WM_CLOSE:
        // O X da moldura do WACUP manda WM_CLOSE para esta janela filha. Sem
        // tratar, o DefWindowProc a destroi e a moldura fica vazia na tela.
        ShowWindow(g_frame ? g_frame : h, SW_HIDE);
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
    case WM_TIMER:                          // troca de faixa e mudancas na pasta
        OnTimer();
        return 0;
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED) OnCommand(LOWORD(w));
        return 0;
    case WM_NOTIFY:
    {
        NMHDR* nh = (NMHDR*)l;
        if (nh->hwndFrom == g_list && nh->code == (UINT)LVN_ITEMCHANGED) UpdateButtons();
        if (nh->hwndFrom == g_list && nh->code == (UINT)NM_DBLCLK) PostMessageW(h, WM_COMMAND, IDM_OPEN, 0);
        if (nh->hwndFrom == g_list && nh->code == (UINT)NM_CUSTOMDRAW)
        {
            NMLVCUSTOMDRAW* cd = (NMLVCUSTOMDRAW*)l;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
            {
                size_t i = (size_t)cd->nmcd.dwItemSpec;
                if (i < g_entries.size() && g_entries[i].current) cd->clrText = Current();
                return CDRF_DODEFAULT;
            }
        }
        break;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK ManagerFrameProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CLOSE) { ShowWindow(h, SW_HIDE); return 0; }
    return CallWindowProcW(g_oldFrameProc, h, m, w, l);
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
    wc.lpfnWndProc = ManagerProc;
    wc.hInstance = g_ctx.hInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = kMgrClass;
    RegisterClassExW(&wc);

    // posicao salva em uma secao nova do INI; as chaves antigas nao mudam
    RECT pr; GetWindowRect(g_ctx.hwndWA, &pr);
    int x = IniInt(L"x", pr.left + 40), y = IniInt(L"y", pr.top + 40);
    int w = IniInt(L"w", S(760)), h = IniInt(L"h", S(420));
    if (w < 300 || w > 10000) w = S(760);
    if (h < 200 || h > 10000) h = S(420);
    RECT want = { x, y, x + w, y + h };
    if (!MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) { x = pr.left + 40; y = pr.top + 40; }

    g_state = (embedWindowState*)GlobalAlloc(GPTR, sizeof(embedWindowState));
    if (!g_state) return false;
    SetRect(&g_state->r, x, y, x + w, y + h);

    g_wnd = CreateWindowExW(0, kMgrClass, L"", WS_CHILD | WS_CLIPCHILDREN,
                            0, 0, w, h, g_ctx.hwndWA, NULL, g_ctx.hInst, NULL);
    if (!g_wnd) { ManagerQuit(); return false; }
    g_state->me = g_wnd;
    g_frame = embed(g_state);
    if (!g_frame || !IsWindow(g_frame)) { g_frame = NULL; ManagerQuit(); return false; }

    SetWindowTextW(g_frame, L"LRC File Manager");
    if (!IsChild(g_frame, g_wnd)) SetParent(g_wnd, g_frame);
    SetRect(&g_state->r, x, y, x + w, y + h);
    SetWindowPos(g_frame, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    g_oldFrameProc = (WNDPROC)SetWindowLongPtrW(g_frame, GWLP_WNDPROC, (LONG_PTR)ManagerFrameProc);

    CreateControls();
    g_picked.clear();                       // sempre comeca na pasta da musica atual
    g_folder.clear();
    g_subdirs = IniInt(L"subpastas", 0) != 0;
    if (g_subdirs) SetWindowTextW(GetDlgItem(g_wnd, IDM_SUBDIRS), L"\u2611 Incluir subpastas");
    LayoutControls();
    ShowWindow(g_wnd, SW_SHOW);
    SetTimer(g_wnd, 1, 500, NULL);
    return true;
}

void ManagerShow(const ManagerContext& ctx)
{
    g_ctx = ctx;
    // recria se a moldura ou o conteudo tiverem sido destruidos
    if (g_frame && (!IsWindow(g_frame) || !IsWindow(g_wnd))) ManagerQuit();
    bool created = !g_frame;
    if (created && !Create())
    {
        MessageBoxW(ctx.hwndWA, L"Não foi possível abrir o LRC File Manager.", L"Gen LRC Lyrics",
                    MB_OK | MB_ICONWARNING);
        return;
    }
    ApplyColors();                          // as cores podem ter mudado
    ShowWindow(g_wnd, SW_SHOW);
    ShowWindow(g_frame, SW_SHOW);
    // ao reabrir, mantem lista, selecao e rolagem (mudancas na pasta: ver OnTimer)
    if (created) RefreshList();
    else if (*g_ctx.currentTrack != g_shownTrack) OnTrackChanged();
    EditorCheckRecovery(g_ctx);             // alteracoes de uma sessao anterior
}

void ManagerQuit()
{
    if (g_dialog && IsWindow(g_dialog)) EndDialog(g_dialog, IDCANCEL);
    StopWatch();
    g_busy = false;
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
    if (g_ctx.hInst) UnregisterClassW(kMgrClass, g_ctx.hInst);
    if (g_font)  { DeleteObject(g_font);  g_font = NULL; }
    if (g_brush) { DeleteObject(g_brush); g_brush = NULL; }
    g_entries.clear();
}
