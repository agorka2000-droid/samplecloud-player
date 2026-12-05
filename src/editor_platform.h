#pragma once
// OS services the editor needs. One implementation per platform (win32/editor_platform_win32.cpp, ...).

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scp::platform
{

/// Native "open .sfz" dialog, modal to nativeParent (HWND / NSView* / X11 Window). Returns a UTF-8 path.
std::optional<std::string> PickSfzFile(void* nativeParent, const std::string& initialUtf8Path);

/// UI font files to try, in order: {regular, semibold}. Missing files fall back to ImGui's default font.
std::vector<std::filesystem::path> UIFontFiles();

/// Opens a URL in the default browser.
void OpenUrl(const char* url);

} // namespace scp::platform
