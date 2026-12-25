#nullable enable
using System.Diagnostics;
using System.Text;

namespace helengine.windows.builder;

/// <summary>
/// Executes the native Windows CMake build for the platform host.
/// </summary>
internal interface IWindowsNativeBuildExecutor {
    /// <summary>
    /// Builds the Windows player from the platform repository root into the supplied native build root.
    /// </summary>
    /// <param name="repositoryRoot">Absolute path to the Windows player repository root.</param>
    /// <param name="buildRoot">Absolute path to the native build directory.</param>
    /// <param name="generatedCoreCppRootPath">Absolute path to the generated core C++ root.</param>
    /// <param name="stagedCodeRootPath">Absolute path to the staged generated code-module root.</param>
    /// <param name="profile">Validated native Windows player profile.</param>
    /// <param name="graphics">Native renderer selected by the project's Windows graphics profile.</param>
    /// <param name="cancellationToken">Cancellation token that can stop the native build.</param>
    /// <returns>Paths to the produced native player artifacts.</returns>
    WindowsNativeBuildResult Build(string repositoryRoot, string buildRoot, string generatedCoreCppRootPath, string stagedCodeRootPath, WindowsNativeBuildProfile profile, WindowsGraphicsBuilder graphics, CancellationToken cancellationToken);
}

/// <summary>
/// Default CMake-backed Windows native build executor.
/// </summary>
internal sealed class WindowsNativeBuildExecutor : IWindowsNativeBuildExecutor {
    /// <summary>
    /// Environment variable that can override the Visual Studio developer command prompt path.
    /// </summary>
    const string VsDevCmdPathEnvironmentVariable = "HELENGINE_VSDEVCMD_PATH";

    /// <summary>
    /// Environment variable that optionally supplies the fixed physics update frequency for one Windows build invocation.
    /// </summary>
    const string PhysicsFixedStepHertzEnvironmentVariable = "HELENGINE_WINDOWS_PHYSICS_FIXED_STEP_HERTZ";

    /// <summary>
    /// Environment variable that optionally supplies the BEPU velocity-iteration count for one Windows build invocation.
    /// </summary>
    const string PhysicsVelocityIterationsEnvironmentVariable = "HELENGINE_WINDOWS_PHYSICS_VELOCITY_ITERATIONS";

    /// <summary>
    /// Environment variable that optionally supplies the BEPU substep count for one Windows build invocation.
    /// </summary>
    const string PhysicsSubstepsEnvironmentVariable = "HELENGINE_WINDOWS_PHYSICS_SUBSTEPS";

    /// <summary>
    /// Visual Studio Installer utility used to discover the active installation.
    /// </summary>
    const string VsWhereRelativePath = @"Microsoft Visual Studio\Installer\vswhere.exe";

    /// <summary>
    /// Shared singleton instance used by production builds.
    /// </summary>
    public static WindowsNativeBuildExecutor Instance { get; } = new WindowsNativeBuildExecutor();

