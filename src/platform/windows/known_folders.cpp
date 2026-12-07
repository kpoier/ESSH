#include "known_folders.hpp"
#include "win32.hpp"

#include <shlobj.h>
#include <shellapi.h>

namespace essh::platform::windows {

std::filesystem::path downloads_folder()
{
    PWSTR path = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, &path);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(path, CoTaskMemFree);
    check_hresult(result, "Locating the Windows Downloads folder");
    return std::filesystem::path(owned.get());
}

void open_downloads_folder()
{
    const ComApartment apartment;
    const auto folder = downloads_folder();
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    request.lpVerb = L"explore";
    request.lpFile = folder.c_str();
    request.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request)) {
        throw_windows_error("Opening the Windows Downloads folder in File Explorer");
    }
}

} // namespace essh::platform::windows
