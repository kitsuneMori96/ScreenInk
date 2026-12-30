# 架构说明

`OverlayWin.claim` 在托盘线程启动前创建会话内命名互斥量 `Local\ScreenInk.Overlay`，退出时在注销热键后、托盘退出提示前关闭句柄。主循环先释放书写快捷键再切穿透；进入书写前检查样式切换结果、窗口可见性和最小化状态。书写期间每轮复查，异常时通过幂等的 `ExitDrawing` 回穿透；若无法恢复穿透则退出。书写期间页面轮询也负责唤醒热键补注册。关闭应用后可运行 `pwsh -File tests/hotkeys.ps1` 做交互桌面回归。

本文记录 ScreenInk 当前的分层、状态流转、平台事实与扩展点。改动涉及模块边界、状态归属或平台适配时，请同步更新这里。

启动时通过 `OverlayWin.metric` 在感知 DPI 的线程上下文读取主屏物理尺寸和系统 DPI，按 96 DPI 换算逻辑尺寸，底部减去一个逻辑像素以避免 Explorer 全屏判定。窗口、画布、输入、工具栏与提示共用该尺寸。Surface Go 实测 1800×1200、150% 对应物理窗口 1800×1199。

## 目标与非目标

目标：

- 在任意 Windows 应用之上提供全屏透明批注层，启动即穿透，不干扰底层鼠标操作。
- 领域规则（墨迹、擦除、撤销、采样）是纯函数，可脱离显示环境做单元测试。
- 平台适配层保持薄：Blood 0.0.25 的 `ui`/`ui.app` 是 pre-alpha，未来升级或替换时只动少数文件。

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
- **适配层**：`render.blood` 按 `InkPage` 把 `InkDoc` 画到 `ui.canvas.Ctx`（应用世界→屏幕平移偏移，用 Catmull-Rom 切线的二次贝塞尔平滑笔迹）；`input.blood` 把鼠标 `ui.InputEvent` 变成 `Msg`（`None` 压力、无侧键），并把 `pen.blood` 的无损笔事件队列逐条翻成同样的 `Msg` 流（每样本自带压力与侧键标志）；`overlay.blood` 描述 `OverlayHud` 窗口、运行期切换点击穿透并注册全局热键；`win/overlay_win.c` 是它的 FFI 垫片（对现有 HWND 增删 `WS_EX_LAYERED | WS_EX_TRANSPARENT`）；`shortcut.blood` 在书写模式把快捷键注册成系统热键、穿透时释放；`view.blood` 投影 `App`（每页一个全屏 canvas + 固定输入层）并绑定快捷键/HUD。`pen.blood` + `win/pen_win.c` 是 Win32 笔输入垫片：子类化覆盖层窗口、把笔 `WM_POINTER`（含 `GetPointerPenInfoHistory` 合并历史与侧键）按样本写入 512 项无损事件队列（逻辑坐标、QPC 时间戳、原始压力、侧键标志），通过 `ui_win_post_wake` 唤醒主循环；落在 HUD 胶囊内的笔接触/悬停仍转发为鼠标消息给 `ui`。`icon.blood` + `win/icon_win.c` 把 exe 内嵌图标资源挂到覆盖层窗口；`tray.blood` + `win/tray_win.c` 管理系统托盘图标、启动/退出提示、左键切换与右键菜单，并用命令队列 + `ui_win_post_wake` 把托盘操作交回主循环；`page.blood` + `win/page_win.c` 读取前台窗口/标题并哈希成页面 key；`shortcut.blood` + `win/shortcut_win.c` 在覆盖层窗口上注册/注销书写模式快捷键热键；`timing.blood` + `win/timing_win.c` 记录全局模式热键到首个接触的延迟，向 `%LOCALAPPDATA%\ScreenInk\input-timing.log` 追加 UTF-16LE 记录。适配层不写领域规则。
- **状态层**：`app.blood` 定义 `Win`、`Msg`、`App`，以及唯一的状态迁移函数 `App.handle`。它是纯函数（除写入传入的 `App` 外无副作用），因此快捷键/HUD/指针事件的语义都能在 `app_tests.blood` 里固定下来。
- **组合根**：`main.blood` 是唯一接触 `ui.app.Runner` 的地方，负责主线程序列、模式就地切换（点击穿透样式/书写快捷键/托盘状态）、首次热键与垫片/托盘挂接、托盘命令消费和绘制/消息分发。

文件都使用 `namespace screenink`。Blood 允许同包同命名空间的兄弟文件用短名互相调用（包括 `priv` 自由函数），因此不引入子包；当某个模块膨胀到 3 个以上同前缀文件或需要独立复用时再考虑折叠目录或拆包。

## 状态模型

### InkDoc（`ink.blood`）

- `strokes: Vec<Stroke>`：已提交和正在绘制的笔迹；每笔含调色板 id（`u8`）和点序列 `Vec<Ink>`，每个点记录世界坐标 `x`、`y` 与 `w`（逻辑像素下的笔宽）；屏幕位置 = 世界坐标 + `(pan_x, pan_y)`。
- `tool`、`ink`、`size`：当前工具、颜色与笔宽档位（`PenSize { Thin, Medium, Thick }`，默认 `.Thin`）。`select_color`、`set_size` 都会把工具切回画笔（OneNote 式“选中的笔”语义）；三者都是全局笔刷，不随页面保存。
- `pen_eraser`：笔侧键临时橡皮开关；`tool()` 返回有效工具（按住时覆盖为 `.Eraser`，不改 `tool` 选择），`set_pen_eraser` 变化时结束当前手势。
- `pan_x/pan_y`、`panning`、`pan_last_x/pan_last_y`：画布平移偏移与手势锚点；`pan_begin`/`pan_to` 按指针屏幕位移累加，`pointer_down`/`pointer_move` 把屏幕坐标减去 pan 转成世界坐标，渲染再加回 pan。
- `pressure`、`has_pressure`：上一采样点用于 EMA 平滑的压力状态；新的笔迹/无压力样本从自身重新开始。
- `undo`、`redo`：页面级历史栈（`Vec<History>`），上限 `UNDO_LIMIT = 64`；`History` 拥有被它移走的笔画（撤销一笔/重做一笔、橡皮移走的笔画及原下标、清空前的全部笔画），撤销/重做只移动所有权，不复制点样本。
- `drawing`、`last_x/last_y/last_t`：当前指针手势状态。
- `PageInk { strokes, undo, redo, pan_x, pan_y }`：一页的完整墨迹快照（笔迹、历史与视口平移），`take_page`/`put_page` 用于切页；`has_content` 在笔迹、历史栈非空或平移非零时为真（因此清空/撤销后的页仍保留可重做历史，仅平移过的空白页也会被记住）。全局笔刷不进入快照。
- 不变量：
  - `pointer_down` 在画笔模式下总是压入一条新笔迹（即使后续没有移动，也会留下一个点；渲染为圆点）并记录一步 `.Stroke` 撤销；起点笔宽：有压力时为 `width_for_pressure(size, smooth_pressure(p, p))`，否则为 `pen_width_base(size)`。
  - `pointer_move` 仅在 `drawing` 为真时生效；运笔距离小于 `POINT_MIN_DISTANCE = 0.8` 时忽略位移，但若携带压力仍会推进 `smooth_pressure` 并更新当前笔迹最新点的笔宽（笔尖停在原地加压或快速点按也能看到压感变化）；时间差为 0 或反向时速度按 0 处理。
  - 笔宽来源：点的 `pressure` 为 `Some(p)` 时先经 `smooth_pressure(prev, p)`（EMA 权重 `PEN_PRESSURE_SMOOTHING = 0.6`），再用 `width_for_pressure(size, smoothed)` 映射：`pressure_curve(p)` 把 `p` clamp 到 `0..=1`、减去死区 `PEN_PRESSURE_DEADZONE = 0.012` 后归一化并取 `pow(u, PEN_PRESSURE_GAMMA = 0.75)`，最后线性映射到当前档位的 `pen_width_bounds(size)`；为 `None`（鼠标、无压感设备、悬停/抬笔）时回退 `width_for_speed(size, speed)` 并清掉 `has_pressure`。压力随每个笔事件样本直接进入 `Msg`，不再按时间戳与 `ui.InputEvent` 配对。
  - `undo`/`redo` 依次回放历史（笔迹、橡皮、清空），并结束手势；空栈/空文档上是 no-op。新的落笔或橡皮步骤会清空 redo 栈。
  - `clear` 只在有笔画时把全部笔画作为一步 `.Clear` 推入撤销栈；清空后的 `undo` 一次恢复全部并可用 `redo` 再次清空。
  - `erase_at` 删除任何含“距指针不超过 `ERASER_RADIUS` 的已记录点”的笔迹，按整笔删除，不分裂线段；每擦掉一批记录一步 `.Erase`（带原下标，撤销时按原顺序插回）。
  - 分页：`plan_pages` 按笔画顺序生成连续区间 `InkPage { start, end, stride }`，每页最多 120 段，整帧最多 1984 段，笔画不跨页。

### App（`app.blood`）

