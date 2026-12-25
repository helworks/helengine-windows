using helengine.windows.builder;
using System.Reflection;

namespace helengine.windows.builder.tests;

/// <summary>
/// Verifies the native Windows build executor emits an amd64 Visual Studio toolchain command line.
/// </summary>
public sealed class WindowsNativeBuildExecutorTests {
    /// <summary>Checks every renderer independently of optimization and profiler settings.</summary>
    [Theory]
    [InlineData("directx11", "DirectX11")]
    [InlineData("directx9", "DirectX9")]
    [InlineData("vulkan", "Vulkan")]
    public void Configure_selects_only_the_requested_native_backend(string id, string backend) {
        var builder = WindowsGraphicsBuilder.Resolve(id);
        foreach (var profile in Enum.GetValues<WindowsNativeBuildProfile>()) {
            string command = InvokePrivateCommandBuilder(
                "BuildConfigureArguments", @"C:\repo", @"C:\build", @"C:\generated", @"C:\staged-code",
                @"C:\vs\VsDevCmd.bat", profile, builder);
            string[] args = command.Split(' ');
            string selected = Assert.Single(args, value => value.StartsWith("-DHELENGINE_WINDOWS_RENDER_BACKEND=", StringComparison.Ordinal));
            Assert.Equal($"-DHELENGINE_WINDOWS_RENDER_BACKEND={backend}", selected);
            Assert.Contains($"-DHELENGINE_WINDOWS_NATIVE_PROFILE={profile}", args);
            Assert.Contains("-DHELENGINE_WINDOWS_INCLUDE_GENERATED_CORE=ON", args);
        }
    }

    /// <summary>Existing trees remain usable when the full profile name still fits.</summary>
    [Theory]
    [InlineData("directx9", 137)]
    [InlineData("vulkan", 139)]
    public void Native_cache_uses_the_full_profile_name_at_the_last_safe_character(string profile, int rootLength) {
        var graphics = WindowsGraphicsBuilder.Resolve(profile);
        string root = @"C:\" + new string('r', rootLength - 3);
        Assert.Equal(Path.Combine(root, profile), graphics.ResolveBuildRoot(root));
        Assert.True(graphics.ResolveBuildRoot(root + "a").Length < 146);
    }

    /// <summary>One 144-character object cache must fit the longest Windows runtime object in all three native trees.</summary>
    [Fact]
    public void Native_caches_stay_distinct_and_fit_the_MSVC_object_path_limit() {
        string cacheRoot = @"C:\" + new string('a', 141);
        const string runtimeObject = @"CMakeFiles\helengine_windows.dir\src\platform\windows\runtime\runtime_player_profile_configuration_error.cpp.obj";
        string[] roots = [
            WindowsGraphicsBuilder.DirectX11.ResolveBuildRoot(cacheRoot),
            WindowsGraphicsBuilder.DirectX9.ResolveBuildRoot(cacheRoot),
            WindowsGraphicsBuilder.Vulkan.ResolveBuildRoot(cacheRoot)
        ];
        Assert.Equal(cacheRoot, roots[0]);
        Assert.Equal(3, roots.Distinct(StringComparer.OrdinalIgnoreCase).Count());
        Assert.All(roots.Skip(1), root => Assert.Equal(cacheRoot, Path.GetDirectoryName(root)));
        Assert.All(roots, root => Assert.InRange(Path.Combine(root, runtimeObject).Length, 1, 259));
    }

