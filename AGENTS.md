# ScreenInk 仓库说明（给 AI 编程代理）

这是 Blood 包（`package.blood` + 仓库根目录的 `.blood` 文件）。项目是 Windows 屏幕批注原型：Blood 0.0.25，工具链版本已在根目录 `workspace.blood` 固定。

Start here: `README.md`（功能/操作/限制）、`CONTRIBUTING.md`（约定/清单）、`docs/ARCHITECTURE.md`（分层/状态/扩展点）、`docs/ROADMAP.md`（优先级）。

## 命令

- 内循环：`pwsh -NoProfile -File scripts/build.ps1 -Task test`（全部 78 项测试在 `inkcore`，热缓存约 0.3 秒）
- 收尾（提交前必须全绿）：`pwsh -NoProfile -File scripts/build.ps1`（check + test + lint + build）
- 单步：`-Task check | test | lint | build | run`；`-Dev` 为 `-O0` 且保留 `dbg`
- 不要直接裸跑 `blood build`/`blood test` 除非已导入 MSVC 环境；脚本自动发现 Blood、Clang 和 x64 工具链，非标准布局回退到 `vcvars64.bat`

## 模块地图（根包 `screenink`，纯逻辑包 `core/` 使用 `inkcore`）

- `main.blood`：组合根 + `ui.app.Runner` 主循环；首轮挂接全局热键/书写快捷键/穿透样式/压感/HUD 命中矩形/图标/托盘，之后模式切换就地切样式与快捷键/命中矩形/托盘提示并 `invalidate`，不重建 overlay；全局/书写热键用注册掩码记录，前台变化、模式切换或托盘手动重试时补缺位，退出 defer 在 `TrayWin.detach` 之前先 `clear_drawing_shortcuts()` + `unregister_hotkeys()`（避免 1.1s 退出提示占住 `Alt+Z`）；每轮外层先消费托盘命令（切换走 `App.handle`，退出跳出主循环由 defer 移除托盘并显示退出提示），再把笔事件队列整批 drain 进 `App.handle` 后只 `invalidate` 一次
- `core/app.blood`：`Msg`、`App`、`App.handle`（唯一的状态迁移入口，纯函数，可单测）、按页 `PageInk` 记忆（LRU 24）
- `core/ink.blood`：`InkDoc`/`Stroke`/`PageInk`/`History` 领域模型和纯操作（落笔、延伸含静止/点按加压更新最新点宽度、擦除、撤销/重做、可撤销清空、三档笔宽、压力曲线/EMA、临时橡皮、画布 pan 与世界坐标、采样步长）
- `render.blood`：`InkDoc` → `ui.canvas.Ctx`（应用 pan、Catmull-Rom 二次贝塞尔平滑、深色描边 + 本色两层、单点圆点）
- `input.blood`：鼠标 `ui.InputEvent` → `Msg`（`None` 压力、无侧键）；`pen_event_msg` 把笔事件队列逐条转成 `Msg`（样本自带压力与侧键标志）
- `view.blood`：画布、快捷键绑定、顶部居中胶囊 HUD（自绘图标/色点/笔宽档位、外层带样式 `col` 承载悬停/按下/选中底色、胶囊 `on_input` 吞间隙事件）、19 槽位建模（`HUD_SLOT_*`/`hud_slot_width/key/label`/`hud_slot_center_x`）与悬停快捷键 tooltip（`hud_tip_x/y`、`show_hud_tip`，`overlay: true, blocks_input: false`；文案与 `describe` 共用 `hud_slot_label`）、`hud_bounds()` 命中矩形
- `overlay.blood`：`OverlayHud` 窗口规格（始终 `ignores_mouse: false`）、运行期点击穿透封装（`extern service OverlayWin`：`set_click_through`）、全局热键掩码式注册 `register_hotkeys(hwnd, registered) -> u32` 与 `unregister_hotkeys(hwnd)`（`HOTKEY_MASK_*`；`needs { ui.WindowHost }`）
- `shortcut.blood`：书写模式快捷键 FFI 封装（`extern service ShortcutWin`：`register/clear`）；`register_drawing_shortcuts(host, registered) -> u32` 掩码式补注册（`SHORTCUT_MASK_*`，14 位）、`clear_drawing_shortcuts()` 释放；书写模式注册为系统热键、穿透与退出时释放
- `win/shortcut_win.c`：快捷键垫片；对 `OverlayHud` 窗口直接 `RegisterHotKey`（id 10..23），绕开 `ui` 每窗 16 个热键上限；依赖 `ui` 的 C 符号 `ui_win_hwnd_for_host`
- `win/overlay_win.c`：点击穿透垫片；对现有覆盖层 HWND 用 `SetWindowLongPtrW(GWL_EXSTYLE)` 增删 `WS_EX_LAYERED | WS_EX_TRANSPARENT` 并 `SetWindowPos(SWP_FRAMECHANGED)`；依赖 `ui_win_hwnd_for_host`，由 `package.blood` 根包 `ffi` 编译并链接 `user32`
- `pen.blood`：Win32 笔输入 FFI 封装（`extern service PenWin`：`attach/detach/set_hud_rect/queue_len/queue_kind/queue_time/queue_x/queue_y/queue_pressure/queue_flags/queue_consume`）；压力归一化、`decode_pen_mods` 在 `core/pen.blood`
- `win/pen_win.c`：覆盖层窗口子类化垫片；`WM_POINTER` 笔输入（含 `GetPointerPenInfoHistory` 历史回放）按样本写入 512 项无损队列（逻辑坐标、QPC 时间戳、原始压力、侧键标志）并 `ui_win_post_wake` 唤醒主循环；HUD 矩形内接触/悬停转发为鼠标消息；零压力接触状态机（缓冲 64 点：压力上升回放落笔，80ms + 6px 转平移，短按忽略）；第一侧键临时橡皮 / `THIRDBUTTON` 平移；吞掉 `PT_TOUCH` 与接触/手势期无按键鼠标移动；依赖 `ui` 的 C 符号 `ui_win_hwnd_for_host`/`blood_ui_now_ns`/`blood_ui_ui_scale`/`ui_win_post_wake`，由 `package.blood` 根包 `ffi` 编译并链接 `user32`
- `tray.blood`：系统托盘 FFI 封装（`extern service TrayWin`：`attach/detach/set_state/poll_event`）与 `TRAY_EVENT_TOGGLE/QUIT` 常量
- `win/tray_win.c`：托盘垫片；隐藏顶层窗口 `ScreenInkTrayWindowClass` + `Shell_NotifyIconW`（ID 101 图标、悬停多行完整快捷键模式 tooltip、独立控制线程与 win/osd_win.h 自绘状态提示、左键切换、右键 `TPM_RETURNCMD` 菜单与「快捷键说明」灰显子菜单、`TaskbarCreated` 重加图标、命令队列 + `ui_win_post_wake`）；退出时先删图标，OSD 与宿主清理并行；依赖 `ui` 的 C 符号 `ui_win_post_wake`，由 `package.blood` 根包 `ffi` 编译并链接 `user32`/`shell32`
- `config.blood`：根包平台常量；`core/config.blood` 保存领域与 HUD 几何参数（笔宽、描边、压感、采样、撤销、分页、热键 id/VK、`FOREGROUND_CHANGED`、`HUD_*` 尺寸、`OVERLAY_BOTTOM_GAP`、`HUD_RIGHT`）；`core/hud.blood`：`HudPanel` 槽位表、`hud_bounds`/`hud_slot_width`/`hud_slot_center_x`/`hud_tip_x/y` 与 `overlay_size` 纯几何；`palette.blood`：`ink_color` 和 HUD `ui.Color` 包装，`core/palette.blood` 提供 `INK_*` 与 `ink_rgb`
- `core/*_tests.blood`：全部 78 项纯逻辑单测（ink/app/pen/timing/paper/viewport/palette/hud；同包内容差辅助函数不能重名：`approx`/`approx_app`/`approx_pen`/`approx_view`/`approx_hud`）。根包不放测试，避免原生 FFI 链接阻断 Blood 的结果缓存

