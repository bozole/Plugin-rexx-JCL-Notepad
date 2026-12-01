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
// Fenêtre construite avec CreateWindowExW + boucle modale manuelle
// (pas de DLGTEMPLATE binaire : format source d'un crash difficile à
// diagnostiquer à distance). Chaque étape est tracée dans
// %APPDATA%\JclRexxIspf\transfert.log pour tout diagnostic à distance.
//
// Ce module n'est pas compilé dans le harnais Linux (API Win32 réelle) :
// le harnais fournit un stub vide de CmdSendZos.

#include "JclRexxTransfert.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace JclRexx {

namespace {

// --- Identifiants de contrôles de la fenêtre --------------------------------
enum {
    IDC_HOST   = 1001,
    IDC_USER   = 1002,
    IDC_PDS    = 1003,
    IDC_MEMBER = 1004,
    IDC_PASS   = 1005,
};

struct DialogCtx {
    std::wstring filePath;                        // fichier courant (enregistré)
    std::wstring member;                          // membre pré-rempli
    std::wstring host, user, pds, memberOut, pass; // validés par la fenêtre
    int result = 0;                               // 1 = OK, 2 = annuler, 0 = fermée
    bool done = false;                            // fin de la boucle modale
};

// --- Petites utilités ---------------------------------------------------

std::wstring EnvVar(const wchar_t *name) {
    DWORD n = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return std::wstring();
    std::wstring v(static_cast<size_t>(n), L'\0');
    ::GetEnvironmentVariableW(name, &v[0], n);
    v.resize(wcslen(v.c_str()));
    return v;
}

// Journal de diagnostic : chaque étape clé est appendue dans
// %APPDATA%\JclRexxIspf\transfert.log. En cas de plantage, le log montre
// la dernière étape réussie.
void LogStep(const wchar_t *step) {
    std::wstring dir = EnvVar(L"APPDATA");
    if (dir.empty()) return;
    dir += L"\\JclRexxIspf";
    ::CreateDirectoryW(dir.c_str(), nullptr);
    HANDLE f = ::CreateFileW((dir + L"\\transfert.log").c_str(), FILE_APPEND_DATA,
                             FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st;
    ::GetLocalTime(&st);
    wchar_t line[512];
    ::wsprintfW(line, L"[%04u-%02u-%02u %02u:%02u:%02u] %s\r\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, step);
    DWORD written = 0;
    ::WriteFile(f, line, static_cast<DWORD>(::lstrlenW(line)) * sizeof(wchar_t),
                &written, nullptr);
    ::CloseHandle(f);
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

std::wstring DlgText(HWND h, int id) {
    wchar_t buf[512];
    UINT n = ::GetDlgItemTextW(h, id, buf, 512);
    return std::wstring(buf, static_cast<size_t>(n));
}

void Uppercase(std::wstring &s) {
    for (wchar_t &c : s)
        if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
}

// --- Fenêtre de saisie (CreateWindowExW, pas de DLGTEMPLATE) ----------------

constexpr wchar_t kWndClass[] = L"JclRexxIspfTransfer";

HWND AddControl(HWND parent, const wchar_t *cls, DWORD style, DWORD ex,
                const wchar_t *text, int id, int x, int y, int cx, int cy,
                HFONT font) {
    HWND c = ::CreateWindowExW(ex, cls, text ? text : L"", WS_CHILD | WS_VISIBLE | style,
                               x, y, cx, cy, parent,
                               reinterpret_cast<HMENU>(static_cast<intptr_t>(id)),
                               nullptr, nullptr);
    if (c && font) ::SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

// Valide la saisie ; true = fermer avec OK.
bool ValidateAndClose(HWND h, DialogCtx *ctx) {
    ctx->host      = DlgText(h, IDC_HOST);
    ctx->user      = DlgText(h, IDC_USER);
    ctx->pds       = DlgText(h, IDC_PDS);
    ctx->memberOut = DlgText(h, IDC_MEMBER);
    ctx->pass      = DlgText(h, IDC_PASS);
    Uppercase(ctx->user);
    Uppercase(ctx->pds);
    ctx->memberOut = SanitizeMember(ctx->memberOut);
    if (ctx->host.empty() || ctx->user.empty() || ctx->pds.empty()) {
        ::MessageBoxW(h, L"Hôte, utilisateur et PDS cible sont obligatoires.",
                      L"Envoyer vers z/OS", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (ctx->pass.empty()) {
        ::MessageBoxW(h, L"Mot de passe requis (il n'est jamais mémorisé).",
                      L"Envoyer vers z/OS", MB_OK | MB_ICONWARNING);
        return false;
    }
    ctx->result = IDOK;
    ::DestroyWindow(h);
    return true;
}

LRESULT CALLBACK TransferWndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *ctx = reinterpret_cast<DialogCtx *>(::GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(l);
        ctx = reinterpret_cast<DialogCtx *>(cs->lpCreateParams);
        ::SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));

        HFONT font = ::CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        ::SetPropW(h, L"JclRexxFont", font); // libéré dans WM_DESTROY
        HFONT bold = ::CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        ::SetPropW(h, L"JclRexxFontBold", bold);

        const int lx = 12, lw = 110, ex = 130, ew = 178, eh = 22;
        const int ys[5] = { 56, 86, 116, 146, 176 }; // sous le bandeau de titre (44 px)
        const wchar_t *labels[5] = {
            L"Hôte z/OS :", L"Nom d'utilisateur :", L"PDS cible :",
            L"Nom membre :", L"Mot de passe :"
        };
        const int ids[5] = { IDC_HOST, IDC_USER, IDC_PDS, IDC_MEMBER, IDC_PASS };
        for (int i = 0; i < 5; ++i) {
            AddControl(h, L"STATIC", 0, 0, labels[i], 200 + i,
                       lx, ys[i] + 3, lw, 16, font);
            DWORD st = WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;
            if (ids[i] == IDC_PASS) st |= ES_PASSWORD;
            AddControl(h, L"EDIT", st, WS_EX_CLIENTEDGE, nullptr, ids[i],
                       ex, ys[i], ew, eh, font);
        }
        AddControl(h, L"BUTTON", WS_TABSTOP | BS_DEFPUSHBUTTON, 0, L"Transférer",
                   IDOK, 130, 208, 88, 26, font);
        AddControl(h, L"BUTTON", WS_TABSTOP | BS_PUSHBUTTON, 0, L"Annuler",
                   IDCANCEL, 226, 208, 88, 26, font);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
            if (ctx) ValidateAndClose(h, ctx);
            return 0;
        }
        if (LOWORD(w) == IDCANCEL) {
            ctx->result = IDCANCEL;
            ::DestroyWindow(h);
            return 0;
        }
        break;
    case WM_ERASEBKGND: {
        // Fond clair + bandeau de titre bleu nuit + liseré accent (sobre).
        HDC hdc = reinterpret_cast<HDC>(w);
        RECT rc{};
        ::GetClientRect(h, &rc);
        HBRUSH bg = ::CreateSolidBrush(RGB(243, 244, 246));
        ::FillRect(hdc, &rc, bg);
        ::DeleteObject(bg);
        RECT hdr{0, 0, rc.right, 44};
        HBRUSH hb = ::CreateSolidBrush(RGB(21, 45, 78)); // bleu nuit
        ::FillRect(hdc, &hdr, hb);
        ::DeleteObject(hb);
        RECT ln{0, 44, rc.right, 47};
        HBRUSH ab = ::CreateSolidBrush(RGB(0, 120, 212)); // liseré bleu clair
        ::FillRect(hdc, &ln, ab);
        ::DeleteObject(ab);
        HFONT bold = static_cast<HFONT>(::GetPropW(h, L"JclRexxFontBold"));
        HFONT reg = static_cast<HFONT>(::GetPropW(h, L"JclRexxFont"));
        HGDIOBJ old = ::SelectObject(hdc, bold ? bold : reg);
        ::SetBkMode(hdc, TRANSPARENT);
        ::SetTextColor(hdc, RGB(255, 255, 255));
        ::TextOutW(hdc, 12, 9, L"Envoi vers z/OS", 15);
        ::SelectObject(hdc, reg);
        ::SetTextColor(hdc, RGB(178, 200, 224));
        ::TextOutW(hdc, 12, 27, L"Transfert du fichier courant vers un PDS", 40);
        ::SelectObject(hdc, old);
        return 1;
    }
    case WM_CLOSE:
        if (ctx) { ctx->result = IDCANCEL; ::DestroyWindow(h); }
        return 0;
    case WM_DESTROY: {
        HANDLE font = ::GetPropW(h, L"JclRexxFont");
        if (font) { ::RemovePropW(h, L"JclRexxFont"); ::DeleteObject(font); }
        HANDLE bold = ::GetPropW(h, L"JclRexxFontBold");
        if (bold) { ::RemovePropW(h, L"JclRexxFontBold"); ::DeleteObject(bold); }
        if (ctx) ctx->done = true;
        return 0;
    }
    }
    return ::DefWindowProcW(h, msg, w, l);
}

// Ouvre la fenêtre de façon modale vis-à-vis de `owner`. Renvoie ctx->result.
int RunTransferDialog(HWND owner, DialogCtx *ctx) {
    HMODULE self = nullptr;
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&RunTransferDialog), &self);
    HINSTANCE hInst = self ? self : ::GetModuleHandleW(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (!::GetClassInfoExW(hInst, kWndClass, &wc)) {
        wc.lpfnWndProc   = TransferWndProc;
        wc.hInstance     = hInst;
        // NB : MAKEINTRESOURCEW (et non IDC_ARROW, défini en ANSI dans les
        // en-têtes) car la version W de LoadCursor attend un LPCWSTR.
        wc.hCursor       = ::LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = kWndClass;
        if (!::RegisterClassExW(&wc)) return 0;
    }

    // Dimension exacte : zone client 320x250 (bandeau 44 px + 5 champs +
    // boutons), convertie en taille de fenêtre par AdjustWindowRect.
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT rc{0, 0, 320, 250};
    ::AdjustWindowRect(&rc, style, FALSE);
    int w = static_cast<int>(rc.right - rc.left);
    int hh = static_cast<int>(rc.bottom - rc.top);

    // Centrage sur la fenêtre de Notepad++.
    HWND h = nullptr;
    RECT ro{};
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (owner && ::GetWindowRect(owner, &ro)) {
        x = static_cast<int>(ro.left) + ((ro.right - ro.left) - w) / 2;
        y = static_cast<int>(ro.top) + ((ro.bottom - ro.top) - hh) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
    }
    h = ::CreateWindowExW(0, kWndClass, L"Envoi vers z/OS",
                          style, x, y, w, hh, owner, nullptr, hInst, ctx);
    if (!h) return 0;

    // Pré-remplissage + focus sur le premier champ vide.
    ::SetDlgItemTextW(h, IDC_HOST, ReadConfig(L"Host").c_str());
    ::SetDlgItemTextW(h, IDC_USER, ReadConfig(L"User").c_str());
    ::SetDlgItemTextW(h, IDC_PDS, ReadConfig(L"Pds").c_str());
    ::SetDlgItemTextW(h, IDC_MEMBER, ctx->member.c_str());
    int first = ReadConfig(L"Host").empty() ? IDC_HOST
              : (ReadConfig(L"User").empty() ? IDC_USER : IDC_PASS);
    HWND hf = ::GetDlgItem(h, first);
    if (!hf) hf = ::GetDlgItem(h, IDC_HOST);

    if (owner) ::EnableWindow(owner, FALSE);
    ::ShowWindow(h, SW_SHOW);
    ::SetForegroundWindow(h);
    if (hf) ::SetFocus(hf);

    // Boucle modale manuelle (pas de PostQuitMessage : c'est la boucle de N++).
    MSG m;
    while (!ctx->done && ::GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (::IsDialogMessageW(h, &m)) continue;
        ::TranslateMessage(&m);
        ::DispatchMessageW(&m);
    }
    if (::IsWindow(h)) ::DestroyWindow(h);
    if (owner) ::EnableWindow(owner, TRUE);
    if (owner) ::SetActiveWindow(owner);
    return ctx->result;
}

} // namespace

// --- Bouton de barre d'outils ------------------------------------------------
// Icône 16x16 dessinée en mémoire : carré arrondi bleu nuit + flèche blanche
// vers le haut (upload). Variante mode sombre : flèche claire sur fond
// transparent. Les objets GDI restent la propriété de la DLL (N++ les garde).

// Remplit un carré arrondi [2..13]x[2..13] (coins amputés de 2 px).
static void DrawRoundedSquare(DWORD *px, DWORD color) {
    for (int y = 2; y <= 13; ++y)
        for (int x = 2; x <= 13; ++x) {
            bool corner = ((x < 4 || x > 11) && (y < 4 || y > 11));
            if (!corner) px[x + y * 16] = color;
        }
}

// Flèche vers le haut : pointe en (8,3), fût 4 px de large.
static void DrawUpArrow(DWORD *px, DWORD color) {
    for (int y = 3; y <= 6; ++y)
        for (int x = 8 - (y - 2); x <= 8 + (y - 2); ++x) px[x + y * 16] = color;
    for (int y = 7; y <= 12; ++y)
        for (int x = 6; x <= 9; ++x) px[x + y * 16] = color;
}

static HBITMAP MakeIconBitmap(DWORD bg, DWORD arrow) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 16;
    bi.bmiHeader.biHeight = -16; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bmp = ::CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) return bmp;
    DWORD *px = static_cast<DWORD *>(bits);
    // BGRA (valeur DWORD little-endian = 0xAABBGGRR).
    for (int i = 0; i < 256; ++i) px[i] = 0x00000000; // transparent hors forme
    if (bg) DrawRoundedSquare(px, bg);
    DrawUpArrow(px, arrow);
    return bmp;
}

