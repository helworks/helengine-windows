#pragma once
#include "directx9_bootstrap.hpp"
#ifdef DrawText
#undef DrawText
#endif
#include "RenderManager2D.hpp"
#include "RenderCommandListBuilder2D.hpp"
#include "RenderCommandList2D.hpp"
#include "IRenderQueue2D.hpp"
#include "float4.hpp"
#include "byte4.hpp"

namespace helengine::windows {
    /// Consumes the Core's ordered HUD commands on the same native device as 3D.
    class DirectX9RenderManager2D : public RenderManager2D {
    public:
        /// Borrows the host bootstrap; it must outlive this manager.
        explicit DirectX9RenderManager2D(DirectX9Bootstrap& bootstrap);
        /// Uploads the complete raw RGBA8 texture.
        RuntimeTexture* BuildTextureFromRaw(TextureAsset* data) override;
        /// Draws the current camera's ordered Core command list.
        void Overlay(IRenderQueue2D* queue);
        /// Consumes a prepared Core command list, including optional debug overlay.
        void DrawCommands(RenderCommandList2D* commands);
        /// Direct sprite drawing requires camera command ordering.
        void DrawSprite(ISpriteDrawable2D* sprite) override;
        /// Direct text drawing requires camera command ordering.
        void DrawText(ITextDrawable2D* text) override;
        /// Direct shape drawing requires camera command ordering.
        void DrawRoundedRect(IRoundedRectDrawable2D* shape) override;
    protected:
        /// Copies a validated strided RGBA8 region into the same native resource.
        void UpdateTextureRegionCore(RuntimeTexture* texture, int32_t x,int32_t y,int32_t width,int32_t height,Array<uint8_t>* pixels,int32_t stride) override;
    private:
        /// Emits one pixel-centered textured quad, retaining painter order.
        void Quad(RuntimeTexture* texture, float4 bounds,float4 uv,byte4 color,RealEvaluation rotation);
        /// Borrows host graphics ownership.
        DirectX9Bootstrap& Bootstrap;
        /// Owns Core text layout and glyph reuse.
        RenderCommandListBuilder2D Builder;
    };
}
