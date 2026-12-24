# 架构说明

本文记录 ScreenInk 当前的分层、状态流转、平台事实与扩展点。改动涉及模块边界、状态归属或平台适配时，请同步更新这里。

## 目标与非目标

目标：

- 在任意 Windows 应用之上提供全屏透明批注层，启动即穿透，不干扰底层鼠标操作。
- 领域规则（墨迹、擦除、撤销、采样）是纯函数，可脱离显示环境做单元测试。
- 平台适配层保持薄：Blood 0.0.22 的 `ui`/`ui.app` 是 pre-alpha，未来升级或替换时只动少数文件。

当前非目标：多显示器、持久化/导出、配置文件、插件系统、跨平台（`ui` 包虽跨平台，但热键虚拟键码与覆盖层验证目前只针对 Windows）。

## 模块与依赖

```
             config.blood      palette.blood
              /   |   \              |
             v    v    v             v
        ink.blood  |   overlay.blood  view.blood <── input.blood
             |     |        |            ^
             v     |        |            |
        render.blood          |         app.blood（Msg / App / App.handle）
             |                |            ^
             +----------> view.blood      |
                                           |
                     main.blood（Runner 循环，组合以上所有）
```

- **领域层**：`config.blood`（常量）、`palette.blood`（颜色 id ↔ `ui.Color`）、`ink.blood`（`InkDoc` 与全部墨迹规则）。`ink.blood` 不引用 `Msg`、`ui.WindowHost`、`ui.InputEvent` 或画布。
- **适配层**：`render.blood` 把 `InkDoc` 画到 `ui.canvas.Ctx`；`input.blood` 把 `ui.InputEvent` 变成 `Msg`；`overlay.blood` 描述 `OverlayHud` 窗口并注册全局热键；`view.blood` 投影 `App` 并绑定窗口内快捷键/工具栏。适配层不写领域规则。
- **状态层**：`app.blood` 定义 `Win`、`Msg`、`App`，以及唯一的状态迁移函数 `App.handle`。它是纯函数（除写入传入的 `App` 外无副作用），因此快捷键/工具栏/指针事件的语义都能在 `app_tests.blood` 里固定下来。
- **组合根**：`main.blood` 是唯一接触 `ui.app.Runner` 的地方，负责主线程序列、窗口重建、热键重注册和绘制/消息分发。

文件都使用 `namespace screenink`。Blood 允许同包同命名空间的兄弟文件用短名互相调用（包括 `priv` 自由函数），因此不引入子包；当某个模块膨胀到 3 个以上同前缀文件或需要独立复用时再考虑折叠目录或拆包。

## 状态模型

### InkDoc（`ink.blood`）

- `strokes: Vec<Stroke>`：已提交和正在绘制的笔迹；每笔含调色板 id（`u8`）和点序列 `Vec<Ink>`，每个点记录 `x`、`y`、`w`（逻辑像素下的笔宽）。
- `tool`、`ink`：当前工具与颜色。`select_color` 会把工具切回画笔。
- `drawing`、`last_x/last_y/last_t`：当前指针手势状态。
- 不变量：
  - `pointer_down` 在画笔模式下总是压入一条新笔迹（即使后续没有移动，也会留下一个点；单点笔迹不渲染线段）。
  - `pointer_move` 仅在 `drawing` 为真时生效；运笔距离小于 `POINT_MIN_DISTANCE` 忽略；时间差为 0 或反向时速度按 0 处理。
  - `undo` 删除最新一条笔迹并结束手势；空文档上是 no-op。
  - `erase_at` 删除任何含“距指针不超过 `ERASER_RADIUS` 的已记录点”的笔迹，按整笔删除，不分裂线段。
  - `choose_stride` 返回使全文档线段数不超过 `FRAME_SEGMENT_BUDGET` 的最小步长。

### App（`app.blood`）

- `doc: InkDoc`：文档。
- `interactive: bool`：期望模式。`true` = 书写（覆盖层捕获输入，显示工具栏）；`false` = 穿透（`ignores_mouse = true`）。
- `hot_handle: u64`：已注册全局热键的窗口句柄；`0` 表示尚未注册。切换模式时清零以触发重注册。
- `applied: bool`：当前已打开窗口创建时使用的模式。主循环用它判断是否需要重建窗口。
- `App.new()` 启动为穿透模式、空文档、画笔、红色。

### 消息流

