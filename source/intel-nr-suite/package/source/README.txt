Intel NR Suite candidate - clean local-import distribution

Only owned glue/runtime artifacts, scripts, configuration, the offline extractor,
and unchanged weight-free Full/Small manifest + zebin templates are included.
Both assets/cold directories are intentionally empty. No external binary or model
is provided. This package is an integration candidate, not GPU/game acceptance.

Run Intel-NR-Manager.cmd for the graphical game/compatibility scanner and one-click
manager UI, or run Install-IntelNR.cmd / PowerShell directly:
  Install-IntelNR.ps1 -Target <EXE> -Route optiscaler
  Install-IntelNR.ps1 -Target <EXE> -Route re-engine-presenter
  Install-IntelNR.ps1 -Target <EXE> -Route re-engine-reshade
  Install-IntelNR.ps1 -Target <EXE> -Route reshade -OpticalFlow amd
  Install-IntelNR.ps1 -Target <EXE> -Route vulkan
  Install-IntelNR.ps1 -Target <EXE> -Route dx9
  Install-IntelNR.ps1 -Target <EXE-or-output-folder> -Route remove
Add -ImportsJson <local-paths.json> -NonInteractive for silent local import selection.
See deps/README-DEPS.txt for paths, optional skips and Full-only vs Full+Small.

Route 1: x64 native DX12 OptiScaler. Insert opens the imported OptiScaler menu.
RE native Presenter (re-engine-presenter): select "RE 引擎原生增强 (统一 DX12 管线)"
in Manager. Import the matching REFramework pd-upscaler build. Use DX12 with FSR
and interlaced rendering disabled. In the game, press Insert and enable
TemporalUpscaler with "Intel NR Presenter (native feed)". The independent
window opens on the first native frame. Ctrl+Insert or the window's title-bar
menu item "Intel NR 设置" opens its controls. The feed
uses REFramework scene color, depth, motion vectors and jitter, and has no separate
game HUD texture. The game's compatibility output uses ordinary spatial scaling.
XeSS, Intel NR weights and XeFG are optional local imports for the Presenter.
XeFG starts off. For best frame rate and latency, set VSync to Off in the
game's graphics settings.
RE + ReShade (re-engine-reshade) also requires the imported x64 Full Add-on
ReShade runtime. The REFramework TemporalUpscaler sends the original color,
motion vectors, depth and jitter to the ReShade add-on, which feeds the native
Presenter. Home opens ReShade and Ctrl+Insert opens the Intel NR panel.
The game keeps the spatial compatibility output required by pd-upscaler.
DX10/11/12 ReShade, Vulkan, DX9 via DXVK, external capture and the built-in
MPC-HC player all use intel_nr_presenter.exe. Vulkan and DX9 provide
Start-With-ReShade.cmd to configure the process-local layer. Use the Manager
capture page for WGC or portable OBS.

The installer deploys both optical-flow options when the local shader cache is
available. AMD optical flow starts by default and the game feeder still supplies
real depth when available. The built-in player starts with both shaders disabled.
Choose ReShade optical flow in the Intel NR panel or on the Manager “控制” page to
enable vort_Motion.fx. Switching back to AMD disables the motion technique.
The Manager can open the in-game panel and apply INI changes to a running
Presenter. Select an offline target to save its settings for the next launch.

The Manager folds RE-Opti and the old OptiHost routes under “实验 / 旧版选项”.
The CLI names are re-engine, reshade-legacy, vulkan-legacy, dx9-legacy and
capture-legacy. The old -native names select their corresponding Presenter route.

Optional missing components disable their own capabilities and are reported in
intel-nr-install.json. "Imported" describes files, not verified GPU compatibility.
NR/SR/FG decoupling and all API/HDR/media/game acceptance still require runtime checks.
The installed Microsoft C++ runtime may be required; see deps-sources.json.

Uninstall uses the retained F/D/B/L manifest and restores backed-up originals.
Logs route collects diagnostic ZIP locally; -LogOutput can choose an explicit file.
No game or host is started during installation. Exit applications normally first.
