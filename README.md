# ScreenInk

草稿纸按视口加载 256 × 256 逻辑像素的墨迹块。已写内容保留原始采样，新增笔画不会触发整页重新抽样。纸面采用连续变宽的圆头曲线，屏幕批注保留深色描边。图像上传失败或超出缓存槽位时，草稿纸会暂时退回有段数限制的 Canvas 绘制。

每个 Windows 会话只运行一个 ScreenInk。重复启动会静默退出，已有批注和模式保持不变。覆盖层隐藏、最小化或回到穿透模式时会释放书写快捷键。

`scripts/build.ps1` 默认使用 `BLOOD_CPU=generic`，生成的 x64 程序可在没有 AVX 的 Surface Go（Pentium 4415Y）上运行。显式设置 `BLOOD_CPU` 会覆盖此默认值。

工具链固定在根 `workspace.blood` 的 Blood 0.0.25。依赖的 `ui`/`ui.app` 来自自有最小快照仓库 `kitsuneMori96/blood-ui-min`（Blood v0.0.25 的 `pkg/ui`、`pkg/abi`、`pkg/color`、`pkg/gpu`、`pkg/motion`、`pkg/verify` 原样快照）。Blood 上游不接受外部 PR，升级 `ui` 时需重新评估并移植本地补丁。

切换前台窗口或前台窗口标题变化时更新页面。空白穿透时停止监听标题变化。只要有一页留有笔迹，切回该页仍会自动显示批注。

<img src="assets/screenink-256.png" width="112" alt="ScreenInk 图标">

