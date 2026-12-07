#include "known_folders.hpp"
#include "win32.hpp"

#include <shlobj.h>

namespace essh::platform::windows {

std::filesystem::path downloads_folder()
{
    PWSTR path = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, &path);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(path, CoTaskMemFree);
    if (FAILED(result)) {
        throw_windows_error("Opening the Windows Downloads folder. Enter an explicit destination if it is unavailable",
                            HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result)
                                                                     : static_cast<DWORD>(result));
    }
    return std::filesystem::path(owned.get());
}

} // namespace essh::platform::windows
