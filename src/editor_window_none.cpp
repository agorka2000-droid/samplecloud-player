// Builds without an editor (Linux without the X11 / OpenGL development files): the plugin runs without a GUI.

#include "editor_window.h"

namespace scp
{

const char* EditorWindow::PlatformApi() { return nullptr; }
bool EditorWindow::UsesPhysicalPixels() { return true; }
std::unique_ptr<EditorWindow> EditorWindow::Create(PlayerPlugin&, uint32_t, uint32_t, double) { return nullptr; }

} // namespace scp