- `doc: InkDoc`：当前页面的墨迹文档（OneNote 式页面绑定：只保存/显示当前页面，含该页的平移偏移）。`Msg.Down/Move` 携带 `pen: PenMods { eraser, pan }`：`App.handle` 先同步 `set_pen_eraser(pen.eraser)`，若 `pen.pan` 则走 `pan_begin/pan_to`，否则按当前有效工具走落笔/擦除；`Up` 结束两种手势。
- `interactive: bool`：期望模式。`true` = 书写（覆盖层捕获输入，显示 HUD）；`false` = 穿透（运行期在现有 HWND 上加 `WS_EX_LAYERED | WS_EX_TRANSPARENT`）。
- `hot_handle: u64`：已注册全局热键的窗口句柄；`0` 表示尚未挂接。覆盖层窗口只创建一次并保持到进程退出，所以模式切换不再清零它。
- `applied: bool`：当前已应用到覆盖层窗口的交互模式。主循环用它判断是否需要切换点击穿透样式与书写快捷键。
- `page: u64`：当前 `doc` 所属页面的 key；`0` 表示尚未拿到上下文。`pages: Vec<SavedPage>` 按“离开时间从旧到新”保存最多 `BOARD_LIMIT = 24` 个非活动页的 `PageInk`（笔迹 + 撤销/重做历史；空页不保存，复用或新增会去重并淘汰最旧页）。
- 页面切换规则（`App.switch_page`）：`Msg.Context { id }` 与当前页相同或 `0` 时忽略；离开时结束手势、把有内容的 `PageInk` 存入 `pages`、按 `BOARD_LIMIT` 裁剪；进入时从 `pages` 取出目标页状态（没有则为空页）。工具、颜色与笔宽是全局笔刷，保留在 `InkDoc` 上，不随页面保存。
- `App.new()` 启动为穿透模式、空文档、画笔、细笔宽、红色。

### 消息流

```
鼠标事件 → canvas_reply(InputEvent) ─┐
笔事件队列（每帧 drain）→ pen_event_msg ┼→ Msg → App.handle(mut App, Msg) → App
全局热键（KeyIn.Hotkey）──────────────┤                                   │
书写模式快捷键（KeyIn.Hotkey）────────┤                                   v
HUD 按钮（鼠标或笔点按转发）───────────┤              view.draw(App) ── render.paint_page(InkDoc, InkPage)
托盘命令（左键切换/菜单切换/退出）─────┘  （退出直接请求主循环结束，不经过 App.handle）
```

`Msg` 变体：`ToggleMode`、`Clear`、`Undo`、`Redo`、`Pen`、`Eraser`、`Color { ink }`、`Size { size }`、`SizeSmaller`、`SizeLarger`、`Down { x, y, t, pressure, pen }`、`Move { x, y, t, pressure, pen }`、`Up`、`Context { id }`、`PageTick`，其中 `pressure: Option<f32>` 是归一化笔压（`0.0..=1.0`），`pen: PenMods` 是该事件匹配到的笔侧键状态（`eraser` / `pan`），`PenSize` 是 `Thin/Medium/Thick`。`PageTick` 是 shell 定时器发给主循环的轮询节拍，由 `main.blood` 解析成 `Context`，`App.handle` 里忽略；`Context` 才是切换当前页面的纯状态迁移。`SizeSmaller`/`SizeLarger` 在 `App.handle` 里用 `pen_size_smaller/larger` 计算下一档并调用 `set_size`（同时切回画笔）。除 `ToggleMode`、撤销/重做/清空与侧键切换带来的手势终止外，没有隐藏的状态修改路径。

## 主循环与模式切换

草稿纸的 `Alt+X` 独立于其他全局热键：Windows 前台窗口事件在覆盖层线程触发重新注册，前台进程是 `OneCommander.exe` 时注销。启动时同步一次；该键不参与周期重试。处理已排队的热键消息时再次检查前台，避免切入 OneCommander 后误切换草稿纸。

`main.blood` 使用 `ui.app.Runner` 手动驱动多轮循环（`ui.app.run` 的简化签名无法表达自定义 `WindowSpec` 与运行期模式切换）：

1. 每轮声明 `OverlayHud` 窗口并 `reconcile_windows()`。处理完托盘、注册与笔事件后，`App.needs_page_watch()` 在书写中或任一页有笔迹时启用 120ms 页面轮询。空白穿透仅在全局热键缺位时保留 1s 重试唤醒，复用 `PageTick` 但跳过前台查询；进入书写时主动同步页面。撤销记录本身无需轮询。
2. 取窗口宿主令牌 `h`（`TrayWin` 与 `PenWin`/`IconWin`/`ShortcutWin`/`OverlayWin` 一并 `provide`），先 drain 托盘命令队列：`TRAY_EVENT_TOGGLE` 走 `App.handle(.ToggleMode)`，`TRAY_EVENT_QUIT` 置 `tray_quit` 并跳出外层循环（`defer` 顺序 LIFO：最后声明的释放热键 defer 最先执行 `clear_drawing_shortcuts()` + `unregister_hotkeys(app.hot_handle)`，之后 `detach_pen()` 恢复原窗口过程、`TrayWin.detach(failed)` 移除图标并开始退出提示、`r.close()` 关闭宿主）。首轮（`h != 0` 且 `h != app.hot_handle`）调用 `register_hotkeys(h, HOTKEY_MASK_NONE)` 与 `register_drawing_shortcuts(h, SHORTCUT_MASK_NONE)`（当前为穿透模式则直接 `clear_drawing_shortcuts()`）取回注册掩码，再 `apply_overlay_mode(h, app.interactive)`、`attach_pen(h)`、`sync_pen_hud_hit(app.interactive)`、`attach_icon(h)`、`attach_tray(app.interactive, hot_mask)`，用 `current_page_id(h)` 采样一次当前页面并送入 `App.handle(.Context { id })`，记录 `app.hot_handle = h`、`app.applied = app.interactive` 与 `last_hot_retry = r.now_ns()`。`apply_overlay_mode` 对穿透模式加、对书写模式清 `WS_EX_LAYERED | WS_EX_TRANSPARENT`；`register_drawing_shortcuts` 在书写模式按位补注册单键快捷键、穿透模式 `clear_drawing_shortcuts()` 清空；`attach_pen` 把压感垫片子类化到窗口；`sync_pen_hud_hit` 把 `view.hud_bounds()`（胶囊 + `HUD_HIT_MARGIN`）下发给垫片，穿透模式传零矩形关闭转发；`attach_icon` 从本模块 exe 的资源 ID 101 加载图标并 `WM_SETICON` 到该窗口；`attach_tray` 通知控制线程更新提示。
3. 之后每轮若窗口仍在且 `app.applied != app.interactive`（`Alt+Z`、`Esc`、HUD 穿透按钮或托盘左键/菜单触发 `ToggleMode` 后），就地调用 `apply_overlay_mode(h, app.interactive)`、书写模式 `register_drawing_shortcuts(h, SHORTCUT_MASK_NONE)` / 穿透模式 `clear_drawing_shortcuts()`、`sync_pen_hud_hit(app.interactive)` 与 `sync_tray_state(app.interactive)`，重置 `last_hot_retry`，更新 `app.applied`，再 `r.invalidate(Win {})` 重绘 HUD；不销毁、不重建窗口，HWND、DComposition/D3D12 表面、已注册全局热键和压感/图标子类保持不变。
4. 每轮外层在模式切换之后检查热键掩码：全局掩码缺位（`hot_mask != HOTKEY_MASK_ALL`）或书写模式快捷键缺位（`interactive` 且 `sc_mask != SHORTCUT_MASK_ALL`）时，按 `HOTKEY_RETRY_NS = 1s` 节流只用当前掩码重试缺失位（`register_hotkeys(h, hot_mask)` / `register_drawing_shortcuts(h, sc_mask)`），不打扰已成功的组合；因此旧实例退出提示占用或其它应用临时占用释放后约 1s 内自动恢复。
5. 首轮确认窗口打开成功（失败返回 2）。
6. `begin_pre_shell` 后循环消费 pump：`.Draw` 调用 `view.draw`，`.On` 调用 `App.handle`（`.PageTick` 先查询 `current_page_id(app.hot_handle)` 再转成 `.Context`），`App.page` 发生变化时调用 `r.invalidate(Win {})` 让覆盖层就地重绘（不重建窗口），`.Done` 推进路由/退出检查（模式切换在下一次外层循环开头生效）。
7. 每轮外层循环开头 drain 笔事件队列：`pen_event_count()` 取当前批长度，对 `0..n` 逐个 `pen_event_msg` 调 `App.handle`，再 `consume_pen_events(n)` 并 `r.invalidate(Win {})` 一次（整批只重绘一帧）。垫片在入队时调用 `ui_win_post_wake(host)`，使 `Runner` 的阻塞轮询立即返回 0 个窗口事件并回到外层循环，因此笔样本的延迟至多一帧，不依赖系统鼠标消息。托盘命令同样通过 `ui_win_post_wake(host)` 唤醒阻塞轮询并回到外层循环消费。

为什么切模式不再重建窗口：`ui` 0.0.22 的 `ignores_mouse` 仍是开窗属性，但它的 shell 只是在开窗时按该标志加 `WS_EX_LAYERED | WS_EX_TRANSPARENT`，并在 `WM_NCHITTEST` 里对 `s->ignores_mouse` 返回 `HTTRANSPARENT`。ScreenInk 始终以交互规格开窗（内部 `s->ignores_mouse = false`），再通过根包 FFI 垫片 `win/overlay_win.c` 对同一个 HWND 增删这两个扩展样式；系统在 `WS_EX_TRANSPARENT` 置位时跳过该窗口的命中测试，回到书写时清掉样式即可。这样既不用等 `ui` 提供运行时接口，也保留了 GPU 资源和句柄；代价是依赖 `ui` 的私有 C 符号 `ui_win_hwnd_for_host`（与压感/快捷键垫片相同）。

