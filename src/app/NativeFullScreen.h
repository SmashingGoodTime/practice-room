/*
    ==========================================================================

    NativeFullScreen.h — telling the WINDOW MANAGER, not just the window.

    WHY THIS FILE EXISTS
    --------------------
    `juce::Desktop::setKioskModeComponent` is the cross-platform way to go full
    screen, and on Linux all it does is resize the component to the display's
    bounds (juce_Windowing_linux.cpp, `Desktop::setKioskComponent`). It never
    asks the window manager for `_NET_WM_STATE_FULLSCREEN`.

    That works by accident and then traps you. Most modern window managers see
    an undecorated window that exactly covers a monitor and mark it full screen
    themselves — so entering looks perfect. Leaving does not work at all: while
    that state is set the WM refuses every resize request, and JUCE never
    clears it. The one place in JUCE that would send the "remove" message
    (`XWindowSystem::setBounds`) guards on `peer->isFullScreen()`, and
    `LinuxComponentPeer::forceSetBoundsPhysical` assigns that flag BEFORE
    making the call — so the branch cannot execute. Measured, not assumed: the
    app went full screen, refused `XMoveResizeWindow` and `wmctrl -e` alike,
    and snapped straight back to its old geometry the instant
    `wmctrl -b remove,fullscreen` was run by hand.

    So the app asks for the state itself, in both directions. Asking on the way
    IN is not redundant either: on a window manager without that heuristic,
    kiosk mode alone leaves panels and docks drawn over the top of a window
    that is merely display-sized.

    NO JUCE HEADERS IN THE .cpp, DELIBERATELY. Xlib is a macro minefield —
    `KeyPress`, `Window`, `Status`, `None` and `Bool` all collide with JUCE
    names — which is why JUCE itself quarantines X11 in a single translation
    unit. This is that quarantine for the one message we need.

    Nothing is LINKED against libX11: the symbols are resolved with dlopen, as
    JUCE's own `X11Symbols` does, so a build that never sees an X server is
    exactly as runnable as it was before.

    On every other platform this is a no-op — Windows and macOS kiosk mode
    already do the real thing.

    THREADING: message thread only, and only from the full-screen toggle.

    ==========================================================================
*/

#pragma once

namespace pr::NativeFullScreen
{

/** Asks the window manager to add or remove its own full-screen state for a
    native window handle (`juce::ComponentPeer::getNativeHandle()`).

    A no-op on anything but X11, on a null handle, or where libX11 or the
    `_NET_WM_STATE` atoms cannot be resolved — a window manager that does not
    speak EWMH is not an error, it is a window manager that JUCE's own resize
    was always going to be enough for. */
void setState (void* nativeWindowHandle, bool shouldBeFullScreen);

} // namespace pr::NativeFullScreen
