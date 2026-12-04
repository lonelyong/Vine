// The Win32 half of `createWindow()`: one window of this process' window class, its messages, and nothing else.

#include <vine/windowing/Window.hpp>

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>

#if !defined(WIN32_LEAN_AND_MEAN)
#    define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

VN_WINDOWING_NS_BEGIN

namespace
{

/// The class every window of this module belongs to; registered once per process.
constexpr wchar_t kWindowClass[] = L"VineWindowingWindow";

/**
 * @brief Converts a UTF-8 title into the UTF-16 the Win32 API takes.
 *
 * @param text The title in UTF-8.
 * @return The same text as UTF-16; empty when @p text is empty or cannot be converted.
 */
std::wstring toWide(const String& text)
{
    const std::string_view bytes = text.std_str_view();
    if (bytes.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), wide.data(), length);
    return wide;
}

/**
 * @brief Registers the window class once per process.
 *
 * @details
 * - A second registration answers `ERROR_CLASS_ALREADY_EXISTS`, which is the same state, not a failure - the Vulkan
 *   backend's own-window class takes the same view.
 *
 * @param instance  The module the class belongs to.
 * @param procedure The window procedure every window of the class uses.
 * @return true when the class exists after the call.
 */
bool ensureWindowClass(HINSTANCE instance, WNDPROC procedure)
{
    static std::once_flag flag;
    static bool           registered = false;
    std::call_once(flag, [instance, procedure]() {
        WNDCLASSEXW window_class{};
        window_class.cbSize        = sizeof(window_class);
        window_class.lpfnWndProc   = procedure;
        window_class.hInstance     = instance;
        window_class.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        window_class.lpszClassName = kWindowClass;
        registered                 = RegisterClassExW(&window_class) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    });
    return registered;
}

/// One Win32 window: its `HWND` and the state its messages maintain.
class Win32Window final : public Window {
  public:
    /**
     * @brief Creates the window or answers why it could not.
     *
     * @param options What the caller asked for.
     * @param why     Receives the reason when no window came up.
     * @return The window, or null.
     */
    [[nodiscard]] static intrusive_ptr<Win32Window> create(const WindowOptions& options, String* why);

  private:
    explicit Win32Window(const WindowOptions& options);
    ~Win32Window() override;

  public:
    [[nodiscard]] NativeWindowHandle nativeHandle() const override;
    [[nodiscard]] int                width() const override;
    [[nodiscard]] int                height() const override;
    [[nodiscard]] bool               isVisible() const override;
    [[nodiscard]] String             title() const override;

    void setTitle(const String& title) override;
    void resize(int width, int height) override;
    void show() override;
    void hide() override;
    void requestClose() override;
    void processEvents() override;

  private:
    /**
     * @brief The class' message procedure: reports size, position and close, and keeps the window alive on `WM_CLOSE`.
     *
     * @return The platform's answer; the close request is the owner's to act on, so `WM_CLOSE` answers 0.
     */
    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

    /**
     * @brief Registers the class and creates the window.
     *
     * @param options What the caller asked for.
     * @param why     Receives the reason when no window came up.
     * @return true when @ref hwnd_ is live.
     */
    bool open(const WindowOptions& options, String* why);

    HWND   hwnd_{ nullptr };
    String title_;
    int    x_{ 0 };
    int    y_{ 0 };
};

Win32Window::Win32Window(const WindowOptions& options)
  : title_(options.title)
{
}

Win32Window::~Win32Window()
{
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

intrusive_ptr<Win32Window> Win32Window::create(const WindowOptions& options, String* why)
{
    intrusive_ptr<Win32Window> window(new Win32Window(options));
    if (!window->open(options, why)) {
        return {};
    }
    return window;
}

bool Win32Window::open(const WindowOptions& options, String* why)
{
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!ensureWindowClass(instance, &Win32Window::windowProc)) {
        if (why != nullptr) {
            *why = String(u8"windowing: the window class could not be registered");
        }
        return false;
    }

    // `WindowOptions` states the CLIENT area, and CreateWindowExW states the outer frame: adjust before creating, so
    // the window a consumer measures is the one it asked for.
    RECT frame{ 0, 0, options.width, options.height };
    AdjustWindowRectEx(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0);

    const std::wstring title = toWide(options.title);
    hwnd_                    = CreateWindowExW(0,
                                               kWindowClass,
                                               title.c_str(),
                                               WS_OVERLAPPEDWINDOW | (options.visible ? WS_VISIBLE : 0),
                                               CW_USEDEFAULT,
                                               CW_USEDEFAULT,
                                               frame.right - frame.left,
                                               frame.bottom - frame.top,
                                               nullptr,
                                               nullptr,
                                               instance,
                                               this);
    if (hwnd_ == nullptr) {
        if (why != nullptr) {
            *why = String(u8"windowing: the window could not be created");
        }
        return false;
    }
    return true;
}

