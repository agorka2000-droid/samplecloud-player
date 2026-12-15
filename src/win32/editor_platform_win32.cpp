#include "../editor_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>

namespace fs = std::filesystem;

namespace scp::platform
{

namespace
{
std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string WideToUtf8(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

fs::path KnownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}
} // namespace

std::vector<std::string> PickAudioFiles(void* nativeParent, const std::string& title)
{
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::vector<std::string> result;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
    {
        const COMDLG_FILTERSPEC filters[] = {{L"Audio files (*.wav, *.aif, *.aiff, *.flac, *.ogg)", L"*.wav;*.aif;*.aiff;*.flac;*.ogg"},
                                             {L"All files (*.*)", L"*.*"}};
        dlg->SetFileTypes(UINT(std::size(filters)), filters);
        dlg->SetTitle(Utf8ToWide(title).c_str());
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT);
        if (SUCCEEDED(dlg->Show(static_cast<HWND>(nativeParent))))
        {
            IShellItemArray* items = nullptr;
            if (SUCCEEDED(dlg->GetResults(&items)))
            {
                DWORD n = 0;
                items->GetCount(&n);
                for (DWORD i = 0; i < n; ++i)
                {
                    IShellItem* item = nullptr;
                    if (FAILED(items->GetItemAt(i, &item))) continue;
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                    {
                        result.push_back(WideToUtf8(path));
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
                items->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(coInit)) CoUninitialize();
    return result;
}

std::optional<std::string> PickSfzFile(void* nativeParent, const std::string& initialUtf8Path)
{
    // The host's UI thread is normally STA already; initialize COM only if it is not.
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::optional<std::string> result;

    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
    {
        const COMDLG_FILTERSPEC filters[] = {{L"SFZ instruments (*.sfz)", L"*.sfz"}, {L"All files (*.*)", L"*.*"}};
        dlg->SetFileTypes(UINT(std::size(filters)), filters);
        dlg->SetTitle(L"Open SFZ instrument");
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);

        if (!initialUtf8Path.empty())
        {
            const fs::path folder = fs::path(Utf8ToWide(initialUtf8Path)).parent_path();
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item))))
            {
                dlg->SetFolder(item);
                item->Release();
            }
        }

        if (SUCCEEDED(dlg->Show(static_cast<HWND>(nativeParent))))
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)))
            {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                {
                    result = WideToUtf8(path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    }

    if (SUCCEEDED(coInit)) CoUninitialize();
    return result;
}

std::optional<std::string> PickFolder(void* nativeParent, const std::string& title, const std::string& initialUtf8Path)
{
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::optional<std::string> result;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
    {
        dlg->SetTitle(Utf8ToWide(title).c_str());
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        if (!initialUtf8Path.empty())
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(Utf8ToWide(initialUtf8Path).c_str(), nullptr, IID_PPV_ARGS(&item))))
            {
                dlg->SetFolder(item);
                item->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(static_cast<HWND>(nativeParent))))
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)))
            {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                {
                    result = WideToUtf8(path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(coInit)) CoUninitialize();
    return result;
}

bool OpenFolder(const std::string& utf8Path)
{
    const std::wstring path = Utf8ToWide(utf8Path);
    std::error_code ec;
    if (path.empty() || !fs::is_directory(fs::path(path), ec)) return false;
    // ShellExecute needs COM on the calling thread, which a host may not have set up
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    AllowSetForegroundWindow(ASFW_ANY); // let the Explorer window come to the front
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"explore";
    sei.lpFile = path.c_str();
    sei.nShow = SW_SHOWNORMAL;
    bool ok = ShellExecuteExW(&sei) != FALSE;
    if (!ok)
    {
        // no "explore" verb registered: start Explorer on the folder
        const std::wstring args = L"\"" + path + L"\"";
        sei.lpVerb = nullptr;
        sei.lpFile = L"explorer.exe";
        sei.lpParameters = args.c_str();
        ok = ShellExecuteExW(&sei) != FALSE;
    }
    if (SUCCEEDED(coInit)) CoUninitialize();
    return ok;
}

bool OpenInTextEditor(const std::string& utf8Path)
{
    const std::wstring path = Utf8ToWide(utf8Path);
    std::error_code ec;
    if (path.empty() || !fs::is_regular_file(fs::path(path), ec)) return false;
    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    AllowSetForegroundWindow(ASFW_ANY);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.nShow = SW_SHOWNORMAL;
    // an editor registered for .sfz itself ("open" may well be another sampler)
    sei.lpVerb = L"edit";
    sei.lpFile = path.c_str();
    bool ok = ShellExecuteExW(&sei) != FALSE;
    if (!ok)
    {
        // the app that opens .txt files, else Notepad
        wchar_t exe[MAX_PATH * 2] = {};
        DWORD len = DWORD(std::size(exe));
        const std::wstring args = L"\"" + path + L"\"";
        sei.lpVerb = nullptr;
        sei.lpParameters = args.c_str();
        if (SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_EXECUTABLE, L".txt", L"open", exe, &len)) && exe[0])
        {
            sei.lpFile = exe;
            ok = ShellExecuteExW(&sei) != FALSE;
        }
        if (!ok)
        {
            sei.lpFile = L"notepad.exe";
            ok = ShellExecuteExW(&sei) != FALSE;
        }
    }
    if (SUCCEEDED(coInit)) CoUninitialize();
    return ok;
}

