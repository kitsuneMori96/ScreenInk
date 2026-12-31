# Changelog

本项目遵循 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)，版本号遵循 [语义化版本](https://semver.org/lang/zh-CN/)。0.x 阶段不保证兼容性，但每次可见变化都会记录在这里。

## [Unreleased]

- 修复切换书写/穿透模式后覆盖层丢失顶层 z-order 被普通窗口遮挡的问题：更新扩展样式后显式重新置顶。
- 把纯逻辑、HUD 几何、调色板 RGB 与全部 78 项测试集中到 `inkcore`；根包测试不再阻断 Blood 结果缓存，lint 同时检查根目录和 `core/`。
- 图标嵌入辅助类型按源码哈希缓存到系统临时目录，避免每次构建重新执行 Roslyn 编译。

- 构建脚本直接发现标准 x64 MSVC 和单版本 Windows SDK，单列初始化耗时，保留 `vcvars64.bat` 回退及全部检查。

- 前台及标题事件替代页面轮询；全局与书写热键改为前台变化、模式切换或托盘「重试注册热键」时补注册，移除周期唤醒。

- 透明穿透且 OneCommander 在前台时自动让出 `Alt+X`；进入书写或切走后恢复草稿纸快捷键。

- 草稿纸改为可见网格查询、按需缓存和笔尾增量绘制，连续插值压感宽度，保留急转折和接触点。惯性平移按时间积分。修复一次擦除多笔后撤销不能恢复原顺序的问题。

- 限制每个 Windows 会话只启动一个实例，避免多个覆盖层分别占用快捷键。隐藏或穿透时释放书写键，重复 `Esc` 不再重新进入书写；修正橡皮快捷键为 `Ctrl+Shift+E`。

- 升级到 Blood 0.0.25：工具链固定在根 `workspace.blood`，`ui`/`ui.app` 改用官方 v0.0.25 源码的自有最小快照（`pkg/ui`、`abi`、`color`、`gpu`、`motion`、`verify`），重新生成 `package.lock`；已移除 0.0.22 的并行 PSO 补丁，Surface Go 启动回到约 1.8 秒（可接受），功能与 73 项测试在本机验证通过。
- 新增首笔延迟日志：每次全局热键进入书写模式后，首个笔/鼠标接触向 `%LOCALAPPDATA%\ScreenInk\input-timing.log` 追加一行 UTF-16LE 记录（触发键、输入类型、工具、热键到样式切换/接触及样式切换到接触耗时、本地时间与 `uptime_ms`），不记录坐标、页面标题或笔迹，用于按真实使用日志评估 `Alt+Z` 后的首笔可靠性。

- 缩短日常检查的环境准备时间，增加开发快速构建、按名称筛选测试、独立笔输入回归和分阶段计时。

- 增加原生张手、握拳、橡皮圆环、草稿移动及边缘缩放光标，工具栏抓手图标改为手掌。
- 草稿纸顶部短条及其正上方的边缘只移动纸张，避免误触缩放。
- 修复草稿缩放后临时橡皮残留；支持四边四角调整大小，A 同时清空本页和草稿并可一起撤销。
- 第二侧键改为点按切换抓手，工具栏显示四向箭头，再按一次恢复原工具。
- 禁止零压力轨迹直接平移，增加快速抬笔惯性；自动恢复上次选用的颜色、笔宽、工具。
- 修复独立第二侧键悬空移动画布的问题，按住时可连续多次落笔滑动。
- 新增 Alt+X 悬浮草稿纸，A 清空透明批注，C 清空草稿并复位视口，支持撤销。
- 书写时默认显示画笔、草稿纸和更多入口，向左展开工具，落笔自动收起。启动时适配主屏尺寸和缩放。
- 并行创建 Windows D3D12 六个 PSO，Surface Go 上覆盖层就绪提示从约 1.95 秒提前到 1.11–1.16 秒（内部 PSO 阶段约 1.46 秒降到 0.82 秒）。依赖改为自有的最小 `ui`/`abi` 快照仓库，仅含这一处补丁；Blood 上游不接受外部 PR。

- 修复默认构建在 Surface Go 4415Y 启动时触发非法指令（`0xC000001D`）的问题。构建脚本默认采用 Blood 的 `generic` CPU 目标。

- 空白穿透待命时停止监听标题变化，保留跨页笔迹恢复。

- 托盘与图形初始化并行，启动期间接收 `Alt+Z`，进入书写时同步前台页面。启动、热键冲突和退出采用短时自绘提示，移除系统气泡和退出时的固定等待。

- 针对启动时任务栏被遮挡、底部出现白条的问题，覆盖层创建时即在底部留出 1 个逻辑像素。

- 修复连续书写超过 D3D12 整帧绘制上限后工具图标和新笔迹消失的问题。密集时降低旧笔迹显示精度，优先保留最新一笔和 HUD。

### Added

- `scripts/build.ps1`：一条命令完成 check / test / lint / build，自动定位 Blood、Clang 并导入 MSVC 环境；首次运行时自动拉取依赖包
- 纯逻辑单元测试 21 个：笔宽曲线、最小移动距离与反向时间戳、橡皮、撤销、清空、颜色切换、采样步长与帧预算、状态迁移、调色板映射
- 工程文档：`README.md`、`CONTRIBUTING.md`、`docs/ARCHITECTURE.md`、`docs/ROADMAP.md`、`AGENTS.md`、`.editorconfig`
- `package.blood` 增加 `toolchain` 固定 Blood 版本
- `LICENSE`：MIT + NO ANTHROPIC License（MITNA-1.0，SPDX `LicenseRef-MITNA-1.0`），README 增加许可说明与限制概述
- 真实数位板压感：`win/pen_win.c` 通过根包 FFI 子类化覆盖层窗口，拦截 `WM_POINTER` 读取笔压并合成 `ui` 消费的鼠标消息；`pen.blood` 归一化压力（0..1024 → 0.0..=1.0）
- 触摸输入被垫片吞掉，手指/手掌不再误画；笔悬停、笔尾橡皮不落墨（侧键后续改为临时橡皮与画布平移，不再参与落墨）
- 新增 `pen_tests.blood`，并补充压力笔宽映射、压力优先于速度、回退速度与压力经 `Msg` 传递的测试（共 27 个纯逻辑单测）
- 分页规划测试：空/小文档单页、新笔画溢出新页、单笔超页抽样、超大笔前后笔画独立页、短笔画多页不超预算（共 29 个纯逻辑单测）
- 应用图标：本地 Qwen-Image 生成石墨底 + 珊瑚红 S 形墨迹 + 白色笔尖图标，输出多尺寸 `assets/screenink.ico`；`scripts/build.ps1` 构建后把图标写入 exe 资源（ID 101），`win/icon_win.c` 在运行期给覆盖层窗口设置大/小图标（`icon.blood`）
- 按窗口/标签页记忆批注：`win/page_win.c` + `page.blood` 用前台 HWND 与标题哈希作为页面 key；`main.blood` 收到前台或标题变化通知后通过 `Msg.Context` 交给 `App.switch_page`，切页自动显隐对应墨迹，最多保留 24 个非活动页（LRU，空页不保存）；工具/颜色/笔宽保持全局
- 新增分页上下文单测：切页/回切、工具与颜色跨页保持、撤销/清空只影响当前页、LRU 淘汰（共 33 个纯逻辑单测）
- OneNote 风格右上角精简胶囊 HUD：深色石墨底 + 珊瑚红强调，图标化按钮（画笔/橡皮选中态、细/中/粗三档笔宽、6 色圆点选中圈、撤销/重做/清空、一键回穿透），无文字标签但 `describe` 提供无障碍名称与快捷键；窄胶囊避开底部字幕/备注
- 按页撤销/重做历史（上限 64 步）：`History` 拥有被移走的笔画，清空、橡皮擦除、落笔都可撤销/重做；`PageInk` 切页时连同历史一起保存；新增 `Msg.Redo`、`Msg.Size`、`Msg.SizeSmaller`、`Msg.SizeLarger` 与 `Ctrl+Y`、`[`/`]` 快捷键
- 三档笔宽（细 `0.35–2.6` / 中 `0.6–4.6` / 粗 `1.0–7.8` 逻辑像素，默认细，比上一版更细且粗细跨度更大）：压感经死区 `0.012` + `gamma 0.75` + EMA `0.6` 平滑后映射到当前档位范围，笔尖静止/点按加压也会更新当前点宽度；鼠标速度回退按档位缩放；选择档位或颜色都会切回画笔
- 笔迹深色描边：每段先画 `STROKE_OUTLINE_PAD = 0.5` 的深色外描边再画本色，白底 PPT 与深色视频上都清晰；单点笔迹画成圆点；相邻采样点用 Catmull-Rom 切线的二次贝塞尔连接（每段仍一条画布线段）
- 新增 HUD/笔宽/历史单测：笔宽档位与映射、重做、清空撤销、橡皮撤销/重做、历史上限、页面快照保留历史、跨页历史恢复（共 41 个纯逻辑单测）
- 书写模式快捷键热键化：`shortcut.blood` + `win/shortcut_win.c` 通过根包 FFI 在覆盖层窗口上直接 `RegisterHotKey`（id 10..23），仅在书写模式注册 `B`/`E`/`C`、`Ctrl+Z`/`Ctrl+Y`、`[`/`]`、`1`–`6`、`Esc`，切回穿透全部注销；覆盖层 `WS_EX_NOACTIVATE` 不抢键盘焦点，书写时单键不再漏给底层应用
- 无重建切换模式：新增 `win/overlay_win.c`（`overlay.blood` 的 `OverlayWin` 服务）在现有覆盖层 HWND 上运行期增删 `WS_EX_LAYERED | WS_EX_TRANSPARENT`，`Alt+Z`/`Esc`/HUD 穿透按钮切换不再销毁/重建窗口，HWND、DComp/D3D12 表面、热键与压感/图标子类保持不变；实测往返约 3–14ms（旧版重建约 0.5s），`perf_probe` 测得进入 6.9–8.6ms、退出 8.9–9.3ms
- 书写手感与侧键：压力添加接触死区 `0.012`、`gamma 0.75`、EMA 平滑 `0.6` 与非线性笔宽映射；`win/pen_win.c` 增加 `GetPointerPenInfoHistory` 合并历史回放，笔样本（逻辑坐标、原始压力、侧键标志、QPC 时间戳）写入 512 项无损事件队列，经 `ui_win_post_wake` 唤醒主循环每帧批量 drain；`pen.blood` 提供队列标量 FFI、`decode_pen_mods` 与 `set_pen_hud_rect`，`input.pen_event_msg` 逐样本生成 `Msg.Down/Move/Up`（携带 `pressure` 与 `pen: PenMods`）
- 笔侧键：第一侧键（`SECONDBUTTON` 或仅 `PEN_FLAG_BARREL`/`PEN_FLAG_ERASER`）按住临时切换橡皮（不改全局工具选择）；第二侧键按住拖动平移画布——支持 `THIRDBUTTON` 的驱动立即平移，只报“零压力笔尖接触”的驱动（Gaomon）由状态机先缓冲 64 点，压力上升回放为落笔，零压持续 80ms 且位移 ≥ 6 逻辑像素转平移，短按不落墨不平移；平移使用世界坐标 + `pan_x/pan_y`（输入减 pan、渲染加 pan、HUD 不动），`PageInk` 随页保存 pan（空白页平移也算有内容），两键同时按下平移优先
- HUD 笔操作与悬停反馈：`view.hud_bounds()`（胶囊布局 + `HUD_HIT_MARGIN`）下发给垫片，起始于 HUD 内的笔接触转发为左键消息操作按钮、笔悬停只转发 HUD 内移动；HUD 按钮改为外层带样式 `col` 承载底色/悬停/按下与点击、内层 `canvas_static` 自绘图标（`ui` 不给 `Spacer` 画按钮底色），胶囊 `row` 关闭后挂 `on_input(.Take)` 吞掉间隙/内边距事件
- 新增压力曲线/平滑、静止加压宽度更新、临时橡皮、画布平移与世界坐标、`PageInk` pan、`App` 侧键橡皮/平移/切页记忆、`decode_pen_mods`、`hud_bounds` 布局契约单测（共 52 个纯逻辑单测）；合成注入验证压力坡度线变粗、正弦曲线无缺列、零压长按/快速拖动平移位移精确、零压短按与快速零压点按无副作用、正压快速点按可见、侧键临时橡皮擦除整笔、HUD 悬停/笔点按清空与选色、320 样本 burst 无缺列，`THIRDBUTTON` 平移走同一平移状态机
- 系统托盘：新增 `tray.blood` + `win/tray_win.c`，用隐藏顶层窗口承载 `Shell_NotifyIconW` 图标（复用 exe 内嵌图标 ID 101）；启动弹出托盘气泡提示运行方式，托盘提示随书写/穿透模式更新，左键单击切换模式，右键菜单包含「书写模式 (Alt+Z)」与「退出 ScreenInk」，双击只切换一次，Explorer 重启（`TaskbarCreated`）自动重加图标；托盘命令经队列 + `ui_win_post_wake` 交回主循环，切换仍走 `App.handle(.ToggleMode)`，退出前显示「ScreenInk 已退出」气泡并停留约 1.8 秒再移除图标；`main.blood` 首轮挂接托盘、模式切换同步托盘状态、退出 defer 移除；`package.blood` 增加 `screenink_tray_*` 符号并链接 `shell32`；进程外探针验证 `Shell_NotifyIconGetRect` 命中通知区、左键/菜单切换样式、菜单退出码 0 且退出气泡成功发出
- 托盘快捷键提示：托盘悬停提示改为多行（CRLF）直接列出当前模式下的完整快捷键（模式切换、橡皮、画笔/橡皮/清空、撤销/重做、笔宽、颜色、`Esc` 回穿透），不再要求右键查看；启动气泡补充书写模式常用快捷键（`B/E/C`、`Ctrl+Z/Y`、`[ ]`、`1-6`、`Esc`）；右键菜单新增「快捷键说明」子菜单，灰显只读行完整列出全局热键（含备用 `Ctrl+Alt+D` / `Ctrl+Alt+E`）与书写模式快捷键；探针通过 `MN_GETHMENU` 核对主菜单与 8 条快捷键子菜单文本，并验证左键/菜单切换与 Down ×3 + Enter 退出
- HUD 悬停快捷键提示：`view.blood` 把胶囊 19 个子节点建模为槽位（宽度/key/文案），鼠标或笔悬停在按钮/色点上时在其下方弹出快捷键 tooltip（`Pen [B]`、`Eraser [E / Ctrl+Alt+E]`、`Red [1]`、`Undo [Ctrl+Z]`、`Pass-through [Alt+Z]` 等），水平居中于控件并夹在屏幕边缘内；tooltip 绘制在 `overlay: true, blocks_input: false` 叠层中，不拦截点击/笔转发，文案与无障碍 `describe` 共用 `hud_slot_label`，颜色与尺寸分别放 `palette.blood`（`hud_tip_bg/border/text`）与 `config.blood`（`HUD_TIP_*`）；像素差分与截图探针验证悬停出现/切换/移开消失且按钮点击、落墨、撤销仍正常
- 热键掩码式注册与事件重试：`overlay.register_hotkeys(hwnd, registered)` 与 `shortcut.register_drawing_shortcuts(host, registered)` 只补缺失位并返回掩码，`unregister_hotkeys` / `clear_drawing_shortcuts` 负责释放；主循环按事件重试未注册的全局与书写快捷键，退出 defer 在 `detach_tray` 的退出气泡等待之前先释放全部热键；新增 HUD 槽位中心与 tooltip 夹紧几何单测（共 54 个纯逻辑单测）

### Changed

- 拆分单体 `main.blood` 为 `config` / `palette` / `ink` / `render` / `input` / `view` / `overlay` / `app` / `main`，所有状态迁移集中到纯函数 `App.handle`
- 画布改为分页渲染（`InkDoc.plan_pages` + 每页一个全屏 `ui.canvas`）：普通笔画 `stride = 1`，新笔画装不下时新开一页而非抽稀整份文档；移除了“只画最后 230 笔”的截断逻辑。加入描边后每段占 2 条画布线段，页面预算由 250 段调为 120 段（共 240 条 ≤ 256）
- 工具栏改为顶部居中的图标化胶囊 HUD（OneNote 参考），清空/撤销/重做按页并可撤销；笔宽从固定曲线改为三档预设，颜色/笔宽选择都会切回画笔
- 橡皮擦、工具判断、笔宽计算统一走 `InkDoc` 方法；`InkDoc.undo` 改用 `stroke_count()`
- 反向时间戳（当前点时间早于上一点）按 0 间隔处理，避免无符号下溢
- 笔宽改为“有笔压按压力曲线/EMA 映射到当前档位 `MIN..=MAX`，否则按速度模拟”；`InkDoc.pointer_down/pointer_move/extend_pen` 与 `Msg.Down/Move` 增加可选 `pressure` 参数，随后 `Msg.Down/Move` 再增加 `pen: PenMods`
- 三档笔宽整体调细为 `0.35–2.6 / 0.6–4.6 / 1.0–7.8`，描边 `STROKE_OUTLINE_PAD` 由 1.3 调到 0.5；`render.paint_stroke` 用 Catmull-Rom 切线的二次贝塞尔（`quad_bezier`）平滑，每段仍只发一条画布线段，分页预算不变；`paint_page` 应用画布 pan
- 压感曲线常量集中到 `config.blood`（`PEN_PRESSURE_DEADZONE=0.012/GAMMA=0.75/SMOOTHING=0.6`，`POINT_MIN_DISTANCE=0.8`，新增 `HUD_HIT_MARGIN=4.0`）；笔输入从与时间戳配对的压力缓冲改为 512 项结构化无损队列，`main.blood` 每轮外层 drain 后只 `invalidate` 一次，鼠标 `canvas_reply` 不再附带笔压
- 主循环改为窗口只创建一次：首轮挂接全局热键、书写快捷键、点击穿透样式、压感子类、图标与托盘，模式切换时就地切换样式与快捷键、同步托盘提示并 `invalidate` 重绘，每轮外层先消费托盘命令再 drain 笔事件队列；`ToggleMode` 不再清零 `hot_handle`，退出时恢复原窗口过程并移除托盘图标
- `package.blood` 增加根包 FFI 配置（编译 `win/pen_win.c`、`win/icon_win.c`、`win/tray_win.c`、`win/page_win.c`、`win/shortcut_win.c`、`win/overlay_win.c` 并链接 `user32`、`shell32`）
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
- 修复按住笔侧键（`PEN_FLAG_BARREL`/`SECONDBUTTON`）时 Windows 清除 `POINTER_FLAG_FIRSTBUTTON` 导致临时橡皮只显示光标不擦除的问题：笔尖接触改为判定 `INCONTACT` 且非 `PEN_FLAG_INVERTED`，历史回放同步放宽；合成注入实测按住侧键可擦除整笔
- 修复侧键切换时正在进行的笔迹/平移跳变：侧键状态变化或平移开始当帧不回放旧合并历史样本，平移手势只回放带 `THIRDBUTTON` 的历史条目，松开侧键后发送悬停移动让临时橡皮/平移状态及时清除
- 修复数位板书写“太粗、粗细变化不明显、跟手差、像拉着直线段端点写字”的问题：笔输入改走无损队列，不再被 `ui` inbox 合并或每事件触发一轮探测绘制；压力曲线改用 `gamma 0.75` 展开常用中低压力段、笔宽与描边整体调细、最小采样间距降到 0.8，并让静止/点按加压更新最新点宽度；`WM_POINTERUPDATE` 历史回放后若无可回放点或仍在零压待分类则补喂当前样本，避免压力提升晚一帧
- 修复零压力接触的短按误落墨/误平移：零压短按与快速零压拖动/点按不产生笔迹也不移动画布；平移仅在持续 80ms 且位移 ≥ 6 逻辑像素后生效
- 修复 HUD 按钮悬停/按下无底色反馈、胶囊间隙点击落到画布的问题：按钮表面改由带样式外层 `col` 承载，胶囊 `row` 显式结束作用域后挂 `on_input(.Take)`；`hud_bounds` 下发给垫片使笔点按 HUD 正常、笔在 HUD 上悬停有反馈、胶囊间隙不落墨；`WM_POINTERUP` 只在擦除侧键曾按住时才补发清除用的无压移动，普通点按不再产生多余移动事件与重绘
- 修复启动应用后无任何可见反馈、退出后用户无法知晓的问题：启动时托盘图标加启动气泡告知运行状态，托盘提示跟随模式，左键/菜单可切换并退出，退出前显示退出气泡再移除图标
- 修复退出后（或同时存在两个实例时）按 `Alt+Z` 无响应的问题：根因是 `detach_tray` 展示退出气泡约 1.8 秒期间旧进程仍持有全局热键，立即重启的新实例 `RegisterHotKey` 失败后被静默忽略且永不重试；现在退出气泡前主动释放全局与书写热键，主循环每秒重试缺失组合（不打扰已成功组合），实测单实例 `Alt+Z`/`Esc` 往返、退出气泡期间重启与双实例接管均正常

## [0.1.0] - 2026-12-24

### Added

- 首个公开原型：Windows 全屏透明 `OverlayHud` 覆盖层，默认穿透
- 全局热键 `Ctrl+Shift+D` 切换书写/穿透（保留墨迹），`Ctrl+Shift+E` 切换橡皮
- 画笔、橡皮擦、撤销、清空、6 种颜色，顶部工具栏与窗口内快捷键
- 速度模拟笔宽（快细慢粗）
