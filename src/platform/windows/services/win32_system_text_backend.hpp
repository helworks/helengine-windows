#pragma once
#if __has_include("ISystemTextBackend.hpp")
#include "ISystemTextBackend.hpp"
#include "ISystemTextLayout.hpp"
#include <memory>

namespace helengine::windows {
class Win32RenderManager2D;
/// Renderer-owned DirectWrite shaping and bounded D2D/WIC raster cache using the existing 2D texture contract.
class Win32SystemTextBackend final : public ::ISystemTextBackend {
    /// Retains native factories, cache entries, one borrowed layout and safely retired texture owners.
    class State;
    /// Owns all native text resources on the renderer's UI/render thread.
    std::unique_ptr<State> Data;
    /// Shares validation, cache identity and borrowed lifetime between complete and clipped requests.
    ::ISystemTextLayout* LayoutRequest(HeCppString text, ::SystemTextStyle* style, float scale, int32_t width, bool wrap, ::TextAlignment alignment, bool clipped, ::float4 window);
public:
    /// Creates platform shaping and raster factories without opening any native application UI.
    explicit Win32SystemTextBackend(Win32RenderManager2D& renderer);
    /// Releases cached owners through the current renderer before its graphics resources are disposed.
    ~Win32SystemTextBackend() override;
    /// Gets the same complete UTF-16 input bound used by native text entry.
    int32_t get_MaximumTextLength() override;
    /// Shapes the complete text and rasterizes its visible ink on a cache miss.
    ::ISystemTextLayout* Layout(HeCppString text, ::SystemTextStyle* style, float scale, int32_t width, bool wrap, ::TextAlignment alignment) override;
    /// Shapes the complete text while restricting raster pixels to a layout-local window.
    ::ISystemTextLayout* LayoutClipped(HeCppString text, ::SystemTextStyle* style, float scale, int32_t width, bool wrap, ::TextAlignment alignment, ::float4 window) override;
    /// Invalidates borrowed layout state and retires textures without breaking queued draw commands.
    void Invalidate() override;
    /// Reports whether the renderer must invalidate retained text commands before releasing retired wrappers.
    bool HasRetiredTextures() const;
    /// Releases retired texture wrappers only after the renderer has consumed current command lists.
    void FlushRetiredTextures();
};
}
#endif
