#pragma once

#include <imgui.h>

extern ImFont* g_FontRegular;
extern ImFont* g_FontBold;
extern ImFont* g_FontContentRegular;
extern ImFont* g_FontContentBold;
extern ImFont* g_FontName;
extern ImFont* g_FontIcons;

// legacy size arguments are accepted; the required Terminus font is always 14 px.
// returns false with a visible error and log; callers stop renderer initialization.
bool LoadFonts(bool mergeIconsIntoText, float sizeMain, float sizeIcons,
    float sizeContent = 14.0f, float sizeContentIcons = 14.0f);