## 改动规则

- 新行为先加到正确的层：领域规则进 `core/ink.blood`，新 `Msg` + `App.handle` 分支进 `core/app.blood`，平台细节进 `overlay.blood`/`input.blood`/`main.blood`。不要让 `core/ink.blood` 依赖 UI/窗口宿主。
- 新 `Msg`、领域操作必须补 `*_tests.blood` 测试；修 bug 先写复现测试。测试不打开窗口。
- 常量按归属进 `core/config.blood`（领域/HUD 几何）或 `config.blood`（根包平台），颜色 id/RGB 进 `core/palette.blood`，`ui.Color` 包装留 `palette.blood`，不散落魔法数字。
- 跨文件需要才标 `pub`，其余 `priv`；私有方法只在本文件用。
- 失败要显式处理（`?`、`try/catch`、`??`）；只有已记录为可忽略的（如热键注册返回 0）才允许 `let _ =`，并写注释。
- 用户可见变化更新 `README.md`；设计变化更新 `docs/ARCHITECTURE.md`；完成事项记入 `CHANGELOG.md` 的 `Unreleased` 并更新 `docs/ROADMAP.md`。
- 临时文件、日志、截图只写系统临时目录（`C:\Users\Administrator\AppData\Local\Temp\opencode`），不进仓库。
- 提交：检查全绿后按中文 Conventional Commits 提交并推送到 `origin main`；`main` 不 force push，开 PR/改历史先问。不提交 `.blood/`、`*.exe`、`*.pdb`。

