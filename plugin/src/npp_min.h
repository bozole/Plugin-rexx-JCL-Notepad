// npp_min.h — Minimal Notepad++ plugin interface subset.
//
// Values verified against notepad-plus-plus/master:
//   PowerEditor/src/Misc/PluginsManager/PluginInterface.h
//   PowerEditor/src/Misc/PluginsManager/Notepad_plus_msgs.h
// Only what this plugin needs is kept here.

#pragma once

#include <windows.h>

#define NPPMSG (WM_USER + 1000)
#define NPPM_GETCURRENTSCINTILLA (NPPMSG + 4)
#define NPPM_SAVECURRENTFILE (NPPMSG + 38)
#define NPPM_GETFULLPATHFROMBUFFERID (NPPMSG + 58)
#define NPPM_GETPLUGINSCONFIGDIR (NPPMSG + 46)
#define NPPM_GETCURRENTBUFFERID (NPPMSG + 60)

#define NPPN_FIRST 1000
#define NPPN_READY (NPPN_FIRST + 1)
#define NPPN_TBMODIFICATION (NPPN_FIRST + 2) // icônes de barre d'outils enregistrables
#define NPPN_FILESAVED (NPPN_FIRST + 8)
#define NPPN_BUFFERACTIVATED (NPPN_FIRST + 10)

// Ajout d'un bouton de barre d'outils (supporte le mode sombre) —
// vérifié dans Notepad_plus_msgs.h (NPPMSG + 101).
#define NPPM_ADDTOOLBARICON_FORDARKMODE (NPPMSG + 101)
struct toolbarIconsWithDarkMode {
    HBITMAP hToolbarBmp;
    HICON hToolbarIcon;
    HICON hToolbarIconDarkMode;
};

struct NppData {
    HWND _nppHandle;
    HWND _scintillaMainHandle;
    HWND _scintillaSecondHandle;
};

typedef void (*PFUNCPLUGINCMD)();

struct ShortcutKey {
    bool _isCtrl;
    bool _isAlt;
    bool _isShift;
    UCHAR _key;
};

struct FuncItem {
    wchar_t _itemName[64];
    PFUNCPLUGINCMD _pFunc;
    int _cmdID;
    bool _init2Check;
    ShortcutKey *_pShKey;
};

const int menuItemSize = sizeof(FuncItem); // 64
