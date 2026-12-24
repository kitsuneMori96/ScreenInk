# ScreenInk

用 [Blood](https://github.com/anomalyco/blood) 写的屏幕批注原型：在 Windows 上用全局热键呼出全屏透明覆盖层，直接在网课 / PPT / 任意窗口上书写标注，切回穿透后鼠标操作不受影响。

> 状态：pre-alpha 原型。仅验证过 Windows 10/11 x64 + Blood 0.0.22。

## 功能

- 全屏透明置顶覆盖层（`OverlayHud`），默认穿透，不挡底层窗口
- 全局热键 `Ctrl+Shift+D` 在「书写 / 穿透」间切换，墨迹保留
- 画笔、橡皮擦、撤销、清空、6 种颜色，顶部工具栏可点
- 笔迹粗细按划线速度模拟（快细慢粗）

| 按键 | 作用 |
|---|---|
| `Ctrl+Shift+D` | 书写 ↔ 穿透 |
| `B` / `E` | 画笔 / 橡皮擦 |
| `C` | 清空 |
| `Ctrl+Z` | 撤销上一笔 |
| `1`–`6` | 红 / 黄 / 绿 / 青 / 蓝 / 白 |
| `Esc` | 回穿透模式 |

## 构建与运行

需要 Blood 0.0.22、LLVM/Clang，以及 MSVC 生成工具（链接阶段需要 `vcvars64.bat` 的环境变量）。

```powershell
$env:PATH = "C:\Users\Administrator\AppData\Local\Programs\Blood\bin;D:\soft\SDK\llvm_admin\LLVM\bin;$env:PATH"
$env:BLOOD_CC = 'D:\soft\SDK\llvm_admin\LLVM\bin\clang.exe'
# 先从 vcvars64.bat 导入 INCLUDE / LIB / LIBPATH / PATH / WindowsSdkDir / WindowsSDKVersion / VCToolsInstallDir / UCRTVersion

blood check
blood test
blood build screenink.main -o screenink.exe
```

## 已知限制

- **没有真实笔压**：Blood `ui` 包的 `InputEvent` 不暴露压力 / 指针设备类型，当前用速度模拟；数位板压感需要 FFI 走 Win32 `WM_POINTER`，或修改 `ui` 包源码
- 切换书写 / 穿透会重建覆盖层窗口（`ignores_mouse` 是开窗属性）
- 画布每帧上限 256 条线段，长笔迹会按步长抽样
- 书写模式下底层画面会轻微泛白
- `Ctrl+Shift+C` 全局热键注册失败（被占用），清空请用按钮或 `C`
