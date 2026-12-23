# MultiOpen · 通用 Windows 程序多开器

免安装、单文件、源码可审计的 Windows 桌面程序多开工具。在不永久修改目标程序的前提下，按限制类型分层选择手段：

1. **启动层**：`Race`（并发启动）、`Isolated`（环境变量数据目录隔离）、`Both`（两者组合）——零注入。
2. **注入层**：挂起创建进程 → 注入原生 payload → 恢复线程（`Inject`）。
3. **Hook 层**（payload 内，基于 [MinHook](https://github.com/TsudaKageyu/minhook)）：`ntdll` 命名对象改名、文件强模式共享、注册表追加后缀、拒绝终止权限、进程枚举隐藏、窗口类名/标题改写。

宿主、payload、32 位注入辅助进程全部使用 **C** 编写（Win32 API），最终分发只需一个 `MultiOpen.exe`（payload 与辅助进程以资源形式内嵌）。

> 仅用于合法的多账号并行、测试调试与工作/生活账号分离。请遵守目标软件许可协议；本工具不绕过服务端校验、硬件绑定或反作弊，详情见[安全与合规](#安全与合规)。

---

## 构建

### 依赖

- **llvm-mingw**（推荐，已用 20261215 版本验证）或 MSYS2 的 mingw-w64（gcc）。
- 需要同时支持 **x86_64 与 i686** 两套编译器（宿主为 x64，payload 为 x86/x64 各一份，`Inject32.exe` 为 x86）。
- 资源编译使用 `windres`。
- 无其他运行时依赖：宿主静态链接 mingw 运行时，仅使用 Windows 10 1809+ 自带的 UCRT / Win32 DLL；payload 完全不依赖 CRT；系统要求 Windows 10 1809+ / Windows 11。

### Linux / macOS 交叉编译

```sh
# 把 llvm-mingw 的 bin 加入 PATH，或放到 ~/.cache/tools/opt/llvm-mingw-*/bin（脚本会自动寻找）
sh build/build.sh
```

或在 PATH 中提供 `x86_64-w64-mingw32-clang` / `i686-w64-mingw32-clang`，也可以显式指定：

```sh
X64_CC=x86_64-w64-mingw32-gcc X86_CC=i686-w64-mingw32-gcc \
X64_WINDRES=x86_64-w64-mingw32-windres sh build/build.sh
```

也提供了 `Makefile`（`make` / `make payloads` / `make clean`），变量同上。

### Windows

在 MSYS2（mingw-w64）或装有 llvm-mingw 的环境里：

```bat
build\build.bat
```

或直接运行 `sh build/build.sh`（Git Bash / MSYS2）。

### 产物

| 文件 | 说明 |
|---|---|
| `build/out/MultiOpen.exe` | **最终分发文件**（x64 宿主，内嵌 payload 与辅助进程） |
| `build/out/payload64.dll` / `payload32.dll` | 注入用 payload（仅从资源提取到 `%LOCALAPPDATA%\MultiOpen\runtime\0.1.0\`） |
| `build/out/Inject32.exe` | 32 位目标的注入中转（同样内嵌） |
| `build/test-out/SingleInstanceDemo64.exe` / `...32.exe` | 冒烟测试用单实例演示程序 |

---

## 使用

### 图形界面

双击 `MultiOpen.exe`，主界面只有三步：

1. 点「浏览...」选目标 exe（会自动带出该程序上次保存的设置）
2. 填实例数（默认 2）
3. 点「启动多开」

- 默认组合为 **Inject + 命名对象改名**（微信等命名互斥体程序直接可用）；界面第二行会显示当前实际配置（如 `当前：Inject · 命名对象改名`）。
- 「全部关闭」终止本宿主启动的全部实例；关闭窗口同样会清理（Job `KILL_ON_JOB_CLOSE`）。
- 其余选项收在「高级设置 ▼」里：模式、启动参数、工作目录、6 个 Hook 开关、强模式后缀、诊断模式。日常使用无需展开。
- 配置按 exe 自动保存/带出，保存在 `%APPDATA%\MultiOpen\config.json`，不需要手动保存目标。

### 命令行

```bat
MultiOpen.exe --cli launch --exe "C:\Program Files\Demo\demo.exe" --count 2
MultiOpen.exe --cli launch --exe "C:\Program Files\Demo\demo.exe" --mode inject ^
    --hooks namedObjects,fileStrong --args "--profile work" --diag
MultiOpen.exe --cli launch --target 示例程序 --wait
MultiOpen.exe --cli instances --exe "C:\Program Files\Demo\demo.exe"
MultiOpen.exe --cli reset --exe "C:\Program Files\Demo\demo.exe"
MultiOpen.exe --cli version
```

常用选项：

| 选项 | 说明 |
|---|---|
| `--args <字符串>` | 启动参数（整段，原样传给目标命令行） |
| `--dir <目录>` | 工作目录（默认 exe 所在目录） |
| `--count <N>` | 实例数，默认 2，最大 64 |
| `--mode race\|isolated\|both\|inject` | 启动模式，默认 `race` |
| `--hooks <列表>` | `namedObjects,fileStrong,registry,denyTerminate,hideFromEnum,windowHook`，或 `all` / `none`；默认仅 `namedObjects` |
| `--strong-suffixes <列表>` | 强模式文件后缀，分号分隔，默认 `.lock;.pid;.mutex` |
| `--stabilize <毫秒>` | 启动后观察时长，默认 800（用于判断“秒退”） |
| `--diag` | 启用诊断并打印 payload 调用记录 |
| `--wait` | 绑定 Job 并等待所有实例退出（Ctrl+C 结束，Job 会清理实例） |
| `--target <名称>` | 使用 `config.json` 中保存的目标 |
| `--config <路径>` | 指定配置文件 |

合并规则：`--target` 读取配置后，命令行选项再覆盖对应字段。

**CLI 默认不绑定 Job**，实例在 CLI 退出后继续运行；`--wait` 才会绑定并在 CLI 退出时清理。退出码：`0` 全部成功 / `1` 部分成功 / `2` 失败或用法错误。

> `MultiOpen.exe` 是 GUI 子系统程序：在 cmd 中直接运行 `--cli` 时命令提示符不会等待（输出仍会附加到父控制台）。脚本中请用 `start /wait MultiOpen.exe --cli ...`、PowerShell `Start-Process -Wait`，或直接重定向输出（`MultiOpen.exe --cli ... > run.log`）。

### 配置格式

```json
{
  "version": 2,
  "targets": [
    {
      "name": "示例程序",
      "exePath": "C:\\Program Files\\Demo\\demo.exe",
      "workDir": "C:\\Program Files\\Demo",
      "args": "",
      "mode": "inject",
      "count": 2,
      "diag": false,
      "hooks": {
        "namedObjects": true,
        "fileLock": false,
        "fileStrongMode": false,
        "strongSuffixes": ".lock;.pid;.mutex",
        "registry": false,
        "denyTerminate": false,
        "hideFromEnum": false,
        "windowHook": false
      }
    }
  ]
}
```

`strongSuffixes` 同时接受分号分隔字符串与字符串数组（兼容设计文档中的数组写法）。`fileLock` 与 `fileStrongMode` 等价，读取时任一为 `true` 即开启文件强模式。

**配置版本迁移**：没有 `"version"` 字段的旧配置在首次加载时会做一次性迁移——模式重置为 `Inject`，Hook 重置为仅 `namedObjects`（旧版 GUI 容易把 `Isolated`、全开 Hook 等实验性设置存进配置，从而引发微信单开或卡加载）；之后保存会带上 `"version": 2`，你在高级设置里做的显式选择会被保留。

---

## 模式选择

```
目标程序是否已有实例在运行？
├─ 否 → 先试 Race（零注入）
│        └─ 失败 → Isolated → 仍失败 → Inject
└─ 是 → Race 无效（锁已被持有）
         ├─ 数据目录锁 → Isolated
         ├─ 命名对象锁 → Inject + namedObjects
         ├─ 文件/注册表锁 → Inject + fileStrong / registry
         └─ 进程/窗口检测 → Inject + denyTerminate / hideFromEnum / windowHook
```

| 模式 | 行为 | 注入 |
|---|---|---|
| `Race` | 全部实例以挂起方式创建后再一起恢复；启动前若有残留实例直接报 `E1006` | 否 |
| `Isolated` | 每个实例独立 `%APPDATA%`、`%LOCALAPPDATA%`、`%USERPROFILE%`、`TEMP`、`TMP`，位于 `%APPDATA%\MultiOpenSandbox\<名称>\instance_<n>` | 否 |
| `Both` | 隔离环境 + 并发启动 | 否 |
| `Inject` | 挂起创建 → 注入 payload → 绑定 Job → 恢复线程；按位数自动选择 64 位直注或 32 位中转 | 是 |

> `Inject` 模式与 `Isolated` 不叠加。需要同时隔离环境变量时，请使用注入层面的 Hook（命名对象/文件/注册表）。

> **Weixin 等命名对象/窗口检测型程序**请直接使用 `Inject`（默认 `namedObjects` 即可；仍冲突时再加 `windowHook`、`hideFromEnum`）。`Isolated` / `Both` 不注入 Hook，只改数据目录或并发启动，无法解除命名互斥体锁，常见表现是 E1005、退出码 `0xFFFFFFFF`。

---

## Hook 开关

| 开关 | 默认 | 作用 |
|---|---|---|
| `namedObjects` | 开 | 为 `NtCreateMutant` / `NtOpenMutant`、Event、Semaphore、Section、Timer、`NtCreateNamedPipeFile` 的对象名追加 `_G<组号>` 后缀（`\KnownDlls\` 除外） |
| `fileStrongMode` | 关 | 对后缀命中（默认 `.lock` `.pid` `.mutex`）的文件打开追加共享读写删并移除 `FILE_OPEN_REQUIRING_OPLOCK` |
| `registry` | 关 | 注册表路径追加 `_G<组号>`；`\Registry\Machine\`、`\Registry\System\` 不动，只处理 HKCU/相对路径 |
| `denyTerminate` | 关 | `NtOpenProcess` 去掉 `PROCESS_TERMINATE`（自身进程除外） |
| `hideFromEnum` | 关 | `NtQuerySystemInformation(SystemProcessInformation)` 中隐藏同名进程，保留自身及全部后代 |
| `windowHook` | 关 | 应用注册的窗口类追加后缀；顶层窗口标题追加后缀；`FindWindow(Ex)` 隐藏其他进程的窗口并支持查找自己的改名窗口 |

所有 Hook 仅在环境变量 `ProcessGroup` 存在时生效；默认只开 `namedObjects`。详见 [docs/hook-list.md](docs/hook-list.md)。

---

## 诊断模式

勾选 `诊断模式` 或加 `--diag`：宿主在启动每个实例前创建共享内存映射 `MultiOpenDiag_<宿主PID>_<序号>`，payload 通过环境变量 `MultiOpenDiagMap` 打开并按 512 槽环形缓冲写入（Hook 名、原对象名、`NTSTATUS`）。宿主在启动观察结束后直接读取自己的映射并写入日志。若 payload 附加映射失败，会写入 `%LOCALAPPDATA%\MultiOpen\diag_fail_<pid>.txt`，宿主读取后删除并报告阶段与 Win32 错误。

已覆盖：Hook 调用记录；注入失败、秒退、位数识别、残留实例、UWP 拒绝均有明确错误码（`E1001`–`E1011`，见 [docs/troubleshooting.md](docs/troubleshooting.md)）。

---

## 测试

`tests/smoke.ps1` 在 Windows 上使用内嵌的 `SingleInstanceDemo` 验证四类场景（Race、命名互斥体、锁文件强模式、窗口检测）。先执行构建，然后：

```powershell
powershell -ExecutionPolicy Bypass -File tests\smoke.ps1
```

也可手动运行：

```bat
build\out\MultiOpen.exe --cli launch --exe build\test-out\SingleInstanceDemo64.exe ^
    --args "--run 4000" --count 3 --mode race --stabilize 600
```

---

## 已知限制

- **子进程传播**：payload 会 Hook `kernelbase!CreateProcessW/A`，把目标自行创建的子进程（渲染器、crashpad_handler 等）也注入同一 payload，使其共享同一 `ProcessGroup` 命名空间；否则主进程改名后子进程找不到对象，微信这类程序会卡在加载转圈。
  - 不传播的情况：跨位数子进程（x64 主进程创建 32 位子进程）、受保护进程（`CREATE_PROTECTED_PROCESS`）、带调试标志（`DEBUG_PROCESS`/`DEBUG_ONLY_THIS_PROCESS`）创建的子进程、沙箱/受限令牌拒绝注入的子进程、以及不走 `CreateProcessW/A` 直接调用 `NtCreateUserProcess` 的子进程。
- **窗口 Hook 的副作用**：顶层窗口标题会带 `_G<组号>` 后缀；挂接 `RegisterClassEx` 后 `GetClassName` 返回带后缀的类名。应用若对标题/类名做硬编码比较，可能行为异常。
- **注册表**：不重定向 HKLM；仅追加后缀，不复制已有键值。
- **文件强模式**：只放宽共享访问，不处理 `LockFileEx` 字节范围锁。
- **命名管道**：`namedObjects` 开启时，服务端 `NtCreateNamedPipeFile` 与客户端 `NtCreateFile`/`NtOpenFile` 的 `\??\pipe\...` / `\Device\NamedPipe\...` 路径会按同一 `_G<组号>` 一致改名（Chromium/Mojo 这类在同一进程内先建管道再连接的 IPC 依赖两侧一致）。
- **不注入、不驱动**：不做内核驱动、反射加载、反作弊对抗、持久化驻留、服务端限制绕过。
- **UWP / Microsoft Store 应用**：检测到 `\WindowsApps\` 路径时直接拒绝（`E1007`）。
- **Windows 7 不受支持**（设计要求 Windows 10 1809+ / Windows 11）。
- **杀软误报**：工具包含进程注入与 API Hook 行为，部分杀软可能拦截或报毒；源码可审计，可自行编译。

---

## 目录结构

```
MultiOpen/
├─ src/
│  ├─ common/            host 与 payload 共用的协议常量（环境变量、诊断布局）
│  ├─ host/              C 宿主：UI、CLI、启动编排、注入、Job、配置、诊断读取
│  ├─ payload/           C payload：MinHook 初始化与各 Hook 模块（无 CRT）
│  └─ inject32/          C 32 位注入辅助进程
├─ third_party/
│  ├─ minhook/           MinHook（BSD-2-Clause）
│  └─ jsmn/              jsmn JSON 分词器（MIT）
├─ build/                构建脚本、资源清单、内嵌资源描述
├─ docs/                 架构、Hook 清单、排障、原始设计草案
├─ tests/                demo 目标程序与冒烟测试脚本
├─ Makefile
└─ README.md
```

---

## 安全与合规

- 不联网、不写系统目录、不创建服务/计划任务、不持久化驻留；只写 `%APPDATA%\MultiOpen*` 与 `%LOCALAPPDATA%\MultiOpen\runtime`。
- 默认最小开关：只开命名对象改名；其余 Hook 需显式开启。
- payload 在 `ProcessGroup` 未设置时完全不生效。
- 文档明确提示：目标软件条款可能限制多开；工具不绕过服务端账号校验、硬件绑定、加密狗与反作弊。
- 使用本工具产生的账号封禁、数据损坏等后果由使用者自行承担。

## 许可证

MIT，见 [LICENSE](LICENSE)。第三方组件许可见 `third_party/*/LICENSE*`。
