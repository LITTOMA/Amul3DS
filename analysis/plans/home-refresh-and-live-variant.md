# ROM Launcher 实施方案：首次开机直接显示、运行中切换 variant、HOME 主动刷新

本文是交接文档，供接手的开发者在当前项目基础上继续实现。

- **基线**：`main` 分支提交 `70a7060`，加上工作区里未提交的改动（见 1.2 节）。
- **地址约定**：除非特别说明，Process9 地址均为 11.8 到 11.17（OLD 和 NEW 相同），HOME 地址均为日版 HOME Menu v31（`0004003000008202`）。

---

## 0. 目标与分期

| 阶段 | 目标 | 风险 | 前置条件 |
|---|---|---|---|
| 一 | 开机准备期间暂缓 HOME 的 SD 标题查询，等 raw 目录发布后再放行。全新 SD 卡第一次开机就能显示游戏，不需要重启 | 中（要改 pxi 的发送循环） | 无 |
| 二 | 在 Rosalina 里切换 ROM variant 后不需要重启，下次启动该游戏就使用新 ROM 和对应的存档目录 | 中 | 不依赖阶段一 |
| 三（研究） | 给 HOME 打补丁，让 Rosalina 能触发 HOME 自己的标题刷新，使切换后的图标和名称立即更新 | 高 | 阶段二完成；需要实机 GDB |

建议每个阶段单独提交，并且在实机测试通过之后再开始下一阶段。

---

## 1. 当前状态

### 1.1 已提交（`70a7060` 及之前）

- **Process9 侧**：raw 源使用有上限的 LRU 句柄缓存（`RAW_SOURCE_MAX_OPEN = 2`），路径对象只在打开期间临时创建，目录大小按检测到的 ROM 数量分配。另外有 NCCH 归还钩子（raw 工厂不缓存 NCCH），以及堆统计查询。
- **Rosalina 侧**：堆监视线程把数据写入 `/luma/logs/p9heap.log`。
- **loader 侧**：存档重定向载荷的栈用量已修复；raw 存档补丁失败时不再致命，而是写日志到 `/luma/logs/romlauncher-loader.log`。

### 1.2 未提交（工作区）：新卡首次开机自动重启

| 文件 | 内容 |
|---|---|
| `sysmodules/pxi/include/raw_program.h`、`source/raw_program.c` | 新增 `RAW_PROGRAM_CMD_STATUS 0x107`；`RawProgram_NoteAmRequest` 统计目录发布之前就到达的 SD 标题查询（命令 1、2、0x48，介质为 SD） |
| `sysmodules/pxi/source/sender.c` | 在**接收**到 pxi:am9 请求时调用 `RawProgram_NoteAmRequest` |
| `sysmodules/rosalina/source/pxi_trace_client.c/.h` | 新增 `PxiTraceClient_GetRawProgramStatus` |
| `sysmodules/rosalina/source/menus/miscellaneous.c` | 新增 `RawImageDatabaseState`；`EnsureRawTitleDatabase` 返回数据库状态；`FinishFreshDatabaseBoot` 写 `publication=...` 日志，必要时创建标记文件 `/luma/config/.dbinit-reboot` 并调用 `APT_HardwareResetAsync()` 重启 |

这部分**已编译通过，但没有在实机测试**。已知一个问题：计数包含了命令 `0x48`，而 Rosalina 自己调用的 am:sys `0x19`（QueryAvailableTitleDatabase）很可能在 Process9 端就是 AM9 的 `0x48`。依据是 `trace.c` 里对 `0x48` 回复的处理：回复第 2 个字正是"数据库是否可用"。如果确实如此，每次新卡开机都会被判定为"HOME 提前查询过"，于是必定重启。阶段一会修正这一点。

处理方式：保留这些改动，作为阶段一的起点，不要回退。

---

## 2. 已确认的事实（实施依据）

### 2.1 HOME 什么时候读取 SD 标题列表

依据是实机 trace，样本保存在 `analysis/homemenu/jpn_v31/virtual-title-am9.log`，以及本次会话里的另外三份 trace。

- **从游戏回到 HOME 时**：会依次执行 `0x48` ReloadDBS(SD)、`0x3F`、GetTitleList(SD，容量 `0x1C00`)、NAND 标题列表、`0x0F` 票据列表，然后对每个标题调用 GetTitleInfo（约 30 次）。
- **停在 HOME 空闲 30 秒**：AM 标题请求为零（`records=0`）。也就是说，**HOME 不会定时轮询**。
- **结论**：HOME 只在开机时，以及每次"回到前台"时构建 SD 标题列表。

### 2.2 伪造"软件已退出"消息行不通（不要这样做）

