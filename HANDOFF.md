# ScreenInk 交接

- `origin/main` 已推送 `0fc4a7d`：书写模式始终保留 `Alt+X`；仅在透明穿透且 OneCommander 在前台时让出。由前台事件和模式切换驱动，无新增轮询。入口：`win/overlay_win.c`、`main.blood`。
- 完整构建、78 项测试和 lint 均通过。MSI 仍运行上一版 `af7aac9`；新版构建在 `C:\Users\Administrator\AppData\Local\Temp\opencode\screenink-paper-mode.exe`。替换前保留用户未保存笔迹，不擅自结束实例。
- 待实测：书写中切到 OneCommander → 写一笔 → `A` 清空 → 撤销恢复。若失败，分别验证工具栏清空和 `A`，排查书写热键注册（`shortcut.blood`）及页面上下文（`main.blood` / `app.blood`）。另确认 `Esc` 回穿透后立即让出 `Alt+X`，切走后能重新打开草稿纸。
- 后续：用前台及标题变化事件替代页面轮询，移除其他热键的周期重试；见 `docs/ROADMAP.md`。