    /// <summary>
    /// Builds the Windows player with CMake and returns the produced executable path.
    /// </summary>
    /// <param name="repositoryRoot">Absolute path to the Windows player repository root.</param>
    /// <param name="buildRoot">Absolute path to the native build directory.</param>
    /// <param name="generatedCoreCppRootPath">Absolute path to the generated core C++ root.</param>
    /// <param name="stagedCodeRootPath">Absolute path to the staged generated code-module root.</param>
    /// <param name="profile">Validated native Windows player profile.</param>
    /// <param name="graphics">Native renderer selected by the project's Windows graphics profile.</param>
    /// <param name="cancellationToken">Cancellation token that can stop the native build.</param>
    /// <returns>Paths to the produced native player artifacts.</returns>
    public WindowsNativeBuildResult Build(string repositoryRoot, string buildRoot, string generatedCoreCppRootPath, string stagedCodeRootPath, WindowsNativeBuildProfile profile, WindowsGraphicsBuilder graphics, CancellationToken cancellationToken) {
        if (string.IsNullOrWhiteSpace(repositoryRoot)) {
            throw new ArgumentException("Repository root must be provided.", nameof(repositoryRoot));
        }
        if (string.IsNullOrWhiteSpace(buildRoot)) {
            throw new ArgumentException("Build root must be provided.", nameof(buildRoot));
        }
        if (string.IsNullOrWhiteSpace(generatedCoreCppRootPath)) {
            throw new ArgumentException("Generated core root must be provided.", nameof(generatedCoreCppRootPath));
        }
        if (string.IsNullOrWhiteSpace(stagedCodeRootPath)) {
            throw new ArgumentException("Staged code root must be provided.", nameof(stagedCodeRootPath));
        }

        WindowsNativeBuildProfileResolution profileResolution = WindowsNativeBuildProfileResolver.Resolve(profile);
        Directory.CreateDirectory(buildRoot);

        string vsDevCmdPath = ResolveVsDevCmdPath();

        RunProcess(
            "cmd.exe",
            BuildConfigureArguments(repositoryRoot, buildRoot, generatedCoreCppRootPath, stagedCodeRootPath, vsDevCmdPath, profile, graphics),
            repositoryRoot,
            Path.Combine(buildRoot, "native-configure.log"),
            cancellationToken);

        RunProcess(
            "cmd.exe",
            BuildNativeBuildArguments(buildRoot, vsDevCmdPath),
            buildRoot,
            Path.Combine(buildRoot, "native-build.log"),
            cancellationToken);

        // Ninja writes the selected player here. A recursive search could pick up another renderer's cache.
        string executablePath = Path.Combine(buildRoot, "helengine_windows.exe");
        if (!File.Exists(executablePath)) {
            throw new InvalidOperationException($"Native Windows build completed, but no player was produced at '{executablePath}'.");
        }

        string pdbPath = Path.ChangeExtension(executablePath, ".pdb");
        if (profileResolution.PdbRequired && !File.Exists(pdbPath)) {
            throw new InvalidOperationException($"Native Windows profiler build completed, but no PDB was produced for '{executablePath}'.");
        }

        return new WindowsNativeBuildResult(executablePath, File.Exists(pdbPath) ? pdbPath : string.Empty);
    }

    /// <summary>
    /// Builds the CMake configure command line for the current Windows player source tree.
    /// </summary>
    /// <param name="repositoryRoot">Absolute path to the Windows player repository root.</param>
    /// <param name="buildRoot">Absolute path to the native build directory.</param>
    /// <param name="generatedCoreCppRootPath">Absolute path to the generated core C++ root.</param>
    /// <param name="stagedCodeRootPath">Absolute path to the staged generated code-module root.</param>
    /// <param name="vsDevCmdPath">Absolute path to the Visual Studio developer command prompt.</param>
    /// <param name="profile">Validated native Windows player profile.</param>
    /// <param name="graphics">Native renderer selected by the project's Windows graphics profile.</param>
    /// <returns>Windows command-line arguments for the configure step.</returns>
    static string BuildConfigureArguments(string repositoryRoot, string buildRoot, string generatedCoreCppRootPath, string stagedCodeRootPath, string vsDevCmdPath, WindowsNativeBuildProfile profile, WindowsGraphicsBuilder graphics) {
        ArgumentNullException.ThrowIfNull(graphics);
        WindowsNativeBuildProfileResolution profileResolution = WindowsNativeBuildProfileResolver.Resolve(profile);
        string physicsOverrideArguments = BuildPhysicsOverrideArguments();
        string voxelGiArguments = BuildVoxelGiArguments();
        string lightmapArguments = BuildLightmapArguments();
        return string.Join(" ", [
            "/c",
            $"call \"{vsDevCmdPath}\" -arch=amd64 -host_arch=amd64 && cmake -S \"{repositoryRoot}\" -B \"{buildRoot}\" -G Ninja -DCMAKE_BUILD_TYPE={profileResolution.CmakeBuildType} -DHELENGINE_WINDOWS_NATIVE_PROFILE={profile} -DHELENGINE_WINDOWS_INCLUDE_GENERATED_CORE=ON -DHELENGINE_CORE_CPP_ROOT=\"{generatedCoreCppRootPath}\" -DHELENGINE_CODE_ROOT=\"{stagedCodeRootPath}\" -DHELENGINE_WINDOWS_RENDER_BACKEND={graphics.Backend}{physicsOverrideArguments}{voxelGiArguments}{lightmapArguments}"
        ]);
    }

