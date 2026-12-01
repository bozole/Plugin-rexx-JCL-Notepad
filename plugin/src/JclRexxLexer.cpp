// JclRexxLexer.cpp — ISPF-like highlighting for JCL and REXX.
//
// Cross-line state encoding:
//   JCL  : bit 0 = instream data (after DD * / DD DATA until a "/*" card),
//          bit 1 = quoted string left open at end of line (continuation).
//   REXX : comment nesting depth (/* ... /* ... */ ... */).

#include "JclRexxLexer.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr int S_DEFAULT  = 40;
constexpr int S_COMMENT  = 41;
constexpr int S_KEYWORD  = 42;
constexpr int S_OPERAND  = 43;
constexpr int S_STRING   = 44;
constexpr int S_NUMBER   = 45;
constexpr int S_INSTREAM = 46;
constexpr int S_LABEL    = 48; // 47 (S_SYMBOLIC) supprimé : « & » jaune + nom vert (captures z/OS)
constexpr int S_BUILTIN  = 49;
constexpr int S_OPERATOR = 50;

constexpr int JCL_INSTREAM = 1;
constexpr int JCL_OPENSTR  = 2;
constexpr int JCL_DLM      = 4; // bloc instream à délimiteur personnalisé (DLM=xx)
constexpr int JCL_DATA     = 8; // DD DATA (le /* y est une donnée, pas un délimiteur)
constexpr int JCL_DLMID_SHIFT = 8; // bits 8-15 : identifiant du délimiteur (registre par vue)

// État REXX : bits 0-7 = profondeur de commentaires /* ... */ imbriqués,
// bit 8 = chaîne ouverte (guillemet non refermé : la couleur « chaîne » se
// poursuit sur les lignes suivantes jusqu'au délimiteur refermant, comme un
// signal d'erreur de syntaxe), bit 9 = délimiteur " (sinon ').
constexpr int REXX_DEPTH_MASK = 0xFF;
constexpr int REXX_OPENSTR    = 0x100;
constexpr int REXX_DQUOTE     = 0x200;

// Palette relevée sur un vrai terminal 3270 (WinCom, TSO/ISPF HILITE actif),
// capture du SAMPLE.rexx fournie par l'utilisateur (jeu de couleurs 3270 standard).
// COLORREF = 0x00BBGGRR.
constexpr COLORREF C_BG       = 0x000000; // noir 3270
constexpr COLORREF C_DEFAULT  = 0x00FF00; // vert : texte standard (variables, nombres, commandes TSO)
constexpr COLORREF C_COMMENT  = 0xFFFF00; // turquoise : commentaires
constexpr COLORREF C_KEYWORD  = 0x0000FF; // rouge : instructions REXX / verbes JCL
constexpr COLORREF C_OPERAND  = 0x00FF00; // vert : opérandes
constexpr COLORREF C_STRING   = 0xFFFFFF; // blanc : chaînes
constexpr COLORREF C_NUMBER   = 0x00FF00; // vert : constantes numériques
constexpr COLORREF C_INSTREAM = 0xFF8080; // bleu #8080FF : données instream (capture JCL réelle)
// (C_SYMBOLIC rose supprimé en v2.7 : « & » jaune + nom vert, confirmé captures z/OS)
constexpr COLORREF C_LABEL    = 0x00FF00; // vert : labels (comme le texte standard)
constexpr COLORREF C_BUILTIN  = 0x0000FF; // rouge : fonctions built-in et variables spéciales (rc...)
constexpr COLORREF C_OPERATOR = 0x00FFFF; // jaune : opérateurs = + - > < : (non gras)
// Lignes de marge verticales (limites de colonnes z/OS) :
constexpr COLORREF C_EDGE = 0x006060;   // teal sombre : limite principale
constexpr COLORREF C_EDGE_DIM = 0x404040; // gris sombre : limite secondaire

inline LRESULT S(HWND h, UINT m, WPARAM w = 0, LPARAM l = 0) {
    return ::SendMessage(h, m, w, l);
}

inline char Up(char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; }
inline bool IsAlpha(char c) { return (Up(c) >= 'A' && Up(c) <= 'Z'); }
inline bool IsDigit(char c) { return c >= '0' && c <= '9'; }
inline bool IsAlnum(char c) { return IsAlpha(c) || IsDigit(c); }
inline bool IsNat(char c) { return c == '#' || c == '@' || c == '$'; }

