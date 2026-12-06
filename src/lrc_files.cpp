// lrc_files.cpp
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif
#include <wchar.h>
#include "lrc_files.h"

static wchar_t Upper(wchar_t c) { return (c >= L'a' && c <= L'z') ? (wchar_t)(c - 32) : c; }

LrcNameError NormalizeLrcName(const std::wstring& typed, std::wstring& out)
{
    size_t a = 0, b = typed.size();
    while (a < b && (typed[a] == L' ' || typed[a] == L'\t')) a++;
    while (b > a && (typed[b - 1] == L' ' || typed[b - 1] == L'\t' || typed[b - 1] == L'.')) b--;
    std::wstring n = typed.substr(a, b - a);

    bool hasExt = n.size() >= 4 && n[n.size() - 4] == L'.' && Upper(n[n.size() - 3]) == L'L' &&
                  Upper(n[n.size() - 2]) == L'R' && Upper(n[n.size() - 1]) == L'C';
    std::wstring base = hasExt ? n.substr(0, n.size() - 4) : n;
    while (!base.empty() && (base[base.size() - 1] == L' ' || base[base.size() - 1] == L'.'))
        base.erase(base.size() - 1);
    if (base.empty()) return NAME_EMPTY;

    for (size_t i = 0; i < base.size(); i++)
        if ((unsigned)base[i] < 32 || wcschr(L"\\/:*?\"<>|", base[i])) return NAME_BAD_CHAR;

    // nomes reservados do Windows (CON, NUL, COM1...), com ou sem extensao
    std::wstring stem = base.substr(0, base.find(L'.'));
    while (!stem.empty() && stem[stem.size() - 1] == L' ') stem.erase(stem.size() - 1);
    for (size_t i = 0; i < stem.size(); i++) stem[i] = Upper(stem[i]);
    if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL" ||
        (stem.size() == 4 && (stem.compare(0, 3, L"COM") == 0 || stem.compare(0, 3, L"LPT") == 0) &&
         stem[3] >= L'1' && stem[3] <= L'9'))
        return NAME_RESERVED;

    std::wstring full = base + (hasExt ? n.substr(n.size() - 4) : std::wstring(L".lrc"));
    if (full.size() > 255) return NAME_TOO_LONG;
    out = full;
    return NAME_OK;
}

std::u16string NewLrcText(const std::u16string& baseName)
{
    std::u16string artist, title = baseName;
    size_t d = baseName.find(u" - ");
    if (d != std::u16string::npos) { artist = baseName.substr(0, d); title = baseName.substr(d + 3); }
    return u"[ar:" + artist + u"]\r\n[ti:" + title + u"]\r\n[al:]\r\n";
}

#ifdef _WIN32
// caminho completo padronizado (resolve "/" misturado com "\", ".." etc.)
static std::wstring Canonical(const std::wstring& p)
{
    wchar_t buf[1024];
    DWORD n = GetFullPathNameW(p.c_str(), 1024, buf, NULL);
    return (n > 0 && n < 1024) ? std::wstring(buf, n) : p;
}

// identifica o arquivo no disco, mesmo escrito de outra forma (nome curto, unidade mapeada)
static bool FileId(const std::wstring& p, BY_HANDLE_FILE_INFORMATION& info)
{
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    BOOL ok = GetFileInformationByHandle(h, &info);
    CloseHandle(h);
    return ok && (info.nFileIndexHigh || info.nFileIndexLow);
}

bool IsLyricsOfTrack(const std::wstring& lrc, const std::wstring& track)
{
    if (track.empty() || track.find(L"://") != std::wstring::npos) return false;
    size_t dot = track.find_last_of(L'.'), slash = track.find_last_of(L"\\/");
    bool ext = dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash);
    std::wstring expected = (ext ? track.substr(0, dot) : track) + L".lrc";

    if (_wcsicmp(Canonical(lrc).c_str(), Canonical(expected).c_str()) == 0) return true;
    BY_HANDLE_FILE_INFORMATION a, b;
    return FileId(lrc, a) && FileId(expected, b) && a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}

DWORD CreateNewLrc(const std::wstring& path, const std::string& bytes)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD wr = 0, err = 0;
    if (!bytes.empty() && (!WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wr, NULL) || wr != bytes.size()))
        err = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
    CloseHandle(h);
    if (err) DeleteFileW(path.c_str());         // acabamos de criar: pode remover
    return err;
}

DWORD RenameLrc(const std::wstring& from, const std::wstring& to)
{
    return MoveFileW(from.c_str(), to.c_str()) ? 0 : GetLastError();    // falha se 'to' existir
}

bool HasRecycleBin(const std::wstring& path)
{
    if (path.size() < 3 || path[1] != L':') return false;               // rede (\\servidor)
    wchar_t root[4] = { path[0], L':', L'\\', 0 };
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

bool SendToRecycleBin(HWND owner, const std::wstring& path)
{
    if (!HasRecycleBin(path)) return false;
    std::wstring from = path;
    from.push_back(L'\0');                      // lista terminada em dois zeros
    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof(op));
    op.hwnd = owner;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    // FOF_WANTNUKEWARNING: o Windows avisa antes se for apagar de vez
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING;
    int r = SHFileOperationW(&op);
    return r == 0 && !op.fAnyOperationsAborted &&
           GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
}
#endif
