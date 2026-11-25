#pragma once

#ifdef _WIN32
#include "platform/ui_text.h"
#endif

namespace disc_diagnostics {
#ifdef _WIN32
using ::tr;
#else
// The native disc reader returns English diagnostics outside the desktop UI.
inline const wchar_t *tr(const wchar_t *message) { return message; }
#define N_(message) message
#endif
}