inline bool EqI(const char *a, const char *b) {
    while (*a && *b) {
        if (Up(*a) != Up(*b)) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

inline bool EqI(const std::string &a, const char *b) { return EqI(a.c_str(), b); }

struct Styler {
    HWND h;
    Sci_Position base;

    void Run(Sci_Position off, Sci_Position len, int style) const {
        if (len <= 0) return;
        S(h, SCI_STARTSTYLING, static_cast<uptr_t>(base + off), 0xFF);
        S(h, SCI_SETSTYLING, static_cast<uptr_t>(len), style);
    }
};

std::string GetLineText(HWND h, Sci_Position line) {
    Sci_Position len = static_cast<Sci_Position>(S(h, SCI_GETLINE, static_cast<WPARAM>(line)));
    if (len <= 0) return std::string();
    std::vector<char> buf(static_cast<size_t>(len) + 1, '\0');
    S(h, SCI_GETLINE, static_cast<WPARAM>(line), reinterpret_cast<LPARAM>(buf.data()));
    std::string s(buf.data(), static_cast<size_t>(len));
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == '\0')) s.pop_back();
    return s;
}

// ---------------------------------------------------------------------------
// JCL
// ---------------------------------------------------------------------------

const char *const kJclVerbs[] = {
    // ELSE/ELSEIF/ENDIF rouges comme IF/THEN (confirmé par capture z/OS Ex4,
    // la v2.3 les avait passés en vert sur une lecture erronée d'une capture).
    "JOB", "EXEC", "DD", "PROC", "PEND", "SET", "IF", "ELSE", "ELSEIF", "ENDIF",
    "INCLUDE", "JCLLIB", "OUTPUT", "CNTL", "ENDCNTL", "EXPORT", "XMIT", "COMMAND", nullptr
};

bool IsJclVerb(const std::string &w) {
    for (int i = 0; kJclVerbs[i]; ++i)
        if (EqI(w, kJclVerbs[i])) return true;
    return false;
}

// Opérateurs logiques/arithmétiques des conditions IF...THEN (jaunes).
// Liste confirmée par l'utilisateur sur z/OS (v2.11). Correspondance du plus
// long d'abord : <>, >=, <=, ==, =<, // avant les caractères simples.
const char *const kJclCondOps[] = {
    "<>", ">=", "<=", "==", "=<", "//", "&&",
    "!", "&", "\\", "<", ">", "*", "/", "%", nullptr
};

// Registre des délimiteurs DLM= par vue Scintilla : l'état inter-lignes ne
// transportant qu'un entier, chaque délimiteur reçoit un identifiant 1-254
// stocké dans les bits 8-15 du line state.
std::map<HWND, std::vector<std::string>> g_dlmReg;

int RegisterDlm(HWND h, const std::string &d) {
    auto &v = g_dlmReg[h];
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == d) return static_cast<int>(i) + 1;
    if (v.size() >= 254) return 0;
    v.push_back(d);
    return static_cast<int>(v.size());
}

std::string LookupDlm(HWND h, int id) {
    auto it = g_dlmReg.find(h);
    if (it == g_dlmReg.end() || id <= 0 || id > static_cast<int>(it->second.size()))
        return std::string();
    return it->second[static_cast<size_t>(id) - 1];
}

Sci_Position ScanJclStringOpen(const std::string &t, Sci_Position pos, bool &closed) {
    closed = false;
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    while (pos < n) {
        if (t[pos] == '\'') {
            if (pos + 1 < n && t[pos + 1] == '\'') { pos += 2; continue; }
            closed = true;
            return pos + 1;
        }
        ++pos;
    }
    return pos;
}