- **唤醒消息只有一个接收点**：HOME 只在 `0x0022F428` 里接收唤醒类 APT 参数。这个函数循环调用 ReceiveParameter，直到命令属于 {1, 0xA 退出, 0xB 暂停, 0xC, 0xD, 0xE, 0xF, 0x11, 0x12, 0x40, 0x41} 之一才返回。HOME 只在把屏幕交给软件或小程序之后才进入它。
- **前台分发器不认退出消息**：前台时，APT 事件分发器 `0x0010FD98` 用 GlanceParameter 查看参数（调用链为 `0x0011AC2C` 到 `0x0012E778`，IPC 头 `0x000E0080`），只处理命令 2、5、8、9。其他命令走到 `0x00110228`，那里只关闭附带的句柄就返回，**参数仍然留在 APT 的参数槽里**。
- **后果**：伪造的 `WAKEUP_EXIT` 会一直留在槽里。等用户下次真的启动游戏，HOME 会立刻读到它，以为游戏已经退出，于是在游戏还在运行时抢回前台。
- **SD 卡通知同样不可用**：SD 卡通知的消费函数是 `0x001F3104`。只要 HOME 认为 SD 卡被拔出、而当前又依赖 SD 卡，就会在 `0x001F31E0` 报致命错误 `0xCFE0F7FF`。不要伪造拔卡通知；单独伪造插卡通知的效果没有分析过，也不建议尝试。

### 2.3 Process9 如何按 TitleID 找到 raw 源

- **查找过程**：`arm9/source/large_patches.s` 里的 `rawImgInstalledStatePostInitHook` 从 `backend+0x2C` 指向的链表头开始遍历，比较条目 `+4`/`+8` 处的 TitleID，**取第一个匹配**。找到后把条目的 RawFactory（条目 `+0x0C`）写入 `state+4`，把 `条目指针 | 1` 写入 `state+0x20`。
- **已有状态对象持有条目指针**：`InstalledTitleState` 一直持有这个条目指针，直到自身被销毁。正在运行的游戏就是这样一直读同一个条目的。所以**不能就地修改条目**，否则正在运行的游戏会读到另一个文件。
- **raw 工厂不缓存 NCCH**：见 `rawSourceReturnNcch`。
- **发布后的限制**：`RAW_SOURCE_COMMIT` 执行后 `published = true`，此后 `BEGIN` 和 `ABORT` 返回 `RAW_BUSY`，`ARM` 也会被拒绝。

### 2.4 元数据与存档

- **pxi 目录记录的用途**：GetTitleInfo 的大小和版本（`trace.c` 的 `PxiTrace_HandleVirtualTitleInfo`）、标题列表注入、`0x56` CheckContentRights、PxiPM 的 trace 重置。
- **存档目录的选择**：loader 每次启动游戏时读取 `/luma/saves/.active`。文件由 32 字节的记录组成，格式为 `TID(16 位十六进制) + RomId(16 位十六进制)`，读取代码是 `sysmodules/loader/source/patcher.c` 的 `rawSaveDirectoryIsActive`。loader 据此把存档路径改写为 `/luma/saves/<TID>/<RomId>/`。
- **variant 选择的保存**：选择结果由 `MiscellaneousMenu_SaveRawSelection` 写入 `/luma/config/romlauncher.cfg`。目前菜单提示的是 "Reboot to activate this ROM variant."

### 2.5 AM 访问的约束

- **单会话**：pxi 注册 `pxi:am9` 时最大会话数为 1，AM 系统模块按顺序处理 AM9 请求。所以只要扣住一个 AM9 请求，**所有客户端的 AM 请求都会被阻塞**，直到放行。
- **Rosalina 的调用时机**：Rosalina 的 `MiscellaneousMenu_AutoPrepareRawImageBridge` 在 `initSystem` 里执行（`sysmodules/rosalina/source/main.c:131`），此时 Rosalina 的其他线程还没有启动。整个准备流程里只有 `EnsureRawTitleDatabase` 使用 AM（am:sys `0x19` 和 `0x18`）。在那之后只用 FS 和 pxi:dev。

---

## 3. 阶段一：暂缓 HOME 的 SD 标题查询

### 3.1 行为

1. Rosalina 检查数据库，必要时创建（使用 AM）。
2. Rosalina 向 pxi:dev 发送 `HOLD_SD_QUERIES(timeoutMs = 10000)`。
3. 此后，AM 发往 Process9 的 SD 标题查询会被 pxi 留在队列里，不发送。扣留的命令为：命令 1（`param1 & 0xFF == SD`）、命令 2（`param2 & 0xFF == SD`）、命令 0x48（`param1 == SD`）。其他请求照常通过。
4. 遇到以下任一情况就放行：Rosalina 提交目录（成功路径和失败路径都会提交）、显式调用 `HOLD(0)`、定时器超时。放行后 pxi 立即发送被扣住的请求。HOME 收到的就是已经包含 raw 标题的完整列表。

### 3.2 pxi:dev 协议

**新命令 `RAW_PROGRAM_CMD_HOLD_SD_QUERIES 0x108`**

- 请求：`IPC_MakeHeader(0x108, 1, 0)`，第 1 个字是超时毫秒数。`0` 表示立即放行；其他值限制在 1 到 30000 之间。
- 回复：`IPC_MakeHeader(0x108, 1, 0)`，第 1 个字是结果。
- 规则：每次开机只能布置一次。已经布置过、正在扣留，或者目录已经发布时，再次布置会返回 `-1`。`0`（放行）任何时候都可以发送。

