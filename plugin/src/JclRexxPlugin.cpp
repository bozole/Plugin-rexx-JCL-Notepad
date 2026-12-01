// JclRexxPlugin.cpp — Notepad++ plugin entry point.
//
// Uses a Scintilla container lexer (SCI_SETILEXER with a null ILexer5) so the
// plugin itself performs the styling when Scintilla sends SCN_STYLENEEDED.
// Because Notepad++ re-associates its own lexer on every buffer activation,
// the highlighting is re-applied on NPPN_BUFFERACTIVATED, either from the
// manual override map or from the file extension.

#include "npp_min.h"
#include "sci_min.h"
#include "JclRexxLexer.h"
#include "JclRexxTransfert.h"

#include <map>
#include <string>

static NppData g_npp{};
static std::map<uptr_t, LangMode> g_modes;
static LangMode g_hwndMode[2] = { LANG_NONE, LANG_NONE };
static bool g_reapplyUI[2] = { false, false };

static const wchar_t *const kJclExt[]  = { L".jcl", L".jcls", L".proc", nullptr };
static const wchar_t *const kRexxExt[] = { L".rexx", L".rex", L".exec", nullptr };

static HWND CurrentSci() {
    int which = -1;
    ::SendMessage(g_npp._nppHandle, NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&which));
    if (which != 0 && which != 1) return nullptr;
    return which == 0 ? g_npp._scintillaMainHandle : g_npp._scintillaSecondHandle;
}

static int SciIndex(HWND h) {
    if (h == g_npp._scintillaMainHandle) return 0;
    if (h == g_npp._scintillaSecondHandle) return 1;
    return -1;
}

static uptr_t CurrentBufferId() {
    return static_cast<uptr_t>(::SendMessage(g_npp._nppHandle, NPPM_GETCURRENTBUFFERID, 0, 0));
}

static std::wstring PathOfBuffer(uptr_t id) {
    LRESULT n = ::SendMessage(g_npp._nppHandle, NPPM_GETFULLPATHFROMBUFFERID,
                              static_cast<WPARAM>(id), 0);
    if (n <= 0) return std::wstring();
    std::wstring path(static_cast<size_t>(n) + 1, L'\0');
    ::SendMessage(g_npp._nppHandle, NPPM_GETFULLPATHFROMBUFFERID, static_cast<WPARAM>(id),
                  reinterpret_cast<LPARAM>(path.data()));
    path.resize(static_cast<size_t>(n));
    return path;
}

static LangMode ModeFromPath(const std::wstring &path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return LANG_NONE;
    std::wstring ext = path.substr(dot);
    for (int i = 0; kJclExt[i]; ++i)
        if (_wcsicmp(ext.c_str(), kJclExt[i]) == 0) return LANG_JCL;
    for (int i = 0; kRexxExt[i]; ++i)
        if (_wcsicmp(ext.c_str(), kRexxExt[i]) == 0) return LANG_REXX;
    return LANG_NONE;
}

static void SetStyle(HWND h, LangMode m) {
    ::SendMessage(h, SCI_SETILEXER, 0, 0);
    JclRexx::ApplyStyles(h, m);
    ::SendMessage(h, SCI_CLEARDOCUMENTSTYLE, 0, 0);
    Sci_Position len = static_cast<Sci_Position>(::SendMessage(h, SCI_GETLENGTH, 0, 0));
    JclRexx::StyleRange(h, 0, len, m);
}

static void ApplyToCurrentBuffer(LangMode m) {
    HWND h = CurrentSci();
    if (!h) return;
    uptr_t id = CurrentBufferId();
    g_modes[id] = m;
    int idx = SciIndex(h);
    if (idx >= 0) g_hwndMode[idx] = m;
    SetStyle(h, m);
}

static void OnBufferActivated(uptr_t id) {
    auto it = g_modes.find(id);
    LangMode m = LANG_NONE;
    if (it != g_modes.end()) {
        m = it->second;
    } else {
        m = ModeFromPath(PathOfBuffer(id));
        if (m != LANG_NONE) g_modes[id] = m;
    }
    HWND h = CurrentSci();
    if (!h) return;
    int idx = SciIndex(h);
    if (idx >= 0) g_hwndMode[idx] = m;
    if (m != LANG_NONE) {
        SetStyle(h, m);
        if (idx >= 0) g_reapplyUI[idx] = true;
    } else {
        // Document non géré (ex. nouveau fichier sans extension) : rendre au
        // thème N++ les couleurs d'éléments posées précédemment sur cette
        // vue Scintilla, sinon la bande noire de ligne courante persiste.
        JclRexx::ResetViewColours(h);
    }
}

