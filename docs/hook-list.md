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

- 无名称（匿名对象）直接放行。
- 名称长度加后缀超过 512 字符时放行原名，避免截断。
- `NtCreateNamedPipeFile` 只覆盖管道**服务端创建**；客户端用 `NtCreateFile` 打开 `\Device\NamedPipe\...` 未改名，属已知限制。
- 全部 Hook 在执行原函数后写一条诊断记录（原始名称 + `NTSTATUS`）。

## 2. 文件（开关 `fileStrongMode`，默认关；强模式）

| Hook 函数 | HookId | 行为 |
|---|---|---|
| `NtCreateFile` | 12 | 路径以配置后缀结尾时：`ShareAccess |= FILE_SHARE_READ|WRITE|DELETE`；清除 `FILE_OPEN_REQUIRING_OPLOCK` |
| `NtOpenFile` | 13 | 同上 |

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

跳过规则：

- 完全限定路径以 `\Registry\Machine\` 或 `\Registry\System\` 开头：跳过（避免非提权写 HKLM 失败与机器级副作用）。
- `\Registry\User\...`、`\Registry\A\...` 等其余路径：追加后缀。
- 相对名称（`RootDirectory != NULL`）：追加后缀。此时无法识别根句柄究竟是 HKCU 还是 HKLM；若应用在 HKLM 下用相对路径打开已有键，改名后可能打不开，需关闭该开关。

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

## 5. 窗口（开关 `windowHook`，默认关）

| Hook 函数 | HookId | 行为 |
|---|---|---|
| `RegisterClassExW/A`、`RegisterClassW/A` | 25 / 26（Ex） | 仅对字符串类名追加后缀，并记录“原名 → 后缀名”映射 |
| `CreateWindowExW/A` | 23 / 24 | ① 类名命中映射时使用后缀类名；② 顶层窗口（非 `WS_CHILD`）的非空标题追加后缀 |
| `FindWindowW/A`、`FindWindowExW/A` | 19–22 | 先按原参数查找，只返回属于当前进程的窗口；未命中或命中他进程时，用“后缀类名 + 后缀标题”重试，只接受当前进程结果 |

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
