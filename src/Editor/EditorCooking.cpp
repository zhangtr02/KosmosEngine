#include "Assets/Cooking/AssetCooker.h"
#include "Core/FileIO.h"
#include "Editor.h"
#include <chrono>
#include <stdexcept>

#ifdef _WIN32
#define NOMINMAX
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <shobjidl.h>
#include <wrl/client.h>
#endif

namespace
{
std::filesystem::path chooseCookDirectory(GLFWwindow* window)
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
} // namespace

void Editor::beginCook()
{
    try
    {
        if (engine_.project().mainScene().empty())
            throw std::runtime_error("Set a main scene before cooking content.");
        const auto directory = chooseCookDirectory(window_);
        if (directory.empty())
            return;
        // Only saved assets cross the worker boundary. Nothing references the live scene.
        auto& jobs = engine_.jobs();
        cookJob_ = jobs.submit(JobSystem::Priority::Background,
                               [project = engine_.project(), directory, &jobs]
                               {
                                   cookProject(project, directory, jobs);
                               });
        cookNotice_ = notifications_.progress("Cooking content", pathUtf8(directory));
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Cook failed", error.what());
    }
}

void Editor::pollCook()
{
    if (!cookJob_.valid() ||
        cookJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    try
    {
        cookJob_.get();
        notifications_.finish(cookNotice_, NotificationType::Success, "Content cooked");
    }
    catch (const std::exception& error)
    {
        notifications_.finish(cookNotice_, NotificationType::Error, "Cook failed", error.what());
    }
}