    /// <summary>Enables optional transport only from an explicit validated module path and resets cached configurations otherwise.</summary>
    /// <returns>Quoted GI source arguments, or an explicit disabled definition when no module was requested.</returns>
    static string BuildVoxelGiArguments() {
        var root = Environment.GetEnvironmentVariable("HELENGINE_VOXEL_GI_ROOT");
        if (string.IsNullOrWhiteSpace(root)) {
            return " -DHELENGINE_ENABLE_VOXEL_GI=OFF";
        }
        if (root.IndexOfAny(['\"', '%', '!', '^', '&', '|', '<', '>', '\r', '\n']) >= 0) {
            throw new InvalidOperationException("HELENGINE_VOXEL_GI_ROOT contains unsupported command-line characters.");
        }
        string fullRoot = Path.GetFullPath(root);
        if (!File.Exists(Path.Combine(fullRoot, "CMakeLists.txt")) || !File.Exists(Path.Combine(fullRoot, "include", "helgi", "VoxelGi.h"))) {
            throw new InvalidOperationException("HELENGINE_VOXEL_GI_ROOT must identify the optional helengine.gi.native source module.");
        }
        return $" -DHELENGINE_ENABLE_VOXEL_GI=ON -DHELENGINE_VOXEL_GI_ROOT=\"{fullRoot.Replace('\\', '/')}\"";
    }

    /// <summary>Enables saved lightmap capture and consumption from the explicit portable tooling module, or resets cached support to disabled.</summary>
    /// <returns>Quoted lightmap source arguments, or an explicit disabled definition when no module was requested.</returns>
    static string BuildLightmapArguments() {
        var root = Environment.GetEnvironmentVariable("HELENGINE_LIGHTMAP_ROOT");
        if (string.IsNullOrWhiteSpace(root)) {
            return " -DHELENGINE_ENABLE_LIGHTMAP=OFF";
        }
        if (root.IndexOfAny(['\"', '%', '!', '^', '&', '|', '<', '>', '\r', '\n']) >= 0) {
            throw new InvalidOperationException("HELENGINE_LIGHTMAP_ROOT contains unsupported command-line characters.");
        }
        string fullRoot = Path.GetFullPath(root);
        if (!File.Exists(Path.Combine(fullRoot, "CMakeLists.txt")) || !File.Exists(Path.Combine(fullRoot, "include", "hellm", "Lightmap.h"))) {
            throw new InvalidOperationException("HELENGINE_LIGHTMAP_ROOT must identify the optional helengine.lightmap.native source module.");
        }
        return $" -DHELENGINE_ENABLE_LIGHTMAP=ON -DHELENGINE_LIGHTMAP_ROOT=\"{fullRoot.Replace('\\', '/')}\"";
    }

