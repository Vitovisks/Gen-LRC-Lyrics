// lrc_common.h - funcoes de texto e tempos usadas por todo o plugin
#ifndef GENLRC_LRC_COMMON_H
#define GENLRC_LRC_COMMON_H

#include <stddef.h>
#include <string>
#include <vector>

struct LyricLine
{
    int          ms;
    std::wstring text;
};

#ifdef _WIN32
// le o arquivo inteiro (limite de 8 MB)
bool ReadWholeFile(const std::wstring& path, std::string& out);
// UTF-8 (com ou sem BOM), UTF-16 (com BOM) ou ANSI
std::wstring DecodeText(const std::string& b);
#endif

void Trim(std::wstring& s);
// aceita mm:ss  mm:ss.x  mm:ss.xx  mm:ss.xxx  mm:ss:xx
bool ParseTimeTag(const wchar_t* s, size_t n, int& out);
// interpretacao para REPRODUCAO: descarta informacoes. Para editar, use LrcDocument.
void ParseLrc(const std::wstring& text, std::vector<LyricLine>& out, bool& synced);

#endif
