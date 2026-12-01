// sci_min.h — Minimal Scintilla 5.x constants for the JCL/REXX container lexer.
//
// Values verified against notepad-plus-plus/master (scintilla/include/Scintilla.h)
// and scintilla.org/Scintilla5Migration.html. Only the subset used by this plugin
// is defined here so the plugin does not need the full upstream headers.
//
// NOTE: SCI_SETILEXER = 4033, verified directly against
// scintilla/include/Scintilla.h of notepad-plus-plus master (line 1243).
// (4003 was SCI_COLOURISE in Scintilla 4, removed in v5 — sending 4003 was
// silently ignored, which is why the UPDATEUI/MODIFIED fallbacks were needed.)
// Ownership is safe: ScintillaBase::WndProc calls LexState()->SetInstance()
// which does instance.reset(instance_) (unique_ptr); Notepad++ passes fresh
// CreateLexer() results without keeping a reference (ScintillaEditView.cpp),
// so SCI_SETILEXER(0,0) frees N++'s lexer with no double-free.

#pragma once

#include <windows.h>
#include <cstdint>

typedef uintptr_t uptr_t;
typedef intptr_t sptr_t;
typedef intptr_t Sci_Position;

// --- Lexers ---------------------------------------------------------------
#define SCLEX_CONTAINER 0
#define SCLEX_NULL 1

// --- Messages used by the plugin -------------------------------------------
#define SCI_CLEARDOCUMENTSTYLE 2005
#define SCI_GETLENGTH 2006
#define SCI_GETCHARAT 2007
#define SCI_GETSTYLEAT 2010
#define SCI_GETENDSTYLED 2028
#define SCI_SETEOLMODE 2031
#define SCI_SETCODEPAGE 2037
#define SCI_STARTSTYLING 2032
#define SCI_SETSTYLING 2033
#define SCI_GETSTYLEINDEXAT 2038
#define SCI_GETTEXTRANGEFULL 2039
#define SCI_STYLECLEARALL 2050
#define SCI_STYLESETFORE 2051
#define SCI_STYLESETBACK 2052
#define SCI_STYLESETBOLD 2053
#define SCI_STYLESETITALIC 2054
#define SCI_STYLESETSIZE 2055
#define SCI_STYLEGETSIZE 2485
#define SCI_SETCARETWIDTH 2188
#define SCI_SETCARETFORE 2069
#define SCI_STYLESETFONT 2056
#define SCI_STYLESETEOLFILLED 2057
#define SCI_STYLESETUNDERLINE 2059
#define SCI_SETLINESTATE 2092
#define SCI_GETLINESTATE 2093
#define SCI_GETLINEENDPOSITION 2136
#define SCI_GETLINE 2153
#define SCI_GETLINECOUNT 2154
#define SCI_LINEFROMPOSITION 2166
#define SCI_POSITIONFROMLINE 2167
#define SCI_SETTEXT 2181
#define SCI_GETTEXT 2182
#define SCI_GETTEXTLENGTH 2183
#define SCI_GETDIRECTFUNCTION 2184
#define SCI_GETDIRECTPOINTER 2185
#define SCI_SETIDLESTYLING 2692
#define SCI_SETILEXER 4033

// Lignes de marge verticales (edge lines). Valeurs verifiees dans le
// Scintilla.h officiel (miroir github.com/mirror/scintilla) :
#define EDGE_NONE 0
#define EDGE_LINE 1
#define EDGE_BACKGROUND 2
#define EDGE_MULTILINE 3
#define SCI_SETEDGECOLUMN 2361
#define SCI_SETEDGEMODE 2363
#define SCI_SETEDGECOLOUR 2365
#define SCI_MULTIEDGEADDLINE 2694
#define SCI_MULTIEDGECLEARALL 2695

// Tabulation -> espaces. Valeurs verifiees dans le Scintilla.h officiel
// (miroir github.com/mirror/scintilla) :
#define SCI_SETTABWIDTH 2036
#define SCI_SETUSETABS 2124
#define SCI_SETTABINDENTS 2260
#define SCI_SETBACKSPACEUNINDENTS 2262

// Éléments (API Scintilla 5, prioritaire sur les anciens SCI_SETCARE*)
// Valeurs vérifiées dans Scintilla.h officiel (dépôt notepad-plus-plus) :
// 2753=set, 2754=get, 2755=reset
#define SCI_SETELEMENTCOLOUR 2753
#define SCI_RESETELEMENTCOLOUR 2755
#define SC_ELEMENT_SELECTION_BACK 11
#define SC_ELEMENT_SELECTION_INACTIVE_BACK 17
#define SC_ELEMENT_CARET 40
#define SC_ELEMENT_CARET_LINE_BACK 50

#define SC_IDLESTYLING_NONE 0
#define SC_IDLESTYLING_TOVISIBLE 1
#define SC_IDLESTYLING_AFTERVISIBLE 2
#define SC_IDLESTYLING_ALL 3

#define STYLE_DEFAULT 32
#define STYLE_LINENUMBER 33
#define STYLE_LASTPREDEFINED 39
#define SCI_STYLEGETFORE 2481
#define SCI_STYLEGETBACK 2482
#define STYLE_MAX 255
#define SC_CP_UTF8 65001

// --- Notifications ----------------------------------------------------------
#define SCN_STYLENEEDED 2000
#define SCN_CHARADDED 2001
#define SCN_UPDATEUI 2007
#define SCN_MODIFIED 2008

#define SC_MOD_INSERTTEXT 0x1
#define SC_MOD_DELETETEXT 0x2

// Layout identical to struct SCNotification in Scintilla.h of
// notepad-plus-plus master (fields verified in order).
struct SCNotification {
    NMHDR nmhdr;
    Sci_Position position;
    int ch;
    int modifiers;
    int modificationType;
    const char *text;
    Sci_Position length;
    Sci_Position linesAdded;
    int message;
    uptr_t wParam;
    sptr_t lParam;
    Sci_Position line;
    int foldLevelNow;
    int foldLevelPrev;
    int margin;
    int listType;
    int x;
    int y;
    int token;
    Sci_Position annotationLinesAdded;
    int updated;
    int listCompletionMethod;
    int characterSource;
};


