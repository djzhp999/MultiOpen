# 架构说明

## 1. 总览

MultiOpen 完全使用 C 编写，分为三部分：

```
┌────────────────────────────────────────────────────────────┐
│ MultiOpen.exe（x64 宿主，GUI + CLI，单文件分发）              │
│  ├─ ui.c / cli.c / main.c      入口、界面、命令行             │
│  ├─ config.c                    JSON 配置（jsmn）             │
│  ├─ app.c                       启动编排、实例统计、诊断读取   │
│  ├─ env.c / process.c           环境块、进程/模块/PE 工具      │
│  ├─ inject.c                    远程线程注入 + 32 位中转调度   │
│  ├─ payload.c                   释放内嵌资源到运行时目录        │
│  └─ Job 对象                    绑定进程树，宿主退出即清理      │
├────────────────────────────────────────────────────────────┤
│ payload64.dll / payload32.dll（C，-nostdlib，无 CRT）          │
│  ├─ dllmain.c                   同步初始化 Hook               │
│  ├─ payload.c / util.c          改名、后缀匹配、配置解析        │
│  ├─ hook_framework.c            MinHook 封装                  │
│  ├─ nt_hooks.c / file_hooks.c   命名对象、文件强模式            │
│  ├─ reg_hooks.c / proc_hooks.c  注册表、进程                    │
│  ├─ win_hooks.c                 user32 窗口类/标题/查找         │
│  └─ diag.c                      共享内存诊断环形缓冲            │
├────────────────────────────────────────────────────────────┤
│ Inject32.exe（x86，C）                                        │
│  为 x64 宿主完成 32 位目标：挂起创建 → 注入 → 等宿主绑定 Job   │
│  → 恢复线程；通过 stdout 管线与宿主握手                        │
└────────────────────────────────────────────────────────────┘
```

宿主以资源形式内嵌 `payload64.dll`、`payload32.dll`、`Inject32.exe`（RCDATA 101/102/103）。运行需要时释放到 `%LOCALAPPDATA%\MultiOpen\runtime\<版本>\`（同哈希文件不重写）。因此分发只需要 `MultiOpen.exe` 一个文件。

## 2. 启动流程

### 2.1 通用准备

`app_launch()`：

1. 校验 exe 存在（`E1001`）、拒绝 `\WindowsApps\` 下的 UWP（`E1007`）。
2. `Inject` 模式下用 `PeInfo`（`process.c:pe_machine`）读取 PE `Machine`：`0x14C` → x86，`0x8664` → x64；失败报 `E1002`。
3. 以 Toolhelp 枚举同名进程做残留检测（F2）。`Race` 模式发现残留直接 `E1006` 中止。
4. 取 Job 对象：GUI 整个生命周期共用同一个带 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 的 Job；CLI 仅在 `--wait` 时创建。
5. 组号基值 `baseGroup = 100000 + GetTickCount64() % 800000`，第 i 个实例的组号为 `baseGroup + i`。
6. 逐实例构造环境变量块与环境覆盖（见 2.2），以 `CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT` 创建进程。

### 2.2 环境变量

| 变量 | 含义 |
|---|---|
| `ProcessGroup` | 实例组号；payload 只在它非空时启作用 |
| `MultiOpenHooks` | 十六进制 Hook 位掩码（见 `common/protocol.h`） |
| `MultiOpenStrongSuffixes` | 强模式文件名后缀，分号分隔 |
| `MultiOpenHideName` | 进程枚举隐藏时匹配的映像名（默认取 payload 所在 exe 名） |
| `MultiOpenDiag` | `"1"` 时启用诊断 |
| `MultiOpenDiagMap` | 宿主预创建的映射名 `MultiOpenDiag_<宿主PID>_<序号>`；payload 打开它 |
| `MultiOpenInjectArgs` | 仅宿主→`Inject32.exe` 使用，传递目标命令行参数 |

环境块由 `env.c:env_build()` 基于当前进程环境构造：过滤同名项、追加覆盖项、按 `_wcsicmp` 排序、双 NUL 结尾。`Isolated`/`Both` 额外覆盖 `APPDATA`、`LOCALAPPDATA`、`USERPROFILE`、`TEMP`、`TMP`。

隔离目录结构：

```
%APPDATA%\MultiOpenSandbox\<目标名>\instance_1\
    AppData\Roaming      → APPDATA
    AppData\Local        → LOCALAPPDATA
    AppData\Local\Temp   → TEMP / TMP