**扩展 `RAW_PROGRAM_CMD_STATUS 0x107` 的回复为 `IPC_MakeHeader(0x107, 9, 0)`**

| 字 | 含义 |
|---|---|
| 1 | 结果 |
| 2 | `earlySdTitleQueries`：目录发布之前已经**发送**给 Process9 的命令 1 或 2（SD）的数量。不再统计 0x48 |
| 3 | 第一个提前查询的命令号 |
| 4、5 | 第一个提前查询的 tick（低位、高位） |
| 6 | `heldRequests`：被扣留过的请求数 |
| 7 | `holdOutcome`：0 未布置，1 扣留中，2 因提交放行，3 显式放行，4 超时 |
| 8、9 | 放行时的 tick（低位、高位） |

Rosalina 端把 `PxiTraceClient_GetRawProgramStatus` 改成填写一个结构体 `RawProgramStatus`，字段与上表对应。

### 3.3 pxi 改动

**`sysmodules/pxi/source/raw_program.c` / `include/raw_program.h`**

```c
static Handle g_holdTimer;
static bool g_holdActive, g_holdUsed, g_holdReleasePending;
static u32 g_heldRequests, g_holdOutcome;
static u64 g_holdReleaseTick;

static bool isSdTitleQuery(u32 cmd, u32 p1, u32 p2);   // 1/2/0x48 on SD, same rules as today
```

需要实现的函数：

- **`RawProgram_Init`**：增加 `assertSuccess(svcCreateTimer(&g_holdTimer, RESET_ONESHOT));`。它在 `initSystem` 里运行，早于 sender 线程启动。
- **`Handle RawProgram_GetHoldTimer(void)`**。
- **`bool RawProgram_ShouldHold(u32 cmd, u32 p1, u32 p2)`**：加锁后返回 `g_holdActive && isSdTitleQuery(...)`。
- **`void RawProgram_NoteAmReceived(u32 cmd, u32 p1, u32 p2)`**：在**接收**时调用。如果正在扣留并且是 SD 标题查询，`g_heldRequests++`。用它替换现有的 `RawProgram_NoteAmRequest`。
- **`void RawProgram_NoteAmSent(u32 cmd, u32 p1, u32 p2)`**：在**发送**给 Process9 前调用。目录尚未发布并且命令为 1 或 2（SD）时，记入 `earlySdTitleQueries`，并记录第一次的命令号和 tick。被扣留、发布后才放行的请求不会算作"提前"。
- **`static void releaseHold(u32 outcome)`**：只在 `g_holdActive` 时生效。依次执行：`g_holdActive = false`、`svcCancelTimer(g_holdTimer)`、记录结果和 tick、`g_holdReleasePending = true`。
- **`void RawProgram_ExpireHold(void)`**：定时器触发时调用 `releaseHold(4)`。如果此时已经不在扣留中，什么都不做（定时器可能在取消前已经触发过）。
- **`bool RawProgram_TakeHoldRelease(void)`**：返回并清除 `g_holdReleasePending`。
- **`COMMIT` 处理**：无论 `accepted` 与否，都调用 `releaseHold(2)` 并设置 `g_holdUsed = true`。
- **`HOLD` 处理**：先校验头部。超时为 0 时调用 `releaseHold(3)`。否则在可以布置时，设置 `g_holdActive = g_holdUsed = true; g_holdOutcome = 1;`，再调用 `svcSetTimer(g_holdTimer, (s64)ms * 1000000LL, 0)`。

**`sysmodules/pxi/source/sender.c`**

- **句柄数组**：改为 `Handle handles[13] = {terminationRequestedEvent, sessionManager.sendAllBuffersToArm9Event, sessionManager.replySemaphore, RawProgram_GetHoldTimer()};`。
- **会话句柄的起始下标从 3 改成 4**，所有相关的地方都要改：
  - `handles[4 + nbIdleSessions]`；
  - `svcReplyAndReceive(&index, handles, 4 + nbIdleSessions, replyTarget)`；
  - 会话关闭分支里的 `posToServiceId[index - 4]`；
  - `default` 分支里的 `posToServiceId[index - 4]`；
  - 越界检查改为 `(u32)index >= 4 + nbIdleSessions`。

  建议定义一个常量，比如 `#define SENDER_FIXED_HANDLES 4`，避免漏改。改错任何一处，所有 IPC 都会出问题，表现是开机卡死。
- **新增 `case 3`**：
  ```c
  case 3: // raw catalog hold timer
      RawProgram_ExpireHold();
      replyTarget = 0;
      continue;
  ```
  与 `case 1` 的写法相同：如果 `replyTarget` 非零，`svcReplyAndReceive` 已经先完成了回复。
- **发送循环**（`for i < 9`）：在检查 `STATE_RECEIVED_FROM_ARM11` 之后，并且**在 `pendingArm9Commands++` 之前**，加入：
  ```c
  if(i == 7 && RawProgram_ShouldHold(data->requestCommandId,
                                     data->requestParam1, data->requestParam2))
      continue;
  ```
  在 `sendPXICmdbuf(...)` 之前加入：`if(i == 7) RawProgram_NoteAmSent(...);`。