## 草稿纸分块渲染

`viewport.blood` 按世界坐标把连续线段范围登记到 256 逻辑像素的稀疏网格，保留笔画顺序，覆盖笔宽和抗锯齿边界。视口只查询相交格。橡皮空扫可通过网格排除，命中后仍遍历文档；删除、页面恢复、撤销和重做会重建索引并递增 epoch，清空直接丢弃索引。屏幕批注也维护索引用于擦除。

`tiles.blood` 在 Draw 阶段通过 `TileWin` 查询 `win/ink_tiles.c`，缓存键包含宿主、分辨率、epoch、格编号和修订号。每块保留已确定曲线的像素及控制点状态，最后一点和端帽画入临时缓冲。曲线用相邻中点连接，急转折保留折点，宽度沿线段插值。上传使用 Blood Win32 的 `blood_ui_image`，每次上传会同步 GPU。图块左上边界变化时重新裁切上传，右下由纸面裁剪。CPU 像素缓存目标 24 MiB，当帧可见块不淘汰；最多 192 个纹理槽，随宿主销毁。上传失败或容量不足时恢复 Canvas。`scripts/build.ps1 -Task pen` 包含增量与整笔像素一致性、裁切及淘汰回归。

## 屏幕批注和回退路径的分页预算

- `ui.canvas` 每个 `Ctx` 最多 256 条线段（`CTX_STROKES`），超出部分被丢弃。
- `PAGE_SEGMENT_BUDGET = 120`：每段墨迹画两次（先 `ink_outline_color()` 深色描边，再 `ink_color(ink)` 本色，均为圆头端帽，描边宽 `w + 2 * STROKE_OUTLINE_PAD`），所以每页最多 `2 * 120 = 240` 条画布线段，留 16 条余量。单点笔迹算 1 段，画成近零长度圆头线段（圆点），同样描边+本色各一次。
- `sampled_segment_count(n, stride) = (n - 2) / stride + 1`（`n >= 2`，`stride >= 1`），对应采样下标 `0, stride, 2*stride, ...` 加上必然包含的末点 `n-1`。
- Win32 D3D12 的 `MAX_STROKES = 4096` 由所有画布共用。扣除 HUD 预留 128 条和双层绘制开销，`InkDoc.plan_pages` 先从 1984 段中为最新一笔保留单页所需段数，再给可见旧笔各留一段，剩余额度按额外段数需求分配，步长变化或满页时换页。连每笔一段都放不下时只显示最近的笔画；原始数据不变。
- `view.draw` 为每个 `InkPage` 在 `root` 里叠一个全屏 `stack_at("ink-page", i)` + `canvas("ink")`；`paint_page` 应用 `pan_x/pan_y` 偏移后只画该页的笔画段。`paint_stroke` 对相邻采样点用 Catmull-Rom 切线转成一个二次贝塞尔控制点（`c.quad_bezier`，仍是一条画布线段、预算不变），首尾段用端点切线退化；先画该笔全部描边段再画全部本色段（避免圆头端帽把描边盖到相邻本色段上），线宽取两端点 `w` 的平均值。HUD 与输入层不应用 pan，保持在屏幕原位。
- 所有页面之后固定放一个全屏空 `stack("ink-input")` 并在它上面挂 `on_input`：Blood 0.0.25 的 `View.on_input` 挂在“最后关闭的节点”上，页数变化（包括第一笔让 0 页变 1 页）不能改变输入目标节点，否则按下的 `InputGrip` 会失效、首个 `Up` 丢失，`drawing` 一直为真，后续悬停 `Move` 会被接到当前笔迹上拉出斜线。
- 代价：单笔超过 120 段时仍会被抽样，步长 > 1 时该笔会有可见折线感；“单笔拆页/预算内重采样”仍列入路线图（分段贝塞尔平滑已完成）。

## HUD 与视图（`view.blood`）

- `win/cursor_win.h` 在覆盖层子类窗口处理 `WM_SETCURSOR` 和笔悬空，利用 `PenWin.cursor` 同步工具、手势和纸张边界。原生光标按需生成并缓存，退出书写时释放；悬空更新光标无需重绘画布。系统报告 `CURSOR_SUPPRESSED` 时使用光标大小的透明穿透窗口绘制同一图形，位置不变时跳过移动。
- `Paper` 持有独立的会话级 `InkDoc` 和视口，按落笔位置锁定手势，纸内使用局部坐标及 `clip_children`。仅在回退时两层平分扣除网格预留后的帧预算。`Alt+X` 切换纸张。四边和四角在落笔时确定拖动方向，对边固定。草稿只同步手选工具，临时橡皮按输入更新。`A` 同时清空当前页和草稿，两个历史栈顶的清空编号相同时联动撤销和重做。
- `hud-row` 右对齐。`App.panel` 在 Closed、Brush 和 Actions 间切换；画笔、草稿纸和更多入口位置固定，附加按钮向左展开。落笔或切换模式收起，继续处理该次输入。
- `panel_range` 选择当前显示的槽位区间，`hud_bounds` 叠加入口、间隔、内边距和命中余量；模式与面板变化时同步给笔输入垫片。
- HUD 槽位建模：`HUD_SLOT_COUNT = 19`（0 画笔、1 橡皮、2 分隔、3–5 细/中/粗、6 分隔、7–12 六色、13 分隔、14 撤销、15 重做、16 清空、17 分隔、18 回穿透），每槽有固定宽度 `hud_slot_width`、稳定声明 key `hud_slot_key`（与 `hud` 里的按钮 key 一一对应）和提示/无障碍文案 `hud_slot_label`（`Pen [B]`、`Eraser [E / Ctrl+Alt+E]`、`Red [1]`、`Undo [Ctrl+Z]`、`Pass-through [Alt+Z]` 等）；`hud_slot_center_x` 镜像胶囊行布局算出槽位中心 x（供 tooltip 对齐），`view_tests.blood` 固定中心与边缘夹紧几何。
- `hud_slot_center_x` 从当前面板首个槽位开始累加宽度，`hud_tip_x` 将悬停快捷键提示限制在主屏内。
- 控件由 `hud_button` 统一生成：外层是带 `Style` 的固定尺寸 `col(key, box, ...)`，内部放 `canvas_static("paint", ...)` 自绘图标，`on_click(Msg)` 与 `describe(flags, label)` 挂在外层 col 上。原因：`ui` 0.0.25 不给 `Spacer` 节点（`canvas_static_styled` 用的就是它）绘制 `Style.bg`/`hover_bg`/`pressed_bg`，只有容器节点才画按钮表面，所以悬停/按下/选中底色必须由外层 col 承载；也不能把 `canvas_static_styled` 直接当按钮。图标/色点/圆点用 `ui.canvas.Ctx` 自绘：`hud_dot` 用近零长度圆头线段画圆点，`hud_ring` 用 `arc` 画选中圈，撤销/重做画圆弧 + 箭头。
- 样式：`regular_style`（透明底、`hud_hover`/`hud_pressed`）、`selected_style`（`hud_accent_tint*`）、`divider_style`（`hud_divider()`）。工具（画笔/橡皮）与笔宽档位选中时图标/圆点为珊瑚红 `hud_accent()`；颜色圆点选中时外加珊瑚红圈，白色圆点额外加浅色细描边防与石墨底融在一起；撤销/重做/清空在无内容时用 `hud_icon_muted()` 置灰。全部尺寸与颜色在 `config.blood`（`HUD_*`、`HUD_TIP_*`）与 `palette.blood`（`hud_*`、`hud_tip_*`）集中定义。
- 胶囊 `row("hud")` 关闭后在它上面挂 `v.on_input(|move _e| .Take)`：`View.on_input` 附着到“刚关闭的节点”，用 `defer v.end` 会挂到最后一个按钮 `act-pass` 上（错误目标），所以这里整组跑在独立作用域里显式结束并在作用域后调用。它吞掉胶囊间隙/内边距上的 `Down`/`Move`/`Up`，防止落到全屏画布 `on_input` 触发落墨，按钮自身的点击与悬停仍正常（`ui` 先从最内层按钮命中）。HUD 悬停/按下视觉反馈已实测有效。
- 键位：`B`/`E`、`A` 或 `C`、`Ctrl+Z`、`Ctrl+Y`、`[`/`]`（`SizeSmaller`/`SizeLarger`）、`1`–`6`、`Esc`；全局热键不变。由于 `OverlayHud` 不接收键盘焦点，这些键都在书写模式由 `shortcut.register_drawing_shortcuts` 注册为 Win32 热键，`view.bind_keys` 一律用空 `Mods` 的 `KeyIn.Hotkey { id }` 绑定（`WM_HOTKEY` 只携带 id）。

## 输入与笔宽

