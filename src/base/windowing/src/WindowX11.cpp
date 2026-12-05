// The Linux half of `createWindow()`: one Xlib window, its events, and nothing else.
//
// WHY XLIB AND NOT XCB. The surface a device creates is an xcb surface, but a window need not be made on that
// connection: an XID is a server-wide name, and the Vulkan backend already presents into a host window created by
// another client. Xlib keeps this file to the calls a window needs (create, map, name, resize, close protocol), and
// the backend's own surface path keeps its xcb connection.
//
// WHY THE DECLARATIONS BELOW ARE HAND-WRITTEN. `windowing-design.md` 2.5 and `N1`: the module links no platform
// library, so building it does not require libX11's development files and loading it does not require a display. The
// entry points are resolved with dlopen and the structures are Xlib's own ABI, which has been fixed since X11R1:
// `XEvent` is 24 longs on every architecture, and the event layouts used here are the published ones. The test suite
// pins the parts this file decodes (a resize and a close request), so a layout mistake fails a case instead of
// producing a window that never reacts.
//
// A DISPLAY CONNECTION DOES NOT SURVIVE ITS SERVER. Xlib reports a fatal I/O error through its PROCESS-WIDE handler,
// whose default prints `XIO: fatal IO error` and terminates the process; returning from a replacement handler still
// ends the process. A dead X server is therefore a process-level event rather than a window state this class could
// answer, and the module deliberately installs no handler (`windowing-design.md` 6.6 - the accepted residual cost).

#include <vine/windowing/Window.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <dlfcn.h>

VN_WINDOWING_NS_BEGIN

namespace
{

/// Xlib's opaque connection type, carried as its own name for readability.
using XDisplay = void;
/// Xlib's `Window`: an XID.
using XWindow = unsigned long;
/// Xlib's `Atom`: an XID.
using XAtom = unsigned long;

/// Xlib's `XConfigureEvent`: a resize or a move of the window.
struct XConfigureEventLayout {
    int           type;
    unsigned long serial;
    int           send_event;
    XDisplay*     display;
    XWindow       event;
    XWindow       window;
    int           x;
    int           y;
    int           width;
    int           height;
    int           border_width;
    XWindow       above;
    int           override_redirect;
};

/// The prefix of `XMapEvent`, `XUnmapEvent` and `XDestroyWindowEvent`.
struct XWindowEventLayout {
    int           type;
    unsigned long serial;
    int           send_event;
    XDisplay*     display;
    XWindow       event;
    XWindow       window;
};

/// Xlib's `XClientMessageEvent`: how a window manager asks a client to act.
struct XClientMessageEventLayout {
    int           type;
    unsigned long serial;
    int           send_event;
    XDisplay*     display;
    XWindow       window;
    XAtom         message_type;
    int           format;
    union {
        char  b[20];
        short s[10];
        long  l[5];
    } data;
};

/// Xlib's `XEvent`, sized as Xlib declares it: a union of 24 longs, whatever the member.
union XEventLayout {
    int                       type;
    XConfigureEventLayout     xconfigure;
    XWindowEventLayout        xwindow;
    XClientMessageEventLayout xclient;
    long                      pad[24];
};

static_assert(sizeof(XEventLayout) == sizeof(long) * 24, "Xlib's XEvent is 24 longs wide");
static_assert(sizeof(XClientMessageEventLayout) <= sizeof(XEventLayout), "an event layout must fit in XEvent");

constexpr int  kClientMessage   = 33;
constexpr int  kConfigureNotify = 22;
constexpr int  kMapNotify       = 19;
constexpr int  kUnmapNotify     = 18;
constexpr int  kPropModeReplace = 0;
constexpr long kStructureNotify = 1L << 17; // StructureNotifyMask
constexpr int  kFalse           = 0;

/**
 * @brief The Xlib entry points this file calls, one table per window.
 *
 * @details
 * - Resolved with `dlopen`/`dlsym` (see the file comment); every member is null until @ref openXlib succeeds.
 * - One table per window, not one per process: `dlopen` reference-counts, so two windows share the library and each
 *   releases it when it goes.
 */
struct Xlib {
    void* handle{ nullptr };