- **接收分支**（`default`）：把原来的 `RawProgram_NoteAmRequest(...)` 改为 `RawProgram_NoteAmReceived(...)`。
- **本地命令处理完之后**：
  ```c
  if(RawProgram_TakeHoldRelease())
      svcSignalEvent(sessionManager.sendAllBuffersToArm9Event);
  ```
  否则被扣住的请求要等下一次别的事件唤醒发送循环才会发出。

**`sysmodules/pxi/source/main.c`**：在 `__wrap_exit` 里关闭定时器句柄。

**静态缓冲区**：被扣住的 pxi:am9 请求会一直占用它的静态缓冲区。这和普通的在途请求一样，`common.h` 里的 `NB_STATIC_BUFFERS 21` 本来就按每个服务各有一个在途请求来设计，不需要改。

### 3.4 Rosalina 改动

**`pxi_trace_client.c/.h`**

- 新增 `Result PxiTraceClient_HoldSdTitleQueries(u32 timeoutMs);`。
- 按 3.2 节修改 `PxiTraceClient_GetRawProgramStatus`。

**`menus/miscellaneous.c` 中 `MiscellaneousMenu_AutoPrepareRawImageBridge` 的新顺序**

```c
#define RAWIMG_HOME_QUERY_HOLD_MS 10000   // 0 disables the hold (rollback switch)

if(rawImgHeldCount != 0) { ... unchanged ... }
... unchanged initialisation ...
if(!MiscellaneousMenu_RawGamesDirectoryHasImages())   // new, see below
{
    MiscellaneousMenu_RecordRawImageAutoPrepare(1, 0, (Result)-1, NULL);
    return false;
}
databaseState = MiscellaneousMenu_EnsureRawTitleDatabase();   // AM work ends here
if(databaseState == RAWIMG_DATABASE_READY)
    MiscellaneousMenu_DeleteRawSdFile(RAWIMG_DATABASE_REBOOT_MARKER);
Result holdResult = 0;   // stays 0 when the hold is disabled, so it never forces a reboot
if(RAWIMG_HOME_QUERY_HOLD_MS != 0)
    holdResult = PxiTraceClient_HoldSdTitleQueries(RAWIMG_HOME_QUERY_HOLD_MS);
detectedCount = MiscellaneousMenu_DetectRawImages(...);
if(detectedCount == 0)
{
    res = (Result)-1;
    goto failure;              // CHANGED: was `return false`; failure commits, which releases the hold
}
... unchanged up to CommitRawPrograms (commit releases the hold) ...
MiscellaneousMenu_LogRawPublication(databaseState, holdResult);   // every boot
if(databaseState == RAWIMG_DATABASE_CREATED ||
   databaseState == RAWIMG_DATABASE_CREATED_PENDING)
    MiscellaneousMenu_FinishFreshDatabaseBoot(...);
```

要点：

- **新函数 `MiscellaneousMenu_RawGamesDirectoryHasImages()`**：打开 `/games` 目录，逐批 `FSDIR_Read`，只要找到一个满足 `MiscellaneousMenu_IsRawImageName` 的普通文件就返回 true。**不要创建目录，不要打开文件**。目的是在完整扫描（30 多个文件，包括 CIA 解析）之前尽快完成数据库检查并开始扣留。
- **出口审计**：从发出 HOLD 到提交之间的所有出口都必须经过提交（`failure` 标签里有 `BeginRawPrograms(NULL)` 和 `CommitRawPrograms(NULL, NULL)`），或者显式调用 `PxiTraceClient_HoldSdTitleQueries(0)`。实现完成后要逐个检查 `return` 语句。
- **`FinishFreshDatabaseBoot` 的重启判断**：满足以下任一条件就认为 HOME 可能看到了不完整的列表：
  ```c
  stale = state == RAWIMG_DATABASE_CREATED_PENDING ||
          R_FAILED(statusResult) || R_FAILED(holdResult) ||
          status.earlySdTitleQueries != 0 ||
          status.holdOutcome == RAW_HOLD_TIMED_OUT;
  ```
  其余逻辑（标记文件、只重启一次）保持不变。
- **日志**：每次开机都向 `/luma/logs/romlauncher-db-init.log` 追加一行（日志内容一律用英文）：
  ```
  publication=<shown-this-boot|automatic-reboot|reboot-suppressed-after-previous-attempt|not-fresh> hold_result=%08lx hold_outcome=<none|active|released-by-commit|released|timed-out> held_requests=%lu early_sd_title_queries=%lu first_early_command=%lx first_early_ms=%lu released_ms=%lu published_ms=%lu
  ```
  这个文件在数据库检查时会被截断重写，所以它总是只包含本次开机的内容。

### 3.5 需要在实机上确认的假设