void StyleJclOperands(const Styler &st, const std::string &t, Sci_Position i, int &state,
                      bool untilThen = false, bool hadOperInit = false) {
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    bool inString = (state & JCL_OPENSTR) != 0;
    Sci_Position runStart = i;
    bool hadOperand = hadOperInit; // vrai après THEN (le champ commentaire s'y applique)

    auto flush = [&](Sci_Position p) {
        if (p > runStart) st.Run(runStart, p - runStart, S_OPERAND);
    };

    while (i < n) {
        char c = t[i];
        if (inString) {
            bool closed = false;
            Sci_Position e = ScanJclStringOpen(t, i, closed);
            flush(i);
            st.Run(i, e - i, S_STRING);
            runStart = i = e;
            hadOperand = true;
            if (!closed) { state |= JCL_OPENSTR; return; }
            state &= ~JCL_OPENSTR;
            inString = false;
            continue;
        }
        if (c == ' ' || c == '\t') {
            if (untilThen) {
                // Particularité IF (confirmée z/OS, v2.10) : entre IF et THEN,
                // les blancs (en nombre quelconque) sont tolérés et ne
                // déclenchent PAS le commentaire. La condition s'arrête au mot
                // THEN (casse indifférente, mot autonome) : THEN est rouge, et
                // après THEN on revient à la règle générale (premier blanc →
                // commentaire).
                Sci_Position k = i;
                while (k < n && (t[k] == ' ' || t[k] == '\t')) ++k;
                if (k + 4 <= n && (t[k] == 'T' || t[k] == 't') &&
                    (t[k + 1] == 'H' || t[k + 1] == 'h') &&
                    (t[k + 2] == 'E' || t[k + 2] == 'e') &&
                    (t[k + 3] == 'N' || t[k + 3] == 'n') &&
                    (k + 4 >= n || !(IsAlnum(t[k + 4]) || IsNat(t[k + 4])))) {
                    flush(i);
                    st.Run(k, 4, S_KEYWORD);
                    StyleJclOperands(st, t, k + 4, state, false, true);
                    return;
                }
                i = k; // blancs simples à l'intérieur de la condition
                continue;
            }
            // Champ commentaire JCL (confirmé z/OS par l'utilisateur, v2.9) :
            // à partir du début du champ opérandes (ex. PGM=nom), le PREMIER
            // blanc — même collé après le '=' de PGM= — fait passer tout le
            // reste de la ligne en commentaire (turquoise). Un ou plusieurs
            // blancs : seuls des blancs jusqu'à la fin de ligne ne déclenchent
            // rien. Uniquement la ligne courante : la ligne suivante repart en
            // mode normal. (Le mot COMMENT de la capture Ex1 n'était qu'un
            // texte de champ commentaire comme un autre — il n'existe aucune
            // instruction JCL COMMENT dans la doc IBM.)
            if (hadOperand) {
                Sci_Position k = i;
                while (k < n && (t[k] == ' ' || t[k] == '\t')) ++k;
                if (k < n) {
                    flush(i);
                    st.Run(i, n - i, S_COMMENT);
                    return;
                }
            }
            ++i;
            continue;
        }
        if (c == '\'') {
            bool closed = false;
            Sci_Position e = ScanJclStringOpen(t, i + 1, closed);
            Sci_Position end = closed ? e : n;
            flush(i);
            st.Run(i, end - i, S_STRING);
            runStart = i = end;
            hadOperand = true;
            if (!closed) { state |= JCL_OPENSTR; return; }
            continue;
        }
        if (c == '&') {
            Sci_Position j = i + 1;
            while (j < n && (IsAlnum(t[j]) || IsNat(t[j]) || t[j] == '#')) ++j;
            // ISPF HILITE (captures Ex2/Ex4) : le « & » est jaune (ponctuation)
            // et le nom de la variable symbolique reste vert — jamais rose.
            flush(i);
            st.Run(i, 1, S_OPERATOR);
            if (j > i + 1) st.Run(i + 1, j - i - 1, S_OPERAND);
            runStart = i = j;
            hadOperand = true;
            continue;
        }
        if (IsDigit(c)) {
            Sci_Position j = i;
            while (j < n && (IsAlnum(t[j]) || t[j] == '.')) ++j;
            flush(i);
            st.Run(i, j - i, S_NUMBER);
            runStart = i = j;
            hadOperand = true;
            continue;
        }
        if (IsAlnum(c)) {
            Sci_Position j = i;
            while (j < n && (IsAlnum(t[j]) || IsNat(t[j]))) ++j;
            std::string w = t.substr(static_cast<size_t>(i), static_cast<size_t>(j - i));
            int stl = S_OPERAND;
            if (EqI(w, "THEN")) stl = S_KEYWORD;
            flush(i);
            st.Run(i, j - i, stl);
            runStart = i = j;
            hadOperand = true;
            continue;
        }
        if (c == '(' || c == ')' || c == ',' || c == '=') {
            flush(i);
            st.Run(i, 1, S_OPERATOR);
            runStart = ++i;
            hadOperand = true;
            continue;
        }
        // Opérateurs logiques/arithmétiques (conditions IF, v2.11) : jaune.
        bool opMatched = false;
        for (int oi = 0; kJclCondOps[oi]; ++oi) {
            Sci_Position L = static_cast<Sci_Position>(strlen(kJclCondOps[oi]));
            if (i + L <= n && t.compare(static_cast<size_t>(i), static_cast<size_t>(L),
                                        kJclCondOps[oi]) == 0) {
                flush(i);
                st.Run(i, L, S_OPERATOR);
                runStart = i = i + L;
                hadOperand = true;
                opMatched = true;
                break;
            }
        }
        if (opMatched) continue;
        ++i;
    }
    flush(n);
}

