// lrc_manager.h - LRC File Manager 
#ifndef GENLRC_LRC_MANAGER_H
#define GENLRC_LRC_MANAGER_H

#include <windows.h>
#include <string>

// o que o gerenciador precisa do plugin (ponteiros: sempre o valor atual)
struct ManagerContext
{
    HWND                hwndWA;
    HINSTANCE           hInst;
    const std::wstring* iniPath;
    const std::wstring* currentTrack;
    const COLORREF*     colorBg;
    const COLORREF*     colorText;
    const COLORREF*     colorCurrent;
    void              (*lyricsChanged)();       // pede para recarregar a letra atual
};

void ManagerShow(const ManagerContext& ctx);    // cria na primeira vez
void ManagerQuit();                             // salva a posicao e destroi

#endif
