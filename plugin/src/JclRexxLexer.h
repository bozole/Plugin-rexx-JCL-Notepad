// JclRexxLexer.h — Container lexer providing ISPF-like highlighting for JCL and REXX.
#pragma once

#include <windows.h>
#include "sci_min.h"

enum LangMode { LANG_NONE = 0, LANG_JCL = 1, LANG_REXX = 2 };

namespace JclRexx {

// Defines the style attributes (foreground/background/bold/italic) for the
// given language on the given Scintilla control.
void ApplyStyles(HWND hSci, LangMode mode);

// Re-applies the caret colour (white) and width. Cheap enough to be called
// on every SCN_UPDATEUI so Notepad++ cannot leave an invisible caret on the
// black background.
void ApplyCaret(HWND hSci);

// Restores the Scintilla element colours (caret, current line background) to
// their Notepad++ theme values. Element colours are per Scintilla view, not
// per buffer, so this MUST be called when leaving a JCL/REXX buffer for an
// unmanaged document, otherwise the black current-line band follows the
// caret on a white background.
void ResetViewColours(HWND hSci);

// Styles [start, end) with the per-line state machines. Cross-line state
// (JCL instream data, REXX comment nesting) is read from / written to
// Scintilla line states, so incremental restyling is safe.
void StyleRange(HWND hSci, Sci_Position start, Sci_Position end, LangMode mode);

} // namespace JclRexx
