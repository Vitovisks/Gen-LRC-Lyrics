// wacup_embed.h - interface de janela integrada do Winamp/WACUP
// (incluir depois de <windows.h>)
#ifndef GENLRC_WACUP_EMBED_H
#define GENLRC_WACUP_EMBED_H

#include <stdint.h>

// Estrutura embedWindowState do SDK Winamp (build x86). Mantida completa para
// que o WACUP possa usar os campos internos sem incompatibilidade de tamanho.
typedef struct embedWindowState embedWindowState;
typedef int (CALLBACK *FFCALLBACK)(embedWindowState*, INT, LPARAM);
struct embedWindowState
{
    HWND me;
    int flags;
    RECT r;
    void* user_ptr;
    union
    {
#pragma pack(push, 1)
        struct
        {
            embedWindowState* link;
            intptr_t attached;
            intptr_t padding1[2];
            GUID guid;
            FFCALLBACK callback;
            intptr_t padding2[52];
            intptr_t hostcount;
            intptr_t reparenting;
            void* wasabi_window;
        };
#pragma pack(pop)
        intptr_t extra_data[64];
    };
};
typedef HWND (*embedWindow_t)(embedWindowState*);

#endif