void StyleJclStatement(const Styler &st, const std::string &t, int &state) {
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    st.Run(0, 2, S_OPERAND);
    state &= ~(JCL_OPENSTR | JCL_DLM | JCL_DATA | 0xFF00);

    Sci_Position i = 2;
    while (i < n && t[i] == ' ') ++i;
    Sci_Position p1 = i;
    while (i < n && t[i] != ' ') ++i;
    Sci_Position e1 = i;
    std::string tok1 = t.substr(static_cast<size_t>(p1), static_cast<size_t>(e1 - p1));

    Sci_Position j = e1;
    while (j < n && t[j] == ' ') ++j;
    Sci_Position p2 = j;
    while (j < n && t[j] != ' ') ++j;
    Sci_Position e2 = j;
    std::string tok2 = t.substr(static_cast<size_t>(p2), static_cast<size_t>(e2 - p2));

    bool continuation = !tok1.empty() && !IsJclVerb(tok1) &&
                        (tok1.find('=') != std::string::npos || tok1.find(',') != std::string::npos);
    if (continuation) {
        StyleJclOperands(st, t, p1, state);
        return;
    }

    std::string verb;
    Sci_Position operandStart = e1;
    if (!tok1.empty() && IsJclVerb(tok1)) {
        verb = tok1;
        st.Run(p1, e1 - p1, S_KEYWORD);
        operandStart = p2;
    } else {
        if (!tok1.empty()) st.Run(p1, e1 - p1, S_OPERAND);
        if (!tok2.empty() && IsJclVerb(tok2)) {
            verb = tok2;
            st.Run(p2, e2 - p2, S_KEYWORD);
            operandStart = e2;
        } else {
            operandStart = p2;
        }
    }

    if (EqI(verb, "DD") && operandStart < n) {
        Sci_Position p = operandStart;
        while (p < n && t[p] == ' ') ++p;
        bool ddStar = false, ddData = false;
        if (p < n && t[p] == '*') {
            ddStar = true;
        } else {
            Sci_Position q = p;
            while (q < n && t[q] != ' ') ++q;
            // Le champ opérandes est un token unique : "DATA", "DATA,DLM=xx",
            // "*"... Comparer jusqu'à la virgule pour reconnaître DD DATA.
            std::string tok = t.substr(static_cast<size_t>(p), static_cast<size_t>(q - p));
            std::string head = tok.substr(0, tok.find(','));
            ddData = EqI(head, "DATA");
        }
        if (ddStar || ddData) {
            state |= JCL_INSTREAM;
            // DLM=xx (captures z/OS Ex2/Ex3) : délimiteur personnalisé. Le bloc
            // se termine à la ligne égale au délimiteur ; sur DD DATA, « /* »
            // est une donnée, sur DD * il termine aussi le bloc.
            Sci_Position k = p; // p = début du champ opérandes (espaces sautés)
            bool inQ = false;
            char qc = 0;
            while (k < n) {
                char c = t[k];
                if (inQ) {
                    if (c == qc) {
                        if (k + 1 < n && t[k + 1] == qc) { k += 2; continue; }
                        inQ = false;
                    }
                    ++k;
                    continue;
                }
                if (c == '\'' || c == '"') { inQ = true; qc = c; ++k; continue; }
                if (c == ' ' || c == '\t') break; // fin du champ opérandes
                if ((c == 'D' || c == 'd') && k + 4 <= n &&
                    (t[k + 1] == 'L' || t[k + 1] == 'l') &&
                    (t[k + 2] == 'M' || t[k + 2] == 'm') && t[k + 3] == '=') {
                    Sci_Position v = k + 4, e = v;
                    while (e < n && t[e] != ',' && t[e] != ' ' && t[e] != '\t') ++e;
                    std::string dlm = t.substr(static_cast<size_t>(v), static_cast<size_t>(e - v));
                    if (!dlm.empty()) {
                        state |= JCL_DLM;
                        if (ddData) state |= JCL_DATA;
                        int id = RegisterDlm(st.h, dlm);
                        state |= (id & 0xFF) << JCL_DLMID_SHIFT;
                    }
                    break;
                }
                ++k;
            }
        }
    }

    // IF/ELSEIF (v2.10) : les blancs entre la condition et THEN sont tolérés
    // (pas de déclenchement du commentaire avant THEN).
    StyleJclOperands(st, t, operandStart, state,
                     EqI(verb, "IF") || EqI(verb, "ELSEIF"));
}