- 鼠标路径：`canvas_reply` 只把左键 `Down`、`Move`、`Up`/`Cancel` 转成消息，其余输入 `Pass`；鼠标没有压力与侧键，统一携带 `pressure: .None`、`pen: PenMods {}`，笔宽走速度回退。笔迹与平移手势不再经过 `ui` 的鼠标 inbox。
- 笔路径：笔输入来自 `win/pen_win.c` 的结构化无损队列，由 `main.blood` 每轮外层循环 drain，经 `input.pen_event_msg` 变成 `Msg`：
  - 垫片通过 `SetWindowLongPtrW(GWLP_WNDPROC)` 子类化覆盖层窗口（窗口句柄由 `ui_win_hwnd_for_host(host)` 从 `Runner.window_handle` 的宿主令牌解析），拦截 `WM_POINTERDOWN/UPDATE/UP`，其余消息透传给原窗口过程；`WM_NCDESTROY` 时清空状态。逻辑坐标由客户区坐标除以 `pen_ui_scale()`（`GetDpiForWindow` × `blood_ui_ui_scale(host)`，与 `ui.InputEvent` 的坐标空间一致）得到。
  - 对 `PT_PEN`：`POINTER_FLAG_INCONTACT` 且 `penFlags & PEN_FLAG_INVERTED == 0` 视为笔尖接触。不能额外要求 `FIRSTBUTTON`：实测（含合成注入和部分驱动的 barrel 行为）按住侧键时 Windows 会把 `FIRSTBUTTON` 换成 `SECONDBUTTON`；`PT_TOUCH` 已提前过滤。`GetPointerPenInfo` 返回 `penMask & PEN_MASK_PRESSURE` 时才采信压力（原始 `0..=1024`，`UP` 消息压力字段是残留值，不能直接读）。
  - 事件队列：`PenEvent { kind, flags, raw, x, y, t_ns }` 写入 512 项环形队列（满时丢最旧样本），`kind` 为 `PEN_KIND_DOWN/MOVE/UP`；每入队一批后调用 `ui_win_post_wake(host)` 唤醒 `Runner`（`wake_dirty` 合并为一次）。Blood 侧通过标量 FFI `queue_len/kind/time/x/y/pressure/flags/consume` 读取并批量消费；`pen.blood` 把原始压力归一化到 `0.0..=1.0`（负值为 `None`），并解码侧键位到 `PenMods`。每个样本携带自身压力与侧键标志，不再按时间戳与 `InputEvent.time_ns` 匹配，因此不受 `ui` 鼠标 inbox 合并与 2ms 容差限制。
  - 历史回放：每次 `WM_POINTERUPDATE` 调用 `GetPointerPenInfoHistory`（返回最新在前的逆序数组），倒序（旧→新）逐点入队，笔尖手势只回放 `INCONTACT` 且非倒置的样本；历史样本的 QPC `PerformanceCount` 用 `pen_history_time_ns` 换算到 `blood_ui_now_ns()` 的单调纳秒域。若本帧没有可回放的历史点或仍处于零压力待分类态，则补喂当前样本，避免压力上升晚一帧或零压平移阈值延迟。
  - 侧键与临时橡皮：`SECONDBUTTON`（或驱动只上报 `PEN_FLAG_BARREL` / `PEN_FLAG_ERASER` 且没有 `THIRDBUTTON`）置 `PEN_EVENT_ERASER`；侧键状态变化时结束当前笔迹并按新标志重启一笔，保留 `eraser` 标志直到抬笔；`WM_POINTERUP` 只有在擦除侧键曾按住时才补发一条无压 `MOVE` 让 `App` 及时清除临时橡皮（普通点按不产生多余事件/重绘）。
  - `THIRDBUTTON` 上升沿或画布内全程零压接触结束时发送 `ToggleGrab`。`App.grab` 跨抬笔保留，落笔时决定平移或书写，临时橡皮优先。抓手状态不写入画笔偏好。
  - `Motion` 按样本时间估计速度，抬笔后在滑行期间按需注册 16ms 定时器，按实际间隔衰减。
  - `OverlayWin` 在 HKCU\Software\ScreenInk 的 Brush DWORD 保存调色板索引、粗细与手动工具；启动时校验恢复，偏好变更时写入。
  - HUD 转发：`pen_in_hud(lx, ly)` 用 `main.blood` 下发的 `hud_bounds()` 矩形判断。**起始于 HUD 内**的笔接触走 `PEN_G_UI` 状态机，用 `SendMessageW` 同步转发为 `WM_LBUTTONDOWN` / `WM_MOUSEMOVE(MK_LBUTTON)` / `WM_LBUTTONUP`，给 `ui` 的按钮点击与按下态；笔悬停移动只在位于 HUD 内（以及离开 HUD 的第一条）时转发为无按键 `WM_MOUSEMOVE`，让 HUD 悬停反馈工作。笔迹/平移手势从不进入 `ui` inbox，避免移动合并与逐事件探测绘制；笔接触或手势活动期间系统在物理光标处补发的无 `MK_LBUTTON` `WM_MOUSEMOVE` 被垫片吞掉。
  - 对 `PT_TOUCH`：吞掉消息，防止 Win32 把触摸提升为鼠标输入（手掌误触）；其他指针类型透传。
- 鼠标（无压力样本）继续用速度曲线：`width_for_speed(size, speed)`，`speed = 距离(px) / 时间(ms)`，宽 = `clamp(pen_width_base(size) - speed * falloff, lo, hi)`，其中 `falloff = PEN_SPEED_FALLOFF * (base / PEN_WIDTH_MEDIUM_BASE)`。数位板有压力时用 `width_for_pressure(size, smoothed)`，忽略速度。
- 三档笔宽（逻辑像素，默认细）：细 `0.35 / 1.35 / 2.6`、中 `0.6 / 2.3 / 4.6`、粗 `1.0 / 3.8 / 7.8`（`MIN / BASE / MAX`）；选择档位与选择颜色一样切回画笔并全局生效。压力映射不是线性：`pressure_curve` 先去掉 `PEN_PRESSURE_DEADZONE = 0.012` 再取 `gamma = 0.75`（`< 1` 展开常用的中低压力段，让粗细变化更明显），`smooth_pressure` 做权重 `0.6` 的 EMA；笔尖停顿仍按新压力更新当前笔迹最新点宽度。`Ink.w` 按“每点笔宽”存储（不是速度或压力值），渲染只消费 `w` 并加 `STROKE_OUTLINE_PAD = 0.5` 的深色描边。Windows 把硬件 8192 级压力归一化为 `0..=1024` 再交给应用，所以在应用层通过死区、gamma、EMA、历史回放与无损队列提升手感，而不是把 raw 上限改成 8192。

## 首笔延迟日志（`timing.blood` + `win/timing_win.c`）

- `Msg.ToggleModeHotkey { id }` 区分 `Alt+Z` 与备用 `Ctrl+Alt+D`，`App.handle` 仍走 `toggle_mode`；仅当热键把模式从穿透切到书写时 `InputTiming.begin` 记录起点（使用 `ui.WindowHost.now_ns()` 的实时 QPC 纳秒域，与笔事件/鼠标事件时间戳同源）。
- 主循环实际应用点击穿透样式后调用 `timing.applied_at` 记录 `key_apply_us` 终点；第一个 `Msg.Down`（笔队列样本自带时间戳或鼠标事件 `time_ns`）调用 `timing.contact` 得到 `key_down_us = down - key`、`apply_down_us = down - applied`，随后取消等待直到下次热键进入书写。
- 退出书写、取消/未进入书写或非热键触发的模式切换会取消未完成样本；`win/timing_win.c` 以 `FILE_APPEND_DATA` 追加一行，写失败静默忽略，不影响输入。日志只有触发键、输入类型、工具、三段耗时、本地时间和 `uptime_ms`，没有坐标、页面标题或笔迹。

## 平台适配事实（Blood 0.0.25，Windows 实测）

