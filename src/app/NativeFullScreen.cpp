#include "NativeFullScreen.h"

//==============================================================================
// X11 ONLY. See NativeFullScreen.h for why there is not a single JUCE include
// in this file.
//==============================================================================
#if defined (__linux__) && ! defined (__ANDROID__)

#include <X11/Xlib.h>

#include <cstdint>
#include <dlfcn.h>
#include <type_traits>

namespace
{
    /** The six libX11 entry points this needs, resolved at run time.

        dlopen rather than a link line: JUCE resolves X11 the same way, and a
        hard `-lX11` would quietly change what the shipped binary requires in
        order to start. libX11 is already in the process by the time any of
        this can be reached — a window has to exist first — so the handle is
        always a cache hit. */
    struct XlibSymbols
    {
        Display* (*openDisplay)       (const char*)                          = nullptr;
        int      (*closeDisplay)      (Display*)                             = nullptr;
        Atom     (*internAtom)        (Display*, const char*, Bool)          = nullptr;
        Window   (*defaultRootWindow) (Display*)                             = nullptr;
        Status   (*sendEvent)         (Display*, Window, Bool, long, XEvent*) = nullptr;
        int      (*flush)             (Display*)                             = nullptr;

        bool isComplete() const noexcept
        {
            return openDisplay != nullptr && closeDisplay != nullptr
                && internAtom  != nullptr && defaultRootWindow != nullptr
                && sendEvent   != nullptr && flush != nullptr;
        }
    };

    const XlibSymbols& xlib()
    {
        // Resolved once. A failure is cached as a failure: a machine with no
        // libX11 will not grow one between two presses of F11.
        static const XlibSymbols symbols = []
        {
            XlibSymbols x;

            void* lib = dlopen ("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);

            if (lib == nullptr)
                lib = dlopen ("libX11.so", RTLD_LAZY | RTLD_LOCAL);

            if (lib == nullptr)
                return x;

            const auto load = [lib] (auto& target, const char* name)
            {
                target = reinterpret_cast<std::remove_reference_t<decltype (target)>> (
                             dlsym (lib, name));
            };

            load (x.openDisplay,       "XOpenDisplay");
            load (x.closeDisplay,      "XCloseDisplay");
            load (x.internAtom,        "XInternAtom");
            load (x.defaultRootWindow, "XDefaultRootWindow");
            load (x.sendEvent,         "XSendEvent");
            load (x.flush,             "XFlush");

            return x;
        }();

        return symbols;
    }

    /** _NET_WM_STATE actions, from the EWMH specification. */
    constexpr long kStateRemove = 0;
    constexpr long kStateAdd    = 1;

    /** data.l[3] of a _NET_WM_STATE message: 1 == "a normal application",
        which is what tells the window manager this came from a user action and
        may therefore steal focus and change the layer. */
    constexpr long kSourceNormalApplication = 1;
}

void pr::NativeFullScreen::setState (void* nativeWindowHandle, bool shouldBeFullScreen)
{
    if (nativeWindowHandle == nullptr)
        return;

    const auto& x = xlib();

    if (! x.isComplete())
        return;

    // A SECOND CONNECTION, rather than JUCE's. JUCE's Display* lives behind
    // XWindowSystem, which is a private module header; opening our own costs
    // one round trip on a keystroke and keeps this file free of JUCE entirely.
    Display* display = x.openDisplay (nullptr);

    if (display == nullptr)
        return;

    // `True` == do not create them. A window manager that has never heard of
    // _NET_WM_STATE_FULLSCREEN is one where JUCE's plain resize was always the
    // whole story, and inventing the atoms would not change that.
    const Atom state      = x.internAtom (display, "_NET_WM_STATE", True);
    const Atom fullScreen = x.internAtom (display, "_NET_WM_STATE_FULLSCREEN", True);

    if (state != None && fullScreen != None)
    {
        XEvent event {};

        event.xclient.type         = ClientMessage;
        event.xclient.display      = display;
        event.xclient.window       = (Window) (std::uintptr_t) nativeWindowHandle;
        event.xclient.message_type = state;
        event.xclient.format       = 32;
        event.xclient.data.l[0]    = shouldBeFullScreen ? kStateAdd : kStateRemove;
        event.xclient.data.l[1]    = (long) fullScreen;
        event.xclient.data.l[2]    = 0;                            // no second property
        event.xclient.data.l[3]    = kSourceNormalApplication;
        event.xclient.data.l[4]    = 0;

        // To the ROOT window, per EWMH: the window manager is listening there,
        // and a message sent to the window itself is simply dropped.
        x.sendEvent (display, x.defaultRootWindow (display), False,
                     SubstructureRedirectMask | SubstructureNotifyMask, &event);

        // Flushed before the caller's own resize goes out on JUCE's connection.
        // The order matters when LEAVING: a resize that reaches the window
        // manager while the full-screen state is still set is simply refused.
        x.flush (display);
    }

    x.closeDisplay (display);
}

#else

void pr::NativeFullScreen::setState (void*, bool) {}

#endif
