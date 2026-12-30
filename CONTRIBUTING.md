# 贡献指南

ScreenInk 还处在早期阶段，目标是小而清晰：领域规则可单测、平台适配层保持薄、每次改动都能被一条命令验证。下面这些约定请和代码一起维护。

## 开发环境

- Windows 10/11 x64，PowerShell 7（`pwsh`）
- [Blood 0.0.25](https://github.com/anomalyco/blood/releases/tag/v0.0.25)（根目录 `workspace.blood` 已用 `toolchain` 固定）
- LLVM/Clang 16+（`BLOOD_CC` 指向 `clang.exe`）
- Visual Studio Build Tools，勾选「使用 C++ 的桌面开发」

## 日常命令

```powershell
pwsh -NoProfile -File scripts/build.ps1              # check + test + lint + build
pwsh -NoProfile -File scripts/build.ps1 -Task test   # 内循环：只跑测试
pwsh -NoProfile -File scripts/build.ps1 -Task lint   # 只 lint 本仓库的 .blood 文件
pwsh -NoProfile -File scripts/build.ps1 -Task build -Dev   # -O0 且保留 dbg 输出
```

日常开发建议在同一个 PowerShell 7.3+ 会话里直接调用脚本。首次测试或构建会导入 MSVC 环境，后续调用复用它。按改动选择命令：

```powershell
./scripts/build.ps1 -Task check                    # 快速检查 Blood 代码
./scripts/build.ps1 -Task test -TestFilter paper   # 按名称子串筛选，核对 picked 数量
./scripts/build.ps1 -Task pen                      # 直接用 Clang 编译并运行无窗口笔输入回归
./scripts/build.ps1 -Task quick                    # 生成 $env:TEMP\ScreenInk-dev.exe
```

`quick` 使用 `--dev`，省略 GUI 子系统修改和图标嵌入，启动时可能显示控制台。验证托盘图标和发布行为请使用 `build`。多个工作区并行时请用 `-OutFile` 分开输出。`[time]` 分别记录环境准备、Blood 命令和脚本总耗时。

- 提交前必须跑通 `scripts/build.ps1`（四项全过）。
- 临时文件、日志、截图只写到系统临时目录，不提交到仓库。
- 不要直接修改 `.blood/pkgs/` 里的依赖缓存；需要改 `ui` 行为时按 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) 的扩展点处理，并先记录决策。

## 提交规范

