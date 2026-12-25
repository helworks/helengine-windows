using System.Buffers.Binary;

namespace helengine.windows.builder;

/// <summary>Deploys the portable Vulkan renderer's built-in SPIR-V modules beside the native player.</summary>
internal static class WindowsVulkanRuntimePackaging {
    /// <summary>Outputs of the shared helengine_vulkan_shaders build target, independent of project materials.</summary>
    internal static IReadOnlyList<string> Modules { get; } = Array.AsReadOnly<string>([
        "frustum_cull.comp.spv", "quad.vert.spv", "quad.frag.spv", "shadow_depth.vert.spv",
        "shadow_depth.frag.spv", "point_shadow_depth.vert.spv", "point_shadow_depth.frag.spv"
    ]);

    /// <summary>Validates the complete set before updating a package, without consulting an SDK at runtime.</summary>
    internal static void Copy(string nativeExecutablePath, string outputRoot) {
        string source = Path.Combine(Path.GetDirectoryName(Path.GetFullPath(nativeExecutablePath)), "shaders");
        string destination = Path.Combine(Path.GetFullPath(outputRoot), "shaders");
        foreach (string module in Modules) {
            Validate(Path.Combine(source, module));
        }
        Directory.CreateDirectory(destination);
        foreach (string module in Modules) {
            File.Copy(Path.Combine(source, module), Path.Combine(destination, module), true);
        }
    }

    /// <summary>Refuses a missing, truncated, non-word-aligned or non-SPIR-V build product.</summary>
    static void Validate(string path) {
        using var stream = File.OpenRead(path);
        Span<byte> magic = stackalloc byte[4];
        if (stream.Length < 20 || stream.Length % 4 != 0) {
            throw new InvalidDataException($"Invalid SPIR-V module length for '{path}'.");
        }
        stream.ReadExactly(magic);
        if (BinaryPrimitives.ReadUInt32LittleEndian(magic) != 0x07230203) {
            throw new InvalidDataException($"Invalid SPIR-V signature for '{path}'.");
        }
    }
}