std::vector<fs::path> UIFontFiles()
{
    const fs::path fonts = KnownFolder(FOLDERID_Fonts);
    return {fonts / L"segoeui.ttf", fonts / L"seguisb.ttf"};
}

void OpenUrl(const char* url) { ShellExecuteW(nullptr, L"open", Utf8ToWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

bool DecodeImage(const std::string& utf8Path, int& width, int& height, std::vector<unsigned char>& rgba)
{
    // Windows Imaging Component; COM may already be set up on this thread by the host
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    {
        IWICImagingFactory* factory = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICBitmapSource* converted = nullptr;
        UINT w = 0, h = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateDecoderFromFilename(Utf8ToWide(utf8Path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, frame, &converted)) &&
            SUCCEEDED(converted->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 8192 && h <= 8192)
        {
            rgba.assign(size_t(w) * size_t(h) * 4, 0);
            if (SUCCEEDED(converted->CopyPixels(nullptr, w * 4, UINT(rgba.size()), rgba.data())))
            {
                width = int(w);
                height = int(h);
                ok = true;
            }
        }
        if (converted) converted->Release();
        if (frame) frame->Release();
        if (decoder) decoder->Release();
        if (factory) factory->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}

bool MoveToTrash(void* nativeParent, const std::vector<std::string>& utf8Paths, int& moved, std::string& error)
{
    moved = 0;
    for (const std::string& p : utf8Paths)
    {
        // one at a time: the count and the reason are then for that file
        std::wstring from = Utf8ToWide(p);
        from.push_back(L'\0'); // a list, ended by two
        from.push_back(L'\0');
        SHFILEOPSTRUCTW op{};
        op.hwnd = static_cast<HWND>(nativeParent);
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        // FOF_ALLOWUNDO: to the Recycle Bin. Where there is none (a network drive) Windows would delete
        // the file for good: FOF_WANTNUKEWARNING asks first, and a No leaves it.
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT;
        const int r = SHFileOperationW(&op);
        if (r != 0 || op.fAnyOperationsAborted)
        {
            error = op.fAnyOperationsAborted ? "Stopped at " + fs::path(Utf8ToWide(p)).filename().u8string()
                                             : "Could not move " + fs::path(Utf8ToWide(p)).filename().u8string() + " to the Recycle Bin";
            return false;
        }
        ++moved;
    }
    return true;
}

const char* TrashName() { return "Recycle Bin"; }

} // namespace scp::platform