- **Rosalina 的数据库初始化会不会产生命令 1 或 2**：阶段一假设 am:sys `0x18`（InitializeTitleDatabase）在 AM 内部不会对 SD 发出命令 1 或 2。验证方法：在新卡上开机，进入 HOME 后立即在 Rosalina 里选择 "Dump virtual-title AM trace"。trace 会无条件记录 AM 的命令 1 到 3。检查 HOME 第一次 GetTitleList 之前有没有其他来源的命令 1 或 2。
  - 如果有：在 HOLD 回复里返回布置那一刻的 `earlySdTitleQueries` 作为基线，判断时用"当前值减去基线"。
- **HOME 第一次查询是否早于扣留开始**：比较日志里的 `first_early_ms` 和扣留开始的时间。如果经常早于扣留开始，就要进一步把数据库检查提前，或者缩短扣留开始之前的步骤。

### 3.6 验收测试（实机）

| 编号 | 场景 | 期望 |
|---|---|---|
| T1 | 已有数据库，`/games` 有 30 个 ROM | 第一次开机 HOME 就显示全部图标；日志 `hold_outcome=released-by-commit`、`early_sd_title_queries=0`；记录开机到 HOME 的时间增加了多少 |
| T2 | 全新 SD 卡（FAT32 格式化，只拷入引导文件、`luma` 和 `/games`） | 第一次开机就显示游戏，不重启；`publication=shown-this-boot` |
| T3 | T2 那张卡第二次开机 | 数据库状态为 READY；标记文件不存在 |
| T4 | `/games` 为空或者不存在 | 不布置扣留（`hold_outcome=none`），HOME 正常 |
| T5 | 超时路径：临时在提交前插入 `svcSleepThread(15 s)`，只用于调试构建 | HOME 约 10 秒后出现；日志为 `timed-out`；新卡上会自动重启一次，第二次开机正常 |
| T6 | 回归：启动和退出游戏、休眠唤醒、用 FBI 安装 CIA、Rosalina 导出 trace | 行为与改动前一致 |
| T7 | OLD 3DS 和 NEW 3DS 各测一遍 | 同 T1 和 T2 |

**回退开关**：把 `RAWIMG_HOME_QUERY_HOLD_MS` 设为 0，Rosalina 就不再发送 HOLD，pxi 的行为与现在完全一样。

---

## 4. 阶段二：运行中切换 variant

### 4.1 设计

- **Process9**：在预留的空槽里创建新的 RawSource 条目，并把它插到链表**头部**：`new->next = head; barrier; backend[0x2C] = new;`。旧条目原样保留，所以已有的 `InstalledTitleState`（正在运行的游戏，或者 HOME 正在进行的图标读取）继续读旧文件，之后新建的状态对象会找到新条目。
- **pxi**：就地替换该 TitleID 的目录记录。pxi 侧只是元数据，没有对象持有引用，可以直接替换。
- **存档**：创建 `/luma/saves/<TID>/<新 RomId>/`，并重写 `.active`。
- **运行检查**：如果这个 TitleID 正是当前的应用程序（包括按 HOME 键挂起的情况），Rosalina 拒绝切换。
- **数量限制**：每次开机最多 `RAW_SOURCE_REPLACE_SLOTS = 4` 次。每次切换会占用一个预分配的条目（约 0x78 字节，开机时就分配好），以及一份路径拷贝（不超过 0x200 字节，来自 Process9 的堆）。旧路径不会释放。用完之后提示需要重启。
- **HOME 图标和名称不会更新**，这是阶段三要解决的问题。

### 4.2 Process9（`arm9/source/raw_source.h`、`raw_source_runtime.c`）

- **新增定义**：
  - `#define RAW_SOURCE_REPLACE_SLOTS 4U`。
  - 命令枚举 `RAW_SOURCE_REPLACE = 10` 和 `RAW_SOURCE_QUERY_ENTRY = 14`。当前已用的编号是 0、1、2、4、5、6、7、8、9、12、13。
  - 统计项 `RAW_SOURCE_STAT_REPLACEMENTS`，追加在枚举末尾，不要改动已有编号。
- **`REPLACE` 命令各字的含义**：`[2]` = NCCH 偏移，`[3]` = 期望的容器（整个文件）大小，`[4]` = NCCH 大小，`[5]` = 0，`[6]`/`[7]` = TitleID。SD 卡是 FAT32，文件大小不会超过 32 位。
- **`configure()`**：首次分配改为 `(capacity + RAW_SOURCE_REPLACE_SLOTS) * sizeof(*sources)`，`allocated` 随之调整。开机配置仍然受 `count == capacity` 限制。
- **`RAW_SOURCE_ARM`**：允许在已发布的状态下布置（条件改为 `if(!armed)`）。`CONFIGURE` 仍然要求未发布。
- **新增 `replace(command)`**：
  1. 要求 `armed && published && capture.outer && capture.path`、`command[5] == 0`、`command[4] >= 0x200`、`count < allocated`。
  2. 从 `(RawSource *)api.backend[0x2c]` 开始沿链表查找该 TitleID，必须存在。
  3. `getOuterSize(capture.outer)` 必须**等于** `command[3]`，并且不小于偏移加 NCCH 大小。这样可以防止误捕获其他模块在同一时间打开的 SD 文件。
  4. 把 `configure()` 里复制路径、初始化 factory 和 view 的代码抽成公共函数 `initEntry(source, command, size)`，两边共用。
  5. 插到链表头部：
     ```c
     source->next = (RawSource *)api.backend[0x2c / 4];
     __asm__ volatile("" ::: "memory");
     api.backend[0x2c / 4] = (uintptr_t)source;
     ++count; replacements++; cancelCapture();
     ```
