Clean package and local import cache

No external binary, external shader, or model weight is shipped. deps-sources.json
lists the upstream release/source pages, cache paths, scope, and expected filenames.
An upstream current release is not a guarantee of compatibility with this candidate.

Only dependencies for the selected route are requested. Each import can be skipped.
DLLs are inspected as PE data. ZIPs use Expand-Archive. The installer tries system
tar.exe for .7z and .tar.gz. If extraction fails, unpack locally and select the DLL
or component file. Shaders accept FX/FXH with their adjacent Includes/resources,
or a source archive. Multi-file runtimes accept one DLL beside its companions.
For XeSS, import matching x64 libxess.dll, igxess.dll, XeFX.dll and XeFX_Loader.dll.
A cache from the older two-file import requires one new import.
Architecture is checked against the target process; host processing is always x64.
SHA256 receipts detect changes to cached imports. They do not authenticate publishers.

Use -ImportsJson <absolute-path.json> for local paths and -NonInteractive for no UI.
JSON example (replace paths with your own):
{
  "optiscaler-custom": "X:/Downloads/project-custom/OptiScaler.dll",
  "nr-weights": "X:/Downloads/nvngx_dlssnr.zip",
  "reshade": "X:/Downloads/ReShade64.dll",
  "vort-motion": "X:/Downloads/vort_Shaders.zip"
}
The legacy -Dll <nvngx_dlssnr.dll-or-zip> parameter is also supported.
-Skip nr-weights,fsr4-xmx,xefg,rest disables just those imports, even if cached.

Download fields in deps-sources.json

- optiscaler-official.url points to the upstream OptiScaler Releases page.
  Select official (option 2) for SR/FG. It is also the noninteractive default.
- optiscaler-custom.url is reserved for the project's Intel NR OptiScaler
  release page. Fill this null field with that page's verified HTTPS URL once
  published. Until then, import the separately obtained project build.
  Press Enter to choose custom interactively, or use -OptiScalerVariant custom.
- fsr4-xmx.url is reserved for a verified Intel XMX build download. Leave it
  null until that download is available. The AMD SDK link is a reference.

Use the installer to import dependencies. Open the original OptiScaler menu
with Insert to control NR, super resolution and frame generation.

Offline extractor input hashes come from the frozen extractor's own source table:
310.8.0.0 -> --profile full, validates/enables Full only.
310.9.16.0 -> --profile both, validates/enables Full and Small.
All cold files are checked against the frozen extractor's 150/70 size/SHA256 tables
in deps/model-files.json. Runtime manifests and zebin templates stay unchanged.
An explicit new -Dll/JSON model input can upgrade an existing Full cache to both.
With no explicit model input, a valid Full cache is reused without another prompt.

Imports are cached in this package's deps/ or nr-intel/, so a second target can reuse
them. If package-cache writes fail, a TEMP copy is used and the reason is printed.
It is removed after installation; a later install from a read-only package may ask
again. Uninstall restores the target and does not erase the package cache.

Portable OBS must include the existing xess-obs-bridge plugin and runtime data.
The dedicated toolkit release page is primary; the generic OBS site is supplementary.
Skipping it selects WGC. No external capture code or resource is redistributed.
