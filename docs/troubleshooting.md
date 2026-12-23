# 排障指南

## 1. 错误码

| 码 | 含义 | 处理建议 |
|---|---|---|
| E1001 | 目标 exe 不存在 | 检查路径；路径含空格时在 CLI 用引号括起 |
| E1002 | PE 位数识别失败 | 非法 PE、文件被占用或权限不足；确认是 32/64 位 Windows 可执行文件 |
| E1003 | 注入失败（`VirtualAllocEx` / `WriteProcessMemory` / `CreateRemoteThread` / 等待超时） | 确认目标未被保护/反注入；杀软可能拦截远程线程；以管理员身份重试 |
| E1004 | 远程 `LoadLibraryW` 返回 0 或模块未出现 | payload 路径不可达、被拦截，或 payload 初始化失败；查看诊断 |
| E1005 | 目标启动后秒退 | 可能原因：单实例锁仍生效（Race/Isolated/Both 无 Hook）、Hook 导致崩溃、隔离环境不被目标接受；看退出码与诊断。Weixin 等程序请改用 Inject + namedObjects |
| E1006 | 已有残留实例，Race 必败 | 改用 `Inject`，或先结束旧实例；`--cli instances --exe ...` 可查看 |
| E1007 | UWP / Store 应用不支持 | 直接不支持，无规避方案 |
| E1008 | 内嵌 payload 资源缺失或写入失败 | 使用完整构建的 `MultiOpen.exe`；检查 `%LOCALAPPDATA%\MultiOpen\runtime` 写权限与杀软 |
| E1009 | 32 位辅助进程失败 | 见日志中的 helper 状态码（1 参数 / 2 非 x86 / 3 CreateProcess / 4 VirtualAllocEx / 5 WriteProcessMemory / 6 CreateRemoteThread / 7 注入等待超时 / 8 LoadLibrary 返回 0 / 9 模块未加载 / 12 恢复超时） |
| E1010 | 进程枚举失败（保留） | 通常为 Toolhelp 快照失败 |
| E1011 | 创建进程或构造环境块失败 | 检查目标路径、权限、工作目录；错误号见日志 |

## 2. 常见问题

### 2.1 启动后立刻闪退（E1005）

1. 先把模式换成 `Inject`，只开 `namedObjects`（默认）重试。
2. 若仍秒退，打开 `诊断模式`（或 `--diag`），观察日志中的 Hook 调用：
   - 完全没有记录：payload 未加载或 `ProcessGroup`/`MultiOpenHooks` 未传入（检查进程是否秒退在注入之前）。
   - 改名后返回 `0xC0000034`（`STATUS_OBJECT_NAME_NOT_FOUND`）：程序先 `Open` 再 `Create`，第二次调用带后缀找不到对象是预期；若程序因此退出，请尝试在配置里保持该 Hook 关闭。
   - 返回 `0xC0000035`（`STATUS_OBJECT_NAME_COLLISION`）：改名冲突，检查组号是否与旧实例重复。
3. 逐个关闭其他 Hook 定位（`fileStrongMode`、`registry`、`windowHook` 风险较高）。

### 2.1.1 Weixin 等程序：Isolated / Both 启动即退出（E1005，退出码 4294967295）

日志特征：

```
[启动] D:\wx\rj\Weixin\Weixin.exe × 3，模式=Isolated，Hook 掩码=0x1
[E1005] 实例 1 (PID=...) 启动后秒退，退出码 4294967295 (0xFFFFFFFF)
```

- `Isolated` / `Both` / `Race` **不注入 payload**，只改变数据目录或并发启动；如果目标用命名互斥体、窗口、进程枚举做单实例判断（Weixin 就属于这一类），新实例仍会被拒绝，退出码常见为 `0xFFFFFFFF`（-1）。
- 正确做法：改用 **Inject + namedObjects**（Weixin 实测 3 实例可同时运行）；若仍被窗口/进程检测挡住，再叠加 `windowHook`、`hideFromEnum`（或直接 `--hooks all`）。
- 残留检测会把已存在的 Weixin 进程也算进去，所以 `Race` 会报 E1006；这是预期行为，不代表 Inject 不可用。
- 升级到 v0.1.1 后，`registry` 开关不再改名 `\Registry\Machine`、`\Registry\User\<SID>` 等 hive 根；`NtCreateSection` / `NtOpenSection` 不再改名 KnownDlls 区段（日志里不会再出现大量 `NtOpenSection ... xxx.dll` 的 0xC0000034），全开 Hook（0x3F）时稳定性更好。

### 2.2 注入被杀软/EDR 拦截

- 现象：`E1003`/`E1004`，或 `Inject32.exe` 被删除、`%LOCALAPPDATA%\MultiOpen\runtime` 文件被隔离。
- 处理：将工具加入白名单；或从源码自行编译；不要关闭系统防护做无标注的测试。
- 架构上无法保证对所有安全软件免报：进程注入 + 远程线程 + ntdll Hook 本身就是敏感行为。