static HICON IconFromBitmap(HBITMAP color) {
    HBITMAP mask = ::CreateBitmap(16, 16, 1, 1, nullptr); // masque tout opaque
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = mask;
    ii.hbmColor = color;
    HICON icon = ::CreateIconIndirect(&ii);
    if (mask) ::DeleteObject(mask);
    return icon;
}

void AddToolbarIcon(const NppData &npp, int cmdId) {
    if (!npp._nppHandle || cmdId <= 0) return;
    // Fond clair : carré bleu nuit + flèche blanche.
    HBITMAP bmp = MakeIconBitmap(0xFF5D3617 /*BGRA = RGB(23,54,93)*/, 0xFFFFFFFF);
    HICON icon = IconFromBitmap(bmp);
    // Mode sombre : fond transparent, flèche gris clair.
    HBITMAP bmpDark = MakeIconBitmap(0x00000000, 0xFFE0E0E0);
    HICON iconDark = IconFromBitmap(bmpDark);
    if (!bmp || !icon || !bmpDark || !iconDark) return;
    toolbarIconsWithDarkMode ti{};
    ti.hToolbarBmp = bmp;
    ti.hToolbarIcon = icon;
    ti.hToolbarIconDarkMode = iconDark;
    ::SendMessage(npp._nppHandle, NPPM_ADDTOOLBARICON_FORDARKMODE,
                  static_cast<WPARAM>(cmdId), reinterpret_cast<LPARAM>(&ti));
}