    XDisplay* (*openDisplay)(const char*){ nullptr };
    int (*closeDisplay)(XDisplay*){ nullptr };
    XWindow (*defaultRootWindow)(XDisplay*){ nullptr };
    XWindow (*createSimpleWindow)(XDisplay*, XWindow, int, int, unsigned int, unsigned int, unsigned int, unsigned long, unsigned long){ nullptr };
    int (*selectInput)(XDisplay*, XWindow, long){ nullptr };
    int (*mapWindow)(XDisplay*, XWindow){ nullptr };
    int (*unmapWindow)(XDisplay*, XWindow){ nullptr };
    int (*storeName)(XDisplay*, XWindow, const char*){ nullptr };
    int (*flush)(XDisplay*){ nullptr };
    int (*destroyWindow)(XDisplay*, XWindow){ nullptr };
    int (*pending)(XDisplay*){ nullptr };
    int (*nextEvent)(XDisplay*, XEventLayout*){ nullptr };
    XAtom (*internAtom)(XDisplay*, const char*, int){ nullptr };
    int (*setWMProtocols)(XDisplay*, XWindow, XAtom*, int){ nullptr };
    int (*changeProperty)(XDisplay*, XWindow, XAtom, XAtom, int, int, const unsigned char*, int){ nullptr };
    int (*resizeWindow)(XDisplay*, XWindow, unsigned int, unsigned int){ nullptr };
    int (*sendEvent)(XDisplay*, XWindow, int, long, XEventLayout*){ nullptr };
};

/**
 * @brief Opens libX11 and resolves every entry point this file uses.
 *
 * @param xlib The table to fill; its handle is closed again by @ref closeXlib on failure.
 * @param why  Receives the reason when the library cannot be used, or null.
 * @return true when every entry point is present.
 */
bool openXlib(Xlib& xlib, String* why)
{
    xlib.handle = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (xlib.handle == nullptr) {
        xlib.handle = dlopen("libX11.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (xlib.handle == nullptr) {
        if (why != nullptr) {
            *why = String(u8"windowing: libX11 is not available, so no window can be created");
        }
        return false;
    }

    xlib.openDisplay        = reinterpret_cast<decltype(xlib.openDisplay)>(dlsym(xlib.handle, "XOpenDisplay"));
    xlib.closeDisplay       = reinterpret_cast<decltype(xlib.closeDisplay)>(dlsym(xlib.handle, "XCloseDisplay"));
    xlib.defaultRootWindow  = reinterpret_cast<decltype(xlib.defaultRootWindow)>(dlsym(xlib.handle, "XDefaultRootWindow"));
    xlib.createSimpleWindow = reinterpret_cast<decltype(xlib.createSimpleWindow)>(dlsym(xlib.handle, "XCreateSimpleWindow"));
    xlib.selectInput        = reinterpret_cast<decltype(xlib.selectInput)>(dlsym(xlib.handle, "XSelectInput"));
    xlib.mapWindow          = reinterpret_cast<decltype(xlib.mapWindow)>(dlsym(xlib.handle, "XMapWindow"));
    xlib.unmapWindow        = reinterpret_cast<decltype(xlib.unmapWindow)>(dlsym(xlib.handle, "XUnmapWindow"));
    xlib.storeName          = reinterpret_cast<decltype(xlib.storeName)>(dlsym(xlib.handle, "XStoreName"));
    xlib.flush              = reinterpret_cast<decltype(xlib.flush)>(dlsym(xlib.handle, "XFlush"));
    xlib.destroyWindow      = reinterpret_cast<decltype(xlib.destroyWindow)>(dlsym(xlib.handle, "XDestroyWindow"));
    xlib.pending            = reinterpret_cast<decltype(xlib.pending)>(dlsym(xlib.handle, "XPending"));
    xlib.nextEvent          = reinterpret_cast<decltype(xlib.nextEvent)>(dlsym(xlib.handle, "XNextEvent"));
    xlib.internAtom         = reinterpret_cast<decltype(xlib.internAtom)>(dlsym(xlib.handle, "XInternAtom"));
    xlib.setWMProtocols     = reinterpret_cast<decltype(xlib.setWMProtocols)>(dlsym(xlib.handle, "XSetWMProtocols"));
    xlib.changeProperty     = reinterpret_cast<decltype(xlib.changeProperty)>(dlsym(xlib.handle, "XChangeProperty"));
    xlib.resizeWindow       = reinterpret_cast<decltype(xlib.resizeWindow)>(dlsym(xlib.handle, "XResizeWindow"));
    xlib.sendEvent          = reinterpret_cast<decltype(xlib.sendEvent)>(dlsym(xlib.handle, "XSendEvent"));

    if (xlib.openDisplay == nullptr || xlib.closeDisplay == nullptr || xlib.defaultRootWindow == nullptr ||
        xlib.createSimpleWindow == nullptr || xlib.selectInput == nullptr || xlib.mapWindow == nullptr ||
        xlib.unmapWindow == nullptr || xlib.storeName == nullptr || xlib.flush == nullptr ||
        xlib.destroyWindow == nullptr || xlib.pending == nullptr || xlib.nextEvent == nullptr ||
        xlib.internAtom == nullptr || xlib.setWMProtocols == nullptr || xlib.changeProperty == nullptr ||
        xlib.resizeWindow == nullptr || xlib.sendEvent == nullptr) {
        if (why != nullptr) {
            *why = String(u8"windowing: libX11 does not export the window entry points this module needs");
        }
        dlclose(xlib.handle);
        xlib = Xlib{};
        return false;
    }
    return true;
}

/// One X11 window: the display connection it lives on, its XID, and the atoms its lifecycle needs.
class X11Window final : public Window {
  public:
    /**
     * @brief Creates the window or answers why it could not.
     *
     * @param options What the caller asked for.
     * @param why     Receives the reason when no window came up.
     * @return The window, or null.
     */
    [[nodiscard]] static intrusive_ptr<X11Window> create(const WindowOptions& options, String* why);

  private:
    explicit X11Window(const WindowOptions& options);
    ~X11Window() override;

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
    /// Pushes the title through both spellings: `WM_NAME` (ICCCM) and `_NET_WM_NAME` (UTF-8, what a modern manager reads).
    void applyTitle();
    [[nodiscard]] bool isValid() const noexcept
    {
        return display_ != nullptr && window_ != 0;
    }

    Xlib     xlib_;
    XDisplay* display_{ nullptr };
    XWindow   window_{ 0 };
    XAtom     wm_protocols_{ 0 };
    XAtom     wm_delete_{ 0 };
    XAtom     net_wm_name_{ 0 };
    XAtom     utf8_string_{ 0 };
    String    title_;
    int       width_{ 0 };
    int       height_{ 0 };
    bool      mapped_{ false };
};

X11Window::X11Window(const WindowOptions& options)
  : title_(options.title)
  , width_(options.width)
  , height_(options.height)
  , mapped_(options.visible)
{
}

X11Window::~X11Window()
{
    if (isValid() && xlib_.destroyWindow != nullptr) {
        (void)xlib_.destroyWindow(display_, window_);
    }
    if (display_ != nullptr && xlib_.closeDisplay != nullptr) {
        (void)xlib_.closeDisplay(display_);
    }
    if (xlib_.handle != nullptr) {
        dlclose(xlib_.handle);
    }
}

intrusive_ptr<X11Window> X11Window::create(const WindowOptions& options, String* why)
{
    intrusive_ptr<X11Window> window(new X11Window(options));

    if (!openXlib(window->xlib_, why)) {
        return {};
    }
    window->display_ = window->xlib_.openDisplay(nullptr);
    if (window->display_ == nullptr) {
        if (why != nullptr) {
            *why = String(u8"windowing: no X display is reachable (is DISPLAY set?)");
        }
        return {};
    }
    window->window_ = window->xlib_.createSimpleWindow(window->display_,
                                                       window->xlib_.defaultRootWindow(window->display_),
                                                       0,
                                                       0,
                                                       static_cast<unsigned int>(options.width),
                                                       static_cast<unsigned int>(options.height),
                                                       0,
                                                       0,
                                                       0x00FFFFFFUL);
    if (window->window_ == 0) {
        if (why != nullptr) {
            *why = String(u8"windowing: the X server refused to create the window");
        }
        return {};
    }

    (void)window->xlib_.selectInput(window->display_, window->window_, kStructureNotify);
    window->wm_protocols_ = window->xlib_.internAtom(window->display_, "WM_PROTOCOLS", kFalse);
    window->wm_delete_    = window->xlib_.internAtom(window->display_, "WM_DELETE_WINDOW", kFalse);
    window->net_wm_name_  = window->xlib_.internAtom(window->display_, "_NET_WM_NAME", kFalse);
    window->utf8_string_  = window->xlib_.internAtom(window->display_, "UTF8_STRING", kFalse);
    if (window->wm_protocols_ != 0 && window->wm_delete_ != 0) {
        // Without this, a manager's close button terminates the client's connection instead of asking it.
        (void)window->xlib_.setWMProtocols(window->display_, window->window_, &window->wm_delete_, 1);
    }
    window->applyTitle();
    if (window->mapped_) {
        (void)window->xlib_.mapWindow(window->display_, window->window_);
    }
    (void)window->xlib_.flush(window->display_);
    return window;
}

NativeWindowHandle X11Window::nativeHandle() const
{
    if (!isValid()) {
        return {};
    }
    // An XID is a 32-bit server-wide name; widening it to a pointer is what every X11 host does to carry it as `void*`.
    return { reinterpret_cast<void*>(static_cast<std::uintptr_t>(window_)), NativeApi::Xlib };
}

int X11Window::width() const
{
    return width_;
}

int X11Window::height() const
{
    return height_;
}

bool X11Window::isVisible() const
{
    return mapped_;
}

String X11Window::title() const
{
    return title_;
}

void X11Window::setTitle(const String& title)
{
    title_ = title;
    applyTitle();
    if (isValid()) {
        (void)xlib_.flush(display_);
    }
}

void X11Window::applyTitle()
{
    if (!isValid()) {
        return;
    }
    const std::string_view bytes = title_.std_str_view();
    (void)xlib_.storeName(display_, window_, bytes.data());
    if (net_wm_name_ != 0 && utf8_string_ != 0) {
        (void)xlib_.changeProperty(display_,
                                   window_,
                                   net_wm_name_,
                                   utf8_string_,
                                   8,
                                   kPropModeReplace,
                                   reinterpret_cast<const unsigned char*>(bytes.data()),
                                   static_cast<int>(bytes.size()));
    }
}

void X11Window::resize(int width, int height)
{
    if (!isValid() || width <= 0 || height <= 0) {
        return;
    }
    (void)xlib_.resizeWindow(display_, window_, static_cast<unsigned int>(width), static_cast<unsigned int>(height));
    // No round trip: the size the platform settles on (a manager may clamp it) arrives as a ConfigureNotify at the
    // next processEvents(), like every other platform event. Waiting here would block on a manager that has not
    // processed the request yet, and the round trip would promise nothing (measured: XSync returns with the event
    // still unqueued when a reparenting manager has not acted).
    (void)xlib_.flush(display_);
}

void X11Window::show()
{
    if (!isValid()) {
        return;
    }
    (void)xlib_.mapWindow(display_, window_);
    (void)xlib_.flush(display_);
    mapped_ = true;
}

void X11Window::hide()
{
    if (!isValid()) {
        return;
    }
    (void)xlib_.unmapWindow(display_, window_);
    (void)xlib_.flush(display_);
    mapped_ = false;
}

void X11Window::requestClose()
{
    if (!isValid()) {
        return;
    }
    // Exactly what a manager sends for its close button when WM_DELETE_WINDOW was announced: a ClientMessage to the
    // window, delivered to the client that created it (event mask 0).
    XEventLayout event{};
    event.xclient.type         = kClientMessage;
    event.xclient.window       = window_;
    event.xclient.message_type = wm_protocols_;
    event.xclient.format       = 32;
    event.xclient.data.l[0]    = static_cast<long>(wm_delete_);
    event.xclient.data.l[1]    = 0; // CurrentTime
    (void)xlib_.sendEvent(display_, window_, kFalse, 0, &event);
    (void)xlib_.flush(display_);
}

void X11Window::processEvents()
{
    if (display_ == nullptr) {
        return;
    }
    // THE WINDOW OUTLIVES ITS OWN DISPATCH (`Window::processEvents`): a handler may drop the owner's last reference,
    // and this local releases it only after the platform loop below has finished - so `this` is not destroyed
    // between two events of the same pump.
    const intrusive_ptr<Window> keep_alive(this);
    while (xlib_.pending(display_) > 0) {
        XEventLayout event{};
        (void)xlib_.nextEvent(display_, &event);
        if (event.type == kConfigureNotify && event.xconfigure.window == window_) {
            const int new_width  = event.xconfigure.width;
            const int new_height = event.xconfigure.height;
            if (new_width != width_ || new_height != height_) {
                width_  = new_width;
                height_ = new_height;
                resized.trigger(width_, height_);
            }
        } else if (event.type == kClientMessage && event.xclient.window == window_) {
            if (event.xclient.message_type == wm_protocols_ && event.xclient.format == 32 &&
                static_cast<XAtom>(event.xclient.data.l[0]) == wm_delete_) {
                closeRequested.trigger();
            }
        } else if (event.type == kMapNotify && event.xwindow.window == window_) {
            mapped_ = true;
        } else if (event.type == kUnmapNotify && event.xwindow.window == window_) {
            mapped_ = false;
        }
    }
}

} // namespace

WindowCreateResult createWindow(const WindowOptions& options)
{
    if (options.width <= 0 || options.height <= 0) {
        return { {}, String(u8"windowing: a window needs a positive client size") };
    }
    String          why;
    intrusive_ptr<X11Window> window = X11Window::create(options, &why);
    if (!window) {
        return { {}, why };
    }
    return { window, {} };
}

VN_WINDOWING_NS_END