### 2.3 32 位目标多开失败

- 确认 `build/out/Inject32.exe` 来自本次构建且内嵌（`E1008` 表示没释放出来）。
- 宿主必须为 64 位（官方构建即如此）；32 位宿主不在支持范围。
- 检查 `PeInfo`：32 位目标 `Machine=0x14C` 才会走 helper。
- helper 本身是 x86 GUI 子系统，不会弹出控制台窗口；所有输出经管道返回宿主。

### 2.4 窗口标题/类名变了

`windowHook` 开启时，顶层窗口标题会追加 `_G<组号>`，注册类名也会追加后缀。这是设计行为（避免 `FindWindow`/`EnumWindows` 检测到旧实例）。若目标程序因此异常（例如自检类名、固定标题比较），关闭 `windowHook`，改用 `namedObjects` 或 `hideFromEnum`。

### 2.5 Race 模式部分实例失败

- 这是正常的：Race 本质是抢锁，输掉的实例会自行退出并被计为失败（E1005）。
- 已有残留实例时 Race 直接报 E1006。
- 想要确定性结果请使用 `Inject`。
- Race 成功数与失败数都会如实写入日志和 `LaunchReport`。

### 2.6 子进程仍然冲突 / 主窗口一直转圈

payload 会通过 `CreateProcessW/A` Hook 把子进程一起注入（v0.1.4 起）。如果主进程启动后卡在加载转圈，通常是没有传播成功，导致主进程把命名对象改名成 `_G<组号>`、子进程却按原名查找：

1. 先确认版本是 v0.1.6 或更新（v0.1.6 修复了命名管道客户端未改名导致 Chromium/Mojo 类 IPC 失败的问题，这通常是"转圈 20 秒后自动关闭"的原因）。首次启动会把旧配置迁移为 `Inject + 仅命名对象改名`（日志里应是 `模式=Inject，Hook 掩码=0x1`）。
   - 若诊断里 `CreateProcessW 状态=0` 表示子进程已成功注入；`状态=1` 表示跨位数跳过；`状态=3` 表示注入失败（沙箱/权限）；`状态=100` 表示调试/受保护进程跳过。
2. 子进程若走 `CreateProcessW/A` 且同位数，会自动注入；以下情况不会：
   - x64 目标启动 32 位子进程（需要额外 32 位中转，当前不支持嵌套传播）；
   - 子进程在沙箱/受限令牌中创建，`VirtualAllocEx`/`CreateRemoteThread` 被拒绝；
   - 目标直接调用 `NtCreateUserProcess`（Chromium 默认不是，某些定制程序会）；
   - 带 `DEBUG_PROCESS` 或 `CREATE_PROTECTED_PROCESS` 创建的子进程。
3. 可临时关闭 `namedObjects` 之外的 Hook 再试（`--hooks namedObjects`），并用 `--diag` 看主进程改了哪些对象名；若日志里出现子进程相关的对象名被改名但子进程没有诊断记录，说明该子进程未被注入。
4. 仍不行时，这类程序当前无法只靠本体 Hook 完整支持，请记录程序名与日志。


### 2.7 Race/Isolated 正常，Inject 失败

- 检查宿主与目标是否同为 64 位（或目标 32 位走 helper）。
- 以管理员身份运行（高完整性目标需要）。
- `/proc`/受限进程：受保护进程（PPL）无法注入。
- 目标带驱动级保护或反作弊：不在支持范围。

### 2.8 隔离目录无法删除

- 有实例仍在运行并占用文件：先 `停止清理` 或结束实例，再删除。
- 删除失败会写入日志；可手动删除 `%APPDATA%\MultiOpenSandbox\<目标名>`。

## 3. 手工诊断步骤

```bat
rem 1) 看当前是否有同名进程
MultiOpen.exe --cli instances --exe "C:\path\app.exe"

rem 2) 只开命名对象 + 诊断
MultiOpen.exe --cli launch --exe "C:\path\app.exe" --mode inject --hooks namedObjects --diag --count 1 --stabilize 1500

rem 3) 换一个干净的新组号重试（每次 CLI 启动都会取新的基值）

rem 4) 仍有问题：保存日志，附上 Windows 版本、目标位数、杀软名称
```

诊断日志示例：

```
[诊断] PID 12345 T20:15:01.123 NtCreateMutant 状态=0x00000000 名称=App_SingleInstance
[诊断] PID 12345 T20:15:01.124 CreateWindowExW 状态=0x00000000 名称=Main Window
```

`0xC0000034` = 对象不存在；`0xC0000035` = 对象已存在；`0x00000000` = 成功。

## 4. 日志位置

- GUI：窗口底部日志面板。
- CLI：stdout（`--cli` 会自动附加到父控制台或使用重定向句柄）。
- 不主动写日志文件；需要留档时重定向：`MultiOpen.exe --cli ... > run.log 2>&1`（PowerShell 中 `2>&1 | Out-File`）。