LRESULT CALLBACK Win32Window::windowProc(const HWND window, const UINT message, const WPARAM wparam, const LPARAM lparam)
{
    auto* self = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<Win32Window*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        if (self != nullptr) {
            self->hwnd_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
    }
    if (self == nullptr) {
        return DefWindowProcW(window, message, wparam, lparam);
    }

    switch (message) {
        case WM_SIZE:
            // A minimized window has no client area to present into; reporting 0 would ask for a 0x0 swapchain.
            if (wparam != SIZE_MINIMIZED) {
                self->resized.trigger(static_cast<int>(LOWORD(lparam)), static_cast<int>(HIWORD(lparam)));
            }
            return 0;
        case WM_MOVE: {
            RECT frame{};
            if (GetWindowRect(window, &frame) != 0 && (frame.left != self->x_ || frame.top != self->y_)) {
                self->x_ = frame.left;
                self->y_ = frame.top;
                self->moved.trigger(self->x_, self->y_);
            }
            return 0;
        }
        case WM_CLOSE:
            // The request is the owner's to act on (`Window::requestClose`): the window stays, and nothing here
            // destroys what the caller holds.
            self->closeRequested.trigger();
            return 0;
        case WM_DESTROY:
            self->hwnd_ = nullptr;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

NativeWindowHandle Win32Window::nativeHandle() const
{
    if (hwnd_ == nullptr) {
        return {};
    }
    return { hwnd_, NativeApi::Win32 };
}

int Win32Window::width() const
{
    RECT client{};
    if (hwnd_ == nullptr || GetClientRect(hwnd_, &client) == 0) {
        return 0;
    }
    return client.right - client.left;
}

int Win32Window::height() const
{
    RECT client{};
    if (hwnd_ == nullptr || GetClientRect(hwnd_, &client) == 0) {
        return 0;
    }
    return client.bottom - client.top;
}

bool Win32Window::isVisible() const
{
    return hwnd_ != nullptr && IsWindowVisible(hwnd_) != 0;
}

String Win32Window::title() const
{
    return title_;
}

void Win32Window::setTitle(const String& title)
{
    title_ = title;
    if (hwnd_ != nullptr) {
        const std::wstring wide = toWide(title);
        SetWindowTextW(hwnd_, wide.c_str());
    }
}

void Win32Window::resize(int width, int height)
{
    if (hwnd_ == nullptr || width <= 0 || height <= 0) {
        return;
    }
    RECT frame{ 0, 0, width, height };
    AdjustWindowRectEx(&frame, static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE)), FALSE, 0);
    SetWindowPos(hwnd_, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Win32Window::show()
{
    if (hwnd_ != nullptr) {
        ShowWindow(hwnd_, SW_SHOW);
    }
}

void Win32Window::hide()
{
    if (hwnd_ != nullptr) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void Win32Window::requestClose()
{
    if (hwnd_ != nullptr) {
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
}

void Win32Window::processEvents()
{
    if (hwnd_ == nullptr) {
        return;
    }
    // Scoped to this window: a host that owns a loop of its own keeps every message that is not ours, and a host that
    // has none gets exactly the messages this window produced.
    MSG message{};
    while (PeekMessageW(&message, hwnd_, 0, 0, PM_REMOVE) != 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

} // namespace

WindowCreateResult createWindow(const WindowOptions& options)
{
    if (options.width <= 0 || options.height <= 0) {
        return { {}, String(u8"windowing: a window needs a positive client size") };
    }
    String                    why;
    intrusive_ptr<Win32Window> window = Win32Window::create(options, &why);
    if (!window) {
        return { {}, why };
    }
    return { window, {} };
}

VN_WINDOWING_NS_END
