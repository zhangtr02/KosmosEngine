#include "FileDialogs.h"
#include "Core/FileIO.h"
#include "Window.h"
#include <GLFW/glfw3.h>
#include <iterator>
#include <stdexcept>

#ifdef _WIN32
#define NOMINMAX
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <wrl/client.h>
#endif

namespace fs = std::filesystem;

fs::path FileDialogs::chooseFile(const Window& window, const FileDialog& options)
{
#ifdef _WIN32
    wchar_t filename[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = glfwGetWin32Window(window.nativeHandle());
    dialog.lpstrFile = filename;
    dialog.nMaxFile = static_cast<DWORD>(std::size(filename));
    const auto title = utf8Path(options.title).wstring();
    const auto extension =
        options.extension ? utf8Path(options.extension).wstring() : std::wstring{};
    auto filter = utf8Path(options.description).wstring();
    filter += L'\0';
    filter += utf8Path(options.pattern).wstring();
    filter += L'\0';
    dialog.lpstrTitle = title.c_str();
    dialog.lpstrFilter = filter.c_str();
    if (!extension.empty())
        dialog.lpstrDefExt = extension.c_str();
    if (!options.directory.empty())
        dialog.lpstrInitialDir = options.directory.c_str();
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!options.save)
        dialog.Flags |= OFN_FILEMUSTEXIST;
    else if (options.confirmOverwrite)
        dialog.Flags |= OFN_OVERWRITEPROMPT;
    if (options.save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))
        return filename;
    if (const auto error = CommDlgExtendedError())
        throw std::runtime_error("Cannot open file picker (error " + std::to_string(error) + ")");
    return {};
#else
    (void)options;
    (void)window;
    throw std::runtime_error("The file picker requires Windows.");
#endif
}

std::filesystem::path FileDialogs::chooseDirectory(const Window& window, const char* title)
{
#ifdef _WIN32
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized))
        throw std::runtime_error("Cannot initialize folder picker");
    struct Cleanup
    {
        ~Cleanup() { CoUninitialize(); }
    } cleanup;
    Microsoft::WRL::ComPtr<IFileOpenDialog> picker;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&picker))))
        throw std::runtime_error("Cannot create folder picker");
    picker->SetTitle(utf8Path(title).c_str());
    picker->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    const auto status = picker->Show(glfwGetWin32Window(window.nativeHandle()));
    if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return {};
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR name = nullptr;
    if (FAILED(status) || FAILED(picker->GetResult(&item)) ||
        FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)))
        throw std::runtime_error("Cannot select the output folder");
    std::filesystem::path path(name);
    CoTaskMemFree(name);
    return path;
#else
    throw std::runtime_error("The folder picker requires Windows.");
#endif
}