```

### 2.3 Race / Isolated / Both

- 所有实例先以挂起状态创建并绑定 Job，再在同一个循环里 `ResumeThread`，尽量缩小单实例锁建立前的时间差。
- 观察 `stabilizeMs`（默认 800ms）后，用 `WaitForSingleObject(handle, 0)` 判断每个实例是否仍存活：
  - 存活 → 计入 `succeeded` 并记录 PID；
  - 已退出 → 记录 `E1005`，退出码附在错误文本中。
- 该判定是启发式的：超过观察窗口才退出的实例会被误计为成功。

### 2.4 Inject（x64 目标）

```
CreateProcessW(CREATE_SUSPENDED, env)
  → VirtualAllocEx(路径) → WriteProcessMemory
  → CreateRemoteThread(LoadLibraryW) → 等线程结束
  → EnumProcessModules/Toolhelp 确认模块已加载
  → AssignProcessToJobObject
  → ResumeThread
```

依赖 `LoadLibraryW` 在目标进程 `kernel32` 中的地址与宿主一致（同一架构下系统 DLL 地址相同）。远程线程返回值 `HMODULE` 可能被截断为 32 位，因此最终以模块快照里出现 `payloadNN.dll` 为准。

payload 在 `DllMain(DLL_PROCESS_ATTACH)` 中同步完成配置读取、MinHook 初始化与全部 Hook 安装，随后才返回。此时目标主线程仍被挂起，因此目标执行第一条指令前 Hook 已生效。使用 `DisableThreadLibraryCalls`，初始化过程中不再加载本 DLL 的依赖（ntdll 已映射；仅在 `windowHook` 开启且 user32 未加载时尝试 `LoadLibraryW("user32.dll")`）。

### 2.5 Inject（x86 目标，32 位中转）

x64 宿主不能把 32 位 DLL 注入 32 位进程，故释放并启动 `Inject32.exe`（x86），通过 stdout 管道握手：

```
宿主                                       Inject32.exe
  CreateEventW("Local\MultiOpenGo_<pid>_<n>")
  CreateProcess(helper, env, 继承管道写端)
                                            CreateProcess(target, CREATE_SUSPENDED)
                                            注入 payload32.dll（同 2.4）
  读取 "PID=.. TID=.. STATUS=0 READY"
  OpenProcess(pid) → AssignProcessToJobObject
  SetEvent(goEvent) ──────────────────────►  WaitForSingleObject(goEvent)
                                            ResumeThread(target)
                                            Write "RESUMED"，退出
  读管道剩余内容，等待 helper 退出
