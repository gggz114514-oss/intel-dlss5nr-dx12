import hashlib
import json
from pathlib import Path
import re
import shutil

root = Path(__file__).resolve().parent
work = root.parent
template = Path("E:/NR-Opti-Intel/dist/Intel-NR-DX12-v0.7.3-gpu-preflight")
dist = root / "dist/Intel-NR-DX12-v0.8-bmg"
payload = dist / "payload"
models = {
    "full": ("EXP-L0-ESIMD-STAGE2-20261126", "EXP-K6-BASELINE-20261118/K6/candidate/model"),
    "small": ("EXP-L0-ESIMD-SMALL-20261127", "EXP-K6-SMALL-20261120/model"),
}

def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def copy_checked(src, dest, digest):
    if sha(src) != digest:
        raise ValueError(f"Frozen input hash mismatch: {src}")
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not dest.exists() or sha(dest) != digest:
        shutil.copy2(src, dest)
    if sha(dest) != digest:
        raise ValueError(f"Packaged file hash mismatch: {dest}")

def inventory(directory, skip=()):
    return [{"path": f.relative_to(directory).as_posix(), "bytes": f.stat().st_size, "sha256": sha(f)}
            for f in sorted(directory.rglob("*")) if f.is_file() and f.relative_to(directory).parts[0] not in skip]

def setup():
    src = (template / "Setup-Intel.ps1").read_text(encoding="utf-8-sig")
    src = src.replace("[switch]$CollectLogs,", "[switch]$CollectLogs, [switch]$VerifyPackage,", 1)
    verify = r"""
function Read-VerifiedManifest {
 $root=[IO.Path]::GetFullPath($PackageDir)
 $manifest=Get-Content -LiteralPath (Join-Path $root 'PACKAGE-MANIFEST.json') -Raw -Encoding UTF8 | ConvertFrom-Json
 $files=@($manifest.files)
 $packageFiles=@($manifest.package_files)
 function Test-ManifestFiles([string]$base, $entries) {
  foreach($f in $entries){
   $p=[IO.Path]::GetFullPath((Join-Path $base $f.path))
   if(!$p.StartsWith($base.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase)){throw "Unsafe package path: $($f.path)"}
   $item=Get-Item -LiteralPath $p
   if($item.PSIsContainer -or $item.Length -ne $f.bytes -or (Get-FileHash -LiteralPath $p).Hash -ne $f.sha256){
    throw "Package size or SHA-256 mismatch: $($f.path)"
   }
  }
 }
 Test-ManifestFiles (Join-Path $root 'payload') $files
 Test-ManifestFiles $root $packageFiles
 return $manifest
}
if($VerifyPackage){
 $verified=Read-VerifiedManifest
 Write-Host ("{0} SHA-256 and byte counts verified for {1} files." -f $verified.version,($verified.files.Count+$verified.package_files.Count))
 exit 0
}
"""
    src = src.replace("$logRoot=Join-Path", verify + "\n$logRoot=Join-Path", 1)
    start = src.index("$manifest=Get-Content (Join-Path $PackageDir")
    end = src.index("$proxy=if(", start)
    src = src[:start] + "$manifest=Read-VerifiedManifest\n" + src[end:]
    src = src.replace(
        'if(!(Test-Path "$env:WINDIR/System32/vulkan-1.dll")){throw \'Vulkan driver is missing. Install the Intel graphics driver, restart Windows, then run Install.cmd again.\'}',
        'if(!(Test-Path "$env:WINDIR/System32/ze_loader.dll")){throw \'未检测到系统 Level Zero 运行时 ze_loader.dll。请安装支持 Intel Arc B 系列的 Intel 显卡驱动，重启 Windows 后再运行 Install.cmd。\'}',
    )
    src = src.replace("Vulkan SDK", "oneAPI SDK")
    if "vulkan-1.dll" in src or "System32/ze_loader.dll" not in src:
        raise ValueError("Installer prerequisite replacement failed")
    (dist / "Setup-Intel.ps1").write_text(src, encoding="utf-8-sig")

