# Hook 清单

所有 Hook 仅在 payload 成功注入且环境变量 `ProcessGroup` 非空、`MultiOpenHooks` 对应位为 1 时安装。对象名后缀统一为 `_G<ProcessGroup>`，已带本组后缀的名称不会重复追加。

## 1. 命名对象（开关 `namedObjects`，默认开）

| Hook 函数 | HookId | 行为 |
|---|---|---|
| `NtCreateMutant` / `NtOpenMutant` | 1 / 2 | `OBJECT_ATTRIBUTES.ObjectName` 追加后缀 |
| `NtCreateEvent` / `NtOpenEvent` | 3 / 4 | 同上 |
| `NtCreateSemaphore` / `NtOpenSemaphore` | 5 / 6 | 同上 |
| `NtCreateSection` / `NtOpenSection` | 7 / 8 | 同上；名称含 `\KnownDlls\` 时跳过 |
| `NtCreateTimer` / `NtOpenTimer` | 9 / 10 | 同上（导出不存在则跳过） |
| `NtCreateNamedPipeFile` | 11 | 同上 |

说明：

- 无名称（匿名对象）直接放行，**不写诊断记录**（避免大量 `名称=(空)` 噪声）。
- 名称长度加后缀超过 512 字符时放行原名，避免截断。
- `NtCreateSection` / `NtOpenSection` 的保护规则：`\KnownDlls\` 路径、以 `RootDirectory` 打开的单个组件名（如 `shcore.dll`，即 KnownDlls 目录句柄下的相对名）、以及以 `.dll` / `.exe` / `.sys` 结尾的名称**一律不改名**，否则会破坏 Windows 加载器的 KnownDlls 查找（日志里会出现大量 `NtOpenSection 状态=0xC0000034 名称=xxx.dll` 并退化为从磁盘重新映射）。
- `NtCreateNamedPipeFile` 只覆盖管道**服务端创建**；客户端用 `NtCreateFile` 打开 `\Device\NamedPipe\...` 未改名，属已知限制。
- 只有实际改名的调用才写诊断记录（原始名称 + `NTSTATUS`）。

## 2. 文件与命名管道客户端（`NtCreateFile`/`NtOpenFile`）

两个开关都会用到这两个 Hook：

| Hook 函数 | HookId | 行为 |
|---|---|---|
| `NtCreateFile` | 12 | ① `namedObjects` 开启且路径为命名管道（`\??\pipe\...`、`\Device\NamedPipe\...`、`\\.\pipe\...`）→ 像其他命名对象一样追加 `_G<组号>`；② `fileStrongMode` 开启且路径以配置后缀结尾 → `ShareAccess \|= FILE_SHARE_READ\|WRITE\|DELETE`，清除 `FILE_OPEN_REQUIRING_OPLOCK` |
| `NtOpenFile` | 13 | 同上 |

> 命名管道必须两侧一致：`NtCreateNamedPipeFile`（服务端）在 `namedObjects` 下改名后，客户端 `CreateFileW` 走的 `NtCreateFile` 同样改名；否则 Chromium/Mojo 这类"先 CreateNamedPipe 再 CreateFile 连接"的 IPC 会直接失败，主窗口卡在加载转圈。

- 后缀列表由 `MultiOpenStrongSuffixes` 控制，宿主默认 `.lock;.pid;.mutex`，大小写不敏感。
- 不创建/不重定向文件；只放宽共享，让第二个实例能打开已有锁文件。
- 不处理 `LockFileEx` / `NtLockFile` 字节范围锁。
- 非命中后缀的文件调用不产生诊断记录。

## 3. 注册表（开关 `registry`，默认关）

| Hook 函数 | HookId | 行为 |
|---|---|---|
| `NtCreateKey` | 14 | 追加后缀 |
| `NtOpenKey` | 15 | 追加后缀 |
| `NtOpenKeyEx` | 16 | 追加后缀 |

跳过规则（v0.1.1 修订）：

- `\Registry\Machine` / `\Registry\System` 本身及其所有子键：跳过（避免破坏 HKLM/LSA 等系统访问）。
- `\Registry\User`、`\Registry\User\<SID>`、`\Registry\User\.Default`：**hive 根不改名**；只有更深一层（如 `\Registry\User\<SID>\Software\Vendor\App`）才追加后缀。`\Registry\A\...` 同理。
- 其他 `\Registry\...` 路径：一律跳过。
- 相对名称（`RootDirectory != NULL`）：必须至少包含一个子键路径（如 `Software\Vendor\App`）才改名；`Software\Microsoft`、`Software\Classes`、`Software\Policies`、`Software\Windows`、`System`、`Environment`、`Control Panel`、`Network` 下的系统设置跳过；单组件名（如 `Weixin.exe`）跳过。
- 只有实际改名的调用才写诊断记录。
- 注意：该 Hook 仍然会把目标在 HKCU 下的应用配置键改名（新建的隔离键没有旧数据），默认关闭；不需要注册表隔离时请勿开启。

## 4. 进程（开关 `denyTerminate`、`hideFromEnum`，各自独立，默认关）

| Hook 函数 | HookId | 开关 | 行为 |
|---|---|---|---|
| `NtOpenProcess` | 17 | `denyTerminate` | 对非自身 PID 去掉 `PROCESS_TERMINATE` 位；`ClientId` 为空时不处理 |
| `NtQuerySystemInformation` | 18 | `hideFromEnum` | `SystemProcessInformation(5)` 成功返回后，在缓冲区中摘除匹配进程 |

隐藏算法：

1. 按 `NextEntryOffset` 遍历 `SYSTEM_PROCESS_INFORMATION` 链表；字段偏移 x64：`ImageName 0x38 / PID 0x50 / PPID 0x58`，x86：`0x38 / 0x44 / 0x48`。
2. 以当前 PID 为根标记自身及全部后代（通过 PPID 链迭代），这些进程永不隐藏。
3. 其余满足 `ImageName` 基本名等于 `MultiOpenHideName`（默认当前 exe 名）的条目原地摘链：把前一个保留条目的 `NextEntryOffset` 加上被摘条目的偏移。保留条目内存不移动，因此 `ImageName.Buffer`、线程数组等内部指针仍有效。
4. 链表首项即使命中也不摘除（首项通常是 System Idle，不会命中）。
5. 分配失败则不做任何修改，原样返回。

限制：只处理类 5；不修改内核态数据；`NtQuerySystemInformation` 的其他调用方不受影响。

## 4.5 子进程传播（payload 启用任意 Hook 时自动安装）

| Hook 函数 | 行为 |
|---|---|
| `kernelbase!CreateProcessW` | 若调用方未指定 `CREATE_SUSPENDED` 且不是调试/受保护进程：临时加上 `CREATE_SUSPENDED` 创建子进程 → 向子进程注入同一 payload DLL → 恢复线程；若调用方本来就要挂起，则只注入不恢复 |
| `kernelbase!CreateProcessA` | 同上 |

- 子进程通过继承的环境变量获得相同的 `ProcessGroup` 与 Hook 掩码，因此整棵进程树使用同一命名空间（`name_G<组号>`），主进程与子进程之间的命名对象 IPC 仍然互通。
- 若调用方传入自定义环境块（`lpEnvironment != NULL`），会把 `ProcessGroup`、`MultiOpenHooks`、`MultiOpenStrongSuffixes`、`MultiOpenHideName`、`MultiOpenDiag`、`MultiOpenDiagMap` 合并替换后传入，并保持 Windows 要求的按变量名序数排序。
- 不传播：x64 主进程的 32 位子进程（`IsWow64Process`）、`CREATE_PROTECTED_PROCESS`、带 `DEBUG_PROCESS`/`DEBUG_ONLY_THIS_PROCESS` 的创建；注入失败（沙箱/受限令牌/反注入）时静默放行原进程。
- 由于子进程会递归安装同一套 Hook，孙子进程也会继续传播。
- 该模块不产生诊断记录（诊断记录仍只覆盖对象改名/权限拦截）。

## 5. 窗口（开关 `windowHook`，默认关）

| Hook 函数 | HookId | 行为 |
|---|---|---|
| `RegisterClassExW/A`、`RegisterClassW/A` | 25 / 26（Ex） | 仅对字符串类名追加后缀，并记录“原名 → 后缀名”映射 |
| `CreateWindowExW/A` | 23 / 24 | ① 类名命中映射时使用后缀类名；② 顶层窗口（非 `WS_CHILD`）的非空标题追加后缀 |
| `FindWindowW/A`、`FindWindowExW/A` | 19–22 | 先按原参数查找，只返回属于当前进程的窗口；未命中或命中他进程时，用“后缀类名 + 后缀标题”重试，只接受当前进程结果 |

归属判断（`FindWindow` 过滤）：窗口属于当前进程、类名/标题带本组 `_G<组号>` 后缀（同组进程树中的子进程窗口），或属于本进程注入过的子进程 PID 时视为“自己的窗口”，否则返回 NULL。这样主进程仍能找到被重命名的自己的窗口/子进程窗口，而其他实例的窗口对其他实例不可见。

为什么要类名映射：

- 应用常以字符串 `"Button"`、`"Static"`、`"Edit"` 调用 `CreateWindowEx`；如果无条件追加后缀会创建失败。因此只有经 `RegisterClass(Ex)` 注册且由我们改名的类才会被改写。
- 目标用 `FindWindow(原类名, 原标题)` 查找自己的窗口时，初始查找可能命中旧实例的窗口（已按进程过滤）或根本找不到；重试使用带后缀的类/标题，因此仍能找到自己的窗口。

副作用与限制：

- `GetClassName` 返回带后缀的类名；顶层窗口标题含后缀（标题栏可见）。对类名/标题做硬编码比较的应用可能受影响。
- 不处理对话框资源（`DialogBox*` 内部创建窗口不走 `CreateWindowEx` 导出）与 `EnumWindows` 后的 `GetWindowText` 直接比较（标题已带后缀，按标题匹配可被规避；按类名匹配同样为后缀类名）。
- 内部窗口创建若绕过 `CreateWindowEx` 导出，则不会应用映射。

## 6. 诊断 HookId 对照

`1` NtCreateMutant、`2` NtOpenMutant、`3` NtCreateEvent、`4` NtOpenEvent、`5` NtCreateSemaphore、`6` NtOpenSemaphore、`7` NtCreateSection、`8` NtOpenSection、`9` NtCreateTimer、`10` NtOpenTimer、`11` NtCreateNamedPipeFile、`12` NtCreateFile、`13` NtOpenFile、`14` NtCreateKey、`15` NtOpenKey、`16` NtOpenKeyEx、`17` NtOpenProcess、`18` NtQuerySystemInformation、`19` FindWindowW、`20` FindWindowA、`21` FindWindowExW、`22` FindWindowExA、`23` CreateWindowExW、`24` CreateWindowExA、`25` RegisterClassExW、`26` RegisterClassExA。

## 7. 未覆盖 / 明确的非目标

- 内核驱动、反射式 DLL 加载、进程镂空（process hollowing）。
- 反作弊、反调试、伪装签名、持久化驻留。
- 服务端账号校验、硬件绑定、加密狗。
- UWP / Microsoft Store 应用。
- 服务、驱动、Session 0 进程的注入（需要额外权限与机制，不在本期）。
