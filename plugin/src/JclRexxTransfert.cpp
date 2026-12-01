// JclRexxTransfert.cpp — envoi du fichier courant vers un PDS z/OS.
//
// Principe : le transfert lui-même est délégué au script PowerShell
// Transfert-Zos.ps1 (FTPS explicite via curl.exe, socle validé par
// l'utilisateur sur sa machine). Le plugin apporte l'ergonomie :
//   - sauvegarde du fichier courant (NPPM_SAVECURRENTFILE, NPPMSG+38) ;
//   - fenêtre de saisie : hôte, utilisateur, PDS cible, membre, mot de passe ;
//   - mémorisation du dernier hôte/utilisateur/PDS dans
//     %APPDATA%\JclRexxIspf\transfert.ini (jamais le mot de passe) ;
//   - lancement de PowerShell avec le mot de passe passé par variable
//     d'environnement ZOS_PASS (jamais en ligne de commande) puis
//     suppression immédiate de la variable.
//
// Ce module n'est pas compilé dans le harnais Linux (API Win32 réelle) :
// le harnais fournit un stub vide de CmdSendZos.

#include "JclRexxTransfert.h"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace JclRexx {

namespace {

// --- Identifiants de contrôles de la fenêtre -------------------------------
enum {
    IDC_HOST   = 1001,
    IDC_USER   = 1002,
    IDC_PDS    = 1003,
    IDC_MEMBER = 1004,
    IDC_PASS   = 1005,
};

struct DialogCtx {
    std::wstring filePath;                       // fichier courant (enregistré)
    std::wstring member;                         // membre pré-rempli
    std::wstring host, user, pds, memberOut, pass; // validés par DlgProc
};

// --- Petites utilitaires ---------------------------------------------------

std::wstring EnvVar(const wchar_t *name) {
    DWORD n = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return std::wstring();
    std::wstring v(static_cast<size_t>(n), L'\0');
    ::GetEnvironmentVariableW(name, &v[0], n);
    v.resize(wcslen(v.c_str()));
    return v;
}

std::wstring ConfigPath() {
    std::wstring dir = EnvVar(L"APPDATA");
    if (dir.empty()) return std::wstring();
    dir += L"\\JclRexxIspf";
    ::CreateDirectoryW(dir.c_str(), nullptr); // échec sans conséquence si existant
    return dir + L"\\transfert.ini";
}

std::wstring ReadConfig(const wchar_t *key, const wchar_t *def = L"") {
    std::wstring ini = ConfigPath();
    if (ini.empty()) return std::wstring(def);
    wchar_t buf[512];
    DWORD n = ::GetPrivateProfileStringW(L"transfert", key, def, buf, 512, ini.c_str());
    return std::wstring(buf, static_cast<size_t>(n));
}

void WriteConfig(const wchar_t *key, const std::wstring &value) {
    std::wstring ini = ConfigPath();
    if (!ini.empty()) ::WritePrivateProfileStringW(L"transfert", key, value.c_str(), ini.c_str());
}

// Nom de membre z/OS valide : A-Z 0-9 # $ @, 8 caractères maximum.
std::wstring SanitizeMember(const std::wstring &raw) {
    std::wstring m;
    for (wchar_t c : raw) {
        if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') ||
            c == L'#' || c == L'$' || c == L'@')
            m += c;
        if (m.size() == 8) break;
    }
    return m.empty() ? std::wstring(L"MEMBRE") : m;
}

std::wstring MemberFromPath(const std::wstring &path) {
    size_t slash = path.find_last_of(L"\\/");
    std::wstring base = (slash == std::wstring::npos) ? path : path.substr(slash + 1);
    size_t dot = base.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) base = base.substr(0, dot);
    return SanitizeMember(base);
}

std::wstring DllDir(void *addrInModule) {
    HMODULE self = nullptr;
    if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR>(addrInModule), &self) || !self)
        return std::wstring();
    wchar_t path[MAX_PATH];
    DWORD n = ::GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring p(path, static_cast<size_t>(n));
    size_t slash = p.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? std::wstring() : p.substr(0, slash + 1);
}

