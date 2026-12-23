# 通用 Windows 程序多开器 项目开发文档（v0.1 草案，原始设计）

版本：v0.1（草案）
日期：2026-12-23
状态：设计阶段

> 本文件为项目初始设计草案，保留原文。实现情况与差异见 README 及 `docs/architecture.md`、`docs/hook-list.md`。

---

## 1. 项目概述

### 1.1 背景

大量 Windows 桌面程序通过命名互斥体、锁文件、注册表标记、进程/窗口枚举等机制限制单实例运行。用户在工作/生活账号分离、多账号并行操作、测试调试等场景下，存在让同一程序同时运行多个实例的需求。现有方案要么只能针对特定程序硬编码，要么需要修改程序文件，通用性和安全性不足。

### 1.2 目标

开发一个**免安装、单文件、源码可审计**的通用多开器，在不永久修改目标程序的前提下，使其能够同时运行多个实例。工具按限制类型分层选择手段：优先使用零注入的启动层方案，必要时才启用用户态注入与 API Hook。

### 1.3 范围

**包含：**
- 启动层：并发启动（Race）、环境变量沙箱隔离（Isolated）、组合模式（Both）
- 注入层：挂起创建进程 + 远程注入原生 payload
- Hook 层：`ntdll` 层对象创建/打开函数改名，文件/注册表/进程/窗口按需拦截
- 配置持久化、实例统计、诊断辅助

**不包含（非目标）：**
- 内核驱动级注入与反射式加载
- 绕过服务端账号级限制、硬件绑定、加密狗
- UWP / Microsoft Store 应用多开
- 反作弊对抗、伪装签名、持久化驻留

### 1.4 术语

| 术语 | 含义 |
|---|---|
| 实例组号 | 注入 payload 用于改写对象名的后缀标识，通过环境变量 `ProcessGroup` 传递 |
| payload | 注入目标进程的原生 DLL，负责 Hook 与改名逻辑 |
| Race 模式 | 并发快速启动，抢在单实例锁生效前完成启动 |
| Isolated 模式 | 为每个实例重定向数据目录环境变量 |
| Both 模式 | Isolated + Race 组合 |
| 强模式（StrongMode） | 放宽文件独占，允许多实例同时打开锁文件 |

---

## 2. 需求

### 2.1 功能需求

| 编号 | 需求 | 优先级 |
|---|---|---|
| F1 | 指定目标 exe 与启动参数、工作目录，启动 N 个实例 | P0 |
| F2 | 启动前检测是否已有残留实例，报告状态 | P0 |
| F3 | Race 模式：并发启动并如实统计成功数量 | P0 |
| F4 | Isolated 模式：每实例独立数据目录，支持删除重置 | P0 |
| F5 | 注入模式：挂起创建 → 注入 payload → 恢复线程 | P0 |
| F6 | Hook 命名对象（Mutant/Event/Semaphore/Section/Timer/NamedPipe）改名 | P0 |
| F7 | Hook 文件创建/打开，可选强模式放宽独占 | P1 |
| F8 | Hook 注册表创建/打开，追加后缀或重定向 | P1 |
| F9 | 进程枚举隐藏 / 拒绝终止权限，两个开关独立 | P1 |
| F10 | 窗口类名/标题 Hook（FindWindow / CreateWindow） | P2 |
| F11 | 配置持久化（按目标 exe 保存模式与开关） | P1 |
| F12 | 32/64 位目标自动识别与对应 payload 选择 | P0 |
| F13 | Job 对象绑定进程树，宿主退出时清理子进程 | P1 |
| F14 | 诊断模式：输出目标进程关键 API 调用日志 | P2 |

### 2.2 非功能需求

- **安全**：不联网、不写系统目录、不做持久化；源码可审计；默认只开命名对象改名。
- **兼容**：Windows 10 1809+ / Windows 11，x64 宿主，支持 x86/x64 目标。
- **轻量**：单文件自包含，免安装，无额外运行时依赖。
- **可诊断**：失败时给出明确原因（进程秒退、注入失败、位数不匹配等）。
- **可控**：Hook 开关逐项可配，不默认全开。

---

## 3. 系统架构

### 3.1 分层

