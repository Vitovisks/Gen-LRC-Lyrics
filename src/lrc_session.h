// lrc_session.h - estado de uma edicao (sem interface: testavel fora do Windows)
#ifndef GENLRC_LRC_SESSION_H
#define GENLRC_LRC_SESSION_H

#include "lrc_document.h"

struct LrcSession
{
    LrcDocument    doc;         // documento na forma da ultima abertura/gravacao
    std::u16string saved;       // texto do editor correspondente
    std::string    disk;        // bytes que se espera encontrar no arquivo
    bool           forced;      // restaurado de copia: ainda nao esta no arquivo

    LrcSession() : forced(false) {}
    void Open(const LrcDocument& d);
    void Restore(const LrcDocument& recovered, const std::string& onDisk);
    bool Dirty(const std::u16string& text) const { return forced || text != saved; }
    // monta em 'out' o que deve ser gravado, sem alterar a sessao.
    // Sem mudancas, 'out' e identico ao original byte a byte.
    LrcResult Build(const std::u16string& text, bool toUtf8, LrcDocument& out) const;
    void Commit(const LrcDocument& written);        // depois de gravar com sucesso
};

#endif
