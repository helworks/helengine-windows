namespace helengine.windows.builder;

/// <summary>Packages a complete Super Resolution runtime deterministically, excluding obsolete or unrequested plugins.</summary>
public static class WindowsDlssRuntimePackaging {
    /// <summary>Names every accepted runtime file, including the licenses retained with the four production DLLs.</summary>
    static readonly string[] Files = { "sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll", "nvngx_dlss.license.txt", "license.txt" };

    /// <summary>Validates the complete optional source before replacing the output; an absent runtime removes stale packaged DLLs.</summary>
    public static void Copy(string nativeExecutablePath, string outputRoot) {
        string source = Path.GetFullPath(Path.Combine(Path.GetDirectoryName(Path.GetFullPath(nativeExecutablePath)), "streamline"));
        string destination = GetDestination(outputRoot);
        if (string.Equals(source.TrimEnd(Path.DirectorySeparatorChar), destination, StringComparison.OrdinalIgnoreCase)
            || source.StartsWith(destination + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) {
            throw new InvalidOperationException("DLSS runtime source and package destination must be different directories.");
        }
        int present = 0;
        for (int index = 0; index < 4; ++index) {
            if (File.Exists(Path.Combine(source, Files[index]))) { ++present; }
        }
        if (present != 0) {
            foreach (string name in Files) {
                if (!File.Exists(Path.Combine(source, name))) {
                    throw new InvalidOperationException("The acquired DLSS runtime is incomplete: " + name);
                }
            }
        }
        if (Directory.Exists(destination)) { Directory.Delete(destination, true); }
        if (present == 0) { return; }
        Directory.CreateDirectory(destination);
        foreach (string name in Files) { File.Copy(Path.Combine(source, name), Path.Combine(destination, name)); }
    }

    /// <summary>Restricts replacement to the explicit package root's ordinary streamline child and rejects roots, files or redirected directories.</summary>
    static string GetDestination(string outputRoot) {
        if (string.IsNullOrWhiteSpace(outputRoot) || !Path.IsPathFullyQualified(outputRoot)) {
            throw new InvalidOperationException("DLSS packaging requires an absolute output root.");
        }
        string root = Path.GetFullPath(outputRoot).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        string volume = Path.GetPathRoot(Path.GetFullPath(outputRoot)).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        if (string.Equals(root, volume, StringComparison.OrdinalIgnoreCase)) {
            throw new InvalidOperationException("DLSS packaging cannot target a filesystem root.");
        }
        string destination = Path.GetFullPath(Path.Combine(root, "streamline")).TrimEnd(Path.DirectorySeparatorChar);
        if (!string.Equals(Path.GetDirectoryName(destination), root, StringComparison.OrdinalIgnoreCase)
            || !string.Equals(Path.GetFileName(destination), "streamline", StringComparison.Ordinal)) {
            throw new InvalidOperationException("DLSS packaging escaped the output root's streamline directory.");
        }
        if (File.Exists(destination) || Directory.Exists(destination) && (File.GetAttributes(destination) & FileAttributes.ReparsePoint) != 0) {
            throw new InvalidOperationException("DLSS package destination must be an ordinary directory, not a file or redirected path.");
        }
        return destination;
    }
}