- **OverlayHud 窗口样式**：书写模式实测 `ex = 0x08200088`（`WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP`）；穿透模式实测 `ex = 0x082800A8`，额外带 `WS_EX_LAYERED (0x80000)` 与 `WS_EX_TRANSPARENT (0x20)`。改为运行期切换后两种模式下的 HWND 不变，样式位与旧版重建窗口时完全一致；`WindowFromPoint` 在穿透模式下命中底层窗口，书写模式下命中覆盖层，DComp 呈现与 HUD 重绘在增删 `WS_EX_LAYERED` 后保持正常。
- **透明性**：非 DComp/HWND 模式会清成不透明深色；OverlayHud+DComp 路径以 alpha=0 清屏，穿透模式下底层画面正常可见。（书写模式下存在轻微泛白面纱，见路线图。）
- **全局热键**：`ui.WindowHost.register_hotkey(hwnd, id, key_code, mods)` 在 Windows 上转调 `RegisterHotKey`，`mods` 位来自 `ui.engine.mac_mod_bits(ui.Mods { ... })`（`cmd`→Ctrl、`shift`→Shift、`opt`→Alt、`ctrl`→Win，名字沿用 macOS 习惯，容易误读）。事件以 `EV_HOTKEY` 进入窗口，表现为 `KeyIn.Hotkey { id }`，在 `view.bind_keys` 中用空 `Mods` 绑定。注册的组合：切换 `Alt+Z`（`Mods { opt: true }`，id 1）+ 备用 `Ctrl+Alt+D`（id 5）；橡皮 `Ctrl+Shift+E`（id 3）+ 备用 `Ctrl+Alt+E`（id 6）。任一被占用只影响该组合本身，另一个仍生效（实测本机 `Ctrl+Shift+E` 被占用时 `Ctrl+Alt+E` 正常）；历史上 `id = 2, VK 0x43`（`Ctrl+Shift+C`）注册返回 0（被占用），所以没有全局清空热键。`overlay.register_hotkeys(hwnd, registered)` 按位掩码（`HOTKEY_MASK_TOGGLE/TOGGLE_ALT/ERASER/ERASER_ALT/ALL`）只补未注册位并返回新掩码，`unregister_hotkeys(hwnd)` 释放全部四个组合；主循环对缺失位按 `HOTKEY_RETRY_NS = 1s` 节流重试。退出时主循环的释放 defer 在 `TrayWin.detach(failed)` 之前执行，因此显示退出提示时 `Alt+Z` 就已释放，立即启动的新实例可直接注册成功（实测菜单退出后 0.01–0.02s 释放，旧实例仍存活时新实例即可切换；两个实例并存时旧实例退出后新实例约 1s 节流内接管）。
- **书写模式快捷键（`shortcut.blood` + `win/shortcut_win.c`）**：`OverlayHud` 在 Win32 上必定带 `WS_EX_NOACTIVATE`，窗口永远拿不到键盘焦点，因此此前 `ui.View.key(KeyIn.Char/Escape, ...)` 绑定的 `B`/`E`/`A` 或 `C`/`Ctrl+Z`/`1`–`6`/`Esc` 实际从未生效（真实 `keybd_event` 探针可复现）。另外 `ui` 0.0.22 的 Win32 shell 每窗只保存 `MAX_HOTKEYS = 16` 个热键，全局 4 个 + 书写模式 15 个会超限。改为由根包 FFI 垫片直接对覆盖层窗口 `RegisterHotKey`：id 10 .. 23 定义在 `config.blood`，`register_drawing_shortcuts(h, registered)` 用 14 位掩码（`SHORTCUT_MASK_ALL = 0x3FFF`）只注册缺失位，在书写模式注册 `B/E/A或C`、`Ctrl+Z`、`Ctrl+Y`、`[`/`]`、`1`–`6`、`Esc`，`clear_drawing_shortcuts()` 在切回穿透或退出时全部注销；主循环同样按 1s 节流重试缺失位。`Mods { cmd: true }` 才映射物理 Ctrl（`MOD_CONTROL`，`Mods.ctrl` 是 Win 键；旧绑定误用了 `ctrl: true`）。`WM_HOTKEY` 由 `ui` 原生窗口过程转成 `EV_HOTKEY` → `KeyIn.Hotkey`，所以 `view.bind_keys` 不再使用 `KeyIn.Char`。`Ctrl+Z`/`Ctrl+Y` 等若被其他应用占用只让该键失效。
- **输入事件**：`ui.InputEvent` 提供 `kind`、`x`、`y`、`rect`、`mods`、`time_ns`；`Down` 只区分左/右/中键，没有压力、倾斜、设备类型或笔按键。`time_ns` 与 `blood_ui_now_ns()` 同源（`QueryPerformanceCounter`）。
- **键盘焦点事实**：覆盖层 `WS_EX_NOACTIVATE` 不接收 `WM_KEYDOWN`/`WM_CHAR`，`KeyIn.Char`/`KeyIn.Escape` 在真实运行中不会到达；所有快捷键必须走系统热键（`WM_HOTKEY`）。`ui` 内部 `Mods.cmd` 对应物理 Ctrl（`UI_MOD_CMD` → `MOD_CONTROL`）。
- **WM_POINTER 合成输入实测**：`CreateSyntheticPointerDevice(PT_PEN, ...)` + `InjectSyntheticPointerInput` 注入的笔事件会到达覆盖层：`WM_POINTERUPDATE`（悬停）→ `WM_POINTERDOWN` → `WM_POINTERUPDATE`（移动）→ `WM_POINTERUP`。`GetPointerPenInfo` 正确返回 `penMask` 与 `pressure`（`0..=1024` 相对值）；`WM_POINTERUP` 的 `penMask` 不含压力位但 `pressure` 字段残留上一帧值，必须用 `penMask & PEN_MASK_PRESSURE` 判断。注入坐标经过调用进程的 DPI 虚拟化（DPI-unaware 进程设定 (100,100) 实际落在 (80,80) 物理像素），而 `ui` 的 `InputEvent.x/y` 是逻辑坐标，分发给窗口的鼠标坐标由 Win32 统一换算，因此垫片使用客户区坐标即可与 `ui` 对齐。
- **合成笔侧键注入实测**：注入 `penFlags = PEN_FLAG_BARREL` + `POINTER_FLAG_FIRSTBUTTON` 时，Windows 返回的 `pointerFlags` 是 `SECONDBUTTON`（`FIRSTBUTTON` 被替换掉），因此接触判定改看 `INCONTACT && !inverted`；`InjectSyntheticPointerInput` 会丢弃 `POINTER_FLAG_THIRDBUTTON`、`FOURTHBUTTON`、`PEN_FLAG_ERASER`，只接受 `BARREL` 与 `INVERTED`，所以 `THIRDBUTTON` 无法直接用合成注入触发（平移状态机曾临时把 `INVERTED` 当平移标志做端到端验证，该临时映射未进入提交）。零压力接触路径可用合成注入构造：不注入压力或 `pressure=0` 的 `INCONTACT` 接触保持零压并拖动，80ms + 6px 后转为平移；短按零压不落墨不平移。
- **旧版端到端探针（零压平移已废弃）（合成 `WM_POINTER`）**：修复后的 `synth_probe2.py` / `synth_extra.py` 验证：压力坡度水平线随压力变粗（细档红/非黑竖向宽度由 2px 增至 4px）、正弦曲线零缺列；零压力长按拖动转平移包围盒位移精确（物理 `(125,-50)` 对应逻辑 `(+100,-40)`）、快速零压拖动位移 `(112,-37)` 对应逻辑 `(+100,-33)` 期望；第一侧键（`BARREL`/`SECONDBUTTON`）临时橡皮可擦除整笔并恢复画笔；零压短按与快速点按不落墨/不平移，正压快速点按留下可见点；HUD 悬停像素变化、笔点按清空按钮清除笔迹、笔点选绿色后落笔与快速点按均可见、点穿透按钮回到穿透（`WS_EX_TRANSPARENT`）；320 样本 burst 正弦无缺列。真实按键注入 `Alt+Z` 可在穿透（`ex = 0x082800A8`）与书写（`ex = 0x08200088`）间往返切换，`Ctrl+Alt+D` 备用同样生效。
- **合成笔期间的系统鼠标消息**：笔接触期间系统会在物理光标位置补发一次无按键的 `WM_MOUSEMOVE(wp = 0)`；垫片在 `g_tip_contact || g_gesture != PEN_G_NONE` 时吞掉它，只有 HUD 转发（`PEN_G_UI`，带/不带 `MK_LBUTTON`）与悬停离开 HUD 时主动发送的移动才会到达 `ui`。`View.on_input` 只挂在 `v.last_closed` 节点上，这也是 `view.draw` 用固定 `ink-input` 节点承接输入、且 HUD 用显式结束作用域后再 `on_input` 的原因。
- **应用图标嵌入**：Blood 0.0.22 的 `package.blood` 没有图标字段，`ld_flags`/`libs` 也不接受包内文件路径。`scripts/build.ps1` 在 `blood build` 之后用 Win32 资源更新 API（`BeginUpdateResourceW` / `UpdateResourceW` / `EndUpdateResourceW`）把 `assets/screenink.ico` 写入 `screenink.exe`：每个尺寸是 `RT_ICON`（id 1..N），目录是 `RT_GROUP_ICON`（id 101）。验证：`ExtractIconEx` 能取出图标组；运行后覆盖层窗口 `WM_GETICON` 的 `ICON_BIG`/`ICON_SMALL` 均非 0。图标本身用本地 Qwen-Image-2.1-turbo（ComfyUI GGUF）生成，再裁掉白边、套超椭圆圆角 alpha 并缩放成 256/128/64/48/40/32/24/20/16 多尺寸 `.ico`。图标资源只在 exe 上；`OverlayHud` 是 `WS_EX_TOOLWINDOW`，不进任务栏和 Alt+Tab，资源管理器 / 托盘通过 `win/icon_win.c` 与 `win/tray_win.c` 复用同一资源。
- **2026-12-27 启动顺序**：`TrayWin.start()` 在 Runner 之前创建控制线程，独立泵消息、注册临时 Alt+Z 并添加托盘。主线程并行初始化图形，拿到宿主后同步交接热键，再消费 SRW 锁保护的命令队列。进入书写前同步页面。`TrayWin.detach` 断开宿主、移除图标并启动退出提示，`r.close()` 与提示并行，最后 `TrayWin.join()`。OSD 用 GDI 圆角分层窗口，禁用激活并穿透点击，定时器只在提示期间存在。
- **系统托盘（`tray.blood` + `win/tray_win.c`）**：覆盖层默认穿透且 `WS_EX_TOOLWINDOW`，启动后没有任何可见窗口。垫片创建一个不可见的隐藏顶层窗口（`ScreenInkTrayWindowClass`，`WS_EX_TOOLWINDOW`，类名 `ScreenInkTrayWindowClass`、标题 `ScreenInk Tray`），注册 `NOTIFYICONDATAW`（`uID = 1`、`hIcon` 来自 exe 资源 ID 101、`NIF_MESSAGE | NIF_ICON | NIF_TIP`）。就绪后由 `win/osd_win.h` 显示自绘提示；托盘悬停提示 `szTip` 随模式更新为多行（CRLF）完整快捷键列表：穿透模式「ScreenInk · 穿透模式 / Alt+Z 开始书写 · Ctrl+Shift+E 橡皮 / 书写：B 画笔 · E 橡皮 · A 批注 / C 草稿 / Ctrl+Z/Y 撤销/重做 · [ ] 笔宽 · 1-6 颜色 · Esc 回穿透」，书写模式「ScreenInk · 书写模式 / Alt+Z 退出书写 · Esc 回穿透 · Ctrl+Shift+E 橡皮 / B 画笔 · E 橡皮 · A 批注 / C 草稿 / Ctrl+Z/Y 撤销/重做 · [ ] 笔宽 · 1-6 颜色」（`screenink_tray_set_state`，长度 113/116 字符，低于 `szTip` 127 上限）。左键单击回调（`WM_APP + 0x51`，`lParam = WM_LBUTTONUP`）入队 `TRAY_EVENT_TOGGLE`；右键弹出菜单（`TPM_RETURNCMD`）依次为「书写模式 (Alt+Z)」、分隔线、「快捷键说明」子菜单、分隔线、「退出 ScreenInk」，子菜单用灰显只读行列出完整快捷键：`Alt+Z / Ctrl+Alt+D` 书写/穿透、`Ctrl+Shift+E / Ctrl+Alt+E` 橡皮、`B / E` 画笔/橡皮、`A` 清空批注、`C` 清空草稿、`Ctrl+Z / Ctrl+Y` 撤销/重做、`[ / ]` 笔宽调细/调粗、`1-6` 颜色、`Esc` 回穿透模式。选中菜单命令后入队对应事件；双击只切换一次（第一个 `UP` 切换，`DBLCLK` 后忽略第二个 `UP`）。入队后调用 `ui_win_post_wake(host)` 唤醒主循环。退出时 `screenink_tray_detach` 立即删除图标，提示结束后释放自加载的 `HICON` 并销毁隐藏窗口；`RegisterWindowMessageW("TaskbarCreated")` 广播到达时重新 `NIM_ADD`，所以 Explorer 重启后图标自动回来。`package.blood` 链接新增 `shell32`。
- **旧版托盘验证（2026-12-25，气泡实现已替换）**：启动 `screenink.exe` 后 `FindWindowW("ScreenInkTrayWindowClass", NULL)` 找到隐藏窗口；`Shell_NotifyIconGetRect(hWnd, uID=1)` 返回 `S_OK` 且矩形位于任务栏通知区（1920×1080、125% DPI 实测 `(1563,1042)–(1590,1080)`）。向隐藏窗口发送回调 `WM_LBUTTONUP` 后覆盖层扩展样式从穿透 `0x082800A8`（含 `WS_EX_TRANSPARENT`）切到书写 `0x08200088`，再次发送切回；右键菜单窗口 `#32768` 响应对其发送 `MN_GETHMENU`，逐项读出菜单文本确认包含「书写模式 (Alt+Z)」「快捷键说明」子菜单（8 条灰显快捷键行，`\t` 右对齐快捷键文本）与「退出 ScreenInk」（双击/右方向键可展开子菜单，探针观测到主菜单与子菜单两个 `#32768` 窗口）。键盘 Down + Enter 选书写模式切换样式；Down ×3 + Enter 选「退出 ScreenInk」，进程退出码 0、总耗时约 1.9 秒（含退出气泡停留 1.8 秒），说明退出气泡 `NIM_MODIFY` 成功且退出清理路径正常。`LoadImageW` 从当前 exe 资源加载 `SM_CXSMICON × SM_CYSMICON` 图标，失败时回退 `IDI_APPLICATION`（共享图标不 `DestroyIcon`）；图标/窗口创建失败不影响覆盖层、热键、笔输入与 HUD，只是没有托盘入口。气泡是否真正弹出受 Windows 通知设置/专注助手影响，但托盘图标悬停提示与右键「快捷键说明」子菜单始终可用。
- **PE 子系统**：Blood 0.0.22 链接出的是 console 子系统（`Subsystem = 3`），从资源管理器/快捷方式直接启动 `screenink.exe` 会弹出一个控制台窗口并抢走前台焦点，导致覆盖层下的页面无法成为 `GetForegroundWindow`，页面记忆失效。`scripts/build.ps1` 在 build 后把 PE optional header 的 Subsystem 字段翻成 Windows GUI（`2`），CRT 入口仍正常调用 `main`；实测从非终端启动不再出现黑框，启动后前台仍是底层页面窗口。
- **页面 key 采样（`win/page_win.c`）**：`screenink_page_current(host)` 先用 `ui_win_hwnd_for_host(host)` 解析覆盖层 HWND，再取 `GetForegroundWindow()`；若前台为空或就是覆盖层自身（例如窗口刚创建），返回上一 key。否则用 `GetWindowTextW` 读标题（不对其他进程发消息，不阻塞），`key = FNV-1a(title 的 UTF-16 码元) ^ (HWND * 0x9E3779B97F4A7C15)`，保证非 0。`OverlayHud` 带 `WS_EX_NOACTIVATE`，书写模式下前台仍是底层 PPT/Edge/AI 窗口；Edge/Chrome 切标签会改顶层窗口标题，因此同一 HWND 的标题变化也能区分标签。标题哈希前不归一化（动态前缀会改变 key），属于已知限制。
- **上下文验证**：端到端探针用两个 WinForms 窗口（不同标题/底色）加 `Alt+Z` 真实按键注入：页面 A 画线后切到 B，墨迹在约 7–11ms 内隐藏；切回 A 后约 48ms 恢复；同一窗口改标题模拟切标签，约 107–121ms（一次 120ms 轮询内）隐藏/恢复；切页后两页各自保留笔迹。探针进程需 `SetProcessDPIAware()`，否则取色坐标受 DPI 虚拟化影响。
- **HUD 验证**：`hud_probe.ps1` 在 1920×1200（125% DPI，覆盖层物理 1920×1080）上真实鼠标点击各按钮：深蓝粗线中心 `(50,173,255)`，纵向扫描可见深色描边与本色；点撤销/重做/清空/再撤销与橡皮/画笔均按预期显隐；点 HUD 不落墨。`pass_probe.ps1` 点最右穿透按钮后覆盖层 `WS_EX_TRANSPARENT` 生效、HUD 隐藏，`Alt+Z` 可再次进入。`timing_probe.ps1` 4 次往返（免重建切换）：启动约 584ms、进入约 6–14ms、退出约 4–7ms（探针轮询间隔 1–2ms，含注入按键与消息处理）。HUD 按钮中心按 1536×864 逻辑布局计算后乘 1.25 转物理坐标。2026-12-25 修复按钮表面后：`hover_probe2.py` 用 `PostMessageW(WM_MOUSEMOVE)` 依次移到 clear/undo/green/pen，HUD 区域分别有约 1433/3066/2604/2531 像素变化（此前为 0）；`hover_probe4.py` 与 `synth_probe2.py` 验证按住/按下态、笔点按清空按钮清除笔迹（`red 6125→5409` 后完全清空）、笔悬停 HUD 有约 1433 像素变化、点穿透按钮回穿透。
- **快捷键验证**：`key_probe.ps1` 用真实 `keybd_event` 注入：`Ctrl+Z` 撤掉刚画的红线、`Ctrl+Y` 恢复（红色竖扫 4px）；`]`→中线（6px）、`]]`→粗线（10px）、`[`→回中线；`C` 清空后 `Ctrl+Z` 一次恢复全部；`5` 选蓝并切回画笔（中心 `(50,173,255)`）；`Esc` 回穿透（数毫秒内 `WS_EX_TRANSPARENT` 生效）、`Alt+Z` 再进入且蓝线仍在。穿透模式下书写快捷键会释放，不再截获底层应用按键。`mode_probe.ps1` 还验证了 `Alt+Z` 进入、HUD 穿透按钮、`Esc` 往返与再次 `Alt+Z` 全程 HWND 不变、模式样式位在 `0x082800A8` 与 `0x08200088` 间切换、HUD 像素随模式显隐、书写时落墨而穿透时不落墨。
- **性能实测（`perf_probe.ps1`，1920×1200 125% DPI 桌面，免重建切换版本两次运行）**：启动到覆盖层窗口 591–605ms；空闲穿透 CPU 0%；`Alt+Z` 进入书写 6.9–8.6ms、退出 8.9–9.3ms（运行期切样式，HWND 不变）；4.1s 连续鼠标绘画 258 个注入点平均 CPU 2.65–5.68%（与重建版 4.16% 同一量级，属采样波动）；绘制后 Private 70.5–70.6MB、WorkingSet 70.3–70.4MB、7 线程、249 句柄、GDI 13、User 15。切换耗时从旧版重建窗口的 519–546ms/532–534ms 降到约 7–9ms（约 60 倍），绘制 CPU 与内存基本持平或略降。启动仍约 0.6s，几乎全部花在 `ui` 首次创建 DComp/D3D12 覆盖层（设备/PSO/队列、DirectWrite、swapchain、glyph atlas）；进程入口到 `Runner.open()` 约 1ms，进程启动到 `main()` 约 50–60ms。WARP 对照（`BLOOD_UI_FORCE_WARP=1`）启动 252ms、进入 139ms、退出 156ms，但绘画 CPU 558%——只适合作为无 GPU 回退，不做默认。