static void CmdApplyJcl()  { ApplyToCurrentBuffer(LANG_JCL); }
static void CmdSendZosMenu() { JclRexx::CmdSendZos(g_npp); }
static void CmdApplyRexx() { ApplyToCurrentBuffer(LANG_REXX); }

// Raccourci clavier de « Envoyer vers z/OS... » : Ctrl+Alt+Z (modifiable
// dans Paramètres > Carte des raccourcis > Plugin commands).
static ShortcutKey g_skSendZos = { true, true, false, 'Z' };

static void CmdReapply() {
    HWND h = CurrentSci();
    if (!h) return;
    uptr_t id = CurrentBufferId();
    auto it = g_modes.find(id);
    LangMode m = (it != g_modes.end()) ? it->second : ModeFromPath(PathOfBuffer(id));
    if (m != LANG_NONE) ApplyToCurrentBuffer(m);
}

static void CmdDisable() {
    HWND h = CurrentSci();
    if (!h) return;
    g_modes.erase(CurrentBufferId());
    int idx = SciIndex(h);
    if (idx >= 0) g_hwndMode[idx] = LANG_NONE;
    ::SendMessage(h, SCI_CLEARDOCUMENTSTYLE, 0, 0);
    ::SendMessage(h, SCI_STYLECLEARALL, 0, 0);
    JclRexx::ResetViewColours(h);
    if (idx >= 0) g_reapplyUI[idx] = false;
}

static void CmdDiagnostic() {
    uptr_t id = CurrentBufferId();
    std::wstring path = PathOfBuffer(id);
    LangMode m = ModeFromPath(path);
    const wchar_t *modeStr = m == LANG_JCL ? L"JCL" : (m == LANG_REXX ? L"REXX" : L"aucun");
    const wchar_t *why = path.empty() ? L" (chemin vide : fichier non enregistré ?)"
                                      : (m == LANG_NONE ? L" (extension non reconnue)" : L"");
    std::wstring msg = L"BufferID : " + std::to_wstring(static_cast<unsigned long long>(id)) +
                       L"\n\nChemin : " + (path.empty() ? L"(vide)" : path) +
                       L"\n\nMode détecté : " + modeStr + why +
                       L"\n\nExtensions reconnues :\n  JCL  : .jcl .jcls .proc\n  REXX : .rexx .rex .exec\n\n"
                       L"Si le mode est correct mais que rien ne se colore, la DLL installée est "
                       L"probablement une ancienne version (voir À propos : v2.15 attendu).";
    ::MessageBoxW(g_npp._nppHandle, msg.c_str(),
                  L"JCL/REXX ISPF — Diagnostic", MB_OK | MB_ICONINFORMATION);
}

static void CmdAbout() {
    ::MessageBoxW(g_npp._nppHandle,
                  L"Coloration syntaxique JCL / REXX type ISPF (z/OS TSO)\n"
                  L"Lexer conteneur Scintilla — compatible Notepad++ 8.4+ (Scintilla 5)\n"
                  L"Version du plugin : 2.15 (palette ISPF 3270 + transfert z/OS + lignes de marge,\n"
                  L"raccourci Ctrl+Alt+Z + bouton de barre d'outils)\n\n"
                  L"Menu : Coloration JCL, Coloration REXX, Envoyer vers z/OS,\n"
                  L"Réappliquer, Désactiver, Diagnostic.",
                  L"JCL/REXX ISPF — À propos", MB_OK | MB_ICONINFORMATION);
}

static FuncItem g_funcs[] = {
    { L"Coloration JCL (ISPF)",  CmdApplyJcl,  0, false, nullptr },
    { L"Coloration REXX (ISPF)", CmdApplyRexx, 0, false, nullptr },
    { L"Envoyer vers z/OS...",  CmdSendZosMenu, 0, false, &g_skSendZos },
    { L"Réappliquer",            CmdReapply,   0, false, nullptr },
    { L"Désactiver",             CmdDisable,   0, false, nullptr },
    { L"Diagnostic",             CmdDiagnostic, 0, false, nullptr },
    { L"À propos",               CmdAbout,     0, false, nullptr },
};

