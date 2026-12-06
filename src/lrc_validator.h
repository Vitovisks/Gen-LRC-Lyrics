// lrc_validator.h - validador de arquivos .lrc (SOMENTE LEITURA)
//
// Analisa um LrcDocument sem alterar nada: o documento e recebido por const&.
#ifndef GENLRC_LRC_VALIDATOR_H
#define GENLRC_LRC_VALIDATOR_H

#include <string>
#include <vector>
#include "lrc_document.h"

enum LrcSeverity { LRC_SEV_INFO = 0, LRC_SEV_WARNING = 1, LRC_SEV_ERROR = 2 };

struct LrcIssue
{
    LrcSeverity    severity;
    int            line;            // 1 = primeira linha; 0 = o arquivo como um todo
    std::u16string message;
    std::u16string suggestion;      // pode ser vazia
};

struct LrcReport
{
    std::vector<LrcIssue>       issues;     // problemas por linha, depois as informacoes
    int                         errors, warnings, infos;
    int                         lineCount, timestampCount, lyricLineCount;
    bool                        hasOffset;
    int                         offsetMs;
    bool                        truncated;  // havia mais ocorrencias do que o limite da lista
    std::u16string              encoding;
    std::vector<std::u16string> metadata;   // "ar=Banda", na ordem do arquivo

    LrcReport() : errors(0), warnings(0), infos(0), lineCount(0), timestampCount(0),
                  lyricLineCount(0), hasOffset(false), offsetMs(0), truncated(false) {}
};

void ValidateLrc(const LrcDocument& doc, LrcReport& report);

#endif
