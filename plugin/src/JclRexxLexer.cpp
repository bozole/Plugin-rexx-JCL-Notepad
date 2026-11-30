// JclRexxLexer.cpp — ISPF-like highlighting for JCL and REXX.
//
// Cross-line state encoding:
//   JCL  : bit 0 = instream data (after DD * / DD DATA until a "/*" card),
//          bit 1 = quoted string left open at end of line (continuation).
//   REXX : comment nesting depth (/* ... /* ... */ ... */).

#include "JclRexxLexer.h"

#include <cstring>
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
constexpr int S_SYMBOLIC = 47;
constexpr int S_LABEL    = 48;
constexpr int S_BUILTIN  = 49;
constexpr int S_OPERATOR = 50;

constexpr int JCL_INSTREAM = 1;
constexpr int JCL_OPENSTR  = 2;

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
constexpr COLORREF C_SYMBOLIC = 0xFF00FF; // rose 3270 : variables symboliques JCL (pas de capture, provisoire)
constexpr COLORREF C_LABEL    = 0x00FF00; // vert : labels (comme le texte standard)
constexpr COLORREF C_BUILTIN  = 0x0000FF; // rouge : fonctions built-in et variables spéciales (rc...)
constexpr COLORREF C_OPERATOR = 0x00FFFF; // jaune : opérateurs = + - > < : (non gras)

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
    // ELSE/ELSEIF/ENDIF volontairement absents : ISPF HILITE les affiche en
    // couleur standard (vert), contrairement à IF/THEN (rouge).
    "JOB", "EXEC", "DD", "PROC", "PEND", "SET", "IF",
    "INCLUDE", "JCLLIB", "OUTPUT", "CNTL", "ENDCNTL", "EXPORT", "XMIT", "COMMAND", nullptr
};

bool IsJclVerb(const std::string &w) {
    for (int i = 0; kJclVerbs[i]; ++i)
        if (EqI(w, kJclVerbs[i])) return true;
    return false;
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

void StyleJclOperands(const Styler &st, const std::string &t, Sci_Position i, int &state) {
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    bool inString = (state & JCL_OPENSTR) != 0;
    Sci_Position runStart = i;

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
            if (!closed) { state |= JCL_OPENSTR; return; }
            state &= ~JCL_OPENSTR;
            inString = false;
            continue;
        }
        if (c == ' ' || c == '\t') { ++i; continue; }
        if (c == '\'') {
            bool closed = false;
            Sci_Position e = ScanJclStringOpen(t, i + 1, closed);
            Sci_Position end = closed ? e : n;
            flush(i);
            st.Run(i, end - i, S_STRING);
            runStart = i = end;
            if (!closed) { state |= JCL_OPENSTR; return; }
            continue;
        }
        if (c == '&') {
            Sci_Position j = i + 1;
            while (j < n && (IsAlnum(t[j]) || IsNat(t[j]))) ++j;
            flush(i);
            st.Run(i, j - i, S_SYMBOLIC);
            runStart = i = j;
            continue;
        }
        if (IsDigit(c)) {
            Sci_Position j = i;
            while (j < n && (IsAlnum(t[j]) || t[j] == '.')) ++j;
            flush(i);
            st.Run(i, j - i, S_NUMBER);
            runStart = i = j;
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
            continue;
        }
        if (c == '(' || c == ')' || c == ',' || c == '=') {
            flush(i);
            st.Run(i, 1, S_OPERATOR);
            runStart = ++i;
            continue;
        }
        ++i;
    }
    flush(n);
}

void StyleJclStatement(const Styler &st, const std::string &t, int &state) {
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    st.Run(0, 2, S_OPERAND);
    state &= ~JCL_OPENSTR;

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
        if (p < n && t[p] == '*') {
            state |= JCL_INSTREAM;
        } else {
            Sci_Position q = p;
            while (q < n && t[q] != ' ') ++q;
            if (EqI(t.substr(static_cast<size_t>(p), static_cast<size_t>(q - p)), "DATA"))
                state |= JCL_INSTREAM;
        }
    }

    StyleJclOperands(st, t, operandStart, state);
}

void StyleJclLine(const Styler &st, const std::string &t, int &state) {
    const Sci_Position n = static_cast<Sci_Position>(t.size());
    if (state & JCL_INSTREAM) {
        if (n >= 2 && t[0] == '/' && t[1] == '*') {
            st.Run(0, n, S_OPERAND);
            state &= ~JCL_INSTREAM;
        } else {
            st.Run(0, n, S_INSTREAM);
        }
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
}

void ApplyStyles(HWND hSci, LangMode mode) {
    (void)mode;
    S(hSci, SCI_SETCODEPAGE, SC_CP_UTF8);
    S(hSci, SCI_SETIDLESTYLING, SC_IDLESTYLING_ALL);
    ApplyCaret(hSci);
    S(hSci, SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, 0xFF000000 | C_BG);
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
    DefineStyle(hSci, S_SYMBOLIC, C_SYMBOLIC, true, false);
    DefineStyle(hSci, S_LABEL, C_LABEL, true, false);
    DefineStyle(hSci, S_BUILTIN, C_BUILTIN, false, false);
    DefineStyle(hSci, S_OPERATOR, C_OPERATOR, false, false);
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