```
┌─────────────────────────────────────────────┐
│  UI / CLI 层（C# .NET 8，自包含单文件）        │
│  目标配置 · 模式选择 · 开关面板 · 实例统计      │
├─────────────────────────────────────────────┤
│  启动编排层                                   │
│  ├─ RaceLauncher     并发启动                 │
│  ├─ IsolatedLauncher 环境变量重定向            │
│  └─ InjectLauncher   挂起创建 + 注入 + 恢复     │
├─────────────────────────────────────────────┤
│  注入引擎（C#）                                │
│  PeInfo · Injector · ProcessLink · Launcher   │
├─────────────────────────────────────────────┤
│  Payload（C/C++，无 CRT，x86/x64 各一份）       │
│  ├─ hook.c        inline hook 框架（MinHook）  │
│  ├─ nt_hooks.c    NtCreate*/NtOpen* 改名       │
│  ├─ file_hooks.c  NtCreateFile 强模式          │
│  ├─ reg_hooks.c   NtCreateKey/NtOpenKey        │
│  ├─ proc_hooks.c  NtOpenProcess/NtQuerySysInfo │
│  └─ win_hooks.c   FindWindow/CreateWindow      │
├─────────────────────────────────────────────┤
│  32 位辅助注入进程（V5Inject32.exe）            │
└─────────────────────────────────────────────┘
```

### 3.2 模块职责

| 模块 | 职责 | 语言 |
|---|---|---|
| UI/CLI | 参数输入、配置读写、结果展示 | C#（实现改为 C） |
| RaceLauncher | 连续 `CreateProcess` 并发拉起 | C#（实现改为 C） |
| IsolatedLauncher | 构造环境块，重定向 APPDATA 等 | C#（实现改为 C） |
| InjectLauncher | 挂起创建、选择 payload、注入、恢复 | C#（实现改为 C） |
| Injector | `VirtualAllocEx` + `WriteProcessMemory` + `CreateRemoteThread(LoadLibrary)` | C# P/Invoke（实现改为 C） |
| PeInfo | 解析 PE 头判断 x86/x64 | C#（实现改为 C） |
| ProcessLink | Job 对象绑定进程树 | C#（实现改为 C） |
| payload | Hook 与改名核心 | C/C++（实现为 C） |
| V5Inject32 | 32 位目标注入辅助 | C/C++（实现为 C，命名 Inject32.exe） |

---

## 4. 核心技术方案

### 4.1 路线选择决策树

```
目标程序是否已有实例在运行？
├─ 否 → 先试 Race（零注入）
│        └─ 失败 → Isolated → 仍失败 → 注入
└─ 是 → Race 无效（锁已被持有）
         ├─ 数据目录锁 → Isolated
         ├─ 命名对象锁 → 注入 + NtCreate*/NtOpen* 改名
         ├─ 文件/注册表锁 → 注入 + 对应 Hook
         └─ 进程/窗口检测 → 注入 + 进程/窗口 Hook
```

### 4.2 启动层

**Race**：循环调用 `CreateProcess`，启动后枚举进程统计实际成功数。要求启动前无残留实例，否则必败。

**Isolated**：为实例 N 创建 `%APPDATA%\MultiOpenSandbox\<程序名>\instance_N`，构造环境块覆盖 `APPDATA`、`LOCALAPPDATA`、`USERPROFILE`，以 `CreateProcess` 传入。**必须使用自定义环境块**（`CreateProcess` 的 `lpEnvironment` 参数），ShellExecute 会忽略重定向。

**Both**：先设隔离环境，再并发启动。

### 4.3 注入层

流程：

1. `CreateProcess` 以 `CREATE_SUSPENDED` 创建目标；
2. `PeInfo` 判断目标位数；
3. 选择对应 payload DLL 路径；
4. 注入：`VirtualAllocEx` 写入 DLL 路径 → `CreateRemoteThread` 调 `LoadLibraryW` → 等待返回；
5. 设置环境变量 `ProcessGroup=<组号>`（在创建进程时通过环境块传入，子进程继承）；
6. `ResumeThread`；
7. 用 Job 对象绑定进程树。

32 位目标：64 位宿主无法直接注入 32 位 DLL，由 `V5Inject32.exe` 以调试方式创建目标并注入 32 位 payload。

### 4.4 Hook 层（payload）

**Hook 点选择**：`kernel32!CreateMutexW` 最终落到 `ntdll!NtCreateMutant`，因此在 `ntdll` 层 Hook，避免 import table 层被绕过。

**改名规则**：

```
原对象名 "App_SingleInstance"
→ "App_SingleInstanceGroup_100002"
```