void StyleJclLine(const Styler &st, const std::string &t, int &state) {
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    const bool startsSlashStar  = n >= 2 && t[0] == '/' && t[1] == '*';
    const bool startsSlashSlash = n >= 2 && t[0] == '/' && t[1] == '/';
    if (state & JCL_INSTREAM) {
        if (state & JCL_DLM) {
            std::string dlm = LookupDlm(st.h, (state >> JCL_DLMID_SHIFT) & 0xFF);
            std::string trimmed = t;
            while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t'))
                trimmed.pop_back();
            const bool isDelim = !dlm.empty() && trimmed == dlm;
            const bool slashStarEnds = startsSlashStar && !(state & JCL_DATA);
            if (isDelim || slashStarEnds) {
                st.Run(0, n, S_OPERAND);
                state &= ~(JCL_INSTREAM | JCL_DLM | JCL_DATA | 0xFF00);
                return;
            }
            st.Run(0, n, S_INSTREAM);
            return;
        }
        // Sans DLM : le bloc se termine à « /* » ET à toute carte « // »
        // (capture Ex1 z/OS : //SYSUT2 DD SYSOUT=A après DD * est recoloré en JCL).
        if (startsSlashStar) {
            st.Run(0, n, S_OPERAND);
            state &= ~JCL_INSTREAM;
            return;
        }
        if (startsSlashSlash) {
            state &= ~JCL_INSTREAM;
            StyleJclStatement(st, t, state);
            return;
        }
        st.Run(0, n, S_INSTREAM);
        return;
    }
    if (n >= 3 && t[0] == '/' && t[1] == '/' && t[2] == '*') {
        st.Run(0, n, S_COMMENT);
        return;
    }
    if (n >= 2 && t[0] == '/' && t[1] == '*') {
        st.Run(0, n, S_OPERAND);
        return;
    }
    if (n >= 2 && t[0] == '/' && t[1] == '/') {
        StyleJclStatement(st, t, state);
        return;
    }
    StyleJclOperands(st, t, 0, state);
}

// ---------------------------------------------------------------------------
// REXX
// ---------------------------------------------------------------------------

const char *const kRexxKeywords[] = {
    "ADDRESS", "ARG", "BY", "CALL", "DO", "DROP", "ELSE", "END", "ENGINEERING",
    "EXIT", "EXPOSE", "FOR", "FORM", "FOREVER", "FUZZ", "IF", "INTERPRET", "ITERATE",
    "LEAVE", "NUMERIC", "OFF", "ON", "OPTIONS", "OTHERWISE", "PARSE", "PROCEDURE", "PULL",
    "PUSH", "QUEUE", "RETURN", "SAY", "SCIENTIFIC", "SELECT", "SIGNAL", "THEN", "TO",
    "TRACE", "UNTIL", "UPPER", "VAR", "VALUE", "WHEN", "WHILE", "WITH", nullptr
};

const char *const kRexxBuiltins[] = {
    "ABBREV", "ABS", "B2X", "BITAND", "BITOR", "BITXOR", "C2B", "C2D", "C2X", "CENTRE",
    "CENTER", "CHARIN", "CHAROUT", "CHARS", "COMPARE", "CONDITION", "COPIES", "COUNTSTR",
    "D2C", "D2X", "DATATYPE", "DATE", "DELSTR", "DELWORD", "FORMAT", "INSERT", "LASTPOS",
    "LEFT", "LENGTH", "LINES", "LISTDSI", "MAX", "MIN", "MSG", "OUTTRAP", "OVERLAY",
    "POS", "QUEUED", "RANDOM", "REVERSE", "RIGHT", "SIGN", "SOURCELINE", "SPACE",
    "STORAGE", "STREAM", "STRIP", "SUBSTR", "SUBWORD", "SYMBOL", "TIME", "TRANSLATE",
    "TRUNC", "USERID", "VALUE", "VERIFY", "WORD", "WORDINDEX", "WORDLENGTH", "WORDPOS",
    "WORDS", "XRANGE", "X2B", "X2C", "X2D", nullptr
};

const char *const kRexxEnvs[] = {
    "TSO", "ISPEXEC", "ISREDIT", "CMS", "XEDIT", "MVS", "LINK", "LINKMVS", "CPIC",
    "CMD", nullptr
};

