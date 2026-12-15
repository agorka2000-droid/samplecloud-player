#pragma once
// OS services the editor needs. One implementation per platform (win32/editor_platform_win32.cpp,
// mac/editor_platform_mac.mm, linux/editor_platform_linux.cpp).

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace scp::platform
{

/// Native "open .sfz" dialog, modal to nativeParent (HWND / NSView* / X11 Window). Returns a UTF-8 path.
std::optional<std::string> PickSfzFile(void* nativeParent, const std::string& initialUtf8Path);

/// Native "open audio files" dialog (WAV, AIFF, FLAC, OGG), several at once, modal to nativeParent.
/// Returns UTF-8 paths; empty if cancelled.
std::vector<std::string> PickAudioFiles(void* nativeParent, const std::string& title);

/// Native folder picker, modal to nativeParent. Returns a UTF-8 path.
std::optional<std::string> PickFolder(void* nativeParent, const std::string& title, const std::string& initialUtf8Path);

/// Shows a folder in the file manager; false if it is not there or could not be opened.
bool OpenFolder(const std::string& utf8Path);

/// Opens a text file (an .sfz) in a text editor: the file's "edit" handler, or the app that opens
/// .txt files (Windows); the default text editor (macOS); the file's default app (Linux).
/// False if it is not there or nothing could be started.
bool OpenInTextEditor(const std::string& utf8Path);

/// Moves files to the Recycle Bin (Windows) or the Trash (macOS, Linux: the freedesktop.org trash),
/// never deleting them outright; modal to nativeParent where the OS asks something. Stops at the
/// first that can't be moved; false, with a reason, then. moved: how many were.
bool MoveToTrash(void* nativeParent, const std::vector<std::string>& utf8Paths, int& moved, std::string& error);

/// "Recycle Bin" or "Trash".
const char* TrashName();

/// UI font files to try, in order: {regular, semibold}. Missing files fall back to ImGui's default font.
std::vector<std::filesystem::path> UIFontFiles();

/// Opens a URL in the default browser.
void OpenUrl(const char* url);

/// Decodes an image file (JPEG, PNG) into 8-bit RGBA, rows top to bottom; false if it cannot.
bool DecodeImage(const std::string& utf8Path, int& width, int& height, std::vector<unsigned char>& rgba);

} // namespace scp::platform