组号来自环境变量 `ProcessGroup`；未设置时 payload 不生效（安全默认）。子进程继承环境变量，整条进程树共用命名空间。

**Hook 函数清单**：

| 类别 | 函数 | 开关 |
|---|---|---|
| 命名对象 | `NtCreateMutant`/`NtOpenMutant`、`NtCreateEvent`/`NtOpenEvent`、`NtCreateSemaphore`/`NtOpenSemaphore`、`NtCreateSection`/`NtOpenSection`、`NtCreateTimer`/`NtOpenTimer`、`NtCreateNamedPipeFile` | 默认开 |
| 文件 | `NtCreateFile`/`NtOpenFile` | 可选，强模式放宽独占 |
| 注册表 | `NtCreateKey`/`NtOpenKey`/`NtOpenKeyEx` | 可选 |
| 进程 | `NtOpenProcess`（拒绝 `PROCESS_TERMINATE`）、`NtQuerySystemInformation`（隐藏名单进程） | 两个独立开关 |
| 窗口 | `FindWindow`/`FindWindowEx`、`CreateWindow` 改写类名/标题 | 可选 |

**强模式**：Hook `NtCreateFile` 后，对命中后缀（`.lock`、`.pid`、`.mutex`）的打开请求，强制附加共享访问标志，避免独占冲突。后缀列表可配。

**进程枚举两策略**：

- `NtOpenProcess` 拒绝终止：对方可见但杀不掉，副作用最小，适合“启动器杀旧再启”。
- `NtQuerySystemInformation` 隐藏：从进程链表中摘除命中名单，适合“见旧即退”。**必须排除自身子进程**，实现时做结构自检与边界校验。

**窗口 Hook**：`CreateWindow` 阶段改写类名/标题后缀，或在 `FindWindow` 返回前伪造结果。优先前者，侵入更小。

### 4.5 32/64 位与进程树

- `PeInfo` 读 PE 头 `Machine` 字段判断位数。
- 64 位宿主注入 64 位 payload；32 位目标走 `V5Inject32.exe`。
- Job 对象 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`，宿主退出时清理整棵进程树。

---

## 5. 模块详细设计

### 5.1 配置模型

```json
{
  "targets": [
    {
      "name": "示例程序",
      "exePath": "C:\\Program Files\\Demo\\demo.exe",
      "workDir": "C:\\Program Files\\Demo",
      "args": "",
      "mode": "inject",
      "hooks": {
        "namedObjects": true,
        "fileLock": false,
        "fileStrongMode": false,
        "strongSuffixes": [".lock", ".pid", ".mutex"],
        "registry": false,
        "denyTerminate": false,
        "hideFromEnum": false,
        "windowHook": false
      }
    }
  ]
}
```

### 5.2 关键接口

```csharp
interface ILauncher {
    LaunchResult Launch(LaunchContext ctx);
}

class LaunchContext {
    public string ExePath;
    public string WorkDir;
    public string Args;
    public int Count;          // 目标实例数
    public int BaseGroup;      // 起始组号
    public HookConfig Hooks;
    public bool Isolated;
}

