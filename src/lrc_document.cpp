// lrc_document.cpp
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
#include <stdio.h>
#include <stdlib.h>
#endif
#include <string.h>
#include <algorithm>
#include "lrc_document.h"

static const size_t kMaxFile = 8 * 1024 * 1024;     // mesmo limite da reproducao

static bool IsUtf16(LrcEncoding e) { return e == LRC_UTF16_LE || e == LRC_UTF16_BE; }

static std::string BomFor(LrcEncoding e)
{
    switch (e)
    {
    case LRC_UTF8_BOM:
    case LRC_ANSI_BOM: return std::string("\xEF\xBB\xBF", 3);
    case LRC_UTF16_LE: return std::string("\xFF\xFE", 2);
    case LRC_UTF16_BE: return std::string("\xFE\xFF", 2);
    default:           return std::string();
    }
}

// UTF-8 estrito -> UTF-16; devolve false se a sequencia for invalida
static bool Utf8To16(const std::string& in, std::u16string& out)
{
    out.clear();
    const unsigned char* p = (const unsigned char*)in.data();
    size_t n = in.size(), i = 0;
    while (i < n)
    {
        unsigned c = p[i], cp, min;
        int extra;
        if (c < 0x80)                { cp = c;        extra = 0; min = 0; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; min = 0x10000; }
        else return false;
        if ((size_t)extra >= n - i) return false;
        for (int k = 1; k <= extra; k++)
        {
            if ((p[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (p[i + k] & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += extra + 1;
        if (cp < 0x10000) out.push_back((char16_t)cp);
        else
        {
            cp -= 0x10000;
            out.push_back((char16_t)(0xD800 + (cp >> 10)));
            out.push_back((char16_t)(0xDC00 + (cp & 0x3FF)));
        }
    }
    return true;
}

static bool U16ToUtf8(const std::u16string& in, std::string& out)
{
    out.clear();
    for (size_t i = 0; i < in.size(); i++)
    {
        unsigned cp = in[i];
        if (cp >= 0xD800 && cp <= 0xDFFF)
        {
            if (cp > 0xDBFF || i + 1 >= in.size() || in[i + 1] < 0xDC00 || in[i + 1] > 0xDFFF) return false;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (in[++i] - 0xDC00);
        }
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800)
        {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return true;
}

static std::u16string AnsiTo16(const std::string& b)
{
#ifdef _WIN32
    if (b.empty()) return std::u16string();
    int n = MultiByteToWideChar(CP_ACP, 0, b.data(), (int)b.size(), NULL, 0);
    if (n <= 0) return std::u16string();
    std::u16string w((size_t)n, u'\0');
    MultiByteToWideChar(CP_ACP, 0, b.data(), (int)b.size(), (wchar_t*)&w[0], n);
    return w;
#else
    std::u16string w;                               // testes: Latin-1
    for (size_t i = 0; i < b.size(); i++) w.push_back((unsigned char)b[i]);
    return w;
#endif
}

static bool U16ToAnsi(const std::u16string& s, std::string& out)
{
    out.clear();
    if (s.empty()) return true;
#ifdef _WIN32
    bool utf8Acp = GetACP() == CP_UTF8;
    if (utf8Acp) return U16ToUtf8(s, out);
    BOOL lost = FALSE;
    const wchar_t* w = (const wchar_t*)s.data();
    int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, (int)s.size(), NULL, 0, NULL, &lost);
    if (n <= 0 || lost) return false;
    out.assign((size_t)n, '\0');
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, (int)s.size(), &out[0], n, NULL, &lost);
    return !lost;
#else
    for (size_t i = 0; i < s.size(); i++)
    {
        if (s[i] > 0xFF) return false;
        out.push_back((char)s[i]);
    }
    return true;
#endif
}

void LrcDocument::Clear()
{
    enc_ = LRC_UTF8;
    lines_.clear();
    tail_.clear();
}

void LrcDocument::LoadBytes(const std::string& data)
{
    Clear();
    size_t start = 0;
    if (data.compare(0, 2, "\xFF\xFE", 2) == 0)      { enc_ = LRC_UTF16_LE; start = 2; }
    else if (data.compare(0, 2, "\xFE\xFF", 2) == 0) { enc_ = LRC_UTF16_BE; start = 2; }
    else
    {
        bool bom = data.compare(0, 3, "\xEF\xBB\xBF", 3) == 0;
        if (bom) start = 3;
        std::u16string tmp;
        if (Utf8To16(data.substr(start), tmp)) enc_ = bom ? LRC_UTF8_BOM : LRC_UTF8;
        else                                   enc_ = bom ? LRC_ANSI_BOM : LRC_ANSI;
    }

    size_t unit = IsUtf16(enc_) ? 2 : 1;
    size_t end = start + (data.size() - start) / unit * unit;
    tail_ = data.substr(end);

    // codigo do caractere que comeca em i
    auto at = [&](size_t i) -> unsigned {
        unsigned a = (unsigned char)data[i];
        if (unit == 1) return a;
        unsigned b = (unsigned char)data[i + 1];
        return enc_ == LRC_UTF16_LE ? (a | (b << 8)) : ((a << 8) | b);
    };

    size_t from = start, i = start;
    while (i < end)
    {
        unsigned c = at(i);
        if (c != '\r' && c != '\n') { i += unit; continue; }
        size_t len = unit;
        if (c == '\r' && i + unit < end && at(i + unit) == '\n') len += unit;
        LrcRawLine l;
        l.bytes = data.substr(from, i - from);
        l.eol = data.substr(i, len);
        lines_.push_back(l);
        i += len;
        from = i;
    }
    if (from < end)
    {
        LrcRawLine l;
        l.bytes = data.substr(from, end - from);
        lines_.push_back(l);
    }
}

std::string LrcDocument::Serialize() const
{
    std::string out = BomFor(enc_);
    for (size_t i = 0; i < lines_.size(); i++) { out += lines_[i].bytes; out += lines_[i].eol; }
    out += tail_;
    return out;
}

std::u16string LrcDocument::DecodeLine(const std::string& b) const
{
    std::u16string w;
    if (IsUtf16(enc_))
    {
        for (size_t i = 0; i + 1 < b.size(); i += 2)
        {
            unsigned x = (unsigned char)b[i], y = (unsigned char)b[i + 1];
            w.push_back((char16_t)(enc_ == LRC_UTF16_LE ? (x | (y << 8)) : ((x << 8) | y)));
        }
    }
    else if (enc_ == LRC_ANSI || enc_ == LRC_ANSI_BOM) w = AnsiTo16(b);
    else Utf8To16(b, w);
    return w;
}

bool LrcDocument::EncodeLine(LrcEncoding enc, const std::u16string& s, std::string& out)
{
    if (IsUtf16(enc))
    {
        out.clear();
        for (size_t i = 0; i < s.size(); i++)
        {
            char lo = (char)(s[i] & 0xFF), hi = (char)(s[i] >> 8);
            out.push_back(enc == LRC_UTF16_LE ? lo : hi);
            out.push_back(enc == LRC_UTF16_LE ? hi : lo);
        }
        return true;
    }
    if (enc == LRC_ANSI || enc == LRC_ANSI_BOM) return U16ToAnsi(s, out);
    return U16ToUtf8(s, out);
}

std::string LrcDocument::EncodedAscii(const char* s) const
{
    std::u16string w;
    while (*s) w.push_back((unsigned char)*s++);
    std::string out;
    EncodeLine(enc_, w, out);
    return out;
}

// quebra mais usada no arquivo (CRLF se nao houver nenhuma)
std::string LrcDocument::DominantEol() const
{
    const std::string c[3] = { EncodedAscii("\r\n"), EncodedAscii("\n"), EncodedAscii("\r") };
    size_t n[3] = { 0, 0, 0 };
    for (size_t i = 0; i < lines_.size(); i++)
        for (int k = 0; k < 3; k++)
            if (lines_[i].eol == c[k]) n[k]++;
    int best = 0;
    for (int k = 1; k < 3; k++) if (n[k] > n[best]) best = k;
    return c[best];
}

std::u16string LrcDocument::LineText(size_t i) const
{
    return i < lines_.size() ? DecodeLine(lines_[i].bytes) : std::u16string();
}

std::u16string LrcDocument::GetEditorText() const
{
    std::u16string out;
    for (size_t i = 0; i < lines_.size(); i++)
    {
        out += DecodeLine(lines_[i].bytes);
        if (!lines_[i].eol.empty()) out += u"\r\n";
    }
    return out;
}

LrcResult LrcDocument::SetEditorText(const std::u16string& text)
{
    struct NewLine { std::u16string s; bool brk; };
    std::vector<NewLine> nv;
    size_t from = 0;
    for (size_t i = 0; i < text.size(); i++)
    {
        if (text[i] != u'\r' && text[i] != u'\n') continue;
        NewLine l = { text.substr(from, i - from), true };
        nv.push_back(l);
        if (text[i] == u'\r' && i + 1 < text.size() && text[i + 1] == u'\n') i++;
        from = i + 1;
    }
    if (from < text.size()) { NewLine l = { text.substr(from), false }; nv.push_back(l); }

    size_t on = lines_.size(), nn = nv.size();
    std::vector<std::u16string> ov(on);
    for (size_t i = 0; i < on; i++) ov[i] = DecodeLine(lines_[i].bytes);

    // match[j] = linha original reaproveitada pela linha nova j (-1 = nenhuma)
    std::vector<long> match(nn, -1);
    size_t pre = 0;
    while (pre < on && pre < nn && ov[pre] == nv[pre].s) { match[pre] = (long)pre; pre++; }
    size_t suf = 0;
    while (suf < on - pre && suf < nn - pre && ov[on - 1 - suf] == nv[nn - 1 - suf].s)
    {
        match[nn - 1 - suf] = (long)(on - 1 - suf);
        suf++;
    }

    size_t a = on - pre - suf, b = nn - pre - suf;
    if (a && b && a <= 4000000 / b)                 // maior subsequencia comum no miolo
    {
        std::vector<int> t((a + 1) * (b + 1), 0);
        auto T = [&](size_t i, size_t j) -> int& { return t[i * (b + 1) + j]; };
        for (size_t i = a; i-- > 0; )
            for (size_t j = b; j-- > 0; )
                T(i, j) = ov[pre + i] == nv[pre + j].s ? T(i + 1, j + 1) + 1
                                                       : std::max(T(i + 1, j), T(i, j + 1));
        for (size_t i = 0, j = 0; i < a && j < b; )
        {
            if (ov[pre + i] == nv[pre + j].s) { match[pre + j] = (long)(pre + i); i++; j++; }
            else if (T(i + 1, j) >= T(i, j + 1)) i++;
            else j++;
        }
    }

    // linha alterada no lugar: aproveita a quebra da linha original correspondente
    std::vector<long> eolFrom(match);
    long prev = -1;
    for (size_t j = 0; j < nn; )
    {
        if (match[j] >= 0) { prev = match[j]; j++; continue; }
        size_t e = j;
        while (e < nn && match[e] < 0) e++;
        long next = e < nn ? match[e] : (long)on;
        if ((long)(e - j) == next - prev - 1)
            for (size_t k = j; k < e; k++) eolFrom[k] = prev + 1 + (long)(k - j);
        j = e;
    }

    std::string dom = DominantEol();
    std::vector<LrcRawLine> res(nn);
    for (size_t j = 0; j < nn; j++)
    {
        if (match[j] >= 0) res[j].bytes = lines_[match[j]].bytes;
        else if (!EncodeLine(enc_, nv[j].s, res[j].bytes)) return LRC_ERR_ENCODING;
        if (nv[j].brk)
        {
            long k = eolFrom[j];
            res[j].eol = (k >= 0 && !lines_[k].eol.empty()) ? lines_[k].eol : dom;
        }
    }
    lines_.swap(res);
    return LRC_OK;
}

LrcResult LrcDocument::ConvertTo(LrcEncoding enc)
{
    if (enc == enc_) return LRC_OK;
    std::vector<LrcRawLine> res(lines_.size());
    for (size_t i = 0; i < lines_.size(); i++)
    {
        if (!EncodeLine(enc, DecodeLine(lines_[i].bytes), res[i].bytes) ||
            !EncodeLine(enc, DecodeLine(lines_[i].eol), res[i].eol))
            return LRC_ERR_ENCODING;
    }
    lines_.swap(res);
    enc_ = enc;
    tail_.clear();
    return LRC_OK;
}

std::u16string LrcDocument::GetTag(const char* key) const
{
    size_t kl = strlen(key);
    for (size_t i = 0; i < lines_.size(); i++)
    {
        std::u16string s = DecodeLine(lines_[i].bytes);
        size_t p = 0;
        while (p < s.size() && (s[p] == u' ' || s[p] == u'\t' || s[p] == 0xFEFF)) p++;
        if (p >= s.size() || s[p] != u'[' || s.size() - p < kl + 2) continue;
        size_t k = 0;
        for (; k < kl; k++)
        {
            char16_t c = s[p + 1 + k];
            if (c >= u'A' && c <= u'Z') c = (char16_t)(c + 32);
            if (c != (unsigned char)key[k]) break;
        }
        if (k < kl || s[p + 1 + kl] != u':') continue;
        size_t v = p + kl + 2, e = s.rfind(u']');   // o valor pode conter [ ]
        if (e == std::u16string::npos || e < v) continue;
        while (v < e && s[v] == u' ') v++;
        while (e > v && s[e - 1] == u' ') e--;
        return s.substr(v, e - v);
    }
    return std::u16string();
}

bool LrcDocument::HasNul() const
{
    for (size_t i = 0; i < lines_.size(); i++)
        if (DecodeLine(lines_[i].bytes).find(u'\0') != std::u16string::npos) return true;
    return false;
}

#ifdef _WIN32
LrcResult LrcDocument::Load(const std::wstring& path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return LRC_ERR_OPEN;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return LRC_ERR_READ; }
    if (sz.QuadPart > (long long)kMaxFile) { CloseHandle(h); return LRC_ERR_TOO_BIG; }
    std::string data((size_t)sz.QuadPart, '\0');
    DWORD rd = 0;
    BOOL ok = data.empty() ? TRUE : ReadFile(h, &data[0], (DWORD)data.size(), &rd, NULL);
    CloseHandle(h);
    if (!ok || rd != data.size()) return LRC_ERR_READ;  // nunca aceitar leitura parcial
    LoadBytes(data);
    return LRC_OK;
}

LrcResult LrcDocument::Save(const std::wstring& path)
{
    std::string data = Serialize();
    std::wstring tmp;
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 100 && h == INVALID_HANDLE_VALUE; i++)
    {
        tmp = path + L".tmp" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(i);
        h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (h == INVALID_HANDLE_VALUE) return LRC_ERR_WRITE;

    DWORD wr = 0;
    BOOL ok = data.empty() ? TRUE : WriteFile(h, data.data(), (DWORD)data.size(), &wr, NULL);
    ok = ok && wr == data.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return LRC_ERR_WRITE; }

    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES)
    {
        if (attr & FILE_ATTRIBUTE_READONLY) { DeleteFileW(tmp.c_str()); return LRC_ERR_REPLACE; }
        if (ReplaceFileW(path.c_str(), tmp.c_str(), NULL, 0, NULL, NULL)) return LRC_OK;
    }
    // arquivo novo, ou sistema de arquivos sem suporte a ReplaceFile
    if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return LRC_OK;
    // se o destino sumiu, o temporario e a unica copia: nao apagar
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) DeleteFileW(tmp.c_str());
    return LRC_ERR_REPLACE;
}
#endif
