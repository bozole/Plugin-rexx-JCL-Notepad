// JclRexxLexer.h — Container lexer providing ISPF-like highlighting for JCL and REXX.
#pragma once

#include <windows.h>
#include "sci_min.h"

enum LangMode { LANG_NONE = 0, LANG_JCL = 1, LANG_REXX = 2 };

namespace JclRexx {

// Defines the style attributes (foreground/background/bold/italic) for the
// given language on the given Scintilla control.
void ApplyStyles(HWND hSci, LangMode mode);

// Styles [start, end) with the per-line state machines. Cross-line state
// (JCL instream data, REXX comment nesting) is read from / written to
// Scintilla line states, so incremental restyling is safe.
void StyleRange(HWND hSci, Sci_Position start, Sci_Position end, LangMode mode);

} // namespace JclRexx
