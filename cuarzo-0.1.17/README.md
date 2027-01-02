# Crystals 合成器修改源码说明（0.1.17 对应源码）

本分支对应 `Cuarzo 动画与桌面补丁 0.1.17` 中合成器 `cz-crystals`（预编译二进制 SHA256 `578f6845fe38b96f8344b9f1f1accdf32614a56a01f6f2fc0d112da05aa7ee1e`）的全部源码修改。

## 本分支直接更新的源文件（与编译基线 blob SHA1 完全一致）

以下 3 个文件的编译基线与本仓库原文件完全一致，因此已直接更新到分支对应路径（可在 Files changed 中直接查看逐行 diff）：

1. `src/Effects/OpenFromIcon.h`（基线 blob `51f6fee6d59f6ea77702563f9cd168681a57bc12`）
2. `src/Effects/OpenFromIcon.cpp`（基线 blob `5fd91f0d67168da53db5a52a7bfd698a51f1878e`）
3. `src/Core/ShellBus.cpp`（基线 blob `2b004e453fc01f0c023d586c77683649e1dccde7`）

主要改动：
- `OpenFromIcon::WindowMapped()`：桌面图标打开的窗口不再调用窗口缩放/沙漏动画，直接正常原地显示。
- 新增 `ShellBus` D-Bus 方法 `IconOpenEffect`（签名 `iiiiay`，仅允许 `SentByDesk` 调用）与 `OpenFromIcon::StartSystemFlash()`（合成器内 `SystemFlash` 节点 200 ms `1→4.5x OutCubic` + `(1-t)^3` 淡出实验实现）。

## 未直接覆盖 `src/` 的演进文件（避免硬覆盖上游新版）

以下 2 个文件在上游/本仓库 `main` 中已演进至 r5 Genie 实现（远端 `main` blob `caf45ddd0e4c70b33145f1f7f7681c3fa9ea2a21` / `0829deb51a0ffd640ff72df05ce3d205f339f2ca`），与预编译二进制所对应的出厂基线不同，因此**不在本分支硬覆盖原 `src/` 文件**，而是将其修改后的完整对应源码与标准 patch 收录在 Release 源码包中：

- `src/Effects/MinimizeAnimation.cpp`（基线 blob `f3a3403cf37abc0436b7529ff6cfb3318fc352d7`，修改后完整文件 blob `fc51690284d9ce420177b50d8285e4db8404dbf2`）
- `src/Effects/MinimizeAnimation.h`（基线 blob `9b52acafc0a71f57a09630a9641278f20a8da958`，修改后完整文件 blob `7c3e79cbe921a8484f6e42047f0defeb78039404`）

Dock 沙漏稳定性修改要点：构造时锁定漏斗终点矩形 `m_fixedDock` 与首次方向 `m_fixedDir` 防止鼠标悬停位移/放大导致鬼畜；`HidesSurface` 增加 `m_baked` 条件；同窗口创建 600 ms 内防重复触发。

## 完整对应源码与标准补丁下载

Release `v0.1.17-anim-patch` 中提供完整对应源码包与独立补丁文件：
- 源码包：`cuarzo-animation-patch-0.1.17-source.tar.gz`（SHA256 `37ade3422e8a8a5cf97bfc7d00383fc1f2fe1ee4f52b8451d77ffffbc9be7ae9`）
- 独立补丁：`crystals-0.1.17.patch`（包含全部 5 个文件的 unified diff）

地址：https://github.com/zhouzhehong/cuarzo-clean-os/releases/tag/v0.1.17-anim-patch

## 版权

遵循上游 `CuarzoSoftware/Crystals` 仓库原始开源许可证与版权头（本仓库根目录 LICENSE 不变）。