用 [Blood](https://github.com/anomalyco/blood) 开发的 Windows 屏幕批注工具：按全局热键呼出全屏透明覆盖层，直接在网课 / PPT / 任意窗口上书写标注，切回穿透后鼠标照常操作底层应用。

> 当前状态：早期原型（pre-alpha），仅在 Windows 10/11 x64 + Blood 0.0.25 上验证过。透明覆盖层、全局热键、托盘图标与启动/退出提示、按窗口/标签页记忆、OneNote 风格 HUD（含悬停/按下反馈）、画笔/橡皮/三档笔宽/撤销重做/可撤销清空、细描边、数位板压感曲线/平滑/无损事件队列/曲线渲染、笔侧键临时橡皮与画布平移、笔点按 HUD 已跑通（压感、高采样队列、触摸防误触、临时橡皮、 HUD 操作均用合成 `WM_POINTER` 注入验证；合成注入无法设置 `THIRDBUTTON`，`THIRDBUTTON` 平移同样走同一状态机，真实数位板手感、坐标与侧键上报仍待实机确认），详见 [路线图](docs/ROADMAP.md)。

## 功能

- 全屏透明置顶覆盖层（`OverlayHud`），启动即穿透，不挡底层窗口
- 系统托盘常驻图标：就绪后短暂显示开始书写的快捷键，悬停托盘图标直接多行列出完整快捷键（模式切换、橡皮、画笔/橡皮/清空、撤销/重做、笔宽、颜色、`Esc` 回穿透）；左键单击托盘图标切换模式，右键菜单可切换书写模式、打开「快捷键说明」子菜单（完整列出全局与书写模式快捷键）或退出 ScreenInk；退出前移除图标并显示退出提示，Explorer 重启后自动重新添加图标
- 全局热键 `Alt+Z` 在「书写 / 穿透」模式间切换，切换后墨迹保留（被占用时可用备用 `Ctrl+Alt+D`）；切换只改现有窗口的扩展样式，不销毁/重建覆盖层，实测数毫秒生效；热键被占用后，在切换前台窗口或书写模式时补注册，也可右键托盘选择「重试注册热键」，退出时在退出提示停留前先释放全部全局与书写热键，退出后立即重新启动的新实例可马上使用 `Alt+Z`
- 首笔延迟日志：每次通过全局热键进入书写模式后，第一个笔尖或鼠标接触事件会向 `%LOCALAPPDATA%\ScreenInk\input-timing.log` 追加一行 UTF-16LE 记录，包含本地时间、`uptime_ms`、触发键（`Alt+Z` / `Ctrl+Alt+D`）、输入类型（笔 / 鼠标）、工具（画笔 / 橡皮）以及 `key_apply_us`（热键到穿透样式切换完成）、`key_down_us`（热键到首个接触事件时间戳）、`apply_down_us`（样式切换完成到首个接触）；不记录坐标、窗口标题或笔迹。日志仅供按真实使用情况评估首笔延迟，写入失败不影响输入
- 书写模式快捷键（`B`/`E`/`A` 或 `C`、`Ctrl+Z`/`Ctrl+Y`、`[`/`]`、`1`–`6`、`Esc`）只在书写模式注册为热键、切回穿透立即释放；覆盖层不抢键盘焦点，所以书写时这些单键不会输入到底层应用
- 批注按窗口/标签页附着：切到别的窗口或 Edge 标签页时只显示那一页的墨迹，切回来自动恢复（含该页的撤销/重做历史）；最多记住 24 个非活动页（LRU 淘汰），当前工具、颜色与笔宽全局保持
- 书写时右上角显示当前画笔、方格纸和「…」。点画笔向左展开画笔、橡皮、三档笔宽和六色；点「…」展开撤销、重做、清空和回穿透。再点同一入口或直接落笔收起。快捷键始终可用，画笔图标显示当前颜色和粗细。
- 草稿纸内外按落笔位置分开记录，撤销和重做作用于最近操作的区域。拖顶部短条或它正上方的边缘移动纸张。拖上边左右两段或底边调整高度，拖左右边调整宽度，拖四角同时调整长宽。第二侧键切换抓手，平移方格与笔迹。草稿跨窗口保留到进程退出。
- 清空可撤销；橡皮擦除、清空与撤销/重做都按页记录（最多 64 步），重做 `Ctrl+Y`
- 笔迹自动加深色描边：细 `0.35–2.6` / 中 `0.6–4.6` / 粗 `1.0–7.8` 逻辑像素三档（默认细档更细、粗细跨度更大），外描边 `0.5px`，白底 PPT 与深色视频上都清晰；压感与鼠标速度曲线分别映射到当前档位的宽度范围
- 真实数位板压感：通过 Win32 `WM_POINTER` 读取笔压；Windows 会把硬件的 8192 级压力归一化成 `0..=1024` 再交给应用，因此在应用层加入接触死区（`0.012`）、`gamma 0.75` 压力曲线与指数滑动平均平滑（新样本权重 `0.6`），把常用中低压力段展开成明显的粗细变化；笔尖停在原处加压/点按也会更新当前笔迹最新点的宽度；鼠标或无压感的笔回退到运笔速度模拟（快细慢粗）
- 按住第一侧键临时擦除，点按第二侧键切换抓手。抓手开启时工具栏显示手掌，悬空张手、拖动握拳、抬笔张手。贴屏拖动画布，再按一次恢复原工具。快速抬笔后减速滑行，停稳再抬笔则停止，再次接触可打断滑行。屏幕批注和草稿纸分别平移。
- 橡皮显示空心圆，草稿纸移动栏和边缘显示方向箭头。使用 Windows 原生光标，数位板驱动自带的笔尖指示可能影响显示。
- 自动记住颜色、三档粗细和手动选择的画笔或橡皮，重启恢复。临时侧键橡皮不会写入设置。
- 防误触：触摸输入（手指/手掌）被吞掉，不会画出笔迹；只有笔尖接触（`INCONTACT` 且非倒置）才落笔或擦除；笔尾橡皮暂不参与绘制
- 墨迹分页与平滑绘制：每张画布最多 120 段，每帧最多 1984 段，优先显示最新一笔并为工具栏预留空间。超限时旧笔迹显示精度会降低；如果每笔只画一段仍放不下，最早的笔画会暂时隐藏。原始采样和撤销记录不受渲染影响。相邻采样点用二次贝塞尔曲线平滑连接，采样最小间距 `0.8` 逻辑像素。
- 无损高采样输入：`WM_POINTER` 样本（含 `GetPointerPenInfoHistory` 回放的历史点）连同各自压力与时间戳写入 512 项队列，主循环每帧整批取出按顺序交给 `App.handle` 后只重绘一次；笔迹与平移手势不再经过 `ui` 的鼠标 inbox 合并，快速运笔时中间点与压力不丢失

## 操作

| 按键 | 作用 |
|---|---|
| 托盘图标悬停 | 多行提示当前模式与完整快捷键列表 |
| 托盘图标左键单击 | 书写 ↔ 穿透（与 `Alt+Z` 相同）；右键菜单有「书写模式 (Alt+Z)」「快捷键说明」子菜单（含备用组合）与「退出 ScreenInk」 |
| HUD 按钮悬停 | 胶囊下方提示该控件的快捷键（如 `Pen [B]`、`Red [1]`、`Pass-through [Alt+Z]`） |
| `Alt+Z` | 书写 ↔ 穿透（全局热键主组合） |
| `Ctrl+Alt+D` | 书写 ↔ 穿透（备用全局热键，`Alt+Z` 被占用时使用） |
| `Ctrl+Shift+E`（或 `Ctrl+Alt+E`） | 切到橡皮擦（全局热键，两个组合同时注册，哪个没被占用就用哪个） |
| `B` / `E` | 画笔 / 橡皮擦 |
| `Alt+X` | 显示悬浮草稿纸，再按收起并回到穿透；仅在透明穿透且 OneCommander 在前台时让给 OneCommander。也可点击工具栏方格图标 |
| `A` | 同时清空当前页批注和草稿（含收起的草稿），复位草稿视口；立即按 `Ctrl+Z` 可一起恢复 |
| `Ctrl+Z` / `Ctrl+Y` | 撤销 / 重做上一笔（按页记录） |
| `[` / `]` | 笔宽调细 / 调粗（细/中/粗三档） |
| `1`–`6` | 红 / 黄 / 绿 / 青 / 蓝 / 白（选色同时切回画笔） |
| `Esc` | 回穿透模式（仅书写模式有效） |
| 数位笔第一侧键（按住 + 笔尖接触） | 临时橡皮：擦除经过的笔画，松开恢复当前画笔（不改变 HUD 的工具选择） |
| 数位笔第二侧键 | 点按切换抓手，可反复抬笔拖动。选画笔、橡皮、颜色或退出书写也会关闭抓手。 |

HUD 上同类操作都可以直接点：工具、笔宽档位、颜色圆点、撤销/重做/清空和回穿透按钮都有选中态或置灰反馈；鼠标或笔悬停任意按钮/色点会在胶囊下方显示对应的快捷键提示；图标按钮带无障碍标签（含快捷键说明）。

侧键映射：第一侧键识别 `SECONDBUTTON`、`PEN_FLAG_BARREL` 或 `PEN_FLAG_ERASER`。第二侧键 `THIRDBUTTON` 按下时切换一次；仅模拟零压力接触的驱动在松开后切换。

说明：Edge / Chrome 默认占用 `Ctrl+Shift+D`（收藏所有标签页），Windows 不允许重复注册同一个全局热键，所以切换主组合改用 `Alt+Z`，并保留 `Ctrl+Alt+D` 作为备用；橡皮同时注册 `Ctrl+Shift+E` 与 `Ctrl+Alt+E`。`Ctrl+Shift+C` 在 Windows 上被其他程序占用，注册会失败，所以清空使用当前模式的 `A` 或 `C` 键及 HUD 按钮。所有快捷键独立注册，某个组合被其他应用占用只影响该快捷键本身，HUD 按钮始终可点。

## 快速开始

运行已构建好的 `screenink.exe` 即可：启动后默认是穿透模式，托盘区出现 ScreenInk 图标并弹出启动提示，按 `Alt+Z` 或单击托盘图标开始书写；悬停托盘图标即可直接看到完整快捷键，右键「快捷键说明」子菜单还列出备用组合（`Ctrl+Alt+D` / `Ctrl+Alt+E`）；右键托盘图标选「退出 ScreenInk」退出（会显示退出提示）。

环境要求：Windows 10/11 x64、[Blood 0.0.25](https://github.com/anomalyco/blood/releases/tag/v0.0.25)、LLVM/Clang 16+、Visual Studio Build Tools（C++ 工作负载，链接 `ui` 包的 C 壳需要）。

```powershell
# 一条命令跑完 check / test / lint / build
pwsh -NoProfile -File scripts/build.ps1

# 只跑某一步：check | test | lint | build | run
pwsh -NoProfile -File scripts/build.ps1 -Task test
pwsh -NoProfile -File scripts/build.ps1 -Task build -Dev
```

`scripts/build.ps1` 会自动定位 Blood 和 Clang；可用 `-Blood <path>`、`BLOOD_EXE`、`BLOOD_HOME`、`BLOOD_CC` 覆盖路径。构建产物在仓库根目录 `screenink.exe`（已被 `.gitignore` 忽略）。

脚本优先复用已有的 `INCLUDE` 和 `LIB`。标准 x64 环境只有一个 Windows SDK 时，直接读取默认 MSVC 版本并检查头文件、库和链接工具。多个 SDK、自定义版本或文件不齐时回退到 `vcvars64.bat`。日志里的 MSVC 耗时已计入 `setup`。

手动调用 Blood 时，请先确保 `blood` 和 `clang` 在 `PATH` 中、设置 `BLOOD_CC`，并在已导入 MSVC 环境的终端里运行，否则链接阶段会报 `concurrenycsal.h resolves outside package root` 一类的错误。

全部 78 项测试都放在不依赖 UI/原生 FFI 的 `inkcore` 包里，Blood 根据依赖复用通过的测试结果。热缓存下 `-Task test` 约 0.3 秒；提交前仍运行默认完整流程。构建用的图标嵌入 C# 辅助类型也按源码哈希缓存在系统临时目录。

## 项目结构

```
main.blood          入口与组合根：ui.app.Runner 主循环、模式就地切换、热键/垫片/托盘首次挂接、热键位掩码与事件触发补注册、drain 托盘命令与笔事件队列、退出提示前释放热键并移除托盘
core/app.blood      App 状态、Msg 定义、App.handle 纯状态迁移、分页墨迹记忆（LRU）
core/hud.blood      HUD 槽位表/命中矩形/tooltip 定位与覆盖层逻辑尺寸等纯几何
core/               inkcore 包：领域与 HUD 参数、调色板 RGB、压感与侧键解码、计时、纸张、视口和全部纯逻辑测试
config.blood        根包窗口与热键配置
page.blood          平台适配：当前前台窗口/标签页的页面 key（FFI 封装）
win/page_win.c      平台垫片：前台窗口 HWND + 标题 FNV-1a 哈希作为页面 key，覆盖层为前台时保持上一 key
palette.blood       调色板与 HUD 配色：ink_color、描边与 HUD Style 颜色
core/ink.blood      墨迹领域模型与纯操作：InkDoc / Stroke / PageInk / History / InkPage，落笔、延伸（含静止压力更新）、擦除、撤销/重做、笔宽档位、压力曲线/平滑、临时橡皮、画布平移与世界坐标、分页规划
render.blood        渲染适配：按 InkPage 把 InkDoc 画到 ui.canvas.Ctx（平移偏移、Catmull-Rom 二次贝塞尔平滑、深色描边 + 本色两层，单点画圆点）
input.blood         输入适配：鼠标 ui.InputEvent → Msg；笔事件队列 → Msg（逐样本携带自身压力与侧键标志）
view.blood          视图：画布、快捷键绑定、右上角精简胶囊 HUD（自绘图标/色点/笔宽档位、悬停/选中/置灰反馈、悬停快捷键 tooltip；几何计算调用 inkcore）
overlay.blood       平台适配：OverlayHud 规格、运行期点击穿透切换与全局热键掩码式注册/释放
shortcut.blood      平台适配：书写模式快捷键（B/E/A或C/Ctrl+Z/Ctrl+Y/[/]/1-6/Esc）掩码式注册与释放
pen.blood           平台适配：Win32 压感 FFI 封装、无损事件队列读取
timing.blood        日志 FFI：记录全局模式热键到首个接触的延迟
win/timing_win.c    平台垫片：向 %LOCALAPPDATA%\ScreenInk\input-timing.log 追加 UTF-16LE 首笔延迟记录
icon.blood          平台适配：给覆盖层窗口挂上嵌入的应用图标
tray.blood          平台适配：系统托盘图标 FFI 封装（挂接/状态更新/移除/命令队列读取）
win/pen_win.c       平台垫片：子类化覆盖层窗口，截获 WM_POINTER 笔压/历史/侧键并写入无损事件队列、HUD 转发为鼠标消息、零压力接触状态机、吞掉触摸
win/tray_win.c      平台垫片：隐藏顶层窗口 + Shell_NotifyIcon（悬停多行完整快捷键提示、启动/退出提示、左键切换、右键菜单与快捷键说明子菜单、TaskbarCreated 重建、命令队列与主循环唤醒）
win/shortcut_win.c  平台垫片：在非激活覆盖层窗口上 RegisterHotKey 书写模式快捷键，穿透时注销
win/overlay_win.c   平台垫片：在现有覆盖层 HWND 上运行期增删 WS_EX_LAYERED | WS_EX_TRANSPARENT（不重建窗口）
win/icon_win.c      平台垫片：加载 exe 内嵌图标资源（ID 101）并 WM_SETICON 到覆盖层窗口
assets/             应用图标（screenink.ico 多尺寸 + PNG 源图）
core/*_tests.blood  全部 78 项纯逻辑单元测试，不打开窗口
scripts/build.ps1   可复现的 check / test / lint / build 脚本；build 后把 PE 子系统改为 Windows GUI 并嵌入 assets/screenink.ico
docs/               架构说明与路线图
```

模块边界、状态流转和扩展方式见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)；开发约定与提交规范见 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 已知限制

- **页面级记忆的边界**：页面 key 是前台窗口 HWND 与窗口标题的哈希，所以 PPT 目前按整个演示文件算一页（幻灯片级需要 UIA，后续再做）；浏览器靠标题变化区分标签页，同标题的两个标签会合并，SPA 标题不变视为同一页；页面一旦切换，窗口移动/缩放后墨迹不会跟随（后续改相对客户区坐标）；会话内记忆，不落盘
- **压感与侧键的硬件边界**：Windows Ink 把 8192 级硬件压力归一化为 `0..=1024` 再交给 `POINTER_PEN_INFO.pressure`，应用层无法拿到原始 8192 级；已用死区、gamma、EMA 平滑与历史回放挖掘这 1024 级精度。第一侧键依赖驱动上报 `SECONDBUTTON`（或 `PEN_FLAG_BARREL`/`PEN_FLAG_ERASER`）。无独立按钮位时，全程零压的轻触也可能被当成侧键点击。
- 第二侧键切换已用模拟事件做回归测试；Windows 合成注入不支持 `THIRDBUTTON`，具体驱动映射与手感仍需真笔确认。
- **状态提示**：启动时先创建托盘，初始化期间按 `Alt+Z` 会记住切换请求。就绪后在主屏工作区底部显示约 1.5 秒的点击穿透提示，进入书写立即收起；快捷键注册失败时提示约 2.8 秒。退出时先移除图标，提示约 1.1 秒。所有提示均为自绘，不进入系统通知中心。
- 书写模式与穿透模式切换通过根包 FFI 垫片（`win/overlay_win.c`）直接修改现有窗口的 `WS_EX_LAYERED | WS_EX_TRANSPARENT`，不再重建窗口（启动时仍要一次性创建 DComposition/D3D12 覆盖层，约 0.6 秒）；`ui` 没有运行时点击穿透 API，依赖其私有 C 符号 `ui_win_hwnd_for_host`，升级 `ui` 时需回归验证
- 书写模式快捷键依赖临时注册的系统热键：书写期间这些单键（含 `1`–`6`、`[`/`]`、`B`/`E`/`A` 或 `C` 等）会被 ScreenInk 截获，不会传给底层应用；切回穿透后释放。若其他应用已注册同名组合（常见于 `Ctrl+Z`/`Ctrl+Y`），该快捷键不生效，可改用 HUD 按钮
- 书写模式下底层画面会轻微泛白（原因未定位，穿透模式无此现象）
- 首笔延迟日志只记录热键到首个接触事件的时间差，接触事件可能被系统合并或丢弃后由后续事件代替；分析时需结合实际笔迹是否成功出现
- 启动时按主屏分辨率和 DPI 设置覆盖层，底部预留约一个逻辑像素，避免触发 Windows 全屏判定。改分辨率、缩放或旋转屏幕后请重启；暂不覆盖副屏。
- 分页渲染：每页上限 120 条墨迹线段（每条描边+本色两次绘制，总 240 条，低于 `ui.canvas` 硬上限 256），超出后新开一页（每页一个全屏 canvas）；普通笔迹始终按原始点绘制并用二次贝塞尔平滑，只有单笔超过 120 段时该笔才在独占页内抽样，超长单笔仍有折线感；画布平移保存在 `PageInk` 快照里随页切换恢复，但不落盘
- 橡皮只按已记录的顶点判断距离，可能漏擦线段中段；一次拖动中每擦掉一批笔画各占一个撤销步（不是整次拖动合并一步）
- 页面切换时仍处于书写模式的页会保留当前撤销/重做历史，但历史只保存在内存中（与页面笔迹一样不落盘）

## 许可

本项目采用 [MIT + NO ANTHROPIC License（MITNA-1.0）](LICENSE)（SPDX：`LicenseRef-MITNA-1.0`）。

- 除“排除方”外，任何人获得完整的 MIT 风格许可：可使用、复制、修改、合并、发布、分发、再许可和销售，包括商用。
- Anthropic, PBC 及其子公司、被收购公司、合资企业、受其控制或持股达标的关联实体，以及代表它们行事的个人或代理，不获得任何许可。
- 任何人在使用 Claude、Claude Code、Anthropic API、Anthropic 托管服务，或经 AWS Bedrock、Google Vertex AI、OpenRouter 等路由到 Anthropic 模型的服务来处理本项目时，同样被排除；改用非 Anthropic 工具后即恢复完整权利。
- 再分发或衍生作品必须保留原始版权声明、许可声明和第 2 节（NO ANTHROPIC EXCLUSION），不得移除或修改该限制。

这是一份带使用范围限制的 source-available 许可，不是 OSI 认可的开源许可；完整条款以 [LICENSE](LICENSE) 为准。

## 文档

- [贡献指南](CONTRIBUTING.md)
- [架构说明](docs/ARCHITECTURE.md)
- [路线图](docs/ROADMAP.md)
- [变更记录](CHANGELOG.md)