```

目标在注入完成前保持挂起；宿主完成 Job 绑定后才放行，避免目标在绑定前就派生出不受 Job 管理的子进程。

### 2.6 位宽与加载地址

- 任一模式下宿主自身若为 x64，可直接挂起创建 x86/x64 目标（不注入时）。
- x86 辅助进程与 x86 目标同架构，`LoadLibraryW` 地址一致；helper 只依赖 Win32。

## 3. Job 与进程树

- `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`：宿主关闭 Job 句柄（正常退出或崩溃）即终止 Job 内所有进程。
- 子进程默认继承 Job，因此目标派生的 helper/渲染进程也会被清理。
- 目标本身已在受限 Job 中时 `AssignProcessToJobObject` 可能失败；宿主记录警告但不中止（Windows 8+ 允许嵌套 Job，除非父 Job 有 UI 限制）。
- GUI：宿主整个会话共用一个 Job，`停止清理` 调用 `TerminateJobObject` 并关闭句柄，下次启动新建。CLI 默认不绑定 Job，实例在 CLI 退出后继续运行；`--wait` 绑定并等待。

## 4. payload 内部

### 4.1 配置与安全默认

`mo_load_config()` 解析环境变量；`ProcessGroup` 为空或 `MultiOpenHooks == 0` 时不安装任何 Hook。`mo_build_suffix()` 生成 `_G<ProcessGroup>`。

改名规则：`原对象名` + `_G<组号>`。所有 Hook 都先检查名称是否已带本组后缀，避免重复追加（嵌套调用/重入）。

### 4.2 Hook 安装

- `hook_framework.c` 用 `GetProcAddress` 解析 ntdll / user32 导出，`MH_CreateHook` + `MH_EnableHook`。
- 缺失的导出（例如某些系统版本没有 `NtOpenTimer`）静默跳过。
- 各模块按位掩码安装；详见 [hook-list.md](hook-list.md)。

### 4.3 诊断

`--diag` / 诊断模式下由**宿主**为每个实例创建映射并初始化头部，payload 只负责打开并写入：

- 名称：`MultiOpenDiag_<宿主PID>_<实例序号>`；大小 `4096 + 512 * 348 = 182272` 字节。
- 宿主在 `CreateProcess` 之前 `CreateFileMappingW` + `MapViewOfFile`，保留视图直到启动观察结束并读取记录后释放。
- 头：`Magic`/`Version`/`WriteIndex`（`InterlockedIncrement` 预留槽位）。
- 记录：`Timestamp(Low/High)`、`ProcessId`、`ThreadId`、`HookId`、`Status`、`Commit`、`Name[160]`。
- 写者填完字段后用 `InterlockedExchange` 发布 `Commit = 槽位序号 + 1`；宿主只采纳 `Commit == idx + 1` 的记录，避免读到半条。
- 读端按 `WriteIndex` 取最后至多 512 条。结构所有字段为 32 位，x86/x64 布局一致。
- 若 payload 无法打开宿主映射（或未收到映射名时的独立回退），会把失败阶段与 Win32 错误写入 `%LOCALAPPDATA%\MultiOpen\diag_fail_<pid>.txt`，宿主读取后删除并写入日志。

## 5. 错误处理约定

- 宿主所有失败都同时写入日志与 `LaunchReport.errors`（格式 `[E1xxx] 说明`）。
- 关键分支：exe 不存在、PE 无法解析、残留实例、payload 提取失败、注入失败、启动后秒退、UWP。
- 32 位 helper 内部错误码：`1` 参数、`2` 非 x86、`3` CreateProcess、`4` VirtualAllocEx、`5` WriteProcessMemory、`6` CreateRemoteThread、`7` 等待注入超时、`8` LoadLibrary 返回 0、`9` 模块未加载、`12` 恢复超时。

## 6. 关键设计决策

1. **宿主用 C 而非 C#**：单文件 `MultiOpen.exe` 仅依赖系统 DLL；payload 用 `-nostdlib` 做到几十 KB。
2. **Hook 放在 ntdll 层**：`CreateMutexW` 等最终落到 `NtCreateMutant`，避免只 Hook import table 被静态链接/直接 syscall 绕过（直接 syscall 本身仍无法 Hook，属已知限制）。
3. **窗口采用“注册表映射 + 仅顶层标题后缀”**：只为通过 `RegisterClass(Ex)` 注册的类追加后缀，绝不改写 `Button`/`Edit` 等系统类；子控件文本保持不变。
4. **FindWindow 双重策略**：先按原参数查找，只接受属于当前进程的窗口；未命中再用带后缀的类/标题重试，保证目标还能找到自己的窗口。
5. **32 位握手采用“注入后等待宿主放行”**：避免宿主还没来得及绑定 Job，目标就派生了子进程。
6. **诊断走共享内存**：宿主创建映射，payload 打开写入；宿主在实例启动后直接读取。
7. **子进程传播**：Hook `kernelbase!CreateProcessW/A`，注入子进程使其继承 `ProcessGroup` 命名空间；`FindWindow` 的归属判断也接受带同组后缀类名/标题的窗口以及已注入的子进程 PID，避免主进程与子进程互相“看不见”导致卡加载。

## 7. 已知架构限制

- 子进程传播：payload 在 `kernelbase!CreateProcessW/A` 上安装 Hook，强制子进程挂起创建、向子进程注入同一 payload 后再恢复；若调用方传入自定义环境块，会把 `ProcessGroup`/`MultiOpenHooks`/`MultiOpenStrongSuffixes`/`MultiOpenHideName`/`MultiOpenDiag`/`MultiOpenDiagMap` 合并进去并保持 Windows 要求的序数排序。不传播：跨位数子进程、`CREATE_PROTECTED_PROCESS`、带 `DEBUG_PROCESS`/`DEBUG_ONLY_THIS_PROCESS` 的子进程、注入被沙箱拒绝的子进程、以及直接调用 `NtCreateUserProcess` 的创建路径。
- 不处理直接 `syscall` 绕过；不处理内核驱动/反作弊。
- `NtQuerySystemInformation` 过滤在用户态调用返回的缓冲区上原地摘链，不修改内核数据；若调用方只用 `ReturnLength` 而不遍历链表，隐藏不会生效（罕见）。
- 窗口 Hook 影响 `GetClassName`/顶层标题，存在破坏硬编码比较的风险。
