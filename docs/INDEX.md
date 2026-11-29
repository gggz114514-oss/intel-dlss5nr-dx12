# 文档索引 — Intel NR Suite (`v0.8.2-suite`)

## 当前用户入口

- [首页与 v0.8.2-suite 下载](../README.zh-CN.md) · [English README](../README.md)
- [发布说明](../RELEASE-NOTES.md)
- [套件源码与构建说明](../source/intel-nr-suite/README.md)
- [历史 DX12 安装、默认设置、卸载与日志](../INSTALL.md)
- [FSR XMX 安装与设置](FSR-XMX-INSTALL.md)
- [其他 DX12 游戏接入](../PORTING.md)
- [GPL／MIT 与开源组件鸣谢](../LICENSES.md)

## 完整优化历程与技术资料（Vulkan → Level Zero ESIMD）

- **[完整优化历程：从 50.82 ms 到 8.42 ms](optimization/FULL-HISTORY.md)**（2026-10-15 Vulkan 初始基线 → `v0.4` → `K6` 封顶 → Level Zero ESIMD `v0.8.0–v0.8.2-suite`）
- [优化记录总览](optimization/README.md)
- [Vulkan 阶段深度技术复盘](optimization/TECHNICAL-RETROSPECTIVE.md)
- [优化方法与退化追因](optimization/METHODS.md)
- [Small 挂死完整经验笔记](optimization/SMALL-GPU-HANG-20261103.md)
- [AMD 参考与迁移边界](optimization/AMD-ATTRIBUTION.md)

## 维护、归档与历史资料

- [版本迭代归档 (v0.4–v0.7.3)](ITERATION-ARCHIVE.md)
- [固定 OPT 上游、Intel 覆盖和构建](DX12-DEVELOPMENT.md)
- [模型生成说明](../ASSETS.md)
- [2026-11-01 多分辨率验证](MULTIRES-20261101.md)
- [2026-11-01 源码构建记录](../BUILD-VERIFICATION.md)
- [实验工具](../tools/experiments/README.md)
- [项目恢复](RECOVERY.md)
