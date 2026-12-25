#pragma once
#include "directx9_bootstrap.hpp"
#include "ShaderStage.hpp"
#include "ShaderResourceType.hpp"
#include <string>
#include <vector>
class ShaderMaterialAsset;
class ShaderAsset;
class ShaderProgramAsset;

namespace helengine::windows {
    /// Owns one packaged SM3 program pair and copied stage-local register metadata independently of source asset lifetime.
    class DirectX9ShaderResource {
    public:
        /// Describes one named constant range or texture in one compiled shader stage.
        struct Binding {
            /// Logical material/engine binding identity copied from CTAB-derived metadata.
            std::string Name;
            /// Compiled stage whose registers receive this binding.
            ShaderStage Stage;
            /// Shared resource classification, without assuming constant and sampler registers share a file.
            ShaderResourceType Type;
            /// Physical D3D9 cN/sN index after removing the shared policy shift.
            UINT Slot;
            /// Declared logical buffer size, preserving inactive trailing fields.
            UINT Size;
        };
        /// Creates device programs directly from verified packaged bytecodes and records their real bindings.
        DirectX9ShaderResource(IDirect3DDevice9* device,ShaderMaterialAsset* material,ShaderAsset* shader);
        /// Only the built-in forward shader has the engine-defined unlit path and shadow slots.
        bool StandardForward = false;
        /// Owns the exact material vertex program.
        Microsoft::WRL::ComPtr<IDirect3DVertexShader9> Vertex;
        /// Owns the exact material pixel program.
        Microsoft::WRL::ComPtr<IDirect3DPixelShader9> Pixel;
        /// Retains independent binding snapshots for vertex and pixel programs.
        std::vector<Binding> Bindings;
    private:
        /// Validates and copies a single stage's shared metadata into SDK register coordinates.
        void CopyBindings(ShaderProgramAsset* program);
    };
}