extern "C" __declspec(dllexport) void setInfo(NppData data) {
    g_npp = data;
}

extern "C" __declspec(dllexport) const wchar_t *getName() {
    return L"JCL/REXX ISPF";
}

extern "C" __declspec(dllexport) FuncItem *getFuncsArray(int *nb) {
    *nb = static_cast<int>(sizeof(g_funcs) / sizeof(g_funcs[0]));
    return g_funcs;
}

extern "C" __declspec(dllexport) void beNotified(SCNotification *scn) {
    if (!scn) return;
    if (scn->nmhdr.code == SCN_MODIFIED) {
        if (scn->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) {
            HWND h = scn->nmhdr.hwndFrom;
            int idx = SciIndex(h);
            if (idx >= 0 && g_hwndMode[idx] != LANG_NONE && !g_reapplyUI[idx]) {
                Sci_Position pos = scn->position >= 0 ? scn->position : 0;
                Sci_Position line = static_cast<Sci_Position>(
                    ::SendMessage(h, SCI_LINEFROMPOSITION, static_cast<WPARAM>(pos), 0));
                if (line > 0) --line;
                Sci_Position start = static_cast<Sci_Position>(
                    ::SendMessage(h, SCI_POSITIONFROMLINE, static_cast<WPARAM>(line), 0));
                Sci_Position len = static_cast<Sci_Position>(::SendMessage(h, SCI_GETLENGTH, 0, 0));
                JclRexx::StyleRange(h, start, len, g_hwndMode[idx]);
            }
        }
        return;
    }
    if (scn->nmhdr.code == SCN_STYLENEEDED) {
        HWND h = scn->nmhdr.hwndFrom;
        int idx = SciIndex(h);
        LangMode m = idx >= 0 ? g_hwndMode[idx] : LANG_NONE;
        if (m != LANG_NONE) {
            Sci_Position start = static_cast<Sci_Position>(::SendMessage(h, SCI_GETENDSTYLED, 0, 0));
            Sci_Position len = static_cast<Sci_Position>(::SendMessage(h, SCI_GETLENGTH, 0, 0));
            JclRexx::StyleRange(h, start, len, m);
        }
        return;
    }
    if (scn->nmhdr.code == SCN_UPDATEUI) {
        HWND h = scn->nmhdr.hwndFrom;
        int idx = SciIndex(h);
        if (idx >= 0) {
            LangMode m = g_hwndMode[idx];
            if (m != LANG_NONE) {
                JclRexx::ApplyCaret(h);
                if (g_reapplyUI[idx]) {
                    g_reapplyUI[idx] = false;
                    SetStyle(h, m);
                } else {
                    Sci_Position endStyled = static_cast<Sci_Position>(::SendMessage(h, SCI_GETENDSTYLED, 0, 0));
                    Sci_Position len = static_cast<Sci_Position>(::SendMessage(h, SCI_GETLENGTH, 0, 0));
                    if (endStyled < len) JclRexx::StyleRange(h, endStyled, len, m);
                }
            }
        }
        return;
    }
    if (scn->nmhdr.code == NPPN_BUFFERACTIVATED) {
        OnBufferActivated(static_cast<uptr_t>(scn->nmhdr.idFrom));
        return;
    }
    if (scn->nmhdr.code == NPPN_READY) {
        OnBufferActivated(CurrentBufferId());
        return;
    }
    if (scn->nmhdr.code == NPPN_TBMODIFICATION) {
        // Bouton « Envoyer vers z/OS » dans la barre d'outils (index 2).
        JclRexx::AddToolbarIcon(g_npp, g_funcs[2]._cmdID);
        return;
    }
    if (scn->nmhdr.code == NPPN_FILESAVED) {
        uptr_t id = static_cast<uptr_t>(scn->nmhdr.idFrom);
        if (g_modes.find(id) == g_modes.end() && id == CurrentBufferId()) {
            LangMode m = ModeFromPath(PathOfBuffer(id));
            if (m != LANG_NONE) ApplyToCurrentBuffer(m);
        }
    }
}

extern "C" __declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM) {
    return TRUE;
}

extern "C" __declspec(dllexport) BOOL isUnicode() {
    return TRUE;
}