    /// <summary>The backend name must come from a known profile, including for assets-only builds.</summary>
    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("directx12")]
    [InlineData("Vulkan")]
    [InlineData("vulkan -DOTHER=ON")]
    public void Unknown_graphics_profile_cannot_choose_another_backend(string id) {
        Assert.Throws<ArgumentException>(() => WindowsGraphicsBuilder.Resolve(id));
    }

    /// <summary>All native backends share the same authored presentation settings and original default.</summary>
    [Fact]
    public void Graphics_profiles_preserve_presentation_settings() {
        var platform = WindowsPlatformDefinitionFactory.Create();
        Assert.Equal(new[] { "directx11", "directx9", "vulkan" }, platform.GraphicsProfiles.Select(p => p.ProfileId));
        Assert.All(platform.BuildProfiles, profile => Assert.Equal("directx11", profile.GraphicsProfileId));
        foreach (var profile in platform.GraphicsProfiles) {
            Assert.Equal(
                new[] { "default-width=1280", "default-height=720", "vsync-enabled=true", "fullscreen-enabled=false" },
                profile.Settings.Select(s => s.SettingId + "=" + s.DefaultValue));
        }
    }

    /// <summary>
    /// Verifies the CMake configure command forces the amd64 developer environment before invoking CMake.
    /// </summary>
    [Fact]
    public void BuildConfigureArguments_forces_amd64_visual_studio_environment() {
        string arguments = InvokePrivateCommandBuilder(
            "BuildConfigureArguments",
            @"C:\repo",
            @"C:\build",
            @"C:\generated",
            @"C:\staged-code",
            @"C:\vs\VsDevCmd.bat",
            WindowsNativeBuildProfile.Debug,
            WindowsGraphicsBuilder.DirectX11);

        Assert.Contains("call \"C:\\vs\\VsDevCmd.bat\" -arch=amd64 -host_arch=amd64", arguments, StringComparison.Ordinal);
    }

    /// <summary>
    /// Verifies the CMake configure command forwards the staged generated code-module root to the native player build.
    /// </summary>
    [Fact]
    public void BuildConfigureArguments_forwards_staged_code_root() {
        string arguments = InvokePrivateCommandBuilder(
            "BuildConfigureArguments",
            @"C:\repo",
            @"C:\build",
            @"C:\generated",
            @"C:\staged-code",
            @"C:\vs\VsDevCmd.bat",
            WindowsNativeBuildProfile.Debug,
            WindowsGraphicsBuilder.DirectX11);

        Assert.Contains("-DHELENGINE_CODE_ROOT=\"C:\\staged-code\"", arguments, StringComparison.Ordinal);
    }

    /// <summary>
    /// Verifies the CMake build command re-enters the amd64 developer environment before compiling native sources.
    /// </summary>
    [Fact]
    public void BuildNativeBuildArguments_forces_amd64_visual_studio_environment() {
        string arguments = InvokePrivateCommandBuilder(
            "BuildNativeBuildArguments",
            @"C:\build",
            @"C:\vs\VsDevCmd.bat");

        Assert.Contains("call \"C:\\vs\\VsDevCmd.bat\" -arch=amd64 -host_arch=amd64", arguments, StringComparison.Ordinal);
        Assert.Contains("cmake --build \"C:\\build\" --target helengine_windows", arguments, StringComparison.Ordinal);
        Assert.DoesNotContain("--config", arguments, StringComparison.Ordinal);
    }

    /// <summary>
    /// Verifies the profiler build configures Ninja with the optimized profiling configuration and explicit native profile.
    /// </summary>
    [Fact]
    public void BuildConfigureArguments_for_profiler_uses_rel_with_deb_info_and_forwards_profile() {
        string arguments = InvokePrivateCommandBuilder(
            "BuildConfigureArguments",
            @"C:\repo",
            @"C:\build",
            @"C:\generated",
            @"C:\staged-code",
            @"C:\vs\VsDevCmd.bat",
            WindowsNativeBuildProfile.Profiler,
            WindowsGraphicsBuilder.DirectX11);

        Assert.Contains("-DCMAKE_BUILD_TYPE=RelWithDebInfo", arguments, StringComparison.Ordinal);
        Assert.Contains("-DHELENGINE_WINDOWS_NATIVE_PROFILE=Profiler", arguments, StringComparison.Ordinal);
    }

    /// <summary>
    /// Verifies a process-scoped physics override is forwarded to CMake without changing default builds.
    /// </summary>
    [Fact]
    public void BuildConfigureArguments_forwards_process_scoped_physics_overrides() {
        const string fixedStepHertzVariable = "HELENGINE_WINDOWS_PHYSICS_FIXED_STEP_HERTZ";
        const string velocityIterationsVariable = "HELENGINE_WINDOWS_PHYSICS_VELOCITY_ITERATIONS";
        const string substepsVariable = "HELENGINE_WINDOWS_PHYSICS_SUBSTEPS";
        string previousFixedStepHertz = Environment.GetEnvironmentVariable(fixedStepHertzVariable);
        string previousVelocityIterations = Environment.GetEnvironmentVariable(velocityIterationsVariable);
        string previousSubsteps = Environment.GetEnvironmentVariable(substepsVariable);

        try {
            Environment.SetEnvironmentVariable(fixedStepHertzVariable, "20");
            Environment.SetEnvironmentVariable(velocityIterationsVariable, "1");
            Environment.SetEnvironmentVariable(substepsVariable, "1");

            string arguments = InvokePrivateCommandBuilder(
                "BuildConfigureArguments",
                @"C:\repo",
                @"C:\build",
                @"C:\generated",
                @"C:\staged-code",
                @"C:\vs\VsDevCmd.bat",
                WindowsNativeBuildProfile.Profiler,
                WindowsGraphicsBuilder.DirectX11);

            Assert.Contains("-DHELENGINE_WINDOWS_PHYSICS_FIXED_STEP_HERTZ=20", arguments, StringComparison.Ordinal);
            Assert.Contains("-DHELENGINE_WINDOWS_PHYSICS_VELOCITY_ITERATIONS=1", arguments, StringComparison.Ordinal);
            Assert.Contains("-DHELENGINE_WINDOWS_PHYSICS_SUBSTEPS=1", arguments, StringComparison.Ordinal);
        } finally {
            Environment.SetEnvironmentVariable(fixedStepHertzVariable, previousFixedStepHertz);
            Environment.SetEnvironmentVariable(velocityIterationsVariable, previousVelocityIterations);
            Environment.SetEnvironmentVariable(substepsVariable, previousSubsteps);
        }
    }

    /// <summary>
    /// Verifies the release build configures Ninja with release optimization and explicit native profile.
    /// </summary>
    [Fact]
    public void BuildConfigureArguments_for_release_uses_release_and_forwards_profile() {
        string arguments = InvokePrivateCommandBuilder(
            "BuildConfigureArguments",
            @"C:\repo",
            @"C:\build",
            @"C:\generated",
            @"C:\staged-code",
            @"C:\vs\VsDevCmd.bat",
            WindowsNativeBuildProfile.Release,
            WindowsGraphicsBuilder.DirectX11);

        Assert.Contains("-DCMAKE_BUILD_TYPE=Release", arguments, StringComparison.Ordinal);
        Assert.Contains("-DHELENGINE_WINDOWS_NATIVE_PROFILE=Release", arguments, StringComparison.Ordinal);
    }

    /// <summary>
    /// Verifies the debug build configures Ninja with debug symbols and explicit native profile.
    /// </summary>
    [Fact]
    public void BuildConfigureArguments_for_debug_uses_debug_and_forwards_profile() {
        string arguments = InvokePrivateCommandBuilder(
            "BuildConfigureArguments",
            @"C:\repo",
            @"C:\build",
            @"C:\generated",
            @"C:\staged-code",
            @"C:\vs\VsDevCmd.bat",
            WindowsNativeBuildProfile.Debug,
            WindowsGraphicsBuilder.DirectX11);

        Assert.Contains("-DCMAKE_BUILD_TYPE=Debug", arguments, StringComparison.Ordinal);
        Assert.Contains("-DHELENGINE_WINDOWS_NATIVE_PROFILE=Debug", arguments, StringComparison.Ordinal);
    }

    /// <summary>
    /// Invokes one private static command-builder helper from the production executor.
    /// </summary>
    /// <param name="methodName">Private helper method name.</param>
    /// <param name="arguments">Ordered method arguments.</param>
    /// <returns>Built command-line arguments string.</returns>
    static string InvokePrivateCommandBuilder(string methodName, params object[] arguments) {
        MethodInfo method = typeof(WindowsNativeBuildExecutor).GetMethod(
            methodName,
            BindingFlags.Static | BindingFlags.NonPublic)
            ?? throw new InvalidOperationException($"Unable to find private method '{methodName}'.");

        return (string)(method.Invoke(null, arguments)
            ?? throw new InvalidOperationException($"Private method '{methodName}' returned no value."));
    }
}
