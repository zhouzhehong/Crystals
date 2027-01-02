#ifndef OPENFROMICON_H
#define OPENFROMICON_H

#include <Core/Types.h>
#include <string>
#include <cstddef>
#include <CZ/skia/core/SkRect.h>

/**
 * @brief Tracks windows Desk is about to open from a desktop icon.
 *
 * Desk announces the icon before mapping the window (ShellBus OpenFromIcon), and sends IconOpenEffect
 * for the compositor's native 200 ms icon flash. The window itself opens normally (no funnel, no
 * window scaling); the genie funnel is reserved for the Dock only.
 */
class OpenFromIcon
{
public:
    /// How long an announced window is waited for.
    static constexpr UInt32 ExpectMs { 3000 };

    /// Desk will map a window titled @p title opened from the icon at @p icon (global coordinates).
    static void Expect(const std::string &title, const SkRect &icon) noexcept;

    /// A toplevel was mapped for the first time: grows from its icon if Desk announced it.
    static void WindowMapped(LToplevelRole &toplevel) noexcept;

    /// System-native icon open flash: draws the icon itself at 1x -> 4.5x (OutCubic) over 200 ms
    /// with (1 - t)^3 fade-out in the compositor. Window visibility is never touched.
    static void StartSystemFlash(const SkRect &icon, const void *pngData, size_t pngSize) noexcept;

    static void Clear() noexcept;
};

#endif // OPENFROMICON_H
