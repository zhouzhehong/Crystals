# Cuarzo Clean OS 0.1.2 — Crystals 修改源码说明

> 本仓库为上游 `CuarzoSoftware/Crystals` 的 fork。本分支在保留完整上游 git 历史与原 `LICENSE`（**GNU LGPL v2.1**）的前提下应用了以下修改，原修改文件版权头保持不变。

- **修改日期**：`2027-01-01`
- **修改主题**：原生神奇吸入最小化/还原动画 Genie（r5）

## 两套代码基线说明（重要）

1. **上游最新 `main` 合并版（当前 `main` 分支 HEAD 中的源码文件）**：
   - 上游基线提交：`9e1b37959689f2d14102bb45ea931f033eb1d92a`
   - 通过 `git merge-file` 将本次全部修改三方合并到上游最新代码之上（保留上游 2026-12-31 的新增重构，无冲突、未覆盖上游新逻辑）。
   - 一键直接应用的 patch：`latest-main-patches` 目录中的 `Crystals-latest-main.patch`（或下方提交里的 `patches-cuarzo-clean-os/Crystals-latest-main.patch`）。
2. **真机发行二进制编译基线（对应 Release `v0.1.2` 预编译 `.run` 安装包）**：
   - 基线提交：`7b3e26e2ee8a5969c47ab9e81e37f8c1bcb6be78`（与发行版当前 `libcz-louvre3` ABI 对齐）
   - 对应标准 patch：见发行版仓库 `release/v0.1.2` 分支的 `source-patches/` 目录。

## 修改内容明细

- 替换 `src/Effects/MinimizeAnimation.h` / `.cpp` 为 128 切条共享快照漏斗形变动画，参数移植自 `SekiroKenjii/macos-genie`（curvature 0.85、leadFrac 0.58、trailFrac 0.38、absorbDepth 0.6、tailFade 0.08，最小化 560ms / 还原 480ms，四方向锁定与 Dock 目标跟随）。

## 修改文件清单（合并到上游最新 main 后）

- `src/Effects/MinimizeAnimation.h`（SHA-256：`1b5e79705e28d6557eab18c148bebef7af690f2227dcad558732ff11a0a7673e`）
- `src/Effects/MinimizeAnimation.cpp`（SHA-256：`c09620b2c0c8bb504b1d472d71a253d5c942d970cfa0d7c61a4da6762e0dd709`）

## 查看精确差异与许可证

```bash
git diff 9e1b37959689f2d14102bb45ea931f033eb1d92a..HEAD
```

- 许可证：GNU LGPL v2.1（见根目录 `LICENSE`）
- 预编译安装包与完整发行版更新日志：https://github.com/zhouzhehong/cuarzo-clean-os/releases/tag/v0.1.2
