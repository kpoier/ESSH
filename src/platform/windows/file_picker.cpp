#include "file_picker.hpp"

#include "win32.hpp"

#include <shobjidl.h>
#include <wrl/client.h>

namespace essh::platform::windows {
namespace {

constexpr HRESULT cancelled = HRESULT_FROM_WIN32(ERROR_CANCELLED);

class DialogCancellation {
public:
    explicit DialogCancellation(IFileDialog& dialog)
    {
        const auto module = GetModuleHandleW(nullptr);
        static const ATOM registered = [module] {
            WNDCLASSW window_class{};
            window_class.lpfnWndProc = dispatch;
            window_class.hInstance = module;
            window_class.lpszClassName = class_name;
            const auto atom = RegisterClassW(&window_class);
            if (atom == 0) {
                throw_windows_error("Registering the Windows file picker cancellation window");
            }
            return atom;
        }();
        const auto identifier = reinterpret_cast<LPCWSTR>(static_cast<ULONG_PTR>(registered));
        window_ = CreateWindowExW(0, identifier, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, module, &dialog);
        if (window_ == nullptr) {
            throw_windows_error("Creating the Windows file picker cancellation window");
        }
    }

    ~DialogCancellation() { DestroyWindow(window_); }
    DialogCancellation(const DialogCancellation&) = delete;
    DialogCancellation& operator=(const DialogCancellation&) = delete;

    void request() const
    {
        // Wake the modal loop on its own STA without blocking SSH shutdown.
        SendNotifyMessageW(window_, close_dialog, 0, 0);
    }

private:
    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
    {
        if (message == WM_NCCREATE) {
            const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
        } else if (message == close_dialog || message == WM_TIMER) {
            auto* dialog = reinterpret_cast<IFileDialog*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            if (SUCCEEDED(dialog->Close(cancelled))) {
                KillTimer(window, retry_close);
            } else if (message == close_dialog) {
                // A disconnect can arrive while Show is still initializing the dialog.
                SetTimer(window, retry_close, 50, nullptr);
            }
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }

    static constexpr wchar_t class_name[] = L"ESSH.FilePickerCancellation";
    static constexpr UINT close_dialog = WM_APP;
    static constexpr UINT_PTR retry_close = 1;
    HWND window_ = nullptr;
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
    check_hresult(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(dialog.GetAddressOf())), "Creating the Windows file picker");

    FILEOPENDIALOGOPTIONS options{};
    check_hresult(dialog->GetOptions(&options), "Reading file picker options");
    check_hresult(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST
                                   | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT), "Setting file picker options");
    check_hresult(dialog->SetTitle(L"ESSH - Select one file to upload"), "Setting the file picker title");

    auto owner = GetConsoleWindow();
    if (!IsWindowVisible(owner)) {
        owner = nullptr;
    }
    const DialogCancellation cancellation(*dialog.Get());
    const std::stop_callback on_stop(stop, [&cancellation] { cancellation.request(); });
    if (stop.stop_requested()) {
        return std::nullopt;
    }
    const HRESULT shown = dialog->Show(owner);
    if (shown == cancelled || stop.stop_requested()) {
        return std::nullopt;
    }
    check_hresult(shown, "Opening the Windows file picker");

    Microsoft::WRL::ComPtr<IShellItem> selection;
    check_hresult(dialog->GetResult(selection.GetAddressOf()), "Reading the selected file");
    PWSTR path = nullptr;
    check_hresult(selection->GetDisplayName(SIGDN_FILESYSPATH, &path), "Reading the selected file path");
    const std::unique_ptr<wchar_t, FreeTaskMemory> file(path);
    return std::wstring(file.get());
}

} // namespace essh::platform::windows