const char *const kRexxServices[] = {
    "VDEFINE", "VDELETE", "VGET", "VPUT", "VRESET", "TBOPEN", "TBCLOSE", "TBCREATE",
    "TBADD", "TBGET", "TBPUT", "TBDELETE", "TBSKIP", "TBTOP", "TBBOTTOM", "TBQUERY",
    "TBSARG", "TBSCAN", "TBVCLEAR", "TBMOD", "TBERASE", "TBSORT", "CONTROL", "DISPLAY",
    "SETMSG", "LMINIT", "LMOPEN", "LMCLOSE", "LMFREE", "LMMCOPY", "LMMADD", "LMMDEL",
    "LMGET", "LMPUT", "LMREP", "FTOPEN", "FTINCL", "FTCLOSE", "FTTERM", "EDIT", nullptr
};

const char *const kRexxSpecialVars[] = {
    "RC", "RESULT", "SIGL", "SYSDATE", "SYSTIME", "SYSUID", "SYSENV", "SYSVA",
    "SYSCALL", "SYSOUTLINE", nullptr
};

bool InList(const char *const *list, const std::string &w) {
    for (int i = 0; list[i]; ++i)
        if (EqI(w, list[i])) return true;
    return false;
}

bool IsRexxIdentStart(char c) {
    return IsAlpha(c) || c == '!' || c == '?' || c == '_' || c == '.';
}

bool IsRexxIdentChar(char c) {
    return IsAlnum(c) || c == '!' || c == '?' || c == '_' || c == '.';
}

bool OnlySpacesBefore(const std::string &t, Sci_Position i) {
    for (Sci_Position k = 0; k < i; ++k)
        if (t[k] != ' ' && t[k] != '\t') return false;
    return true;
}

void StyleRexxLine(const Styler &st, const std::string &t, int &depth) {
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    Sci_Position i = 0;
    int nest = depth & REXX_DEPTH_MASK;
    bool strOpen = (depth & REXX_OPENSTR) != 0;
    char qc = (depth & REXX_DQUOTE) ? '"' : '\'';

    if (strOpen) {
        Sci_Position j = i;
        bool closed = false;
        while (j < n) {
            if (t[j] == qc) {
                if (j + 1 < n && t[j + 1] == qc) { j += 2; continue; }
                ++j;
                closed = true;
                break;
            }
            ++j;
        }
        st.Run(i, j - i, S_STRING);
        i = j;
        strOpen = !closed;
    }

    while (i < n) {
        if (nest > 0) {
            Sci_Position j = i;
            while (j < n && nest > 0) {
                if (t[j] == '/' && j + 1 < n && t[j + 1] == '*') { ++nest; j += 2; continue; }
                if (t[j] == '*' && j + 1 < n && t[j + 1] == '/') { --nest; j += 2; continue; }
                ++j;
            }
            st.Run(i, j - i, S_COMMENT);
            i = j;
            continue;
        }
        char c = t[i];
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '/' && i + 1 < n && t[i + 1] == '*') {
            Sci_Position j = i + 2;
            int d = 1;
            while (j < n && d > 0) {
                if (t[j] == '/' && j + 1 < n && t[j + 1] == '*') { ++d; j += 2; continue; }
                if (t[j] == '*' && j + 1 < n && t[j + 1] == '/') { --d; j += 2; continue; }
                ++j;
            }
            st.Run(i, j - i, S_COMMENT);
            i = j;
            nest = d;
            continue;
        }
        if (c == '\'' || c == '"') {
            qc = c;
            Sci_Position j = i + 1;
            bool closed = false;
            while (j < n) {
                if (t[j] == c) {
                    if (j + 1 < n && t[j + 1] == c) { j += 2; continue; }
                    ++j;
                    closed = true;
                    break;
                }
                ++j;
            }
            st.Run(i, j - i, S_STRING);
            i = j;
            strOpen = !closed;
            continue;
        }
        if (IsDigit(c)) {
            Sci_Position j = i;
            while (j < n && (IsAlnum(t[j]) || t[j] == '.')) ++j;
            st.Run(i, j - i, S_NUMBER);
            i = j;
            continue;
        }
        if (IsRexxIdentStart(c)) {
            Sci_Position j = i;
            while (j < n && IsRexxIdentChar(t[j])) ++j;
            std::string w = t.substr(static_cast<size_t>(i), static_cast<size_t>(j - i));
            int style = S_DEFAULT;
            if (InList(kRexxKeywords, w)) style = S_KEYWORD;
            else if (InList(kRexxBuiltins, w)) style = S_BUILTIN;
            else if (InList(kRexxSpecialVars, w)) style = S_BUILTIN;

            if (style == S_DEFAULT) {
                Sci_Position k = j;
                while (k < n && t[k] == ' ') ++k;
                if (k < n && t[k] == ':' && OnlySpacesBefore(t, i)) style = S_LABEL;
            }
            st.Run(i, j - i, style);
            i = j;
            continue;
        }
        if (c && strchr("=+-*<>|&\\~^:", c)) { st.Run(i, 1, S_OPERATOR); ++i; continue; }
        st.Run(i, 1, S_DEFAULT);
        ++i;
    }
    depth = nest | (strOpen ? REXX_OPENSTR : 0) | ((strOpen && qc == '"') ? REXX_DQUOTE : 0);
}

