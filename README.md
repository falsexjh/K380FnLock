# K380 Fn Lock

适用于 Windows 10/11 和通过蓝牙直连的原版罗技 K380（HID 046D:B342）。Release 提供 Windows x64 单文件 EXE。双击运行后在通知区域常驻，默认使用当前用户权限，无需另装运行库或罗技软件。

## 托盘

左键或右键点击图标，菜单只有两个选项：

- **开机启动**。勾选后在当前 Windows 用户登录时运行。启用前请将 EXE 放到固定位置。移动 EXE 后可从新位置运行并重新勾选。
- **Fn 锁定**。勾选对应标准 F1～F12，取消勾选对应键盘默认的多媒体功能。切换确认后，工具记住这次选择，在程序启动、K380 蓝牙重连或电脑唤醒后重新应用。

悬停显示第一行「k380 fn lock」，第二行「状态：lock」或「状态：unlock」。闭锁为橙色，开锁为青色。键盘未连接或状态无法确认时图标为灰色。成功切换后显示简短系统提示，提示是否弹出取决于 Windows 的通知设置。

从 v1.0.0 升级后，使用新版切换一次 Fn Lock 或运行一次 --enable / --disable，即可保存想要恢复的模式。悬停时程序按需读取键盘，图标显示键盘报告的状态。

图标若位于隐藏区域，请点 Windows 任务栏的「显示隐藏的图标」箭头。

## 快捷键

默认是 Ctrl+Alt+F11。Microsoft 将 F12 保留给调试器。多媒体模式下，若 F11 键发出的是音量指令，需要同时按 Fn。也可以将快捷键改为两种模式下皆可直接按的组合，例如 Ctrl+Alt+K。<https://learn.microsoft.com/en-us/windows/desktop/api/winuser/nf-winuser-registerhotkey>

如需修改，在 %LOCALAPPDATA%\K380FnLock\settings.ini 创建以下内容，然后退出并重启程序：

~~~ini
[Hotkey]
Modifiers=Ctrl+Alt
Key=K
~~~

修饰键可用 Ctrl、Alt、Shift、Win，无空格，用 + 连接。Key 支持 A–Z、0–9、F1–F24（F12 除外），设为 Off 可关闭快捷键。Windows 的 RegisterHotKey 没有独立的 Fn 修饰符。本工具没有绑定 Fn+Esc。可在实体键盘上前后分别执行 --status，检查特定固件是否在键盘内部处理该组合键。<https://support.logi.com/hc/en-us/articles/360024158554-Getting-started-K380-Multi-Device-Bluetooth-Keyboard>

开机启动由托盘选项写入当前用户的 Windows Run 项。Windows「启动应用」中的禁用设置可覆盖登录启动。INI 保存快捷键和最近确认的选择（[Keyboard] 中的 Mode）。

## 命令行

在 PowerShell 中，将 GUI 程序的输出接入管道可同步等待结束：

~~~powershell
.\K380FnLock.exe --status | Out-Host
.\K380FnLock.exe --enable | Out-Host
.\K380FnLock.exe --disable | Out-Host
.\K380FnLock.exe --toggle | Out-Host
.\K380FnLock.exe --exit | Out-Host
~~~

--enable 锁定，--disable 解锁，--toggle 先读取设备再切换。前三个切换命令成功时输出读回状态，--status 直接报告读回状态。--exit 关闭托盘实例，也可用来重启并加载新的快捷键配置。命令行操作无需后台实例。GUI 运行时只有一个托盘实例。

| 退出码 | 含义 |
| --- | --- |
| 0 | 成功 |
| 2 | 参数错误 |
| 3 | K380 未连接 |
| 4 | 功能不兼容或无法读回 Fn Lock 状态 |
| 5 | HID 或系统操作失败 |
| 6 | 另一项 K380 操作仍在执行 |

如果设备明确表示无法读取状态，--enable 和 --disable 可发送指定状态，但只收到写入响应时仍会报告无法读回并返回 4。自动切换需要已知状态，托盘也只在设备确认后显示锁定或解锁。

## 构建 Release

需要 CMake 3.20+、支持 C++17 的 MSVC 或 MinGW-w64 以及 Windows 系统头文件和库。解压源码，在项目目录运行：

