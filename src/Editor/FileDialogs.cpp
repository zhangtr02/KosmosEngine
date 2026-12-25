#include "FileDialogs.h"
#include "Project/Project.h"
#include "Workspace.h"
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

fs::path FileDialogs::chooseFile(GLFWwindow* window, FileAction action,
                                 const Project& currentProject)
{
#ifdef _WIN32
    wchar_t filename[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = glfwGetWin32Window(window);
    dialog.lpstrFile = filename;
    dialog.nMaxFile = static_cast<DWORD>(std::size(filename));
    const bool project = action == FileAction::NewProject || action == FileAction::OpenProject;
    const bool save = action == FileAction::SaveSceneAs || action == FileAction::NewProject;
    const bool model = action == FileAction::ImportModel;
    fs::path initial;
    if (!project && currentProject)
    {
        initial = currentProject.assetsDirectory();
        const auto preferred = initial / (model ? "Models" : "Scenes");
        if (fs::is_directory(preferred))
            initial = preferred;
        dialog.lpstrInitialDir = initial.c_str();
    }
    if (project)
    {
        dialog.lpstrTitle = save ? L"New Project" : L"Open Project";
        dialog.lpstrFilter = L"Kosmos Project (*.kproject)\0*.kproject\0";
        dialog.lpstrDefExt = L"kproject";
    }
    else
    {
        dialog.lpstrTitle = model ? L"Import Model" : save ? L"Save Scene As" : L"Open Scene";
        dialog.lpstrFilter = model ? L"Models (*.gltf, *.glb, *.fbx)\0*.gltf;*.glb;*.fbx\0"
                                   : L"Kosmos Scene (*.kosmos)\0*.kosmos\0";
        dialog.lpstrDefExt = model ? nullptr : L"kosmos";
    }
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!save)
        dialog.Flags |= OFN_FILEMUSTEXIST;
    else if (!project)
        dialog.Flags |= OFN_OVERWRITEPROMPT;
    if (save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))
        return filename;
    if (const auto error = CommDlgExtendedError())
        throw std::runtime_error("Cannot open file picker (error " + std::to_string(error) + ")");
    return {};
#else
    (void)action;
    throw std::runtime_error("The file picker requires Windows.");
#endif
}

std::filesystem::path FileDialogs::chooseCookDirectory(GLFWwindow* window)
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
    picker->SetTitle(L"Cook Content - choose an empty folder outside Assets");
    picker->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    const auto status = picker->Show(glfwGetWin32Window(window));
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
