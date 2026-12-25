using helengine.baseplatform.Definitions;

namespace helengine.windows.builder;

/// <summary>Maps a project graphics profile to exactly one native Windows player build.</summary>
internal sealed class WindowsGraphicsBuilder {
    /// <summary>Default renderer for projects authored before graphics backend selection.</summary>
    internal static readonly WindowsGraphicsBuilder DirectX11 = new("directx11", "DirectX 11", "DirectX11");

    /// <summary>Builds the native D3D9 player with the DirectX 9.0c feature set.</summary>
    internal static readonly WindowsGraphicsBuilder DirectX9 = new("directx9", "DirectX 9.0c", "DirectX9");

    /// <summary>Builds the Windows player with the shared native Vulkan renderer.</summary>
    internal static readonly WindowsGraphicsBuilder Vulkan = new("vulkan", "Vulkan", "Vulkan");

    /// <summary>Binds a project id to a fixed CMake backend, never a user-provided command fragment.</summary>
    WindowsGraphicsBuilder(string profileId, string displayName, string backend) {
        ProfileId = profileId;
        DisplayName = displayName;
        Backend = backend;
    }

    /// <summary>Stable graphics profile stored by the project.</summary>
    internal string ProfileId { get; }

    /// <summary>Renderer label shown by the editor.</summary>
    string DisplayName { get; }

    /// <summary>Renderer linked into the native player by CMake.</summary>
    internal string Backend { get; }

    /// <summary>Rejects missing or unsupported backends before the builder touches the output.</summary>
    internal static WindowsGraphicsBuilder Resolve(string profileId) {
        if (profileId == DirectX11.ProfileId) {
            return DirectX11;
        } else if (profileId == DirectX9.ProfileId) {
            return DirectX9;
        } else if (profileId == Vulkan.ProfileId) {
            return Vulkan;
        }
        throw new ArgumentException($"Unsupported Windows graphics profile '{profileId}'. Expected directx11, directx9 or vulkan.", nameof(profileId));
    }

    /// <summary>Keeps existing DirectX 11 cache locations and isolates each additional binary tree.</summary>
    internal string ResolveBuildRoot(string cacheRoot) {
        if (this == DirectX11) {
            return cacheRoot;
        }

        // Reserve a separator, the longest runtime object (112 characters) and a trailing NUL.
        // Keep existing cache locations when they fit the Windows compiler path limit.
        const int MaxObjectRootLength = 260 - 1 - 112 - 1;
        string namedRoot = Path.Combine(cacheRoot, ProfileId);
        return namedRoot.Length <= MaxObjectRootLength ? namedRoot : Path.Combine(cacheRoot, this == DirectX9 ? "9" : "v");
    }

    /// <summary>Gives every renderer its own settings using the same window and presentation contract.</summary>
    internal PlatformGraphicsProfileDefinition CreateDefinition() {
        return new PlatformGraphicsProfileDefinition(
            ProfileId,
            DisplayName,
            $"Native Windows rendering with {DisplayName}",
            [
                new PlatformSettingDefinition(
                    "default-width",
                    "Default Width",
                    PlatformSettingKind.Text,
                    "1280",
                    true,
                    []),
                new PlatformSettingDefinition(
                    "default-height",
                    "Default Height",
                    PlatformSettingKind.Text,
                    "720",
                    true,
                    []),
                new PlatformSettingDefinition(
                    "vsync-enabled",
                    "VSync Enabled",
                    PlatformSettingKind.Boolean,
                    "true",
                    true,
                    []),
                new PlatformSettingDefinition(
                    "fullscreen-enabled",
                    "Fullscreen Enabled",
                    PlatformSettingKind.Boolean,
                    "false",
                    true,
                    [])
            ]);
    }
}
