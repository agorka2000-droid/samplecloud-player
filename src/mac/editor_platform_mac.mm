// macOS services of the editor: NSOpenPanel for files and folders, NSWorkspace for Finder and URLs.

#include "../editor_platform.h"

#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>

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

std::vector<std::string> PickAudioFiles(void* /*nativeParent*/, const std::string& title)
{
    @autoreleasepool
    {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = YES;
        panel.allowedFileTypes = @[ @"wav", @"aif", @"aiff", @"flac", @"ogg" ];
        panel.message = ToNs(title);
        NSWindow* hostWindow = [NSApp keyWindow];
        const NSModalResponse response = [panel runModal];
        [hostWindow makeKeyWindow];
        std::vector<std::string> result;
        if (response != NSModalResponseOK) return result;
        for (NSURL* url in panel.URLs)
            if (const char* path = url.fileSystemRepresentation) result.push_back(path);
        return result;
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

bool OpenInTextEditor(const std::string& utf8Path)
{
    @autoreleasepool
    {
        BOOL isDir = NO;
        NSString* path = ToNs(utf8Path);
        if (path.length == 0 || ![[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&isDir] || isDir) return false;
        // "open -t": the default text editor
        NSError* error = nil;
        NSTask* task = [NSTask launchedTaskWithExecutableURL:[NSURL fileURLWithPath:@"/usr/bin/open"]
                                                   arguments:@[ @"-t", path ]
                                                       error:&error
                                          terminationHandler:nil];
        return task != nil && error == nil;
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

bool DecodeImage(const std::string& utf8Path, int& width, int& height, std::vector<unsigned char>& rgba)
{
    // ImageIO decodes, Core Graphics draws it into an RGBA buffer
    NSURL* url = [NSURL fileURLWithPath:ToNs(utf8Path)];
    CGImageSourceRef source = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
    if (!source) return false;
    CGImageRef image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
    CFRelease(source);
    if (!image) return false;
    const size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    bool ok = false;
    if (w > 0 && h > 0 && w <= 8192 && h <= 8192)
    {
        rgba.assign(w * h * 4, 0);
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(rgba.data(), w, h, 8, w * 4, space, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(space);
        if (ctx)
        {
            CGContextDrawImage(ctx, CGRectMake(0, 0, CGFloat(w), CGFloat(h)), image);
            CGContextRelease(ctx);
            width = int(w);
            height = int(h);
            ok = true;
        }
    }
    CGImageRelease(image);
    return ok;
}

bool MoveToTrash(void* nativeParent, const std::vector<std::string>& utf8Paths, int& moved, std::string& error)
{
    (void)nativeParent;
    moved = 0;
    @autoreleasepool
    {
        for (const std::string& p : utf8Paths)
        {
            NSURL* url = [NSURL fileURLWithPath:ToNs(p)];
            NSError* err = nil;
            if (![[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:nil error:&err])
            {
                error = "Could not move " + std::string(url.lastPathComponent.UTF8String ?: "") + " to the Trash" +
                        (err ? std::string(": ") + (err.localizedDescription.UTF8String ?: "") : std::string());
                return false;
            }
            ++moved;
        }
    }
    return true;
}

const char* TrashName() { return "Trash"; }

} // namespace scp::platform