- **按条目统计打开次数**：在 `RawSource` 末尾增加 `uint32_t opens`，在 `openOuter` 成功时递增（加在末尾不影响已有的 static assert）。`RAW_SOURCE_QUERY_ENTRY` 返回数组下标 `command[2]` 对应条目的 `opens`，用于实机验证新条目确实被用到。
- **主机测试**（`arm9/tests/raw_source_runtime_test.c`）需要新增的用例：
  - 发布后执行替换，链表头变为新条目；
  - 旧条目有读者时仍然可用；
  - 槽位用完时返回错误；
  - 容器大小不符时返回错误；
  - 发布后执行 `ARM`、`CANCEL`；
  - 改为按链表遍历查找时，取到的是第一个匹配。
- **ITCM 空间**：代码会增加大约两三百字节。必须确认 `arm9/linker.ld` 里的 ASSERT 仍然通过；常驻区是 `0x01FF8000` 到 `0x01FFA800`，后面是异常栈。

**必须在实机上验证**：静态分析无法确认 Process9 不会按 TitleID 缓存 `InstalledTitleState`。验证方法：切换后启动游戏，用 `RAW_SOURCE_QUERY_ENTRY` 确认新条目的 `opens` 增加了，旧条目没有增加。

### 4.3 pxi

- **新命令 `RAW_PROGRAM_CMD_REPLACE 0x109`**：
  - 请求：`IPC_MakeHeader(0x109, RAW_PROGRAM_RECORD_WORDS, 0)`，后面跟一条记录。
  - 条件：已发布、不在暂存中、记录有效、该 TitleID 已存在。满足时在锁内就地替换，并保留原来的 `generation`。
  - 回复：`IPC_MakeHeader(0x109, 2, 0)`，内容为结果和下标。

### 4.4 Rosalina

- **新增客户端函数**：`PxiTraceClient_ReplaceRawSource(u32 ncchOffset, u32 ncchSize, u32 fileSize, u32 tidLow, u32 tidHigh, u32 snapshot[])` 和 `PxiTraceClient_ReplaceRawProgram(const RawProgramRecord *)`。现有的 `RawImageControl` 会把偏移的高 32 位放进 `[3]`，与 REPLACE 的定义冲突，所以要写专用的 helper。
- **新增 `MiscellaneousMenu_ApplyRawVariantLive(const RawImageMenuInfo *choice)`**，返回以下结果之一：`APPLIED`、`LEGACY_BACKEND`、`TITLE_RUNNING`、`NOT_PUBLISHED`、`NO_SLOTS`、`PROCESS9_FAILED`、`PARTIAL`。执行步骤：
  1. **前置条件**：要求 `rawImgUsingLazySources` 为真，并且 `rawImgHeldInfo` 里有这个 TitleID，否则返回 `LEGACY_BACKEND` 或 `NOT_PUBLISHED`。如果 RomId 与当前的相同，直接返回 `APPLIED`。
  2. **运行检查**：调用 `PMDBG_GetCurrentAppInfo`（用法见 `miscellaneous.c:111`）。如果当前应用程序的 programId 就是这个 TitleID，返回 `TITLE_RUNNING`。
  3. **校验 ROM 布局**：沿用开机流程的 32 位偏移和大小检查。
  4. **创建存档目录**：`/luma/saves/<TID>/<RomId>`，使用 `CreateDirectoryIfNeeded`。这一步失败没有副作用。
  5. **在 Process9 里切换**：依次执行 `ARM_CAPTURE(tid)`、`IFile_Open(choice->path)`、`GetRawImageDiagnostic` 校验、`ReplaceRawSource`，最后 `IFile_Close`。任一步失败就发送 `CANCEL` 并返回 `PROCESS9_FAILED`。容器大小不符时允许重试一次。
  6. **更新 pxi**：调用 `ReplaceRawProgram(MakeRawProgram(choice))`。
  7. **更新存档目录表**：`rawImgHeldInfo[k] = *choice;`，然后调用 `MiscellaneousMenu_PrepareRawSaveCatalog(rawImgHeldInfo, rawImgHeldCount)` 重写 `.active`。
  8. **处理部分失败**：第 6 步或第 7 步失败时返回 `PARTIAL`。此时 Process9 已经切换，必须提示用户在游戏前重启。