~~~powershell
.\build-release.ps1
~~~

Visual Studio 生成器将 EXE 放在 build-release\Release。MinGW-w64 可在编译器和 Ninja 均加入 PATH 后运行：

~~~powershell
.\build-release.ps1 -CMakeArgs @('-G', 'Ninja', '-DCMAKE_CXX_COMPILER=g++')
~~~

Ninja 将 EXE 放在 build-release。Release 静态链接编译器运行库，使用 Windows 自带的系统 DLL（含系统 UCRT）。程序不联网，不安装驱动。 

## HID++ 实现

Windows 将此 K380 的 HID++ 短报告和长报告放在同一设备的两个顶层集合下。程序校验 VID/PID、集合用途、报告长度及共同的 Windows PnP 父节点，用 0x10 写入、用 0x11 接收响应。每次操作先从 HID++ Root 查询功能索引，优先使用 0x40A2，必要时查询 0x40A0。功能 0 读取反转状态，功能 1 设置，随后再次读取确认。0 表示标准功能键，1 表示多媒体键。

K380 固件在蓝牙重连后可能恢复多媒体模式。Windows 仍可能保留 HID 设备接口，因此工具也接收 K380 对应的蓝牙连接事件。重连后等待 HID 通道就绪，再检查并按需恢复已保存的选择。恢复最多重试两次。空闲时等待 Windows 消息。<https://learn.microsoft.com/en-us/windows/win32/bluetooth/bluetooth-and-wm-devicechange-messages>

四个指定项目均可访问，示例都使用原版 K380 的 HID++ 写入，前三者和 setfnlock 的硬件标识相符。本实现仅参考设备与协议资料，源码独立编写。

- dheygere 的 Windows 示例使用 HIDAPI 和固定索引发送短报告，仓库根目录未见许可证文件。<https://github.com/dheygere/k380-fn-lock-for-windows/blob/main/main.c>
- mribbons 的命令行示例也使用短报告，README 标注 MIT，所见根目录未列出单独的 LICENSE 文件。<https://github.com/mribbons/k380fnlk>
- aimatochysia 使用 Python 变量跟踪切换，仓库标注 GPL-3.0。<https://github.com/aimatochysia/K380-Fn-Lock>
- AnmSleepalone 使用 Rust/Tauri 和 HIDAPI，仓库根目录未见许可证文件。<https://github.com/AnmSleepalone/setfnlock/blob/main/src-tauri/src/setfn.rs>
- Logitech 的公开功能目录和 Solaar 的 K380 实机记录确认了 0x40A2。<https://github.com/Logitech/cpg-docs/blob/master/hidpp20/README.rst> <https://github.com/pwr-Solaar/Solaar/issues/1671>

## 验证

在 Windows 11 x64 上，用已连接的 K380 实测了四个命令、参数错误退出码、Ctrl+Alt+F11 全局切换和托盘单实例。新版用隔离配置验证了键盘处于 unlock 时，启动托盘会恢复保存的 lock。实机关闭键盘电源再打开后，状态读回为 lock，不按 Fn 时 F12 也不再调高音量。

| 指标 | 实测 |
| --- | --- |
| v1.0.1 EXE 大小 | 248,832 字节（243 KiB） |
| v1.0.0 的 20 秒空闲采样 | CPU 时间增加 0.00 ms |
| v1.0.0 私有工作集 | 1.34 MiB |
| v1.0.0 私有提交量 | 2.57 MiB |
| v1.0.0 总工作集（含共享页） | 11.82 MiB |

专属内存低于 5 MiB，总工作集超过 5 MiB。内存为单机采样。

仍需在桌面手动复核：

1. 左键和右键各打开一次托盘菜单，检查只有两项。点击「Fn 锁定」后悬停，确认文本、勾选和图标一致。
2. 在两种模式下分别按 F12 和 Fn+F12，确认标准功能键与音量键对应正确。测试 Fn+Esc 前后可读一次 --status。
3. 从系统休眠唤醒后，检查状态和图标是否重新同步。断开时可运行 --status 验证退出码 3 或设备超时 5。
4. 勾选「开机启动」，注销后再登录，确认程序出现在托盘。取消勾选可关闭该设置。
