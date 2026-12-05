#pragma once
// Editor color themes. The editor reads every color from the current theme, so a theme change
// applies on the next frame.

#include <cstdint>
#include <string>
#include <vector>

namespace scp
{

struct Theme
{
    const char* id;
    const char* name;
    const char* blurb;

    // window and panels
    uint32_t bg, panel, panel2, border, text, textDim;
    // accent: arcs, lit LEDs, the open page; accentText: accent-colored text (on panels and on
    // accentFill); accentFill: a selected button (with its hover / pressed shades)
    uint32_t accent, accentText, accentFill, accentFillHover, accentFillActive;
    uint32_t ok, warn, error;
    // controls
    uint32_t hover, pressed, frameHover, frameActive, header, headerHover, headerActive;
    // the little screens (envelope, filter, effects) and the meter
    uint32_t screen, screenLine, screenLine2, screenText, screenGrid;
    // keyboard
    uint32_t keyWhite, keyBlack, keyWhiteSilent, keyBlackSilent, keyMarkWhite, keyMarkBlack;
    uint32_t keyDownWhite, keyDownBlack, keySwitchWhite, keySwitchBlack;
    // knobs and the fader cap
    uint32_t knobFace, knobHover, knobPointer, capFace, capHover;
};

/// Every theme, the default first.
const std::vector<Theme>& Themes();
/// The theme in use.
const Theme& Th();
/// Uses the theme with this id (the default if there is none).
void UseTheme(const std::string& id);

} // namespace scp
