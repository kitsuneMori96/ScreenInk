# Changelog

本项目遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，版本号遵循 [语义化版本](https://semver.org/lang/zh-CN/)。0.x 阶段不保证兼容性，但每次可见变化都会记录在这里。

## [Unreleased]

### Added

- `scripts/build.ps1`：一条命令完成 check / test / lint / build，自动定位 Blood、Clang 并导入 MSVC 环境；首次运行时自动拉取依赖包
- 纯逻辑单元测试 21 个：笔宽曲线、最小移动距离与反向时间戳、橡皮、撤销、清空、颜色切换、采样步长与帧预算、状态迁移、调色板映射
- 工程文档：`README.md`、`CONTRIBUTING.md`、`docs/ARCHITECTURE.md`、`docs/ROADMAP.md`、`AGENTS.md`、`.editorconfig`
- `package.blood` 增加 `toolchain` 固定 Blood 版本
- `LICENSE`：MIT + NO ANTHROPIC License（MITNA-1.0，SPDX `LicenseRef-MITNA-1.0`），README 增加许可说明与限制概述

### Changed

- 拆分单体 `main.blood` 为 `config` / `palette` / `ink` / `render` / `input` / `view` / `overlay` / `app` / `main`，所有状态迁移集中到纯函数 `App.handle`
- 画布抽样改为对整份文档取统一最小步长（`InkDoc.choose_stride`），保证每帧不超过 250 段；移除了“只画最后 230 笔”的截断逻辑
- 橡皮擦、工具判断、笔宽计算统一走 `InkDoc` 方法；`InkDoc.undo` 改用 `stroke_count()`
- 反向时间戳（当前点时间早于上一点）按 0 间隔处理，避免无符号下溢

### Fixed

- 修复长文档在极端点数下仍可能超出画布 256 段上限的问题（步长上限 512 改为按预算求最小步长）

## [0.1.0] - 2026-12-24

### Added

- 首个公开原型：Windows 全屏透明 `OverlayHud` 覆盖层，默认穿透
- 全局热键 `Ctrl+Shift+D` 切换书写/穿透（保留墨迹），`Ctrl+Shift+E` 切换橡皮
- 画笔、橡皮擦、撤销、清空、6 种颜色，顶部工具栏与窗口内快捷键
- 速度模拟笔宽（快细慢粗）