    /// <summary>
    /// Builds the optional physics CMake arguments requested through the current process environment.
    /// </summary>
    /// <returns>An empty string when no override was requested; otherwise the three validated CMake definitions.</returns>
    static string BuildPhysicsOverrideArguments() {
        string fixedStepHertz = Environment.GetEnvironmentVariable(PhysicsFixedStepHertzEnvironmentVariable);
        string velocityIterations = Environment.GetEnvironmentVariable(PhysicsVelocityIterationsEnvironmentVariable);
        string substeps = Environment.GetEnvironmentVariable(PhysicsSubstepsEnvironmentVariable);
        bool hasAnyOverride = !string.IsNullOrWhiteSpace(fixedStepHertz)
            || !string.IsNullOrWhiteSpace(velocityIterations)
            || !string.IsNullOrWhiteSpace(substeps);
        if (!hasAnyOverride) {
            return string.Empty;
        }
        if (!int.TryParse(fixedStepHertz, out int parsedFixedStepHertz) || parsedFixedStepHertz <= 0) {
            throw new InvalidOperationException($"Environment variable '{PhysicsFixedStepHertzEnvironmentVariable}' must be a positive integer when a Windows physics override is requested.");
        }
        if (!int.TryParse(velocityIterations, out int parsedVelocityIterations) || parsedVelocityIterations <= 0) {
            throw new InvalidOperationException($"Environment variable '{PhysicsVelocityIterationsEnvironmentVariable}' must be a positive integer when a Windows physics override is requested.");
        }
        if (!int.TryParse(substeps, out int parsedSubsteps) || parsedSubsteps <= 0) {
            throw new InvalidOperationException($"Environment variable '{PhysicsSubstepsEnvironmentVariable}' must be a positive integer when a Windows physics override is requested.");
        }

        return $" -DHELENGINE_WINDOWS_PHYSICS_FIXED_STEP_HERTZ={parsedFixedStepHertz} -DHELENGINE_WINDOWS_PHYSICS_VELOCITY_ITERATIONS={parsedVelocityIterations} -DHELENGINE_WINDOWS_PHYSICS_SUBSTEPS={parsedSubsteps}";
    }

    /// <summary>
    /// Builds the native CMake build command line for the configured build tree.
    /// </summary>
    static string BuildNativeBuildArguments(string buildRoot, string vsDevCmdPath) {
        return string.Join(" ", [
            "/c",
            $"call \"{vsDevCmdPath}\" -arch=amd64 -host_arch=amd64 && cmake --build \"{buildRoot}\" --target helengine_windows"
        ]);
    }

    /// <summary>
    /// Resolves the Visual Studio developer command prompt path from the current machine.
    /// </summary>
    /// <returns>Absolute path to VsDevCmd.bat.</returns>
    static string ResolveVsDevCmdPath() {
        string? overridePath = Environment.GetEnvironmentVariable(VsDevCmdPathEnvironmentVariable);
        if (!string.IsNullOrWhiteSpace(overridePath) && File.Exists(overridePath)) {
            return Path.GetFullPath(overridePath);
        }

        string? vsInstallDir = Environment.GetEnvironmentVariable("VSINSTALLDIR");
        if (!string.IsNullOrWhiteSpace(vsInstallDir)) {
            string candidatePath = Path.Combine(vsInstallDir, @"Common7\Tools\VsDevCmd.bat");
            if (File.Exists(candidatePath)) {
                return Path.GetFullPath(candidatePath);
            }
        }

        string? vsWherePath = ResolveVsWherePath();
        if (!string.IsNullOrWhiteSpace(vsWherePath) && File.Exists(vsWherePath)) {
            string resolvedPath = QueryVsWhereForVsDevCmd(vsWherePath);
            if (!string.IsNullOrWhiteSpace(resolvedPath) && File.Exists(resolvedPath)) {
                return Path.GetFullPath(resolvedPath);
            }
        }

        string[] fallbackInstallRoots = [
            @"C:\Program Files\Microsoft Visual Studio\2022\BuildTools",
            @"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools",
            @"C:\Program Files\Microsoft Visual Studio\2022\Community",
            @"C:\Program Files (x86)\Microsoft Visual Studio\2022\Community",
            @"C:\Program Files\Microsoft Visual Studio\2022\Professional",
            @"C:\Program Files (x86)\Microsoft Visual Studio\2022\Professional",
            @"C:\Program Files\Microsoft Visual Studio\2022\Enterprise",
            @"C:\Program Files (x86)\Microsoft Visual Studio\2022\Enterprise"
        ];

        for (int index = 0; index < fallbackInstallRoots.Length; index++) {
            string candidatePath = Path.Combine(fallbackInstallRoots[index], @"Common7\Tools\VsDevCmd.bat");
            if (File.Exists(candidatePath)) {
                return Path.GetFullPath(candidatePath);
            }
        }

        throw new InvalidOperationException(
            $"Unable to locate Visual Studio developer command prompt. Set '{VsDevCmdPathEnvironmentVariable}' or install Visual Studio Build Tools.");
    }