- **写日志**：追加到 `/luma/logs/romlauncher-variant.log`：`variant-switch tid=%016llx old_romid=%016llx new_romid=%016llx outcome=%s p9_result=%08lx pxi_result=%08lx save_result=%08lx`。
- **菜单流程**：在 `MiscellaneousMenu_SelectRawVariant` 里 `SaveRawSelection` 成功之后调用上面的函数，按结果显示（界面文字用英文）：
  - `APPLIED`："Variant switched.\nIt will be used the next time you start the game.\nThe HOME Menu icon updates after a reboot."
  - `TITLE_RUNNING`："Close the game first, then select the variant again.\nThe selection is saved and also applies after a reboot."
  - `PARTIAL`："Variant switched, but the save catalog could not be updated (0x%08lx).\nReboot before playing."
  - 其他结果：保持现有的 "Selection saved.\n\nReboot to activate this ROM variant."，并附上原因。
- **菜单环境**：打开 Rosalina 菜单时 FS 和 pxi 仍然正常工作。现有的 variant 菜单本来就会在菜单里扫描文件，可以作为参考。

### 4.5 验收测试

| 编号 | 场景 | 期望 |
|---|---|---|
| V1 | 选一个有两个 variant 的游戏（最好能区分，比如版本号或语言不同），在 HOME 停留时切换，然后启动 | 运行的是新 variant；存档写在新 RomId 目录；新条目的 `opens` 增加 |
| V2 | 再切回原来的 variant | 运行旧 variant，使用旧存档 |
| V3 | 游戏挂起在 HOME 时尝试切换 | 被拒绝，并显示提示 |
| V4 | 连续切换 5 次 | 第 5 次提示需要重启 |
| V5 | 切换后重启 | 选择已保存，开机使用所选 variant |
| V6 | 观察 `p9heap.log` | 每次切换，推指针区空闲空间减少不超过约 0.7 KB |
| V7 | 非 lazy 后端（固件低于 11.8） | 仍然提示需要重启 |

---

## 5. 阶段三（研究）：让 HOME 主动刷新

### 5.0 先做的廉价判断（阶段二完成后）

选一个两个 variant 图标或名称不同的游戏。切换后**真的启动它再退出**，让 HOME 走一次自然的回到前台重扫，看图标和名称是否更新：

- **会更新**：说明 HOME 的刷新逻辑会读取新元数据，阶段三值得做。
- **不会更新**：说明 HOME 按 TitleID 缓存了图标（可能在它的 extdata 缓存里）。即使触发刷新也没用，**终止阶段三**。另外记录一下重启之后会不会更新。

### 5.1 不要做

- 不要伪造 APT 参数（原因见 2.2 节）。
- 不要伪造 SD 卡插拔通知。

### 5.2 第一步：用 GDB 抓重扫时的调用栈

准备：

- **GDB**：devkitARM 自带 `arm-none-eabi-gdb`，在 Docker 镜像里的路径是 `/opt/devkitpro/devkitARM/bin/`。也可以用 WSL 里的 `gdb-multiarch`。
- **网络**：主机和 3DS 在同一个局域网。

步骤：

1. 在 Rosalina 菜单里依次打开 Debugger options、Enable debugger。
2. 在 Rosalina 菜单里打开 Process list，选中 `menu`，选择 Attach debugger，记下它分配的端口（4000 到 4002）。关闭 Rosalina 菜单。
3. 在 GDB 里执行 `set architecture arm`，然后 `target remote <3DS IP>:<端口>`。
4. 设置断点（日版 v31 地址）：
   - `break *0x0010E73C`：AM GetTitleList 的包装函数（IPC 头 `0x00020082`）；
   - `break *0x0010E6EC`：AM GetTitleCount 的包装函数。

   这两个函数在静态代码里既没有直接调用，也没有数据引用，调用者是运行时组装的函数指针，所以只能用动态方法找。
5. 执行 `continue`，在 HOME 里启动一个游戏，再从 HOME 关闭它。断点命中后执行 `info registers` 和 `x/256wx $sp`，把输出保存成文本。反复 `continue`，收集同一轮重扫的所有命中（SD 和 NAND 各一次）。
6. 另外在 `0x0022F428` 的返回点设断点，确认是哪个调用者处理了"软件退出"之后的流程（这个函数有 10 个调用者，可以用 `hm.py callers 22f428` 列出）。
7. 收集完成后执行 `detach`，并关闭调试器。

分析：

- 运行 `py -3 analysis/homemenu/tools/hm.py stackret <保存的输出>`，列出栈上可能的返回地址（前一条指令是 BL 或 BLX 的值）。
- 据此还原调用链：AM 包装函数、标题列表服务、重扫函数 F、恢复处理函数 G、`0x22F428` 的调用者。

**这一步的产出**：确定重扫函数 F 的入口、参数（`this` 是否来自某个全局单例）和所在线程；确认开机时的第一次枚举是否也走 F；确认调用 F 之前 HOME 有没有依赖某个状态变量（比如当前所在的界面）。

### 5.3 第二步：设计补丁

