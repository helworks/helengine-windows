# NVIDIA Streamline dependency

Pinned official release: [Streamline v2.14.16](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16).

Official x64 SDK archive SHA256:
`32041E51DB0CAB709A271B72A352281B690C2ABBD669A827809401A5DD23956B`.

Run `scripts/acquire-streamline.ps1` from this repository to restore the production runtime.
The script verifies the archive hash and NVIDIA Authenticode signatures, and extracts only headers,
licenses and the four production Super Resolution dependencies: `sl.interposer.dll`, `sl.common.dll`,
`sl.dlss.dll` and `nvngx_dlss.dll`. Frame Generation, Ray Reconstruction, Reflex and development overlays
are not packaged. Temporary downloads use `C:\temp\helengine-streamline` and are removed on exit.
The separately licensed, unrelated Nsight Perf header is excluded from this dependency subset.

The Windows player places these DLLs in its `streamline` subdirectory. Headers and licenses are tracked;
the acquired DLLs are ignored. Missing runtime files leave native rendering available with an explicit
capability reason. A build must not describe a native fallback as successful DLSS execution.

The Streamline headers and interposer are covered by the retained MIT `license.txt`; DLSS/NGX binaries
are covered by `bin/x64/nvngx_dlss.license.txt` and `external/ngx-sdk/license.txt` (NVIDIA RTX SDK license).
Redistribution must retain the applicable notices and satisfy the NVIDIA license distribution requirements.
The wrapper uses a stable custom-engine project GUID and engine version instead of inventing an
NVIDIA-issued application ID. Shipping qualification or a registered application ID should be coordinated
with NVIDIA when required by the application's release process.

`DLSSOptions::alphaUpscalingEnabled` is present in official SDK structure version 3. NVIDIA documents alpha
upscaling as experimental and potentially more expensive; Glass enables it explicitly. It is evaluated as
part of DLSS, without substituting a spatial alpha resize. OTA updates are disabled to preserve the pin.

Initialize the wrapper before creating the first swap chain, attach the native D3D11 device, upgrade the
DXGI factory before creating swap chains, and retain the returned proxy swap chains for Present/resize.
Call `BeginFrame` once per rendered engine frame; the room and Glass use separate stable viewport IDs.
After DLSS evaluation the renderer restores its pipeline state. Free viewport resources when cameras
are removed. Shut Streamline down before releasing its last swap chain and D3D11 device.
The interposer module remains loaded after `Shutdown`; destroy the wrapper only after releasing the
upgraded DXGI proxy interfaces so their COM release methods cannot execute from an unloaded module.
