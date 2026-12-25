namespace helengine.windows.builder.tests;

/// <summary>Checks that a Vulkan package carries its exact renderer dependencies outside the build tree.</summary>
public sealed class WindowsVulkanRuntimePackagingTests {
    /// <summary>Replaces stale built-ins only after every input is present and has a SPIR-V header.</summary>
    [Theory]
    [InlineData("missing")]
    [InlineData("signature")]
    [InlineData("short")]
    [InlineData("unaligned")]
    [InlineData("valid")]
    public void Copy_validates_all_shaders_before_delivery(string mode) {
        string root = Directory.CreateTempSubdirectory("vk-package-").FullName;
        try {
            string build = Path.Combine(root, "build");
            string output = Path.Combine(root, "package");
            string shaders = Path.Combine(build, "shaders");
            Directory.CreateDirectory(shaders);
            string target = Path.Combine(output, "shaders");
            Directory.CreateDirectory(target);
            string stale = Path.Combine(target, "quad.vert.spv");
            File.WriteAllText(stale, "previous");
            string exe = Path.Combine(build, "helengine_windows.exe");
            WriteModules(build);
            string last = Path.Combine(shaders, "point_shadow_depth.frag.spv");
            if (mode == "missing") {
                File.Delete(last);
                Assert.Throws<FileNotFoundException>(() => WindowsVulkanRuntimePackaging.Copy(exe, output));
            } else if (mode == "valid") {
                WindowsVulkanRuntimePackaging.Copy(exe, output);
                Assert.Equal(7, Directory.GetFiles(target).Length);
                foreach (string module in WindowsVulkanRuntimePackaging.Modules) {
                    Assert.Equal(File.ReadAllBytes(Path.Combine(shaders, module)), File.ReadAllBytes(Path.Combine(target, module)));
                }
                return;
            } else {
                File.WriteAllBytes(last, new byte[mode == "signature" ? 20 : mode == "short" ? 16 : 21]);
                Assert.Throws<InvalidDataException>(() => WindowsVulkanRuntimePackaging.Copy(exe, output));
            }
            Assert.Equal("previous", File.ReadAllText(stale));
        } finally {
            Directory.Delete(root, recursive: true);
        }
    }

    /// <summary>Writes synthetic headers for a builder test, never consumed by a Vulkan driver.</summary>
    internal static void WriteModules(string build) {
        string input = Path.Combine(build, "shaders");
        Directory.CreateDirectory(input);
        byte[] header = new byte[20];
        System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(header, 0x07230203);
        foreach (string module in WindowsVulkanRuntimePackaging.Modules) {
            File.WriteAllBytes(Path.Combine(input, module), header);
        }
    }
}
