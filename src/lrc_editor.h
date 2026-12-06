// lrc_editor.h - editor LRC integrado
#ifndef GENLRC_LRC_EDITOR_H
#define GENLRC_LRC_EDITOR_H

#include "lrc_manager.h"

// abre o arquivo no editor (pergunta antes se houver alteracoes nao salvas)
// line > 0: leva o cursor ate essa linha (1 = primeira)
void EditorOpen(const ManagerContext& ctx, const std::wstring& path, int line = 0);
// true se este arquivo esta aberto no editor com alteracoes nao salvas
bool EditorHasUnsaved(const std::wstring& path);
// oferece restaurar uma copia de recuperacao deixada pela sessao anterior.
// false = ainda ha uma copia pendente (o usuario adiou a decisao)
bool EditorCheckRecovery(const ManagerContext& ctx);
void EditorFileRenamed(const std::wstring& from, const std::wstring& to);
void EditorQuit();                      // grava recuperacao se preciso e destroi

#endif
