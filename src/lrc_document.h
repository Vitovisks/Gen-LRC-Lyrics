// lrc_document.h - documento LRC ORIGINAL, para o gerenciador, editor e validador
//
// Cada linha guarda os bytes exatamente como estao no arquivo, junto com a
// propria quebra de linha. Linhas nao editadas voltam para o disco byte a byte.
#ifndef GENLRC_LRC_DOCUMENT_H
#define GENLRC_LRC_DOCUMENT_H

#include <stddef.h>
#include <string>
#include <vector>

enum LrcEncoding { LRC_UTF8, LRC_UTF8_BOM, LRC_UTF16_LE, LRC_UTF16_BE, LRC_ANSI, LRC_ANSI_BOM };
enum LrcResult
{
    LRC_OK,
    LRC_ERR_OPEN,           // nao abriu
    LRC_ERR_TOO_BIG,        // maior que 8 MB
    LRC_ERR_READ,
    LRC_ERR_ENCODING,       // ha caracteres que nao cabem na codificacao atual
    LRC_ERR_WRITE,          // falha ao gravar o temporario (original intacto)
    LRC_ERR_REPLACE         // falha na substituicao
};

struct LrcRawLine
{
    std::string bytes;      // conteudo, sem a quebra
    std::string eol;        // quebra original ("" na ultima linha sem quebra)
};

class LrcDocument
{
public:
    LrcDocument() { Clear(); }
    void Clear();                                   // documento novo: UTF-8, CRLF

    void LoadBytes(const std::string& data);
    std::string Serialize() const;

    LrcResult Load(const std::wstring& path);
    // grava em arquivo temporario e depois substitui o destino
    LrcResult Save(const std::wstring& path);

    // texto para a caixa de edicao: todas as quebras viram CRLF
    std::u16string GetEditorText() const;
    // aplica o texto editado; linhas que nao mudaram mantem bytes e quebra.
    // Em caso de LRC_ERR_ENCODING o documento nao e alterado.
    LrcResult SetEditorText(const std::u16string& text);

    // reescreve o documento em outra codificacao (decisao do usuario)
    LrcResult ConvertTo(LrcEncoding enc);

    // primeiro valor de um metadado, ex.: GetTag("ar"). Vazio se nao existir.
    std::u16string GetTag(const char* key) const;

    size_t LineCount() const { return lines_.size(); }
    std::u16string LineText(size_t i) const;

    LrcEncoding Encoding() const { return enc_; }
    bool HasNul() const;    // uma caixa de texto cortaria o conteudo: nao editar

private:
    std::u16string DecodeLine(const std::string& b) const;
    static bool EncodeLine(LrcEncoding enc, const std::u16string& s, std::string& out);
    std::string DominantEol() const;
    std::string EncodedAscii(const char* s) const;

    LrcEncoding             enc_;
    std::vector<LrcRawLine> lines_;
    std::string             tail_;      // byte solto no fim de um UTF-16 de tamanho impar
};

#endif