## 扩展点

### 压感进一步能力

当前垫片已处理主笔尖压感/历史回放、第一侧键临时橡皮与第二侧键平移；笔尾橡皮（倒置笔尖）、倾斜/旋转（`POINTER_PEN_INFO` 的 `penMask` 相应位）、可配置压力曲线与灵敏度、真实数位板侧键上报适配还没做。扩展时：

- 新指针语义（例如笔尾擦除）先在 `win/pen_win.c` 里识别并合成对应鼠标消息；笔尾橡皮可复用 `eraser` 标志或增加新的 `PEN_EVENT_*` 位，再由 `input.blood`/`Msg` 决定语义；领域规则仍留在 `ink.blood`（例如 `erase_at`）。
- 侧键映射见 `win/pen_win.c` 的 `eraser_now`、`pan_down` 和 `g_pending`。
- 压力到笔宽的曲线在 `ink.blood` 的 `pressure_curve` / `smooth_pressure` / `width_for_pressure`；若要做可配置曲线，常量放 `config.blood` 并补 `ink_tests.blood`。
- 触屏/手写笔的精准触摸（`PT_PEN` 以外的笔类）或 `WM_POINTER` 捕获（`SetPointerCapture`）目前未使用；若将来窗口被重新创建（例如做多显示器），需要重新 `attach_pen`，并处理 `WM_NCDESTROY`。

