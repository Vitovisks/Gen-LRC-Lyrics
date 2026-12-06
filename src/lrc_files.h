// lrc_files.h - operacoes com arquivos .lrc
#ifndef GENLRC_LRC_FILES_H
#define GENLRC_LRC_FILES_H

#include <string>

enum LrcNameError { NAME_OK, NAME_EMPTY, NAME_BAD_CHAR, NAME_RESERVED, NAME_TOO_LONG };

// valida o nome digitado e acrescenta ".lrc" se faltar
LrcNameError NormalizeLrcName(const std::wstring& typed, std::wstring& out);
// conteudo inicial de um arquivo novo (so metadados; "Artista - Titulo" preenche ar/ti)
std::u16string NewLrcText(const std::u16string& baseName);

#ifdef _WIN32
#include <windows.h>
// true se 'lrc' e o arquivo de letra que o plugin procura para a musica 'track'
bool  IsLyricsOfTrack(const std::wstring& lrc, const std::wstring& track);
// nenhuma das funcoes sobrescreve um arquivo existente. Retorno: codigo do Windows.
DWORD CreateNewLrc(const std::wstring& path, const std::string& bytes);
DWORD RenameLrc(const std::wstring& from, const std::wstring& to);
// a Lixeira so e garantida em unidades fixas
bool  HasRecycleBin(const std::wstring& path);
bool  SendToRecycleBin(HWND owner, const std::wstring& path);
#endif

#endif
