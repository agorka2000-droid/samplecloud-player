// macOS services of the editor: NSOpenPanel for files and folders, NSWorkspace for Finder and URLs.

#include "../editor_platform.h"

#import <Cocoa/Cocoa.h>

#if !__has_feature(objc_arc)
#error "editor_platform_mac.mm needs ARC (-fobjc-arc)"
#endif

namespace fs = std::filesystem;

namespace scp::platform
{

namespace
{

NSString* ToNs(const std::string& utf8)
{
    NSString* s = [NSString stringWithUTF8String:utf8.c_str()];
    return s ? s : @"";
}

/// Runs the panel app-modally (the editor wants the answer synchronously) and returns the chosen path.
std::optional<std::string> RunPanel(NSOpenPanel* panel)
{
    NSWindow* hostWindow = [NSApp keyWindow];
    const NSModalResponse response = [panel runModal];
    [hostWindow makeKeyWindow]; // give the keyboard back to the window with the editor
    if (response != NSModalResponseOK) return std::nullopt;
    NSURL* url = panel.URLs.firstObject;
    const char* path = url ? url.fileSystemRepresentation : nullptr;
    if (!path) return std::nullopt;
    return std::string(path);
}

} // namespace

std::optional<std::string> PickSfzFile(void* nativeParent, const std::string& initialUtf8Path)
{
    @autoreleasepool
    {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.allowedFileTypes = @[ @"sfz" ];
        panel.message = @"Open SFZ instrument";
        if (!initialUtf8Path.empty())
        {
            const fs::path folder = fs::u8path(initialUtf8Path).parent_path();
            panel.directoryURL = [NSURL fileURLWithPath:ToNs(folder.u8string()) isDirectory:YES];
        }
        return RunPanel(panel);
    }
}

std::optional<std::string> PickFolder(void* nativeParent, const std::string& title, const std::string& initialUtf8Path)
{
    @autoreleasepool
    {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = NO;
        panel.canChooseDirectories = YES;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        panel.message = ToNs(title); // modern panels do not show the title
        panel.prompt = @"Choose";
        if (!initialUtf8Path.empty()) panel.directoryURL = [NSURL fileURLWithPath:ToNs(initialUtf8Path) isDirectory:YES];
        return RunPanel(panel);
    }
}

bool OpenFolder(const std::string& utf8Path)
{
    @autoreleasepool
    {
        BOOL isDir = NO;
        NSString* path = ToNs(utf8Path);
        if (path.length == 0 || ![[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&isDir] || !isDir) return false;
        return [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:path isDirectory:YES]];
    }
}

std::vector<fs::path> UIFontFiles()
{
    // San Francisco, the system UI font (macOS 10.15+); it has no separate semibold file, so the
    // title uses it too. Without it the editor falls back to ImGui's built-in font.
    return {"/System/Library/Fonts/SFNS.ttf"};
}

void OpenUrl(const char* url)
{
    if (!url) return;
    @autoreleasepool
    {
        NSString* s = [NSString stringWithUTF8String:url];
        NSURL* u = s ? [NSURL URLWithString:s] : nil;
        if (u) [[NSWorkspace sharedWorkspace] openURL:u];
    }
}

} // namespace scp::platform