### 模式切换（已实现，后续可替换为 `ui` 原生接口）

当前由 `win/overlay_win.c` 在现有 HWND 上增删 `WS_EX_LAYERED | WS_EX_TRANSPARENT` 实现免重建切换（见 `overlay.apply_overlay_mode` 与 `main.blood`）。若后续 `ui` 提供运行时 `ignores_mouse`/点击穿透接口，可删掉该垫片与 `OverlayWin` 服务，把 `apply_overlay_mode` 改为调用 `ui` API；`App.applied` 与主循环的就地切换结构可保持不变。

### 新增工具或快捷键

- 新工具：`Tool` 加变体 → `Msg`/`handle` 分支 → `InkDoc` 操作与单测 → `render`（如需新笔型）→ `view.bind_keys`/HUD → README 快捷键表。
- 新快捷键：在 `config.blood` 加 `HOTKEY_*` 与 `VK_*`；全局组合在 `overlay.register_hotkeys` 注册，书写模式快捷键在 `shortcut.register_drawing_shortcuts` 注册（同步新增掩码位并更新 `SHORTCUT_MASK_ALL`），并都在 `view.bind_keys` 用 `KeyIn.Hotkey { id }` + 空 `Mods` 绑定（`OverlayHud` 收不到 `KeyIn.Char`）。纯逻辑部分用 `app_tests.blood` 固定。

## 决策记录

- **2026-12-24 采用 OverlayHud 覆盖层**：相比标准窗口 + 截图背景，真透明由 DComp 直接合成，点击穿透由 `WS_EX_TRANSPARENT` 完成，无需截屏。最初受 `ignores_mouse` 开窗后不可变限制需要重建窗口切换模式，2026-12-25 已改为运行期切扩展样式（见下文）。
- **2026-12-24 同一命名空间多文件而非拆多包**：兄弟文件共享 `priv` 可见性，没有额外 manifest 与授权摩擦；等模块需要独立版本或复用时再升级为子包。
- **2026-12-24 纯领域 + 薄适配**：所有状态迁移经 `App.handle`，单测不需要窗口宿主；平台行为靠实机验证并记录在本文。
- **2026-12-24 笔宽字段前置**：`Ink.w` 按每点笔宽存储，压感接入时只替换填充源。
- **2026-12-24 调色板以 id 存储**：`Stroke.ink` 是 `u8`，`ui.Color` 只出现在渲染/视图/测试边界；界面按钮与测试统一引用 `INK_*` 常量。
- **2026-12-24 全局笔迹预算（已被分页取代）**：`choose_stride` 对整份文档取统一最小步长，取代“只画最后 230 笔”的截断策略；问题是一旦墨迹总量变大，所有旧笔迹都会一起被抽稀成折线。
- **2026-12-25 分页渲染取代全文档抽样**：`plan_pages` 按笔画顺序分页，每页一个全屏 `ui.canvas`（预算内、步长 1，普通笔画不跨页；加入描边后预算从 250 段调为 120 段，见 §渲染与分页预算），只有单笔超预算时才在该笔独占页内抽样；`view.draw` 在所有页面之后固定放 `ink-input` 作为 `on_input` 目标，避免页数变化让 `InputGrip` 失效而丢 `Up`。
- **2026-12-25 切换热键改为 `Alt+Z`**：Edge/Chrome 在 Windows 上默认占用 `Ctrl+Shift+D`（收藏所有标签页），`RegisterHotKey` 冲突只返回失败；切换主组合改为 `Alt+Z`（`Mods { opt: true }`），保留 `Ctrl+Alt+D` 作备用，橡皮保留 `Ctrl+Shift+E` + `Ctrl+Alt+E`。不改热键系统本身，可诊断/可配置仍留在路线图。
- **2026-12-25 应用图标走构建后资源写入，不引入 `.rc` 到 Blood 构建**：`ui` 不暴露设置窗口图标的接口，Blood 也没有资源编译/图标字段；在 `scripts/build.ps1` 的 build 步骤之后用 `UpdateResourceW` 写入图标资源，运行期由 `win/icon_win.c` 加载并 `WM_SETICON`。代价是直接裸跑 `blood build` 不会带图标（仓库约定本就用脚本构建）。
- **2026-12-25 垫片过滤接触期无按键鼠标移动**：`ui.InputKind.Move` 不携带按键状态，系统在笔接触期间补发的光标处 `WM_MOUSEMOVE(wp = 0)` 会被当成悬停移动接到当前笔迹；在 `win/pen_win.c` 的窗口子类中，笔接触期间丢弃无 `MK_LBUTTON` 的 `WM_MOUSEMOVE`，不改 `ui` 依赖。
- **2026-12-25 批注按窗口/标签页附着**：`page.blood` + `win/page_win.c` 用前台 HWND + 标题哈希生成页面 key，主循环用 `r.sh.every(PAGE_POLL_MS)` 轮询并以 `Msg.Context` 触发 `App.switch_page`，`view` 只绘制当前页；每页保存笔迹并在 `BOARD_LIMIT` 内 LRU 淘汰，空页不占位。切换页面与模式切换都只 `invalidate` 重绘/就地改样式，不重建窗口。工具/颜色仍是全局笔刷。PPT 幻灯片级、URL 级与窗口相对坐标留待后续。
- **2026-12-25 构建脚本翻 PE 子系统为 GUI**：Blood 0.0.22 默认产出 console 子系统 exe，直接启动会开控制台并抢前台焦点，破坏“前台窗口即被批注页面”的前提；在 `scripts/build.ps1` build 后原地把 Subsystem 从 3 改为 2，不改 Blood 工具链。
- **2026-12-25 OneNote 风格 HUD 与工具语义**：工具/颜色/笔宽按“选中的笔”处理（选颜色或笔宽切回画笔、工具与颜色跨页全局保持），HUD 改为顶部居中窄胶囊 + 自绘图标/色点 + 选中/置灰反馈；清空、橡皮、撤销/重做按页记录为可回放的历史（`History` 拥有被移走的笔画，撤销/重做零拷贝），每页 `PageInk` 快照把历史一起保存。笔宽改三档（细/中/粗，默认细），每段描边+本色两次绘制，因此页面预算降到 120 段以适配 `ui.canvas` 256 上限。橡皮一次拖动中每批删除各占一步历史（未做手势级合并）。
- **2026-12-25 书写快捷键走自有热键垫片**：`OverlayHud` 无法获得键盘焦点（`WS_EX_NOACTIVATE`），且 `ui` 0.0.22 每窗 `MAX_HOTKEYS = 16` 放不下全局 + 书写模式全部快捷键。因此新增 `shortcut.blood` + `win/shortcut_win.c`，直接用根包 FFI `RegisterHotKey` 到同一个覆盖层 HWND（id 10..23，不占用 `ui` 的热键表），只在书写模式注册、穿透时 `UnregisterHotKey`；`WM_HOTKEY` 由 `ui` 的窗口过程转成 `KeyIn.Hotkey`，`view.bind_keys` 统一绑定 hotkey id。物理 Ctrl 用 `Mods { cmd: true }`（`Mods.ctrl` 是 Win 键）。代价是书写模式会全局截获这些键（符合批注模态语义）。快捷键注册失败仍按单个组合忽略、HUD 可点。
- **2026-12-25 无重建切换模式**：`ui` 0.0.22 仍把 `ignores_mouse` 当作开窗属性，但实际效果只是开窗时给窗口加 `WS_EX_LAYERED | WS_EX_TRANSPARENT`。改为始终以 `ignores_mouse = false` 开窗，在 `win/overlay_win.c` 中对同一个 HWND `SetWindowLongPtrW(GWL_EXSTYLE)` 增删这两个样式并 `SetWindowPos(SWP_FRAMECHANGED)`；`ToggleMode` 不再清 `hot_handle`，主循环就地切换样式与书写快捷键并 `invalidate`。实测 HWND 全程不变，`Alt+Z`/`Esc`/HUD 穿透按钮往返 3–14ms（旧版重建约 0.5s），DComp 呈现、HUD 重绘、点击穿透、落墨与快捷键均正常；代价是依赖 `ui_win_hwnd_for_host` 私有符号，升级 `ui` 需回归。
- **2026-12-25 退出气泡期间提前释放热键 + 热键失败节流重试**：复现确认按 `Alt+Z` 失效的原因是退出时 `detach_tray` 的 1.8s 退出气泡期间旧进程仍持有全局热键，立即重启的新实例 `RegisterHotKey` 失败后被静默忽略且永不重试。改为退出 defer 顺序上先 `clear_drawing_shortcuts()` + `unregister_hotkeys()`，主循环记录全局/书写热键注册掩码并对缺失位按 `HOTKEY_RETRY_NS = 1s` 节流补注册（只动缺位，不打扰已成功组合）。实测单实例 `Alt+Z`/`Esc` 往返、退出气泡期间重启与双实例接管均恢复；代价是其他应用较晚释放的组合最多延迟约 1s 生效。
- **2026-12-25 HUD 悬停快捷键提示复用槽位几何**：胶囊 19 个子节点在 `view.blood` 里集中为槽位表（宽度/key/文案），`hud`、`hud_bounds`、`hud_slot_center_x` 与 `hud_slot_label` 共用同一份定义，tooltip 用 `v.hovered()` + `scope_id` 推导的槽位 id 判定悬停项，绘制在 `overlay: true, blocks_input: false` 的全屏叠层中，不引入额外状态、不拦截点击或笔转发；文案与无障碍 `describe` 一致。实测悬停画笔/橡皮/颜色/回穿透按钮时胶囊下方出现对应提示、移开消失，点击按钮与落墨正常。
- **2026-12-25 压感走根包 FFI 垫片而不 fork `ui`**：`package.blood` 的 `ffi.windows` 直接编译 `win/pen_win.c` 并链接 `user32`；初期垫片子类化覆盖层窗口，把 `WM_POINTER` 笔输入同步合成为 `ui` 已有的鼠标消息，并用环形缓冲 + `time_ns`（容差 2ms、样本消费一次）把压力与侧键标志配对回 `InputEvent`（当晚因 inbox 合并丢样本改为上面的无损队列 + 主循环 drain，时间戳配对与 2ms 容差一并移除）。这样不改 `.blood/pkgs/`、不依赖 `ui` 升级，鼠标速度回退与领域模型保持原样。代价是依赖 `ui` 私有 C 符号 `ui_win_hwnd_for_host`、`blood_ui_now_ns`、`blood_ui_ui_scale` 与 `ui_win_post_wake`（已由 `package.blood` 固定工具链版本约束，升级 `ui` 时需回归验证）。触摸消息被吞掉，避免 Windows 把手指/手掌提升为鼠标导致误画。
- **2026-12-25 书写手感与侧键**：硬件 8192 级压力经 Windows 归一化为 `0..=1024`，因此不追求 raw 上限 8192，而是在应用层用死区 + gamma + EMA 平滑提升低压力段连续性与落笔稳定度；三档笔宽调到 `0.35–2.6 / 0.6–4.6 / 1.0–7.8`，描边由 1.3 降到 0.5，渲染用 Catmull-Rom 切线的二次贝塞尔连接采样点（每段仍一条画布线段，分页预算不变）。笔第一侧键作临时橡皮（`set_pen_eraser` 覆盖 `tool()`，不改全局工具选择），第二侧键作画布平移（世界坐标 + `pan_x/pan_y`，输入减 pan、渲染加 pan，HUD 不动，`PageInk` 随页保存 pan）。侧键标志随每个笔事件样本进入 `Msg.Down/Move.pen`，触摸仍被吞掉。实机侧键上报差异留作已知边界（见 README）。
- **2026-12-25 笔输入改为无损队列 + 主循环 drain**：初版把笔样本同步合成为鼠标消息走 `ui` inbox，`ui` 会合并连续移动、每条事件触发一轮 pump/探测绘制，导致采样丢失、跟手差与压力延迟。改为 `win/pen_win.c` 自管 512 项结构化事件队列（每样本自带逻辑坐标、压力、侧键标志、QPC 时间戳），通过 `ui_win_post_wake` 唤醒 `Runner`；`main.blood` 每轮外层 drain 整批喂 `App.handle` 后一次 `invalidate`。笔迹/平移不进 `ui` inbox；仅 HUD 矩形内的接触与悬停仍转发为鼠标消息保住 `ui` 按钮与 `hover_bg`。同时把 `ui` 不绘制 `Spacer` 底色的问题用外层带样式 `col` 包装解决（HUD 悬停/按下反馈恢复）；零压力接触状态机兼容把第二侧键报成零压笔尖的驱动（80ms + 6px 阈值区分平移与落笔/短按）。压力曲线改为 `gamma 0.75`（展开中低压力段）、死区 `0.012`、EMA `0.6`，最小采样间距 `0.8`，并让静止/点按加压也更新最新点宽度；`hud_bounds()` 几何契约与静止压力更新各有单测固定。
- **2026-12-25 托盘走自有隐藏窗口 + 命令队列**：`ui` 0.0.22 没有托盘 API，而覆盖层是 `WS_EX_TOOLWINDOW` 且默认穿透，用户看不到进程是否在运行。新增 `tray.blood` + `win/tray_win.c`：隐藏顶层窗口（而非 message-only，因为需要接收 `TaskbarCreated` 广播）承载 `Shell_NotifyIconW` 托盘图标、提示更新、启动/退出气泡、左键切换与右键菜单；托盘操作只入队并 `ui_win_post_wake(host)`，`main.blood` 把 `TRAY_EVENT_TOGGLE` 交给 `App.handle(.ToggleMode)`（保持唯一状态迁移入口），`TRAY_EVENT_QUIT` 跳出主循环后由 defer 清理（退出气泡停留 1.8 秒再移除图标）。选用 `TPM_RETURNCMD` 直接拿菜单返回值，避免模态菜单期间的 `WM_COMMAND` 重入；`g_menu_open` 与 300ms 间隔防右键重复弹菜单。代价是 `package.blood` 多链接一个 `shell32`，并在 `main.blood` 增补托盘生命周期挂接；无托盘图标时其余功能仍照常工作。