- **补丁位置**：`sysmodules/loader/source/patcher.c` 中 `patchCode` 的 `isHomeMenu` 分支（约 1441 行）。任何特征码匹配失败都只能**跳过补丁，不能 `goto error`**，必须保证 HOME 能正常启动。
- **触发方式**：在 HOME 的内存里放一个 u32 标志。Rosalina 通过 `svcMapProcessMemoryEx` 映射 HOME 的内存并写入这个标志，参考 `sysmodules/rosalina/source/process_patches.c:80` 的用法（按进程名 `menu` 打开）。Rosalina 需要知道标志的地址，可以选下面任一做法：
  - loader 在代码洞里写入"魔数 + 标志地址"，Rosalina 扫描这个魔数；
  - Rosalina 用同一套特征码自己算出地址。
- **挂钩点**：主线程里 HOME 处于顶层、空闲时每帧都会执行的位置。候选是前台 APT 分发器 `0x0010FD98` 的入口，需要先用 GDB 确认它是否每帧都在主线程调用。钩子的逻辑是：`if(flag) { flag = 0; F(...); }`，然后执行被覆盖的原指令。
- **代码洞**：HOME 的 .text 没有现成的空闲区。候选位置：Luma 已经把 SMDH 锁区检查函数的开头改成了 `mov r0,#1; bx lr`，函数剩下的部分是死代码，需要量一下它有多长。.bss 不可执行，不能用。
- **版本适配**：挂钩点、F、全局对象的字面量、代码洞都要按字节特征唯一匹配。各区域 HOME 的 TitleID 见 `patchCode` 开头。没有全部匹配就不打补丁，Rosalina 检测不到魔数时也就不提供刷新。
- **Rosalina 侧**：阶段二切换结果为 `APPLIED`，并且检测到补丁时，设置标志，并提示 "HOME Menu will refresh after you close this menu."

### 5.4 风险与决策点

- **在错误的界面调用 F 可能让 HOME 崩溃**：例如在文件夹、设置子菜单或对话框里。缓解办法是只在第一步确认过的顶层状态下执行 F；状态不符就保留标志，等下一帧再检查。
- **时间盒**：第一步和第二步合计 3 到 5 个工作日。如果 F 依赖复杂的状态，或者无法稳定地适配多个版本，就停止，维持"图标在重启后更新"。

---

## 6. 构建、测试与工具

- **构建**（在仓库根目录，用 PowerShell，不要用 `&&`）：
  ```powershell
  docker run --rm -v "$($PWD.Path):/work" -w /work luma3ds-build:rawimg-trace bash -lc "git config --global --add safe.directory /work; make -j8"
  ```
  必须挂载到 `/work`，因为已有的依赖文件引用了 `/work/...`。容器里的工具要用完整路径，比如 `/opt/devkitpro/devkitARM/bin/arm-none-eabi-objdump`。
- **ARM9 主机测试**（WSL，带 ASan 和 UBSan）：
  ```powershell
  wsl -e bash -lc 'cd /mnt/c/Users/litto/Documents/ChatGPT/Luma3DS-Mod/arm9/tests; gcc -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -o /tmp/raw_source_runtime_test raw_source_runtime_test.c; /tmp/raw_source_runtime_test'
  ```
  不要提交编译产物 `arm9/tests/raw_source_runtime_test`。
- **实机日志**：

  | 路径 | 内容 |
  |---|---|
  | `/luma/logs/romlauncher-db-init.log` | 数据库检查、扣留和发布情况（阶段一） |
  | `/luma/logs/p9heap.log` | Process9 堆空闲空间，每秒一行 |
  | `/luma/logs/romlauncher-loader.log` | loader 打 raw 存档补丁失败时的记录 |
  | `/luma/logs/virtual-title-am9.log` | 在 Rosalina 里选择 "Dump virtual-title AM trace" 后导出；先选 "Clear virtual-title AM trace" 可以清空 |
  | `/luma/logs/romlauncher-variant.log` | 新增，阶段二 |
- **trace 分析**：
  - 记录行的正则：`^\d{4} [0-9a-f]{16} (REQ|RSP|FIN) (\S+)\s+cmd=(\w+)`；
  - 换算秒数：tick 除以 `268111856`；
  - 文件头的 `records=`、`dropped=` 表示记录数和丢弃数。
- **HOME 代码分析**：
  - 代码转储：`analysis/homemenu/jpn_v31/homemenu-code.bin`。基址 `0x100000`，.text 结束于 `0x30514C`。这个文件没有纳入 git 跟踪，接手时需要从当前工作目录拷贝。
  - 辅助脚本：`analysis/homemenu/tools/hm.py`，需要先 `py -3 -m pip install capstone`。支持的命令有 `words`、`dis`、`callers`、`stackret`。
- **项目约定**：
  - 日志内容和界面文字一律用英文；
  - PowerShell 命令里不用 `&&`；
  - 改动 ARM9 常驻代码后要确认 ITCM 的 ASSERT 仍然通过。

## 7. 提交建议

- **提交 A**（阶段一）：pxi 扣留机制、Rosalina 调整准备顺序、新卡首次开机的兜底重启。也就是 1.2 节的工作区改动加上阶段一的改动。
- **提交 B**：阶段二。
- **提交 C**：阶段三，单独提交，默认依赖特征码检测，检测不到就不启用。