```
指针事件 → canvas_reply(InputEvent) ─┐
窗口内按键 ─────────────────────────┼→ Msg → App.handle(mut App, Msg) → App
全局热键（KeyIn.Hotkey）────────────┤                                   │
工具栏按钮 ──────────────────────────┘                                   v
                                                      view.draw(App) ── render.paint_doc(InkDoc)
```

`Msg` 变体：`ToggleMode`、`Clear`、`Undo`、`Pen`、`Eraser`、`Color { ink }`、`Down { x, y, t }`、`Move { x, y, t }`、`Up`。除 `ToggleMode`、`Undo`、`Clear` 带来的手势终止外，没有隐藏的状态修改路径。

## 主循环与模式切换

`main.blood` 使用 `ui.app.Runner` 手动驱动多轮循环（`ui.app.run` 的简化签名无法表达自定义 `WindowSpec` 与重建逻辑）：

1. 每轮先看是否满足重建条件：`opened && app.applied != app.interactive`。满足则清空窗口声明并 `reconcile_windows()`，把 `applied` 更新为目标模式、`hot_handle` 清零，进入下一轮重建。
2. 否则声明 `OverlayHud` 窗口（标题 `WINDOW_TITLE`，尺寸 `SCREEN_W × SCREEN_H`，`origin = (0, 0)`，`ignores_mouse = !interactive`）并 `reconcile_windows()`。
3. 取窗口句柄；若句柄非 0 且与 `app.hot_handle` 不同（首轮或重建后），调用 `register_hotkeys(h)` 并记录。
4. 首轮确认窗口打开成功（失败返回 2），记录 `app.applied`。
5. `begin_pre_shell` 后循环消费 pump：`.Draw` 调用 `view.draw`，`.On` 调用 `App.handle`，`.Done` 推进路由/退出检查。

为什么切模式要重建窗口：`ui` 0.0.22 的 `ignores_mouse` 是 `OverlayHud` 开窗时的属性，没有运行时切换接口。实测重建前后窗口句柄会变化，但 `App` 与 `InkDoc` 都留在进程内，墨迹不丢。这是当前已知折中，改进方向见路线图。

## 渲染与帧预算

- `ui.canvas` 每个 `Ctx` 最多 256 条线段（`CTX_STROKES`），超出部分被丢弃。
- `FRAME_SEGMENT_BUDGET = 250`，留 6 条余量。
- `sampled_segment_count(n, stride) = (n - 2) / stride + 1`（`n >= 2`，`stride >= 1`），对应采样下标 `0, stride, 2*stride, ...` 加上必然包含的末点 `n-1`。
- `paint_stroke` 按采样下标逐段调用 `c.line(...)`，线宽取两端点 `w` 的平均值，圆头端帽。
- 代价：当步长大于 1 时，长笔迹会出现可见折线感；平滑贝塞尔与“预算内重采样”列入路线图。

## 输入与笔宽

- `canvas_reply` 只把左键 `Down`、`Move`、`Up`/`Cancel` 转成消息，其余输入 `Pass`。
- `ui.InputEvent` 没有压力或设备类型字段。当前 `Ink.w` 由 `width_for_speed(speed)` 填充：`speed = 距离(px) / 时间(ms)`，宽 = `clamp(PEN_WIDTH_BASE - speed * PEN_SPEED_FALLOFF, PEN_WIDTH_MIN, PEN_WIDTH_MAX)`。
- `Ink.w` 从一开始就按“每点笔宽”存储（不是速度值），渲染只消费 `w`。接入真实压感时只需改变 `extend_pen` 中 `w` 的来源，模型、渲染和测试的其余部分不需要动。

## 平台适配事实（Blood 0.0.22，Windows 实测）

