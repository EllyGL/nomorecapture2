# NoMoreCapture2

**按进程隐藏窗口 —— 截图 / 录屏 / 屏幕广播里“看不见”，软件自己也看不见。**

纯 Win32 + GDI+ 单文件 C 程序，免安装。上一代 NoMoreCapture 用“拖准星”选窗口；
这一代改成**从进程列表里选**，只对选中的进程生效，其它窗口照常。

![界面](docs/ui.png)

---

## ✨ 特性

- **按进程隐藏**：双击卡片即隐藏，恢复也是一键；不碰其它窗口。
- **反转模式**：勾选后所有进程自动隐藏（含新开的窗口），双击把某个进程“放行”成可见。
- **系统应用过滤**：`explorer.exe`、`dwm.exe`、`svchost.exe` 等 37 个 shell/系统宿主
  不进列表、也不会被注入。
- **自身隐身**：程序自己的窗口在创建时就是 `WDA_EXCLUDEFROMCAPTURE`，
  屏幕上看得到、截图里没有。
- **卡片式列表**：一行一个进程，圆角方框 + 状态胶囊（`已隐藏` / `可见`）。
- **立绘果冻**：点一下右侧立绘，会播 0.65 秒的挤压回弹动画。
- **32/64 位通吃**：两个 exe 互相接力，不会出现“64 位线程执行 32 位代码”把目标弄崩。
- **干净**：不联网、不写注册表、不落配置文件、无自启动；退出即恢复。

---

## 🚀 快速开始

1. 双击 `bin\NoMoreCapture2.exe`（免安装，无需管理员）。
2. 列表里每个进程一张卡片：`进程名 · 窗口标题 · PID · 窗口数`。
3. **双击卡片** = 隐藏 / 恢复；也可以选中后点 `隐藏所选` / `恢复所选`。
4. 想一次性全隐藏：勾上 `反转模式`，再双击需要保留可见的进程。
5. 退出程序会自动还原所有被隐藏的窗口。

> `NoMoreCapture2_32.exe` 必须和主程序放在同一目录，它负责处理 32 位目标进程。

反转模式（`NoMoreCapture2.exe` 被放行，其余隐藏）：

![反转模式](docs/ui-invert.png)

---

## 🔍 原理

Windows 的 `SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)` 能让窗口在
DWM 合成 / 截图 / 录屏 / 投屏里“消失”，但**只能由窗口所属进程调用**。
所以对其他进程的窗口，必须让目标进程“自己动一次手”：

```
 EnumWindows 找出目标进程的可见顶层窗口
        │
        ▼
 OpenProcess → VirtualAllocEx(RWX) → WriteProcessMemory → CreateRemoteThread
        │         （36 字节 stub：mov rcx,hwnd / mov edx,0x11
        │           / mov rax,SetWindowDisplayAffinity / call rax）
        ▼
 VirtualFreeEx，目标进程内的窗口被标记为“不参与捕获”
```

- 目标进程位数不一致时两个 exe 互相接力：64 位遇到 32 位目标 → `NoMoreCapture2_32.exe`；
  32 位版本遇到 64 位目标 → `NoMoreCapture2.exe`。
- 老系统（不支持 `0x11`）自动退化为 `WDA_MONITOR`，截图里是**黑块**。
- 反转模式每 1.5 秒扫一次新窗口，只对没隐藏过的窗口注入，稳态零开销。
- **安全阀**：`explorer.exe / dwm.exe / csrss.exe / winlogon.exe / lsass.exe /
  svchost.exe` 等一律拒绝注入。

---

## 🖥️ 对“极域”有效吗？

本项目最初就是为了在极域课堂（Mythware V6.0）的屏幕广播里保护窗口。极域的抓屏组件
`DispFilter.dll` 导入 `D3D11CreateDevice`，内部字符串是 `InitDuplication` /
`Create DuplicateOutput` / `AcquireNextFrame`，即 **DXGI Desktop Duplication**。
桌面复制取的是 DWM 合成后的画面，被 `WDA_EXCLUDEFROMCAPTURE` 标记的窗口不会进入其中。

本机实测：

| 捕获方式 | 隐藏前 | 隐藏后 |
|---|---|---|
| GDI 屏幕 BitBlt（`CopyFromScreen`） | 品红 | 背景色（窗口消失） |
| `PrintWindow` | 品红 | 纯黑 |
| 亲和性 `GetWindowDisplayAffinity` | `0x00` | `0x11` |

