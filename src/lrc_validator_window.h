// lrc_validator_window.h - janela do validador (moldura do WACUP)
#ifndef GENLRC_LRC_VALIDATOR_WINDOW_H
#define GENLRC_LRC_VALIDATOR_WINDOW_H

#include "lrc_manager.h"

// valida o arquivo (somente leitura) e mostra o resultado; reaproveita a janela
void ValidatorShow(const ManagerContext& ctx, const std::wstring& path);
void ValidatorFileRenamed(const std::wstring& from, const std::wstring& to);
void ValidatorQuit();

#endif