bool FileExists(const std::wstring &p) {
    DWORD a = ::GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring Quote(const std::wstring &s) { return L"\"" + s + L"\""; }

// --- Construction du modèle de fenêtre en mémoire ---------------------------

struct DlgBuilder {
    std::vector<BYTE> b;

    void Push(WORD v) {
        b.push_back(static_cast<BYTE>(v & 0xFF));
        b.push_back(static_cast<BYTE>(v >> 8));
    }
    void Dword(DWORD v) {
        while (b.size() % 4) b.push_back(0);
        Push(static_cast<WORD>(v & 0xFFFF));
        Push(static_cast<WORD>(v >> 16));
    }
    void WStr(const wchar_t *s) {
        while (*s) Push(static_cast<WORD>(*s++));
        Push(0);
    }
    void Item(DWORD style, DWORD ex, WORD x, WORD y, WORD cx, WORD cy, WORD id,
              WORD cls, const wchar_t *text) {
        Dword(style);
        Dword(ex);
        Push(x); Push(y); Push(cx); Push(cy); Push(id);
        Push(0xFFFF); Push(cls);              // classe = atome
        if (text && *text) WStr(text); else Push(0);
        Push(0);                              // pas de données de création
    }
};

constexpr DWORD kChild = WS_CHILD | WS_VISIBLE;
constexpr DWORD kEdit  = kChild | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;

std::vector<BYTE> BuildTemplate() {
    DlgBuilder b;
    b.Dword(WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER);
    b.Dword(0);            // extended style
    b.Push(12);            // nombre de contrôles
    b.Push(0); b.Push(0); b.Push(232); b.Push(130);
    b.Push(0);             // menu : aucun
    b.Push(0);             // classe : par défaut
    b.WStr(L"Envoyer vers z/OS");
    b.Push(9);             // taille de police
    b.Push(400);           // graisse
    b.b.push_back(0);      // italique
    b.b.push_back(0);      // charset
    b.WStr(L"Segoe UI");

    // Libellés (statiques) + champs (éditions), 2 colonnes.
    const WORD lx = 10, lw = 58, ex = 72, ew = 150, eh = 13;
    const WORD ys[5] = { 8, 27, 46, 65, 84 };
    const wchar_t *labels[5] = {
        L"Hôte z/OS :", L"Utilisateur :", L"PDS cible :",
        L"Membre :", L"Mot de passe :"
    };
    const int ids[5] = { IDC_HOST, IDC_USER, IDC_PDS, IDC_MEMBER, IDC_PASS };
    for (int i = 0; i < 5; ++i) {
        b.Item(kChild | SS_LEFT, 0, lx, static_cast<WORD>(ys[i] + 2), lw, 9,
               static_cast<WORD>(200 + i), 0x0082 /*STATIC*/, labels[i]);
        DWORD st = kEdit;
        if (ids[i] == IDC_PASS) st |= ES_PASSWORD;
        b.Item(st, WS_EX_CLIENTEDGE, ex, ys[i], ew, eh,
               static_cast<WORD>(ids[i]), 0x0080 /*EDIT*/, nullptr);
    }
    b.Item(kChild | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 72, 110, 70, 14,
           IDOK, 0x0080 /*BUTTON*/, L"Transférer");
    b.Item(kChild | WS_TABSTOP | BS_PUSHBUTTON, 0, 152, 110, 70, 14,
           IDCANCEL, 0x0080 /*BUTTON*/, L"Annuler");
    return b.b;
}

std::wstring DlgText(HWND h, int id) {
    wchar_t buf[512];
    UINT n = ::GetDlgItemTextW(h, id, buf, 512);
    return std::wstring(buf, static_cast<size_t>(n));
}

void Uppercase(std::wstring &s) {
    for (wchar_t &c : s)
        if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
}

INT_PTR CALLBACK DlgProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto ctx = reinterpret_cast<DialogCtx *>(::GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (msg) {
    case WM_INITDIALOG: {
        ctx = reinterpret_cast<DialogCtx *>(l);
        ::SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        ::SetDlgItemTextW(h, IDC_HOST, ReadConfig(L"Host").c_str());
        ::SetDlgItemTextW(h, IDC_USER, ReadConfig(L"User").c_str());
        ::SetDlgItemTextW(h, IDC_PDS, ReadConfig(L"Pds").c_str());
        ::SetDlgItemTextW(h, IDC_MEMBER, ctx->member.c_str());
        // Focus sur le premier champ vide (hôte, sinon utilisateur, sinon mot de passe).
        int first = ReadConfig(L"Host").empty() ? IDC_HOST
                  : (ReadConfig(L"User").empty() ? IDC_USER : IDC_PASS);
        ::SetFocus(::GetDlgItem(h, first));
        return FALSE; // focus déjà posé
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
            if (!ctx) return TRUE;
            ctx->host   = DlgText(h, IDC_HOST);
            ctx->user   = DlgText(h, IDC_USER);
            ctx->pds    = DlgText(h, IDC_PDS);
            ctx->memberOut = DlgText(h, IDC_MEMBER);
            ctx->pass   = DlgText(h, IDC_PASS);
            Uppercase(ctx->user);
            Uppercase(ctx->pds);
            ctx->memberOut = SanitizeMember(ctx->memberOut);
            if (ctx->host.empty() || ctx->user.empty() || ctx->pds.empty()) {
                ::MessageBoxW(h, L"Hôte, utilisateur et PDS cible sont obligatoires.",
                              L"Envoyer vers z/OS", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            if (ctx->pass.empty()) {
                ::MessageBoxW(h, L"Mot de passe requis (il n'est jamais mémorisé).",
                              L"Envoyer vers z/OS", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            ::EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(w) == IDCANCEL) { ::EndDialog(h, IDCANCEL); return TRUE; }
        break;
    case WM_CLOSE:
        ::EndDialog(h, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

} // namespace

void CmdSendZos(const NppData &npp) {
    // 1. Fichier courant : chemin nécessaire, sauvegarde automatique.
    // NB : uintptr_t et non uptr_t (défini seulement dans sci_min.h, non
    // inclus ici) ; le BufferID de N++ est un pointeur 64 bits, il faut un
    // type assez large (cf. correction v1.2 de la troncature 32 bits).
    uintptr_t id = static_cast<uintptr_t>(
        ::SendMessage(npp._nppHandle, NPPM_GETCURRENTBUFFERID, 0, 0));

    LRESULT len = ::SendMessage(npp._nppHandle, NPPM_GETFULLPATHFROMBUFFERID,
                                static_cast<WPARAM>(id), 0);
    if (len <= 0) {
        ::MessageBoxW(npp._nppHandle,
                      L"Le document courant n'est pas enregistré.\n"
                      L"Enregistrez-le d'abord (son nom devient le membre z/OS).",
                      L"Envoyer vers z/OS", MB_OK | MB_ICONWARNING);
        return;
    }
    ::SendMessage(npp._nppHandle, NPPM_SAVECURRENTFILE, 0, 0); // NPPMSG+38

    std::wstring path(static_cast<size_t>(len) + 1, L'\0');
    ::SendMessage(npp._nppHandle, NPPM_GETFULLPATHFROMBUFFERID, static_cast<WPARAM>(id),
                  reinterpret_cast<LPARAM>(path.data()));
    path.resize(static_cast<size_t>(len));

    // 2. Fenêtre de saisie (pré-remplie avec le dernier emplacement utilisé).
    DialogCtx ctx;
    ctx.filePath = path;
    ctx.member = MemberFromPath(path);

    std::vector<BYTE> tmpl = BuildTemplate();
    INT_PTR dres = ::DialogBoxIndirectParamW(::GetModuleHandleW(nullptr),
                                             reinterpret_cast<LPCDLGTEMPLATEW>(tmpl.data()),
                                             npp._nppHandle, DlgProc,
                                             reinterpret_cast<LPARAM>(&ctx));
    if (dres == static_cast<INT_PTR>(-1)) {
        // Diagnostic : la fenêtre n'a pas pu être créée (modèle invalide ?).
        // On affiche le code d'erreur au lieu de rester silencieux.
        ::MessageBoxW(npp._nppHandle,
                      (L"Ouverture de la fenêtre de transfert impossible.\n"
                       L"Code d'erreur Windows : " + std::to_wstring(::GetLastError()) +
                       L"\nMerci de signaler ce code.").c_str(),
                      L"Envoyer vers z/OS", MB_OK | MB_ICONERROR);
        return;
    }
    if (dres != IDOK)
        return;

    // 3. Mémorisation du dernier emplacement (jamais le mot de passe).
    WriteConfig(L"Host", ctx.host);
    WriteConfig(L"User", ctx.user);
    WriteConfig(L"Pds", ctx.pds);

    // 4. Script PowerShell : à côté de la DLL, sinon %APPDATA%\JclRexxIspf.
    std::wstring dir = DllDir(reinterpret_cast<void *>(&CmdSendZos));
    std::wstring script = dir + L"Transfert-Zos.ps1";
    if (!FileExists(script)) {
        std::wstring alt = EnvVar(L"APPDATA") + L"\\JclRexxIspf\\Transfert-Zos.ps1";
        if (FileExists(alt)) script = alt;
        else {
            ::MessageBoxW(npp._nppHandle,
                          (L"Script introuvable :\n" + script +
                           L"\n\nCopiez Transfert-Zos.ps1 (fourni dans le dépôt, "
                           L"dossier zos/) à côté de JclRexxIspf.dll ou dans "
                           L"%APPDATA%\\JclRexxIspf\\.").c_str(),
                          L"Envoyer vers z/OS", MB_OK | MB_ICONERROR);
            return;
        }
    }

    // 5. Mot de passe par variable d'environnement (jamais en ligne de
    //    commande) ; suppression immédiate après le lancement.
    ::SetEnvironmentVariableW(L"ZOS_PASS", ctx.pass.c_str());

    std::wstring cmd =
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File " + Quote(script) +
        L" -ZosHost " + Quote(ctx.host) +
        L" -ZosUser " + Quote(ctx.user) +
        L" -TargetPds " + Quote(ctx.pds) +
        L" -MemberName " + Quote(ctx.memberOut) +
        L" -FilePaths " + Quote(ctx.filePath);

    size_t slash = ctx.filePath.find_last_of(L"\\/");
    std::wstring workdir =
        (slash == std::wstring::npos) ? std::wstring() : ctx.filePath.substr(0, slash);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    BOOL ok = ::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                               CREATE_NEW_CONSOLE, nullptr,
                               workdir.empty() ? nullptr : workdir.c_str(), &si, &pi);
    ::SetEnvironmentVariableW(L"ZOS_PASS", nullptr); // supprimée quoi qu'il arrive

    if (!ok) {
        ::MessageBoxW(npp._nppHandle,
                      L"Impossible de lancer PowerShell.\n"
                      L"Vérifiez que powershell.exe est disponible dans le PATH.",
                      L"Envoyer vers z/OS", MB_OK | MB_ICONERROR);
        return;
    }
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
    // La fenêtre console affiche la progression et le résultat du transfert.
}

} // namespace JclRexx