### Surface Go 构建兼容性

MSI 上 Blood 0.0.22 默认生成的程序包含 AVX 指令，Surface Go 4415Y 上在创建托盘前以 `0xC000001D` 退出。`scripts/build.ps1` 默认指定 `BLOOD_CPU=generic`。回归验证需在无 AVX 的目标机交互桌面检查启动、Alt+Z、落墨、Esc 和正常退出；仅运行开发机单测无法覆盖这项兼容性。

### Surface Go 启动瓶颈与并行 PSO

2026-12-27 在临时诊断构建（不进入正式版）中用 QPC 标记测量 Surface Go 交互桌面启动链路：`main` 到托盘线程启动约 0.7ms、托盘窗口创建完成约 13ms、托盘图标添加完成约 69ms；GPU 设备/队列/root signature 约 103ms；**六个 PSO 同步创建合计约 1463ms**（quad 392、vibrancy 84、tri 127、glyph 129、stroke 636、image 95ms），占覆盖层初始化约 88%；交换链/DComp 约 87ms，挂接与首次绘制约 11ms，OSD 创建显示约 25ms。外部启动到就绪提示约 1946ms，到托盘窗口约 253ms；5 秒空白待命 CPU 0.0ms、工作集约 70MiB。落墨路径内部很快（On→首帧 P50 0.316ms、P95 1.156ms；Draw 主体 P50 0.171ms；Present P50 0.301ms），40 次外部像素检测 P50 18.51ms / P95 20.01ms / max 36.99ms，外部延迟主要来自桌面合成与显示提交。

Blood 0.0.25 的官方 `ui/win/d3d12_win.c` 在 `shared_create_pipelines` 中串行创建上述 6 个 PSO。0.0.22 评估期间曾在自有最小快照仓库 `kitsuneMori96/blood-ui-min`（当时 commit `272a0e4`，内容为 Blood v0.0.22 的 `pkg/ui` + `pkg/abi`）中把六个创建任务分到六个线程并发调用 `make_pso`，全部完成后沿用原有非空校验；D3D12 device 的 pipeline state 创建接口为 free-threaded，各线程只写各自输出槽位。实测内部 PSO 阶段约 1463ms → 815ms，外部启动到就绪提示约 1946ms → 1114/1162ms（两次），落墨 P50 18.69–18.88ms、P95 20.39ms（其中一次出现 2 个约 37–39ms 尾部离群值），5 秒待命 CPU 0.0ms、工作集 72MiB，退出码 0；`Alt+Z` 进入 P50 3.01ms / P95 4.40ms / max 5.20ms，`Esc` 回穿透 P50 1.51ms / P95 2.51ms / max 3.56ms。2026-12-27 迁移到 Blood 0.0.25 时，自有快照更新为官方 v0.0.25 源码（commit `a4e3d169406201447ea8fe5e2644316d4921bc8b`，含 `pkg/ui`、`abi`、`color`、`gpu`、`motion`、`verify`），不包含此并行 PSO 补丁；启动回到约 1.8 秒，已接受作为版本跟进基线，后续再评估是否吸收该优化。
