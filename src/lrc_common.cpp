// lrc_common.cpp - codigo movido sem alteracoes do gen_lrclyrics v1.2.0
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
// usado somente pelos testes fora do Windows
#include <wchar.h>
#include <wctype.h>
#define _wcsnicmp wcsncasecmp
#define _wtoi(s) ((int)wcstol((s), NULL, 10))
#endif
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <algorithm>
#include "lrc_common.h"

#ifdef _WIN32
bool ReadWholeFile(const std::wstring& path, std::string& out)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart > 8 * 1024 * 1024)
    {
        CloseHandle(h);
        return false;
    }
    out.assign((size_t)sz.QuadPart, '\0');
    DWORD rd = 0;
    BOOL ok = TRUE;
    if (sz.QuadPart > 0) ok = ReadFile(h, &out[0], (DWORD)sz.QuadPart, &rd, NULL);
    CloseHandle(h);
    out.resize(rd);
    return ok != 0;
}

// UTF-8 (com ou sem BOM), UTF-16 (com BOM) ou ANSI
std::wstring DecodeText(const std::string& b)
{
    const unsigned char* u = (const unsigned char*)b.data();
    size_t n = b.size();

    // UTF-16 LE
    if (n >= 2 && u[0] == 0xFF && u[1] == 0xFE)
        return std::wstring((const wchar_t*)(u + 2), (n - 2) / 2);

    // UTF-16 BE
    if (n >= 2 && u[0] == 0xFE && u[1] == 0xFF)
    {
        std::wstring w((n - 2) / 2, L'\0');
        for (size_t i = 0; i < w.size(); i++)
            w[i] = (wchar_t)((u[2 + 2 * i] << 8) | u[3 + 2 * i]);
        return w;
    }

    const char* p = b.data();
    int len = (int)n;
    if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) { p += 3; len -= 3; }
    if (len <= 0) return std::wstring();

    UINT  cp = CP_UTF8;
    DWORD fl = MB_ERR_INVALID_CHARS;
    int wl = MultiByteToWideChar(cp, fl, p, len, NULL, 0);
    if (wl == 0)                       // nao e UTF-8 valido -> ANSI
    {
        cp = CP_ACP;
        fl = 0;
        wl = MultiByteToWideChar(cp, fl, p, len, NULL, 0);
    }
    std::wstring w((size_t)wl, L'\0');
    if (wl > 0) MultiByteToWideChar(cp, fl, p, len, &w[0], wl);
    return w;
}
#endif

void Trim(std::wstring& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n' || s[a] == 0xFEFF || s[a] == 0x3000)) a++;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n' || s[b - 1] == 0x3000)) b--;
    s = s.substr(a, b - a);
}

// ---------------------------------------------------------------------------
// Interpretacao do .lrc (ou de qualquer texto no formato LRC)
// ---------------------------------------------------------------------------
// aceita mm:ss  mm:ss.x  mm:ss.xx  mm:ss.xxx  mm:ss:xx
bool ParseTimeTag(const wchar_t* s, size_t n, int& out)
{
    size_t i = 0, st = 0;
    long mm = 0, ss = 0, frac = 0;
    int  fd = 0;

    while (i < n && s[i] >= L'0' && s[i] <= L'9') { mm = mm * 10 + (s[i] - L'0'); i++; if (i - st > 4) return false; }
    if (i == st || i >= n || s[i] != L':') return false;
    i++;
    st = i;
    while (i < n && s[i] >= L'0' && s[i] <= L'9') { ss = ss * 10 + (s[i] - L'0'); i++; if (i - st > 3) return false; }
    if (i == st) return false;

    if (i < n && (s[i] == L'.' || s[i] == L':'))
    {
        i++;
        st = i;
        while (i < n && s[i] >= L'0' && s[i] <= L'9')
        {
            if (fd < 3) { frac = frac * 10 + (s[i] - L'0'); fd++; }
            i++;
        }
        if (i == st) return false;
        while (fd < 3) { frac *= 10; fd++; }
    }
    if (i != n) return false;

    out = (int)(mm * 60000 + ss * 1000 + frac);
    return true;
}

void ParseLrc(const std::wstring& text, std::vector<LyricLine>& out, bool& synced)
{
    out.clear();
    synced = false;

    int offset = 0;
    std::vector<std::wstring> plain;

    size_t pos = 0, n = text.size();
    while (pos <= n)
    {
        size_t e = text.find(L'\n', pos);
        if (e == std::wstring::npos) e = n;
        std::wstring line = text.substr(pos, e - pos);
        pos = e + 1;

        Trim(line);
        if (line.empty())
        {
            // linha em branco: separa estrofes quando o texto nao tem tempos
            if (!plain.empty() && !plain.back().empty()) plain.push_back(std::wstring());
            continue;
        }

        std::vector<int> times;
        bool meta = false;
        size_t k = 0;

        while (k < line.size() && line[k] == L'[')
        {
            size_t c = line.find(L']', k);
            if (c == std::wstring::npos) break;

            std::wstring tag = line.substr(k + 1, c - k - 1);
            int t = 0;
            if (ParseTimeTag(tag.c_str(), tag.size(), t))
            {
                times.push_back(t);
            }
            else
            {
                if (tag.size() > 7 && _wcsnicmp(tag.c_str(), L"offset:", 7) == 0)
                    offset = _wtoi(tag.c_str() + 7);
                meta = true;     // [ar:..] [ti:..] [al:..] [Verso 1] etc.
            }
            k = c + 1;
        }

        std::wstring body = line.substr(k);

        // remove tags de palavra <mm:ss.xx> (LRC estendido)
        size_t a = 0;
        while ((a = body.find(L'<', a)) != std::wstring::npos)
        {
            size_t b = body.find(L'>', a);
            if (b == std::wstring::npos) break;
            std::wstring inner = body.substr(a + 1, b - a - 1);
            int tmp = 0;
            if (ParseTimeTag(inner.c_str(), inner.size(), tmp)) body.erase(a, b - a + 1);
            else a = b + 1;
        }
        Trim(body);

        if (!times.empty())
        {
            for (size_t i = 0; i < times.size(); i++)
            {
                LyricLine ll;
                ll.ms = times[i];
                ll.text = body;
                out.push_back(ll);
            }
        }
        else if (!meta && !body.empty())
        {
            plain.push_back(body);
        }
    }

    if (!out.empty())
    {
        for (size_t i = 0; i < out.size(); i++)
        {
            int v = out[i].ms - offset;      // offset positivo = letra mais cedo
            out[i].ms = v < 0 ? 0 : v;
        }
        std::stable_sort(out.begin(), out.end(),
                         [](const LyricLine& a, const LyricLine& b) { return a.ms < b.ms; });
        synced = true;
    }
    else
    {
        while (!plain.empty() && plain.back().empty()) plain.pop_back();
        for (size_t i = 0; i < plain.size(); i++)
        {
            LyricLine ll;
            ll.ms = 0;
            ll.text = plain[i];
            out.push_back(ll);
        }
        synced = false;
    }
}