void DefineStyle(HWND h, int sid, COLORREF fore, bool bold, bool italic) {
    S(h, SCI_STYLESETFORE, sid, fore);
    S(h, SCI_STYLESETBACK, sid, C_BG);
    S(h, SCI_STYLESETBOLD, sid, bold ? 1 : 0);
    S(h, SCI_STYLESETITALIC, sid, italic ? 1 : 0);
}

} // namespace

namespace JclRexx {

void ApplyCaret(HWND hSci) {
    // Les couleurs d'éléments sont des colouralpha (RGBA, alpha = octet haut,
    // cf. Editor.cxx : ColourRGBA(lParam)) → alpha 0xFF = opaque. Le rendu GDI
    // de N++ ignore l'alpha, mais le canal legacy SCI_SETCARETFORE (couleur RGB
    // simple) est maintenu en secours.
    S(hSci, SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET, 0xFFFFFFFF);
    S(hSci, SCI_SETCARETFORE, 0xFFFFFF);
    S(hSci, SCI_SETCARETWIDTH, 2);
}

void ResetViewColours(HWND hSci) {
    // Rend à Notepad++ la main sur le caret et la ligne courante (couleurs du
    // thème). Sans cela, le fond noir de ligne courante posé sur un buffer
    // JCL/REXX persiste sur le contrôle Scintilla quand on bascule vers un
    // document non géré (bande noire suivant le caret sur fond blanc).
    S(hSci, SCI_RESETELEMENTCOLOUR, SC_ELEMENT_CARET, 0);
    S(hSci, SCI_RESETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, 0);
    S(hSci, SCI_RESETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK, 0);
    S(hSci, SCI_RESETELEMENTCOLOUR, SC_ELEMENT_SELECTION_INACTIVE_BACK, 0);
    // Retirer les lignes de marge posees par le plugin (les lignes de marge
    // configurees dans les preferences Notepad++ seraient restaurees au
    // prochain changement de style de N++).
    S(hSci, SCI_MULTIEDGECLEARALL, 0, 0);
    S(hSci, SCI_SETEDGEMODE, EDGE_NONE, 0);
}

void ApplyEdges(HWND hSci, LangMode mode) {
    // Lignes de marge verticales symbolisant les limites de colonnes z/OS.
    // L'edge column Scintilla est 0-based : la valeur 72 trace la ligne au
    // debut de la 73e colonne (1-based), apres 72 caracteres.
    //   JCL  : une ligne a la colonne 73 (la 72e = continuation, au-dela
    //          non interprete ; LRECL 80, 8 dernieres colonnes reservees) ;
    //   REXX : une ligne a la colonne 73 et une a la colonne 248 (LRECL
    //          255, 8 derniers caracteres reserves).
    // Scintilla ne sait tracer que des lignes pleines (pas de pointilles) :
    // les deux limites REXX sont distinguees par la couleur (gris sombre
    // pour la 73e, teal sombre pour la 248e).
    if (mode == LANG_JCL) {
        S(hSci, SCI_MULTIEDGECLEARALL, 0, 0);
        S(hSci, SCI_SETEDGEMODE, EDGE_LINE, 0);
        S(hSci, SCI_SETEDGECOLUMN, 72, 0);
        S(hSci, SCI_SETEDGECOLOUR, C_EDGE, 0);
    } else if (mode == LANG_REXX) {
        S(hSci, SCI_MULTIEDGECLEARALL, 0, 0);
        S(hSci, SCI_SETEDGEMODE, EDGE_MULTILINE, 0);
        S(hSci, SCI_MULTIEDGEADDLINE, 72, C_EDGE_DIM);
        S(hSci, SCI_MULTIEDGEADDLINE, 247, C_EDGE);
    } else {
        S(hSci, SCI_MULTIEDGECLEARALL, 0, 0);
        S(hSci, SCI_SETEDGEMODE, EDGE_NONE, 0);
    }
}

void ApplyStyles(HWND hSci, LangMode mode) {
    S(hSci, SCI_SETCODEPAGE, SC_CP_UTF8);
    S(hSci, SCI_SETIDLESTYLING, SC_IDLESTYLING_ALL);
    // Tabulation -> espaces : z/OS n'accepte pas les caracteres de tabulation
    // dans les membres JCL/REXX (conversion EBCDIC imprevisible). La touche
    // Tab insere donc l'equivalent de 2 espaces, et Tab en debut de ligne
    // indente au multiple de 2 suivant (Retour arriere desindente).
    S(hSci, SCI_SETUSETABS, 0, 0);
    S(hSci, SCI_SETTABWIDTH, 2, 0);
    S(hSci, SCI_SETTABINDENTS, 1, 0);
    S(hSci, SCI_SETBACKSPACEUNINDENTS, 1, 0);
    ApplyCaret(hSci);
    S(hSci, SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, 0xFF000000 | C_BG);
    // Sélection (v2.12, demande utilisateur) : le gris par défaut du thème est
    // trop clair sur fond noir — on le fonce (#404040) pour que le texte
    // sélectionné (vert/blanc/turquoise) reste lisible. Le texte sélectionné
    // garde sa couleur (on ne touche pas à SC_ELEMENT_SELECTION_TEXT).
    // Sélection inactive (autre vue) : encore plus sombre (#303030).
    S(hSci, SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK, 0xFF404040);
    S(hSci, SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_INACTIVE_BACK, 0xFF303030);
    S(hSci, SCI_STYLESETFORE, STYLE_DEFAULT, C_DEFAULT);
    S(hSci, SCI_STYLESETBACK, STYLE_DEFAULT, C_BG);
    int size = static_cast<int>(S(hSci, SCI_STYLEGETSIZE, STYLE_DEFAULT));
    if (size > 0 && size < 12) S(hSci, SCI_STYLESETSIZE, STYLE_DEFAULT, 12);
    // Conserver les couleurs de la marge des numéros de ligne du thème
    // Notepad++ : SCI_STYLECLEARALL recopie STYLE_DEFAULT (vert) sur tous les
    // styles, y compris STYLE_LINENUMBER — on sauvegarde avant, restaure après.
    const long lnFore = static_cast<long>(S(hSci, SCI_STYLEGETFORE, STYLE_LINENUMBER));
    const long lnBack = static_cast<long>(S(hSci, SCI_STYLEGETBACK, STYLE_LINENUMBER));
    S(hSci, SCI_STYLECLEARALL);
    S(hSci, SCI_STYLESETFORE, STYLE_LINENUMBER, lnFore);
    S(hSci, SCI_STYLESETBACK, STYLE_LINENUMBER, lnBack);
    DefineStyle(hSci, S_COMMENT, C_COMMENT, false, true);
    DefineStyle(hSci, S_KEYWORD, C_KEYWORD, true, false);
    DefineStyle(hSci, S_OPERAND, C_OPERAND, false, false);
    DefineStyle(hSci, S_STRING, C_STRING, false, false);
    DefineStyle(hSci, S_NUMBER, C_NUMBER, false, false);
    DefineStyle(hSci, S_INSTREAM, C_INSTREAM, false, true);
    DefineStyle(hSci, S_LABEL, C_LABEL, true, false);
    DefineStyle(hSci, S_BUILTIN, C_BUILTIN, false, false);
    DefineStyle(hSci, S_OPERATOR, C_OPERATOR, false, false);
    ApplyEdges(hSci, mode);
}

void StyleRange(HWND hSci, Sci_Position start, Sci_Position end, LangMode mode) {
    if (mode == LANG_NONE) return;
    Sci_Position total = static_cast<Sci_Position>(S(hSci, SCI_GETLENGTH));
    if (end > total) end = total;

    Sci_Position line = static_cast<Sci_Position>(S(hSci, SCI_LINEFROMPOSITION, static_cast<WPARAM>(start)));
    int state = line > 0 ? static_cast<int>(S(hSci, SCI_GETLINESTATE, static_cast<WPARAM>(line - 1))) : 0;
    Sci_Position lastLine = static_cast<Sci_Position>(S(hSci, SCI_LINEFROMPOSITION, static_cast<WPARAM>(end)));

    for (Sci_Position l = line; l <= lastLine; ++l) {
        Sci_Position base = static_cast<Sci_Position>(S(hSci, SCI_POSITIONFROMLINE, static_cast<WPARAM>(l)));
        Styler st{hSci, base};
        std::string text = GetLineText(hSci, l);
        int newState = state;
        if (mode == LANG_JCL) StyleJclLine(st, text, newState);
        else StyleRexxLine(st, text, newState);
        S(hSci, SCI_SETLINESTATE, static_cast<WPARAM>(l), newState);
        state = newState;
    }
}

} // namespace JclRexx
