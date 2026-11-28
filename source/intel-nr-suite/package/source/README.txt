Intel NR Suite candidate - clean local-import distribution

Only owned glue/runtime artifacts, scripts, configuration, the offline extractor,
and unchanged weight-free Full/Small manifest + zebin templates are included.
Both assets/cold directories are intentionally empty. No external binary or model
is provided. This package is an integration candidate, not GPU/game acceptance.

Run Intel-NR-Manager.cmd for the graphical game/compatibility scanner and one-click
manager UI, or run Install-IntelNR.cmd / PowerShell directly:
  Install-IntelNR.ps1 -Target <EXE> -Route optiscaler
  Install-IntelNR.ps1 -Target <EXE> -Route reshade
  Install-IntelNR.ps1 -Target <EXE> -Route vulkan
  Install-IntelNR.ps1 -Target <EXE> -Route dx9
  Install-IntelNR.ps1 -Target <output-folder> -Route capture -Capture obs
  Install-IntelNR.ps1 -Target <EXE-or-output-folder> -Route remove
Add -ImportsJson <local-paths.json> -NonInteractive for silent local import selection.
See deps/README-DEPS.txt for paths, optional skips and Full-only vs Full+Small.

Route 1: x64 native DX12 OptiScaler. Insert opens the imported OptiScaler menu.
Route 2: ReShade DX10/11/12, Vulkan layer, or DX9 via DXVK. Home opens ReShade.
ReShade shares to the adjacent Intel-NR-Suite/OptiHost.exe; it uses --ipc-pid.
Vulkan/DX9 route creates Start-With-ReShade.cmd for a process-local layer environment.
Route 3: Start-OptiHost.cmd opens the existing OptiHostLauncher window picker.
Host CLI also accepts --hwnd <decimal-window-handle> or --title <title-substring>.
The host's OptiHost.ini selects PreferOBS=1 (dedicated OBS) or 0 (WGC).
Capture is 1:1 at source resolution; choose a lower game render resolution yourself
for external upscaling. Do not downsample a native high-resolution game via OBS.

Optional missing components disable their own capabilities and are reported in
intel-nr-install.json. "Imported" describes files, not verified GPU compatibility.
NR/SR/FG decoupling and all API/HDR/media/game acceptance still require runtime checks.
The installed Microsoft C++ runtime may be required; see deps-sources.json.

Uninstall uses the retained F/D/B/L manifest and restores backed-up originals.
Logs route collects diagnostic ZIP locally; -LogOutput can choose an explicit file.
No game or host is started during installation. Exit applications normally first.