void CmdSendZos(const NppData &npp) {
    LogStep(L"entree CmdSendZos");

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
    LogStep(L"fichier identifie, sauvegarde");
    ::SendMessage(npp._nppHandle, NPPM_SAVECURRENTFILE, 0, 0); // NPPMSG+38

    std::wstring path(static_cast<size_t>(len) + 1, L'\0');
    ::SendMessage(npp._nppHandle, NPPM_GETFULLPATHFROMBUFFERID, static_cast<WPARAM>(id),
                  reinterpret_cast<LPARAM>(path.data()));
    path.resize(static_cast<size_t>(len));
    LogStep(L"sauvegarde faite, ouverture fenetre");

    // 2. Fenêtre de saisie (pré-remplie avec le dernier emplacement utilisé).
    DialogCtx ctx;
    ctx.filePath = path;
    ctx.member = MemberFromPath(path);

    int dres = RunTransferDialog(npp._nppHandle, &ctx);
    LogStep(dres == IDOK ? L"fenetre fermee : Transférer"
                         : L"fenetre fermee : annulee");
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
            LogStep(L"script introuvable");
            ::MessageBoxW(npp._nppHandle,
                          (L"Script introuvable :\n" + script +
                           L"\n\nCopiez Transfert-Zos.ps1 (fourni dans le dépôt, "
                           L"dossier zos/) à côté de JclRexxIspf.dll ou dans "
                           L"%APPDATA%\\JclRexxIspf\\.").c_str(),
                          L"Envoyer vers z/OS", MB_OK | MB_ICONERROR);
            return;
        }
    }
    LogStep(L"script trouve, lancement powershell");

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
        LogStep(L"echec lancement powershell");
        ::MessageBoxW(npp._nppHandle,
                      L"Impossible de lancer PowerShell.\n"
                      L"Vérifiez que powershell.exe est disponible dans le PATH.",
                      L"Envoyer vers z/OS", MB_OK | MB_ICONERROR);
        return;
    }
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
    LogStep(L"powershell lance, transfert en cours dans la console");
    // La fenêtre console affiche la progression et le résultat du transfert.
}

} // namespace JclRexx
