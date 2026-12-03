#include "file_picker.hpp"

#include "win32.hpp"

#include <shobjidl.h>
#include <wrl/client.h>

namespace essh::platform::windows {
namespace {

void check_result(HRESULT result, const char* operation)
{
    if (FAILED(result)) {
        throw_windows_error(operation, HRESULT_FACILITY(result) == FACILITY_WIN32
            ? HRESULT_CODE(result) : static_cast<DWORD>(result));
    }
}

class ComApartment {
public:
    ComApartment()
    {
        check_result(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE),
                     "Initializing the Windows file picker");
    }

    ~ComApartment() { CoUninitialize(); }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
};

constexpr HRESULT cancelled = HRESULT_FROM_WIN32(ERROR_CANCELLED);

class DialogStopTimer {
public:
    DialogStopTimer(IFileDialog& dialog, std::stop_token stop) : dialog_(dialog), stop_(stop)
    {
        // The dialog pumps messages on this STA. Close must run on the same thread as Show.
        timer_ = SetTimer(nullptr, 0, 100, check_stop);
        if (timer_ == 0) {
            throw_windows_error("Starting the Windows file picker timer");
        }
        active_ = this;
    }

    ~DialogStopTimer()
    {
        active_ = nullptr;
        KillTimer(nullptr, timer_);
    }

    DialogStopTimer(const DialogStopTimer&) = delete;
    DialogStopTimer& operator=(const DialogStopTimer&) = delete;

private:
    static void CALLBACK check_stop(HWND, UINT, UINT_PTR timer, DWORD)
    {
        if (active_ != nullptr && active_->timer_ == timer && active_->stop_.stop_requested()) {
            active_->dialog_.Close(cancelled);
        }
    }

    static inline thread_local DialogStopTimer* active_ = nullptr;
    IFileDialog& dialog_;
    std::stop_token stop_;
    UINT_PTR timer_ = 0;
};

struct FreeTaskMemory {
    void operator()(wchar_t* pointer) const noexcept { CoTaskMemFree(pointer); }
};

} // namespace

std::optional<std::wstring> choose_upload_file(std::stop_token stop)
{
    if (stop.stop_requested()) {
        return std::nullopt;
    }
    const ComApartment apartment;
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    check_result(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(dialog.GetAddressOf())), "Creating the Windows file picker");

    FILEOPENDIALOGOPTIONS options{};
    check_result(dialog->GetOptions(&options), "Reading file picker options");
    check_result(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST
                                   | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT), "Setting file picker options");
    check_result(dialog->SetTitle(L"ESSH - Select one file to upload"), "Setting the file picker title");

    auto owner = GetConsoleWindow();
    if (!IsWindowVisible(owner)) {
        owner = nullptr;
    }
    const DialogStopTimer timer(*dialog.Get(), stop);
    const HRESULT shown = dialog->Show(owner);
    if (shown == cancelled || stop.stop_requested()) {
        return std::nullopt;
    }
    check_result(shown, "Opening the Windows file picker");

    Microsoft::WRL::ComPtr<IShellItem> selection;
    check_result(dialog->GetResult(selection.GetAddressOf()), "Reading the selected file");
    PWSTR path = nullptr;
    check_result(selection->GetDisplayName(SIGDN_FILESYSPATH, &path), "Reading the selected file path");
    const std::unique_ptr<wchar_t, FreeTaskMemory> file(path);
    return std::wstring(file.get());
}

} // namespace essh::platform::windows