## Blood 0.0.25 注意点

- `let mut` 已移除，直接写 `let`（局部变量默认可变）。
- `Vec.pop` / `Vec.remove` 会 `fails { std.NotFound }`；清空 `mut Vec` 用 `for x in move std.mem.take(mut xs)`；`slice(0, n-1)` 返回新 `Vec`。
- 浮点字段不能 `@derive(Eq)`；`@derive(Copy)` 结构体超过 64 字节会被 lint 提示。
- 依赖 `ui` 的 C 壳在 Windows 上需要 MSVC 的 `INCLUDE`/`LIB` 环境，`blood test` 链接同样需要。
- `blood lint` 不加参数会附带大量依赖包的提示；只 lint 本仓库文件：根目录及 `core/` 的 `.blood` 文件（脚本已如此处理）。
- `blood build` 默认 release 会去掉 `dbg`，调试用 `--dev` 或 `blood run`。
- Blood 文档示例有时落后于编译器（例如 `ui.app.run` 的 `on` 签名），以 `blood check` 提示和 `.blood/pkgs/` 里的实际源码为准。
- 压感 `extern service PenWin` 的调用方需要 `needs { PenWin }` 或在 `main` 里 `provide { PenWin } { ... }`；`main` 用多服务列表 `provide { ui.WindowHost, PenWin, IconWin, TrayWin, PageWin, ShortcutWin, OverlayWin } { ... }`。`Runner.window_handle` / `overlay.register_hotkeys` 的参数是不透明宿主令牌，不是 HWND，垫片内部用 `ui_win_hwnd_for_host` 解析。改 `win/pen_win.c` 时不要引入 `bool` 以外的 C23 特性假设（独立用旧版 cl 调试时需手动补 `<stdbool.h>`）；真实 `pen_debug.log` 之类的临时日志绝不能提交。
- `OverlayHud` 在 Win32 上始终带 `WS_EX_NOACTIVATE`，不会获得键盘焦点：`ui.View.key(KeyIn.Char/Escape, ...)` 收不到真实按键，快捷键必须在书写模式注册为系统热键（`shortcut.blood` / `win/shortcut_win.c`，id 见 `config.blood`）并在 `view.bind_keys` 用空 `Mods` 的 `KeyIn.Hotkey { id }` 绑定。`ui` 的 `Mods.cmd` 才是物理 Ctrl（`.ctrl` 是 Win 键）。`win/shortcut_win.c` 的 `mods` 参数用 `ui.engine.mac_mod_bits(ui.Mods { ... })` 位（bit0 Ctrl / bit1 Shift / bit2 Alt / bit3 Win）。
- 书写模式切换（`Alt+Z` / `Esc` / HUD 穿透按钮）已改为免重建：`win/overlay_win.c` 对同一 HWND 增删 `WS_EX_LAYERED | WS_EX_TRANSPARENT`，实测数毫秒生效（探针等 200–300ms 足够，1–2ms 轮询也可）。`ui` 仍无运行时点击穿透 API；`OverlayHud` 始终以 `ignores_mouse: false` 开窗，若改成 `true` 内部 `WM_NCHITTEST` 会永久 `HTTRANSPARENT`。跨进程 PowerShell 改样式无效（readback 为 0），验证必须走进程内或 `GetWindowLongPtrW` 只读检查 HWND/样式位。
- 托盘验证进程外探针：`FindWindowW("ScreenInkTrayWindowClass", NULL)` 拿隐藏托盘窗口，`Shell_NotifyIconGetRect(hwnd, uID=1)` 验证图标已在通知区；`PostMessageW(tray, WM_APP+0x51, 1, WM_LBUTTONUP/WM_RBUTTONUP)` 模拟托盘回调，右键菜单窗口 `#32768` 发送 `MN_GETHMENU` 可读菜单/快捷键子菜单文本，菜单用 `SendInput` 键盘（Down+Enter 切换；End+Enter 退出）验证；退出前退出提示会让进程停留约 1.1s（全局/书写热键已在进入提示等待前释放）。`win/tray_win.c` 修改前先停掉运行中的 `screenink.exe`（否则 `blood build` 覆盖 exe / 嵌入图标失败）。探针结束务必确认无残留 `screenink.exe`（残留实例会占住 `Alt+Z` 干扰后续测试）。
- 热键注册是掩码式：`register_hotkeys(hwnd, mask)` / `register_drawing_shortcuts(h, mask)` 只补 mask 未置位的组合，返回更新后的掩码；主循环按前台、模式与托盘事件补缺位，退出 defer 在 `TrayWin.detach` 之前主动释放。改动注册列表时同步掩码常量（`HOTKEY_MASK_ALL`、`SHORTCUT_MASK_ALL`）。HUD 悬停提示靠 `v.hovered()` + `scope_id("hud-row").child("hud")` 与槽位 key 匹配，新增 HUD 控件需同步 `HUD_SLOT_*`/`hud_slot_width`/`hud_slot_key`/`hud_slot_label` 和 `hud_slot_center_x` 的子节点宽度求和。
- `package.blood` 的 `ui`/`ui.app` 指向自有最小快照仓库 `kitsuneMori96/blood-ui-min`（Blood v0.0.25 的 `pkg/ui`、`pkg/abi`、`pkg/color`、`pkg/gpu`、`pkg/motion`、`pkg/verify` 原样快照；Blood 上游不接受外部 PR）。不要直接改 `.blood/pkgs/` 或正式依赖缓存；升级 `ui` 时需重出快照并重跑 `blood pkg lock`。
- Blood 0.0.25 只允许根 `workspace.blood` 或独立 `package.blood` 声明 `toolchain`；同时存在 `workspace.blood` 时 `package.blood` 里的 `toolchain` 会报错。
- 压感端到端验证不要靠真实数位板：用 `CreateSyntheticPointerDevice(PT_PEN/PT_TOUCH, 1, POINTER_FEEDBACK_NONE)` + `InjectSyntheticPointerInput` 注入合成笔/触摸（探针放系统临时目录）。注意 `WM_POINTERUP` 的 `pressure` 是残留值，必须看 `penMask & PEN_MASK_PRESSURE`；合成坐标受调用进程 DPI 虚拟化影响，屏幕截图里的坐标不一定等于注入坐标。合成注入带 `PEN_FLAG_BARREL` 会把 `pointerFlags` 的 `FIRSTBUTTON` 换成 `SECONDBUTTON`（所以笔尖接触判定只看 `INCONTACT && !INVERTED`），并且无法注入 `THIRDBUTTON`/`FOURTHBUTTON`/`PEN_FLAG_ERASER`；验证平移状态机只能在临时构建里把 `INVERTED` 映射为平移（勿提交该临时映射）。