def stage():
    dist.mkdir(parents=True, exist_ok=True)
    old = json.loads((template / "PACKAGE-MANIFEST.json").read_text(encoding="utf-8-sig"))
    for f in old["files"]:
        name = f["path"]
        if name == "nrvk_bridge.dll" or name.startswith(("nr-intel/full/", "nr-intel/small/")):
            continue
        src = template / "payload" / name
        if src.stat().st_size != f["bytes"]:
            raise ValueError(f"Template size mismatch: {src}")
        copy_checked(src, payload / name, f["sha256"])
    for name in ("Install.cmd", "Uninstall.cmd", "Collect-Logs.cmd"):
        shutil.copy2(template / name, dist / name)
    for name in ("SOURCE", "SOURCE-LICENSES"):
        shutil.copytree(template / name, dist / name, dirs_exist_ok=True)
    shutil.copytree(root / "bridge", dist / "SOURCE/bridge-v08", dirs_exist_ok=True)
    result = {}
    for model, (sealed, material) in models.items():
        engine = work / sealed
        graph = json.loads((engine / "graph.json").read_text(encoding="utf-8-sig"))
        source = work / material / "manifest"
        destination = payload / "nr-intel" / model
        notes = {}
        for file, label in (("port_network_manifest.json", "manifest"), ("port_network_runtime.txt", "runtime")):
            copy_checked(source / file, destination / "manifest" / file, graph[label])
            notes[label] = graph[label]
        for digest, item in graph["assets"].items():
            src = Path(item["path"])
            if src.stat().st_size != item["bytes"]:
                raise ValueError(f"Cold asset size mismatch: {src}")
            copy_checked(src, destination / "assets/cold" / src.name, digest)
        for src, dest in (("pool.tsv","engine_pools.tsv"), ("matrices.tsv","engine_matrices.tsv")):
            shutil.copy2(engine / src, destination / "manifest" / dest)
        zebin = engine / "native/bmg.zebin"
        expected = {"full":"dd42d4efdf95d18148ec9cd2b312efde50c17d155a56aec9e8cfd8885db15b0a",
                    "small":"a419135d37848f8e12a0172704483fbf90c782e4d7b9c4010fdb4ece3b4aeaf8"}[model]
        copy_checked(zebin, destination / "bmg.zebin", expected)
        bridge = root / "build" / model / "nrvk_bridge.dll"
        bridge_hash = sha(bridge)
        copy_checked(bridge, destination / "nrvk_bridge.dll", bridge_hash)
        if model == "full":
            copy_checked(bridge, payload / "nrvk_bridge.dll", bridge_hash)
        result[model] = {**notes, "zebin_sha256":expected, "bridge_sha256":bridge_hash, "cold_assets":len(graph["assets"])}
    setup()
    (dist / "MODEL-STATUS.txt").write_text(
        "Intel-NR-DX12 v0.8-bmg 便携候选\n"
        "Full 310.8 与 Small 310.9.16.0 共用 D3D12 / Level Zero 互操作接口。\n"
        "使用各自封板 bmg.zebin，模型按当前输入和网络分辨率生成运行时路由。\n"
        "v0.8 宿主实机画质、性能及生命周期验收见工程 V08-ACCEPTANCE-REPORT.md。\n", encoding="utf-8-sig")
    (dist / "README.txt").write_text(
        "Intel-NR-DX12 v0.8-bmg 便携候选\n\n"
        "适用于 Windows 10/11 x64、Intel Arc B 系列（BMG）和支持 Level Zero 的 Intel 图形驱动。\n"
        "安装前退出游戏。运行 Install.cmd 并选择实际渲染用的 DX12 EXE。\n"
        "卸载用 Uninstall.cmd。诊断日志用 Collect-Logs.cmd，导出到本机。\n"
        "离线自检可运行 powershell.exe -NoProfile -ExecutionPolicy Bypass -File Setup-Intel.ps1 -VerifyPackage。\n"
        "保留 v0.7.3 的 OptiScaler 宿主、控制和安装回滚流程。Full 与 Small 通过 D3D12 共享资源、共享 Fence 运行封板 Level Zero 模块。\n"
        "当前交付为候选，验收状态和数据以工程 V08-ACCEPTANCE-REPORT.md 为准。\n", encoding="utf-8-sig")
    manifest = {"version":"v0.8-bmg", "models":result, "files":inventory(payload),
                "package_files":inventory(dist, ("payload","PACKAGE-MANIFEST.json"))}
    (dist / "PACKAGE-MANIFEST.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False)+"\n", encoding="utf-8")
    print(json.dumps({"models":result, "files":len(manifest["files"])+len(manifest["package_files"]),
                      "package_bytes":sum(f["bytes"] for key in ("files","package_files") for f in manifest[key])}, indent=2))

if __name__ == "__main__":
    stage()