- 提交信息用中文 [Conventional Commits](https://www.conventionalcommits.org/zh-CN/)：`feat:`、`fix:`、`refactor:`、`docs:`、`test:`、`chore:`、`perf:`。
- 一次提交只做一件事；重构与行为变更分开提交，方便 review 和回退。
- 每个可交付的改动在检查通过后直接提交并推送；不要 force push `main`，不要遗留未推送的提交。
- 较大的改动先开分支或 issue 说明动机，再动手。

## 代码约定

### 文件与命名

- 根目录用 `namespace screenink`，`core/` 用 `namespace inkcore`。根包通过 `inkcore.` 访问公开接口。
- 文件名、函数名、字段名用 `snake_case`；类型与枚举变体用 `UpperCamelCase`；测试文件统一 `*_tests.blood`。
- 某个前缀的文件达到 3 个及以上时，再折叠进同名子目录（Blood 风格指南建议），目前保持扁平。
- 单个文件只承担一个职责；文件顶部写一段简短注释说明边界。

### 分层与依赖方向

1. `core/` 保存纯数据与规则，禁止依赖 UI 和原生 FFI。`core/palette.blood` 提供颜色 id 和 RGB，根目录 `palette.blood` 转换为 `ui.Color`。
2. `render.blood`、`input.blood`、`overlay.blood`、`shortcut.blood`、`pen.blood`、`tray.blood`、`view.blood`、`win/*.c`：适配层。只做格式转换与平台调用，不写领域规则。`pen.blood` 是 Win32 笔输入 FFI 边界，`win/pen_win.c` 只负责子类化生命周期、`WM_POINTER` 到无损事件队列的转换、HUD 转发与零压力接触状态机；`tray.blood` + `win/tray_win.c` 只负责托盘图标、提示、菜单与命令队列；`shortcut.blood` + `win/shortcut_win.c` 只负责书写模式快捷键热键的注册与释放；`overlay.blood` + `win/overlay_win.c` 只负责覆盖层窗口规格与运行期点击穿透样式；笔宽曲线等规则留在 `core/ink.blood`。
3. `core/app.blood`：`Msg`、`App` 和唯一的纯状态迁移函数 `App.handle`。
4. `main.blood`：组合根与 `ui.app.Runner` 主循环，不承载业务规则。

禁止反向依赖：`core/ink.blood` 不得引用 `ui.WindowHost`、`ui.InputEvent` 或 `Msg`；适配层不得绕过 `App.handle` 直接改 `App` 字段。

### 状态与消息

- 所有用户可见的状态变化都走 `App.handle`；新增消息先加 `Msg` 变体、在 `handle` 中补分支，再在 `core/app_tests.blood` 补测试。
- 工具、颜色、当前笔迹、撤销/清空规则属于 `InkDoc`；模式、热键句柄、窗口模式记录属于 `App`。
- 枚举用 `@derive(Copy, Eq, Show)`；跨文件使用的字段和函数标 `pub`，仅本文件使用的辅助函数标 `priv`（私有方法留在本文件内，由公开方法或同文件自由函数调用）。

### 常量与魔法数字

- 可调参数集中在 `core/config.blood`（领域与 HUD 几何）或 `config.blood`（根包平台）；颜色 id/RGB 在 `core/palette.blood`，`ui.Color` 包装在 `palette.blood`。
- 新增颜色：加 `INK_*` 常量、`ink_color` 分支、`INK_COUNT`，补 `core/palette_tests.blood`，再在 `view.blood` 加按钮/按键并在 README 快捷键表登记。
- 只有 0/1、调色板 RGB、空字符串等自解释字面量允许直接写在逻辑里。

### 错误与失败

- Blood 的 `Vec.pop` / `Vec.remove` 等会 `fails`，必须显式处理；不允许用 `let _ =` 静默吞掉可能失败的结果（热键注册、`attach_pen` 的窗口尚未就绪这类已明确记录为可忽略的除外，需写注释说明原因）。
- `package.blood` 的 `ffi.windows.c_sources` 是仓库内唯一的 C 入口；`win/pen_win.c` 依赖 `ui` 私有 C 符号 `ui_win_hwnd_for_host`、`blood_ui_now_ns`、`blood_ui_ui_scale` 与 `ui_win_post_wake`，`win/shortcut_win.c`、`win/page_win.c`、`win/overlay_win.c` 依赖 `ui_win_hwnd_for_host`，`win/tray_win.c` 依赖 `ui_win_post_wake` 并链接 `shell32`；升级 `ui` 或工具链时要做压感/队列、HUD 操作、托盘、页面 key、快捷键与免重建模式切换回归（见 `docs/ARCHITECTURE.md`）。
- 宿主时间戳等外部输入不可信：使用前做边界处理（参考 `extend_pen` 的反向时间戳处理），并写测试固定行为。

### 测试

- 纯逻辑（领域运算、状态迁移、调色板、HUD 几何）都要有单元测试，全部放在 `core/*_tests.blood`；测试不得打开窗口或依赖系统状态，也不要放回根包（会触发原生链接并禁用结果缓存）。
- 测试名用英文小写行为描述（如 `undo removes one stroke at a time and ends the gesture`），一个测试只验证一类行为。
- 浮点比较用容差（`core/ink_tests.blood` 的 `approx`；其他测试文件的辅助函数因同命名空间不重名，分别叫 `approx_app`、`approx_pen`、`approx_view`、`approx_hud`），不要直接 `==` 字面量。
- 修 bug 先写能复现的失败测试，再修到通过。
- 涉及窗口、热键、透明穿透、压感的改动无法自动测时，在提交信息或 PR 中贴出实机验证步骤与结果（窗口样式、探针场景、截图路径等）。压感可用 `CreateSyntheticPointerDevice(PT_PEN, ...)` + `InjectSyntheticPointerInput` 注入合成笔做端到端探针，不需要真实数位板；触摸误触场景可用同法注入 `PT_TOUCH`。

### 文档同步

- 用户可见行为变化：更新 `README.md`（功能、快捷键表、已知限制）。
- 设计或边界变化：更新 `docs/ARCHITECTURE.md` 的模块说明与决策记录。
- 完成路线图条目：在 `CHANGELOG.md` 的 `Unreleased` 下记录，并更新 `docs/ROADMAP.md` 勾选状态。
- Blood 版本升级：更新根 `workspace.blood` 的 `toolchain`、`package.blood` 的依赖与 `package.lock`、README 与 AGENTS 中的版本描述，并在 CHANGELOG 记录。

## 提交前检查清单

- [ ] `pwsh -NoProfile -File scripts/build.ps1` 全绿（check / test / lint / build）
- [ ] 新行为有对应测试，修 bug 有回归测试
- [ ] 没有把 `.blood/`、`*.exe`、`*.pdb`、日志、截图或临时探针加入暂存区
- [ ] 用户可见变化已同步 README / CHANGELOG / 架构文档（如适用）
- [ ] 提交信息符合中文 Conventional Commits，改动范围单一