    /// <summary>
    /// Resolves the Visual Studio Installer helper path on the current machine.
    /// </summary>
    /// <returns>Absolute path to vswhere.exe when available; otherwise null.</returns>
    static string? ResolveVsWherePath() {
        string? programFilesX86 = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86);
        if (string.IsNullOrWhiteSpace(programFilesX86)) {
            return null;
        }

        string candidatePath = Path.Combine(programFilesX86, VsWhereRelativePath);
        return File.Exists(candidatePath) ? candidatePath : null;
    }

    /// <summary>
    /// Uses vswhere to discover the active Visual Studio installation's developer command prompt.
    /// </summary>
    /// <param name="vsWherePath">Absolute path to vswhere.exe.</param>
    /// <returns>Absolute path to VsDevCmd.bat when discovery succeeds; otherwise null.</returns>
    static string? QueryVsWhereForVsDevCmd(string vsWherePath) {
        ProcessStartInfo startInfo = new ProcessStartInfo {
            FileName = vsWherePath,
            Arguments = "-latest -products * -requires Microsoft.Component.MSBuild -property installationPath",
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false,
            CreateNoWindow = true
        };

        using Process process = Process.Start(startInfo) ?? throw new InvalidOperationException($"Failed to start '{vsWherePath}'.");
        string output = process.StandardOutput.ReadToEnd();
        string error = process.StandardError.ReadToEnd();
        process.WaitForExit();

        if (process.ExitCode != 0) {
            return null;
        }

        string installationPath = output.Trim();
        if (string.IsNullOrWhiteSpace(installationPath) && !string.IsNullOrWhiteSpace(error)) {
            installationPath = error.Trim();
        }

        if (string.IsNullOrWhiteSpace(installationPath)) {
            return null;
        }

        string candidatePath = Path.Combine(installationPath, @"Common7\Tools\VsDevCmd.bat");
        return File.Exists(candidatePath) ? candidatePath : null;
    }

    /// <summary>
    /// Runs one process and throws when it fails.
    /// </summary>
    static void RunProcess(string fileName, string arguments, string workingDirectory, string logPath, CancellationToken cancellationToken) {
        if (string.IsNullOrWhiteSpace(logPath)) {
            throw new ArgumentException("Log path must be provided.", nameof(logPath));
        }

        StringBuilder logBuilder = new();
        ProcessStartInfo startInfo = new ProcessStartInfo {
            FileName = fileName,
            Arguments = arguments,
            WorkingDirectory = workingDirectory,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false,
            CreateNoWindow = true
        };

        using Process process = Process.Start(startInfo) ?? throw new InvalidOperationException($"Failed to start '{fileName}'.");
        process.OutputDataReceived += (_, eventArgs) => {
            if (!string.IsNullOrEmpty(eventArgs.Data)) {
                logBuilder.AppendLine(eventArgs.Data);
            }
        };
        process.ErrorDataReceived += (_, eventArgs) => {
            if (!string.IsNullOrEmpty(eventArgs.Data)) {
                logBuilder.AppendLine(eventArgs.Data);
            }
        };
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();

        while (!process.HasExited) {
            cancellationToken.ThrowIfCancellationRequested();
            process.WaitForExit(100);
        }

        process.WaitForExit();
        Directory.CreateDirectory(Path.GetDirectoryName(logPath) ?? workingDirectory);
        File.WriteAllText(logPath, logBuilder.ToString());

        if (process.ExitCode != 0) {
            throw new InvalidOperationException($"Process '{fileName} {arguments}' failed with exit code {process.ExitCode}. See '{logPath}'.");
        }
    }
}