- **OverlayHud 窗口样式**：书写模式实测 `ex = 0x08200088`（`WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP`）；穿透模式实测 `ex = 0x082800A8`，额外带 `WS_EX_LAYERED (0x80000)` 与 `WS_EX_TRANSPARENT (0x20)`。`WindowFromPoint` 在穿透模式下命中底层窗口，书写模式下命中覆盖层。
- **透明性**：非 DComp/HWND 模式会清成不透明深色；OverlayHud+DComp 路径以 alpha=0 清屏，穿透模式下底层画面正常可见。（书写模式下存在轻微泛白面纱，见路线图。）
- **全局热键**：`ui.WindowHost.register_hotkey(hwnd, id, key_code, mods)` 在 Windows 上转调 `RegisterHotKey`，`mods` 位来自 `ui.engine.mac_mod_bits(ui.Mods { ... })`（`cmd`→Ctrl、`shift`→Shift、`opt`→Alt、`ctrl`→Win，名字沿用 macOS 习惯，容易误读）。事件以 `EV_HOTKEY` 进入窗口，表现为 `KeyIn.Hotkey { id }`，在 `view.bind_keys` 中用空 `Mods` 绑定。`id = 3, VK 0x45`（`Ctrl+Shift+E`）注册成功；`id = 2, VK 0x43`（`Ctrl+Shift+C`）返回 0（被占用）。
- **输入事件**：`ui.InputEvent` 提供 `kind`、`x`、`y`、`rect`、`mods`、`time_ns`；`Down` 只区分左/右/中键，没有压力、倾斜、设备类型或笔按键。
- **窗口内按键**：`KeyIn.Char { ch }` 使用小写码点，`Ctrl+Z` 表示为 `ch = 122` 加 `Mods { ctrl: true }`。

## 扩展点

### 接入真实数位板压感（P0）

两条路线，二选一或组合：

1. **自建 Win32 指针消息通道**：用 Blood FFI 声明 `GetPointerInfo`/`GetPointerType` 等，在覆盖层窗口过程里处理 `WM_POINTERDOWN/UPDATE/UP`，把 `pressure`（0..1024，归一化到 `PEN_WIDTH_MIN..=PEN_WIDTH_MAX`）和 `pointerType` 送进 `Msg` 或独立驱动。注意 `ui` 的 `Runner` 拥有窗口过程，外包一层需要 `ui` 暴露子类化钩子或改用独立窗口。
2. **扩展/替换 `ui` 包**：在 `shell_win.c` / `ui_host_abi.h` 增加压力字段并让 `InputEvent` 透传。包源码在 `.blood/pkgs/` 缓存中可按文档修改验证，但升级依赖会被覆盖；长期方案是 vendor 或在 `package.blood` 指向 fork 的 `.Git` 依赖。

无论哪条路线，领域侧只需要让 `extend_pen` 用真实压力（或压力+速度混合）计算 `w`，并保留速度回退给鼠标输入。

### 改进模式切换（P1）

当前重建窗口的做法源于 `ignores_mouse` 只能在开窗时设置。可选方向：升级 `ui` 后使用运行时切换接口；或通过 FFI 调用 `SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ...)` 动态增删 `WS_EX_TRANSPARENT`（需确认与 `ui` 内部窗口状态不冲突）。改动集中在 `main.blood` 的循环与 `overlay.blood`。

### 新增工具或快捷键

- 新工具：`Tool` 加变体 → `Msg`/`handle` 分支 → `InkDoc` 操作与单测 → `render`（如需新笔型）→ `view.bind_keys`/工具栏 → README 快捷键表。
- 新快捷键：全局热键在 `config.blood` 加 `HOTKEY_*` 与 `VK_*`，在 `overlay.register_hotkeys` 注册并在 `view.bind_keys` 绑定；窗口内按键只改 `view.bind_keys`。纯逻辑部分用 `app_tests.blood` 固定。

## 决策记录

- **2026-12-24 采用 OverlayHud 覆盖层**：相比标准窗口 + 截图背景，真透明由 DComp 直接合成，点击穿透由 `WS_EX_TRANSPARENT` 完成，无需截屏。代价是 `ignores_mouse` 开窗后不可变，需要重建窗口切换模式。
- **2026-12-24 同一命名空间多文件而非拆多包**：兄弟文件共享 `priv` 可见性，没有额外 manifest 与授权摩擦；等模块需要独立版本或复用时再升级为子包。
- **2026-12-24 纯领域 + 薄适配**：所有状态迁移经 `App.handle`，单测不需要窗口宿主；平台行为靠实机验证并记录在本文。
- **2026-12-24 笔宽字段前置**：`Ink.w` 按每点笔宽存储，压感接入时只替换填充源。
- **2026-12-24 调色板以 id 存储**：`Stroke.ink` 是 `u8`，`ui.Color` 只出现在渲染/视图/测试边界；界面按钮与测试统一引用 `INK_*` 常量。
- **2026-12-24 全局笔迹预算**：`choose_stride` 对整份文档取统一最小步长，取代“只画最后 230 笔”的截断策略，保证任何情况下都不超出画布 256 段上限。
