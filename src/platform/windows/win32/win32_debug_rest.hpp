#pragma once
#include <string>
#include <cstdint>
namespace helengine::windows {
class DirectX11Bootstrap;
/// Opt-in loopback test control for the primary Windows player view.
class Win32DebugRest {
public:
    /// Opens the listener only when a port and session bearer are configured.
    static void Start();
    /// Polls one bounded HTTP connection without blocking the rendering thread.
    static void Tick(int width, int height, bool hdr);
    /// Supplies client-pixel input to the normal engine input snapshot.
    static bool Pointer(int& x, int& y, bool& down);
    /// Reads the resolved primary output only on an authenticated frame request.
    static void BeforePresent(DirectX11Bootstrap& output);
    /// Publishes frame evidence after a successful presentation.
    static void Presented(bool success);
};
}