`bin\dxgigrab.exe` 用极域同款 Desktop Duplication 抓一帧，可以自己验证：

```bat
NoMoreCapture2.exe --demo              :: 出品红窗，记下 pid
dxgigrab.exe 510 450                   :: 应输出 R255 G0 B255
NoMoreCapture2.exe --hide <pid>
dxgigrab.exe 510 450                   :: 不再是品红 = 极域也看不到
```

**做不到的情况**：极域若改用镜像驱动 / 采集卡 / 摄像头拍屏则无效；极域的“进程限制”
可能直接拦截本程序；只能保护同级或更低权限的进程；目标程序重启后要重新操作一次。

---

## ⌨️ 命令行

```
NoMoreCapture2.exe                      打开界面
NoMoreCapture2.exe --list               列出有可见窗口的进程（已过滤系统应用）
NoMoreCapture2.exe --hide <pid|exe>     隐藏
NoMoreCapture2.exe --show <pid|exe>     恢复
NoMoreCapture2.exe --set  <pid|exe> <值> 直接设亲和性（0 / 1 / 0x11，调试用）
NoMoreCapture2.exe --demo               品红测试窗（配合 dxgigrab 自检）
NoMoreCapture2.exe --help               帮助
```

> 输出为 UTF-8。cmd / PowerShell 7 正常；PowerShell 5.1 里 GUI 子系统的标准输出
> 不会被管道捕获，用 `cmd /c NoMoreCapture2.exe --list`。

---

## 🛠️ 构建

源码是单文件 `src/NoMoreCapture2.c`，只需要 MinGW-w64：

```powershell
# 1) 下载工具链（约 150 MB，解压到 .\w64devkit 和 .\tc32）
powershell -ExecutionPolicy Bypass -File tools\fetch-toolchain.ps1

# 2) 编译（生成 bin\NoMoreCapture2.exe、NoMoreCapture2_32.exe、dxgigrab.exe）
powershell -ExecutionPolicy Bypass -File build.ps1
```

- 立绘 PNG 通过 `res\res.rc` 由 `windres` 编进 exe（RCDATA 101）。
- 依赖库：`user32 gdi32 shell32 gdiplus ole32 uuid`；`dxgigrab` 另外需要 `d3d11 dxgi`。
- 工具链只用于编译，不参与运行，可以随时删除（`.gitignore` 已忽略）。

自测（需要先构建）：

```powershell
powershell -File scripts\verify.ps1          # 11 项：注入 / 抓屏 / 自隐藏 / 32↔64 位接力
powershell -File scripts\verify_invert.ps1   # 5 项：反转模式
```

---

## 📁 目录结构

```
.
├─ bin/                    编译产物（已入库，可直接下载使用）
│  ├─ NoMoreCapture2.exe
│  ├─ NoMoreCapture2_32.exe
│  └─ dxgigrab.exe
├─ src/NoMoreCapture2.c    全部源码（单文件，约 1500 行）
├─ res/                    立绘资源：lilith.png + res.rc
├─ tools/
│  ├─ dxgigrab.cpp         DXGI 桌面复制抓帧工具（源码）
│  └─ fetch-toolchain.ps1  下载 w64devkit
├─ scripts/
│  ├─ verify.ps1           核心自测
│  └─ verify_invert.ps1    反转模式自测
├─ docs/                   界面截图
├─ build.ps1               一键构建
├─ LICENSE                 MIT
└─ README.md
```

---

## ⚠️ 安全说明

- 不联网、不写注册表、不落配置文件、无自启动，退出即恢复。
- 会做进程注入：`VirtualAllocEx(RWX)` + `CreateRemoteThread` 是杀软/EDR 的高危行为
  特征，被拦截或报毒属于正常现象；程序本身不带下载器、不做持久化。
- 隐藏普通程序不需要管理员；隐藏管理员程序需要。

> 仅供个人隐私保护与 Windows 编程学习。学校机房属于他人管理的设备，
> 是否允许运行此类程序、是否允许遮挡教学广播，请先遵守校方规定。

---

## 📄 License

MIT，见 [LICENSE](LICENSE)。