class LaunchResult {
    public int Requested;
    public int Succeeded;
    public List<int> Pids;
    public List<string> Errors;
}
```

### 5.3 错误码（节选）

| 码 | 含义 | 处理建议 |
|---|---|---|
| E1001 | 目标 exe 不存在 | 检查路径 |
| E1002 | 位数识别失败 | 非法 PE 或权限不足 |
| E1003 | 注入失败（OpenProcess/VirtualAllocEx） | 检查权限、杀软拦截 |
| E1004 | LoadLibrary 远程返回 0 | payload 路径不可达或被拦截 |
| E1005 | 目标进程启动后秒退 | 补开对应 Hook 开关，看诊断日志 |
| E1006 | 已有残留实例，Race 无效 | 改用注入模式 |
| E1007 | UWP 应用不支持 | 直接拒绝 |

### 5.4 诊断模式

注入 payload 后，Hook 函数在改名/放行前将原始调用记录到内存环形缓冲，宿主通过共享内存读取，输出到日志文件。默认关闭，避免性能与误报影响。

---

## 6. 开发环境与依赖

| 项 | 选型 |
|---|---|
| 宿主语言 | C# .NET 8，`PublishSingleFile=true` 自包含（实现改为 C / Win32） |
| payload | C/C++，MSVC，无 CRT（`/MT` 或静态链接），x86/x64 各一份（实现为 C，`-nostdlib`） |
| Hook 库 | MinHook（开源、x86/x64 inline hook） |
| 注入辅助 | `V5Inject32.exe`（C/C++，32 位）（实现为 `Inject32.exe`） |
| 调试工具 | Process Explorer、API Monitor、x64dbg、Process Monitor |
| 构建 | MSBuild + 批处理脚本，产物合并为单文件分发（实现为 mingw 交叉构建） |

---

## 7. 目录结构

```
MultiOpen/
├─ src/
│  ├─ Host/                  C# 宿主
│  │  ├─ UI/
│  │  ├─ Launchers/          Race / Isolated / Inject
│  │  ├─ Injection/          Injector / PeInfo / ProcessLink
│  │  └─ Config/
│  ├─ Payload/               C/C++
│  │  ├─ hook.c
│  │  ├─ nt_hooks.c
│  │  ├─ file_hooks.c
│  │  ├─ reg_hooks.c
│  │  ├─ proc_hooks.c
│  │  └─ win_hooks.c
│  └─ Inject32/              32 位辅助
├─ build/
├─ docs/
│  ├─ architecture.md
│  ├─ hook-list.md
│  └─ troubleshooting.md
└─ tests/
```

---

## 8. 开发计划

| 阶段 | 内容 | 产出 |
|---|---|---|
| M1 | Race + Isolated 启动层 | 可对 Electron 类程序多开 |
| M2 | 注入引擎 + 命名对象改名 | 可对命名互斥体程序多开（已有实例场景） |
| M3 | 文件/注册表 Hook + 强模式 | 覆盖锁文件/注册表类 |
| M4 | 进程/窗口 Hook | 覆盖枚举/窗口检测类 |
| M5 | 配置持久化、诊断模式、Job 清理 | 可用性完善 |
| M6 | 32 位目标支持、测试与文档 | 发布候选 |

---

## 9. 测试计划

- **功能测试**：每种限制类型各选 1–2 个代表程序，验证单开/多开/已有实例再开。
- **位数测试**：x86 与 x64 目标各覆盖。
- **回归测试**：Hook 全关时工具行为等价于普通启动器；默认开关不破坏单实例程序的正常行为。
- **稳定性**：连续启动 10 实例、宿主异常退出后进程树清理。
- **误报测试**：主流杀软扫描产物，记录误报并调整（自包含、不联网、不持久化）。
- **边界**：UWP、服务端限制、自校验程序应明确报错而非崩溃。

---

## 10. 风险与合规

| 风险 | 影响 | 缓解 |
|---|---|---|
| 杀软误报注入行为 | 产物被拦截 | 源码可审计、默认最小开关、不联网不持久化 |
| 目标程序自校验 | Hook 后崩溃 | 诊断模式定位，必要时放弃该目标 |
| 目标软件条款限制多开 | 账号风控 | 文档明确提示，工具不绕过服务端校验 |
| 内核级反作弊 | 用户态 Hook 失效 | 明确不在范围内，不提供驱动方案 |
| 32 位注入复杂度 | 开发周期延长 | M6 独立排期，先保证 64 位可用 |

---

## 11. 附录：Hook 函数速查

| 层 | 函数 | 用途 |
|---|---|---|
| ntdll | `NtCreateMutant` / `NtOpenMutant` | 互斥体改名 |
| ntdll | `NtCreateEvent` / `NtOpenEvent` | 事件改名 |
| ntdll | `NtCreateSemaphore` / `NtOpenSemaphore` | 信号量改名 |
| ntdll | `NtCreateSection` / `NtOpenSection` | 内存节改名 |
| ntdll | `NtCreateTimer` / `NtOpenTimer` | 定时器改名 |
| ntdll | `NtCreateNamedPipeFile` | 命名管道改名 |
| ntdll | `NtCreateFile` / `NtOpenFile` | 文件锁强模式 |
| ntdll | `NtCreateKey` / `NtOpenKey` / `NtOpenKeyEx` | 注册表隔离 |
| ntdll | `NtOpenProcess` | 拒绝终止权限 |
| ntdll | `NtQuerySystemInformation` | 进程枚举隐藏 |
| user32 | `FindWindow` / `FindWindowEx` | 窗口检测拦截 |
| user32 | `CreateWindow` | 窗口类名/标题改写 |

---

文档到此为 v0.1 草案。
