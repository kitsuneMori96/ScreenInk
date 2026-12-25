# Changelog

本项目遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，版本号遵循 [语义化版本](https://semver.org/lang/zh-CN/)。0.x 阶段不保证兼容性，但每次可见变化都会记录在这里。

## [Unreleased]

### Added

- `scripts/build.ps1`：一条命令完成 check / test / lint / build，自动定位 Blood、Clang 并导入 MSVC 环境；首次运行时自动拉取依赖包
- 纯逻辑单元测试 21 个：笔宽曲线、最小移动距离与反向时间戳、橡皮、撤销、清空、颜色切换、采样步长与帧预算、状态迁移、调色板映射
- 工程文档：`README.md`、`CONTRIBUTING.md`、`docs/ARCHITECTURE.md`、`docs/ROADMAP.md`、`AGENTS.md`、`.editorconfig`
- `package.blood` 增加 `toolchain` 固定 Blood 版本
- `LICENSE`：MIT + NO ANTHROPIC License（MITNA-1.0，SPDX `LicenseRef-MITNA-1.0`），README 增加许可说明与限制概述
- 真实数位板压感：`win/pen_win.c` 通过根包 FFI 子类化覆盖层窗口，拦截 `WM_POINTER` 读取笔压并合成 `ui` 消费的鼠标消息；`pen.blood` 归一化压力（0..1024 → 0.0..=1.0）
- 触摸输入被垫片吞掉，手指/手掌不再误画；笔悬停、笔尾橡皮与侧键不落墨
- 新增 `pen_tests.blood`，并补充压力笔宽映射、压力优先于速度、回退速度与压力经 `Msg` 传递的测试（共 27 个纯逻辑单测）
- 分页规划测试：空/小文档单页、新笔画溢出新页、单笔超页抽样、超大笔前后笔画独立页、短笔画多页不超预算（共 29 个纯逻辑单测）
- 应用图标：本地 Qwen-Image 生成石墨底 + 珊瑚红 S 形墨迹 + 白色笔尖图标，输出多尺寸 `assets/screenink.ico`；`scripts/build.ps1` 构建后把图标写入 exe 资源（ID 101），`win/icon_win.c` 在运行期给覆盖层窗口设置大/小图标（`icon.blood`）
- 按窗口/标签页记忆批注：`win/page_win.c` + `page.blood` 用前台 HWND 与标题哈希作为页面 key；`main.blood` 每 120ms 轮询并通过 `Msg.Context` 交给 `App.switch_page`，切页自动显隐对应墨迹，最多保留 24 个非活动页（LRU，空页不保存）；工具/颜色/笔宽保持全局
- 新增分页上下文单测：切页/回切、工具与颜色跨页保持、撤销/清空只影响当前页、LRU 淘汰（共 33 个纯逻辑单测）
- OneNote 风格顶部居中胶囊 HUD：深色石墨底 + 珊瑚红强调，图标化按钮（画笔/橡皮选中态、细/中/粗三档笔宽、6 色圆点选中圈、撤销/重做/清空、一键回穿透），无文字标签但 `describe` 提供无障碍名称与快捷键；窄胶囊避开底部字幕/备注
- 按页撤销/重做历史（上限 64 步）：`History` 拥有被移走的笔画，清空、橡皮擦除、落笔都可撤销/重做；`PageInk` 切页时连同历史一起保存；新增 `Msg.Redo`、`Msg.Size`、`Msg.SizeSmaller`、`Msg.SizeLarger` 与 `Ctrl+Y`、`[`/`]` 快捷键
- 三档笔宽（细 1.3–4.6 / 中 2.2–8.4 / 粗 3.4–13.5 逻辑像素，默认细）：压感线性映射到当前档位范围，鼠标速度回退按档位缩放；选择档位或颜色都会切回画笔
- 笔迹深色描边：每段先画 `STROKE_OUTLINE_PAD = 1.3` 的深色外描边再画本色，白底 PPT 与深色视频上都清晰；单点笔迹画成圆点
- 新增 HUD/笔宽/历史单测：笔宽档位与映射、重做、清空撤销、橡皮撤销/重做、历史上限、页面快照保留历史、跨页历史恢复（共 41 个纯逻辑单测）
- 书写模式快捷键热键化：`shortcut.blood` + `win/shortcut_win.c` 通过根包 FFI 在覆盖层窗口上直接 `RegisterHotKey`（id 10..23），仅在书写模式注册 `B`/`E`/`C`、`Ctrl+Z`/`Ctrl+Y`、`[`/`]`、`1`–`6`、`Esc`，切回穿透全部注销；覆盖层 `WS_EX_NOACTIVATE` 不抢键盘焦点，书写时单键不再漏给底层应用
- 无重建切换模式：新增 `win/overlay_win.c`（`overlay.blood` 的 `OverlayWin` 服务）在现有覆盖层 HWND 上运行期增删 `WS_EX_LAYERED | WS_EX_TRANSPARENT`，`Alt+Z`/`Esc`/HUD 穿透按钮切换不再销毁/重建窗口，HWND、DComp/D3D12 表面、热键与压感/图标子类保持不变；实测往返约 3–14ms（旧版重建约 0.5s），`perf_probe` 测得进入 6.9–8.6ms、退出 8.9–9.3ms

### Changed

- 拆分单体 `main.blood` 为 `config` / `palette` / `ink` / `render` / `input` / `view` / `overlay` / `app` / `main`，所有状态迁移集中到纯函数 `App.handle`
- 画布改为分页渲染（`InkDoc.plan_pages` + 每页一个全屏 `ui.canvas`）：普通笔画 `stride = 1`，新笔画装不下时新开一页而非抽稀整份文档；移除了“只画最后 230 笔”的截断逻辑。加入描边后每段占 2 条画布线段，页面预算由 250 段调为 120 段（共 240 条 ≤ 256）
- 工具栏改为顶部居中的图标化胶囊 HUD（OneNote 参考），清空/撤销/重做按页并可撤销；笔宽从固定曲线改为三档预设，颜色/笔宽选择都会切回画笔
- 橡皮擦、工具判断、笔宽计算统一走 `InkDoc` 方法；`InkDoc.undo` 改用 `stroke_count()`
- 反向时间戳（当前点时间早于上一点）按 0 间隔处理，避免无符号下溢
- 笔宽改为“有笔压按压力线性映射 `PEN_WIDTH_MIN..=PEN_WIDTH_MAX`，否则按速度模拟”；`InkDoc.pointer_down/pointer_move/extend_pen` 与 `Msg.Down/Move` 增加可选 `pressure` 参数
- 主循环改为窗口只创建一次：首轮挂接全局热键、书写快捷键、点击穿透样式、压感子类与图标，模式切换时就地切换样式与快捷键并 `invalidate` 重绘；`ToggleMode` 不再清零 `hot_handle`，退出时恢复原窗口过程
- `package.blood` 增加根包 FFI 配置（编译 `win/pen_win.c`、`win/icon_win.c`、`win/page_win.c`、`win/shortcut_win.c`、`win/overlay_win.c` 并链接 `user32`）
- 全局热键调整：切换主组合改为 `Alt+Z`（`Ctrl+Alt+D` 保留为备用），橡皮保留 `Ctrl+Shift+E` / `Ctrl+Alt+E`；工具栏标签改为 `Pass-through [Alt+Z]`、`Eraser [E / Ctrl+Alt+E]`，避开 Edge/Chrome 占用的 `Ctrl+Shift+D`

### Fixed

- 修复墨迹增多后整份文档被抽稀成折线的问题：改为按笔画分页渲染，旧笔迹始终保持 `stride = 1` 的原始采样精度
- 修复分页后第一笔/换页时的 `Up` 丢失导致画笔保持绘制状态、后续悬停移动被接到当前笔迹拉出额外斜线的问题：`view.draw` 用固定的全屏 `ink-input` 节点承接 `on_input`，不随页数变化
- 修复合成笔迹出现到物理鼠标光标位置的斜线：`win/pen_win.c` 在笔接触期间吞掉系统补发的无 `MK_LBUTTON` 的 `WM_MOUSEMOVE`
- 修复长文档超出画布 256 段上限的问题：现在由分页保证每页不超过预算（当前 120 段墨迹 × 2 次绘制），仅单笔超过一页时按最小可行步长抽样
- 修复未选工具/颜色时工具栏没有选中反馈、清空无法撤销、没有重做的问题：HUD 提供选中态与置灰反馈，清空/橡皮/落笔进入按页撤销/重做历史
- 修复书写模式快捷键（`B`/`E`/`C`、`Ctrl+Z`、`1`–`6`、`Esc` 等）实际不生效的问题：`OverlayHud` 带 `WS_EX_NOACTIVATE` 永远拿不到键盘焦点，旧的窗口内 `KeyIn.Char` 绑定收不到按键，且 `Ctrl+Z` 误用了 `Mods.ctrl`（Win 键）；改为在书写模式注册系统热键并统一绑定 `KeyIn.Hotkey`，物理 Ctrl 用 `Mods.cmd`，真实按键注入探针全部通过
- 修复直接启动 `screenink.exe` 时弹出控制台窗口并抢走前台焦点、导致页面记忆拿不到底层窗口的问题：`scripts/build.ps1` 在链接后把 PE 子系统从 console（3）改为 Windows GUI（2）
- 修复合成的鼠标事件全部得到相同笔宽的问题：压力样本按 `blood_ui_now_ns()` 时间戳与 `InputEvent.time_ns` 配对（2ms 容差，命中后消费一次），避免旧笔压污染后续真实鼠标事件
- `WM_POINTERUP` 的 `pressure` 字段残留上一帧值，改为仅在 `penMask & PEN_MASK_PRESSURE` 时采信压力，避免抬笔被误判

## [0.1.0] - 2026-12-24

### Added

- 首个公开原型：Windows 全屏透明 `OverlayHud` 覆盖层，默认穿透
- 全局热键 `Ctrl+Shift+D` 切换书写/穿透（保留墨迹），`Ctrl+Shift+E` 切换橡皮
- 画笔、橡皮擦、撤销、清空、6 种颜色，顶部工具栏与窗口内快捷键
- 速度模拟笔宽（快细慢粗）
