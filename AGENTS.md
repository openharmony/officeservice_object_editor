# AGENTS.md — object_editor（对象编辑）

> 路径: `foundation/officeservice/object_editor` | 子系统: `officeservice` | SysCap: `SystemCapability.ContentEmbed.ObjectEditor` | 仅标准系统
>
> **维护规则**: 使用 agent 进行代码修改时，如新增代码结构或功能特性，必须同步更新本文档及 `docs/knowledge/` 下对应知识文档。

## 代码结构

```
interfaces/
  kits/c/                  # 对外 NDK 头 — content_embed_{common,proxy,document,extension}.h (@since 24)
  innerkits/include/       # 内部接口 — 三条 IPC 通道、错误码、常量（无 GN 目标，纯头文件）
frameworks/
  ndk/                     # NDK C API 实现 — 安装为 ndk/libcontent_embed_ndk.so
  kits/extension/          # OE Extension 运行时框架（type 511）
extension_ability/         # Extension 进程 IPC 骨架（stub + 反调 proxy；编入 content_embed_extension）
client/                    # 客户端库 — ObjectEditorClient 单例、ManagerProxy、回调 Stub、死亡监听
document/                  # MS-CFB 复合文档引擎（StorageIO/DirTree/AllocTable/Stream）
package/                   # 通用包兜底（Ole10Native + inotify；编入 client .so）
system_ability/            # SA 66528 主体 — 路由/连接池/限流/空闲退出（libcontent_embed_service.z.so）
database/                  # 注册库（RDB + resmgr + content_embed_config 解析）
common/                    # ObjectEditorConfig(DLP)、UserMgr、SystemUtils、ExtensionProxy
utils/                     # 权限校验、BMS 工具、事件管理、HiLog 封装（域 0xD005118）
sa_profile/                # 66528.json（bindercall 按需拉起、auto-restart=false）
etc/                       # object_editor_service.cfg + diversion_map.json（OLE 改道表）
test/                      # unittest（40 套）+ fuzztest（18 个 NDK proxy fuzzer）+ mock/
```

> 若子目录包含自己的 `AGENTS.md`，则该目录范围内的任务以子目录文档为准。

| 构建目标（`part:object_editor`） | 类型 | 产物 |
|---|---|---|
| `frameworks/ndk:content_embed_ndk` | 共享库 | `ndk/libcontent_embed_ndk.so`（对外 C API） |
| `frameworks/kits/extension:content_embed_extension` | 共享库 | `libcontent_embed_extension.z.so`（Extension 框架 + extension_ability 骨架） |
| `frameworks/kits/extension:content_embed_extension_module` | 共享库 | dlopen 入口（`extensionability/`，type 511） |
| `client:content_embed_client` | 共享库 | `libcontent_embed_client.z.so`（含 document/package/common 源码） |
| `system_ability:content_embed_service` | 共享库 | `libcontent_embed_service.z.so`（SA 主体，`use_exceptions`） |
| `utils:content_embed_utils` | 共享库 | 权限/事件/日志工具 |
| `sa_profile:object_editor_service_sa_profile` | profile | `/system/profile/object_editor_service.json` |
| `etc:object_editor_service_etc` / `:object_editor_service_diversion` | 配置 | init cfg / `diversion_map.json` |
| `test:test_target` | group | `unittest:unittest` + `fuzztest:fuzztest` |

`bundle.json` 的 `group_type`（fwk/service/test）是目标清单事实源；依赖 27 个 OH 组件。

## 知识路由

| 问题 | 先读 |
|---|---|
| 三条 IPC 通道（Manager 9 命令 / Extension 7 命令 / Callback 4 命令） | `interfaces/innerkits/include/iobject_editor_manager.h` → `object_editor_manager_stub.cpp`（手写分发表） |
| 会话建立全流程（StartWork → SA 路由 → AMS 拉起 → Initial） | `client/src/object_editor_client.cpp` → `system_ability/src/object_editor_manager_system_ability.cpp` |
| 格式选择策略（默认应用/最新注册/diversion/通用包） | `GetObjectEditorFormat` + `HandleDefaultAppFormatPolicy`（`object_editor_manager_system_ability.cpp`） |
| 注册数据入库与 BMS 事件 | `database/src/object_editor_manager_database.cpp` → `object_editor_manager_utils.cpp`（`content_embed_config` 解析） |
| CFB 复合文档读写 | `document/src/storage.cpp`（`StorageIO::Load/Flush`）→ `dirtree.cpp` → `stream.cpp` |
| 共享 `Stream` 并发与所有权（`streamMutex_`/`Close`/`shared_ptr`） | `document/src/stream.cpp` → `document/src/pole.cpp`（`GetStream`/`DeleteEntry`/`~Storage`） |
| `StreamImpl::entry_` 读取与 `DirTree`/`ExtendEntry` 写入的锁对称 | `document/src/stream.cpp`（`entry_` 解引用全程持 `ioMutex_`）→ `document/src/storage.cpp`（`ExtendEntry`） |
| OEID 存储与序列化 | `document/src/object_editor_document.cpp`（`FlushOEid`）→ `document/src/utils.cpp` |
| Extension 生命周期与回调 | `frameworks/kits/extension/src/object_editor_extension.cpp` → `extension_ability/src/object_editor_extension_stub.cpp` |
| 客户端回调分发与销毁竞态 | `client/src/object_editor_client_callback.cpp`（`DispatchFlagGuard`）→ `object_editor_extension_death_recipient.cpp`（`ExtensionDeathCtx`） |
| 空闲回收（Extension 20s / SA 600s） | `system_ability/src/object_editor_connection.cpp` → `object_editor_manager_system_ability.cpp`（`TimerThreadStopSA`） |
| Extension 连接建立与并发复用 | `object_editor_manager_system_ability.cpp`（`ConnectObjectEditorExtAbility`，`connectMutex_`）→ `object_editor_connection.cpp`（`StartConnect/DoConnect`） |
| 错误码 | `interfaces/kits/c/content_embed_common.h`（对外）+ `object_editor_err_code.h`（内部四族）+ `frameworks/ndk/src/object_editor_native_common.cpp`（映射表） |
| 权限/限流/调用方校验 | `object_editor_manager_system_ability.cpp`（`CallbackEnter`）+ `utils/src/object_editor_permission_utils.cpp` |
| DLP 拦截 | `common/src/object_editor_config.cpp`（唯一消费点，fail-closed） |
| 快照传递机制 | `frameworks/ndk/src/object_editor_proxy_capi.cpp`（GetSnapshot）+ `extension_capi.cpp`（SetSnapshot，PNG 走文件不走 parcel） |
| mock 体系 | `test/mock/`（链接期符号抢占 + gmock + `stub.h` 二进制补桩三种机制） |

### docs/knowledge 文档路由

| 问题 | 先读 |
|---|---|
| OE、OEID、会话、diversion 等术语的当前仓语义 | [术语表](docs/knowledge/glossary.md) |
| 业务定位、职责边界、输入输出与协作服务 | [业务背景](docs/knowledge/business-context.md) |
| 架构分层、关键流程、非功能设计与构建入口 | [架构设计及约束](docs/knowledge/architecture.md) |
| 修改代码前的 IPC/并发/生命周期/安全/格式约束 | [编码铁律](docs/knowledge/coding-standards.md) |

按任务选择文档：先查[术语表](docs/knowledge/glossary.md)统一语义，再读[业务背景](docs/knowledge/business-context.md)与[架构](docs/knowledge/architecture.md)定位模块，最后沿文中源码路径深入；修改实现前核对[编码铁律](docs/knowledge/coding-standards.md)。上述知识用于导航，具体行为仍需结合当前源码与实际配置确认。

**关键术语**: OE（对象编辑框架）、OEID（OE 文档标识，存根目录项 CLSID）、OE Extension（type 511 contentEmbed）、PACKAGE_OEID（`0003000C-...` 通用包兜底）、diversion（Windows OLE CLSID 改道）、isLinking（嵌入 vs 链接）、OESA_UID（7061，SA 固定 UID）、documentId（UUID v4 会话键）。

**按任务类型定位**:

| 任务 | 起点 |
|---|---|
| 新增/修改 IPC 命令 | `iobject_editor_manager.h`（枚举+接口）→ stub → proxy → SA 实现（4 处同步，见宪法 1） |
| 新增 OE 服务端格式支持 | `content_embed_config.json` 字段 → `object_editor_manager_utils.cpp`（解析）→ RDB 表 |
| 修改复合文件格式行为 | `document/src/storage.cpp`（Flush 写序）→ 对应测试套 `test/unittest/document/` |
| 修复会话/回调竞态 | `client/src/object_editor_client_callback.cpp` → `object_editor_client.cpp`（`PrepareForDestroy`）→ `client/src/object_editor_extension_death_recipient.cpp`（死亡通知） |
| 调整生命周期/空闲策略 | `object_editor_connection.cpp`（20s）+ `object_editor_manager_system_ability.cpp`（600s） |
| 修复连接池并发/重复连接 | `system_ability/src/object_editor_manager_system_ability.cpp`（`ConnectObjectEditorExtAbility`） |
| 修复流/目录树并发（`entry_` 字段竞态） | `document/src/stream.cpp`（`StreamImpl` 读锁对称） |
| 新增 NDK C API | `interfaces/kits/c/` 头 → `frameworks/ndk/src/*_capi.cpp` → fuzzer（`test/fuzztest/frameworks/ndk/proxy/`） |

**编辑任何文件前，先声明**: (1) 任务类别、(2) 已读文档（本文 + docs/knowledge 对应篇）、(3) 适用约束（项目宪法条目编号）。

## 项目宪法（专家约束）

1. **IPC 面四处同步**: 三个 `.idl` 文件**均无 GN 目标引用**，stub/proxy 全手写。改 Manager IPC 面 = 同步改 `iobject_editor_manager.h`（接口 + `IObjectEditorManagerIpcCode`）、`object_editor_manager_stub.cpp`（分发表 + handler）、`object_editor_manager_proxy.cpp`、SA 实现。Extension/Callback 通道同理。
2. **IPC 命令只追加**: 新命令追加到 `IPC_CODE_END` 前，禁止重排/删除既有枚举——重排会静默破坏全系统跨进程 IPC。
3. **接口令牌与命令校验前置**: 所有 proxy `WriteInterfaceToken` + `TF_SYNC`；所有 stub 先校验 descriptor 与 code 范围再解 parcel；Extension 侧新命令必须校验 `GetCallingUid()==OESA_UID(7061)` 或 `callerTokenId`。
4. **回调锁外执行**: 客户端 `callbackMutex_` 锁内只取指针/查表/置 `DispatchFlagGuard` 标志，用户 C 回调在锁外（binder 线程）执行；回调内禁止调用会获取该锁的 API。
5. **禁止 detach 线程**: 新增长生命周期线程必须可 join；现有 `TimerThreadStopSA` 的 detach+捕获 this 是已知缺陷，禁止复制。
6. **销毁顺序**: 持客户端指针的 death recipient 先 `RemoveDeathRecipient` 再销毁对象（`DestroyExtensionProxy/StopWork` 现有序序不可调换）；`PrepareForDestroy` 分发中拒绝销毁的语义必须保留。
7. **OEID 字段语义**: OEID = 根目录项 CLSID（`DirTree` index 0）；`Storage::Clsid()` 读的是文件头 CLSID，两者不同字段，禁止混用。GUID 序列化按前 3 组小端反转的既定规则。
8. **Flush 事务写序**: 目录树 → MiniFAT → FAT → DIFAT → Header 最后；失败仅回滚内存。禁止在序列中插入落盘步骤。碎片回收 `RebuildAndFlush` 的“新建-拷贝-验证-替换”顺序不可省略验证。
9. **DLP fail-closed**: 查询失败一律按“在 DLP 沙箱”处理；`WITH_DLP` 仅 `system_ability`/`frameworks/ndk` 定义（`object_editor_dlp_part_enabled`，见 `object_editor.gni`）；client .so 内同源码无宏，修改 `object_editor_config.cpp` 需考虑双编译环境。
10. **安全前置**: 服务端处理文件路径前必须 `SystemUtils::ValidateAndNormalizePath`（防沙箱逃逸）；文件后缀过 `IsValidFileExt`（防 SQL LIKE 注入）；新 IPC 命令接入 `CallbackEnter` 权限矩阵与 50 req/s 限流；注册来源保持 `REGISTER_OBJECTEDITOR_EXTENSION` 准入校验。
11. **错误码转换**: 内部四族（3531xxx/3532xxx/3533xxx/3534xxx）跨层必须经 `ConvertErrorToCode`/`ValidateErrorCode` 转为 `CE_ERR_*` 对外码；禁止往 `SA_CONNECT_LIMIT_EXCEED` 上叠加新语义（该码已混用三种失败场景）。
12. **安全构建配置**: 生产库保持 `branch_protector_ret = "pac_ret"` + `sanitize { cfi = true; cfi_cross_dso = true; }`；豁免需具体理由。DLP 代码必须 `#ifdef WITH_DLP` 包裹。
13. **禁止魔数**: 复用已定义常量（`OBJECT_EDITOR_SERVICE_SA_ID=66528`、`LOAD_TIMEOUT_MS=5000`、`SA_EXIT_TIME_S=600`、`RETRY_TIMES`、`CONNECT_TIMEOUT` 等）；新增数值常量一律命名定义。
14. **同名源码双编译**: `object_editor_config.cpp`/`object_editor_document.cpp` 等同时编入 client .so（无 WITH_DLP）与 ndk .so（有）——修改需确认两处编译语义一致。
15. **修改业务实现必须运行受影响测试套**（`test/unittest/<module>/` 对应 `ohos_unittest` target）；报告完成前给出已验证/未验证清单。
16. **StreamImpl 并发纪律**：`StreamImpl` 全部可变状态由 `streamMutex_`（recursive）保护，所有公有方法全程持锁并检查 `closed_`；锁序单向 `Storage::mutex_ → streamMutex_ → StorageIO::ioMutex_`，禁止反向。`Storage::DeleteEntry`/`~Storage` 放弃流所有权前必须先 `Close()` 排空在途操作；`GetStream(reuse=true)` 不得复用已关闭流。
17. **Extension `objects` map 原子性**：`ceInstance_->objects` 上的"存在性检查 + 插入"必须在**同一把 `objectsMutex` 临界区**内完成（`CreateObject` 先锁外构造完对象再进单临界区）；禁止恢复 check→锁外→re-check+insert 双检模式。回滚 erase 必须校验 `iter->second == object` 身份，禁止按 documentId 盲擦。onAttach/onDetach 保持锁外调用。已知独立残余（TB2）：Close 的 erase 与 onDetach 调用之间窗口的回调顺序。
18. **SA 代理锁纪律**：`oeSAProxy_`/`deathRecipient_` 只在 `proxyMutex_` 下访问；`GetObjectEditorProxy` 无自锁（函数头注释声明调用方必须持 `proxyMutex_`）。`LoadSystemAbilitySuccess` 先 `proxyMutex_` 发布 proxy、再 `loadMutex_` 置 `loadState_` + `notify_all`（顺序不可倒；notify 必须 all，多调用方可并发等待）。`GetIObjectEditorManager` 禁止持 `proxyMutex_` 跨 samgr 调用与 `WaitLoadStateChange`（快查块持锁即释放，等待在锁外，返回前重新持锁）。`proxyMutex_` 与 `loadMutex_` 禁止嵌套。
19. **SA 状态监听器锁纪律**：`saStatusListener_` 只在 `listenerMutex_` 下访问（`SubscribeSystemAbility`/`UnsubscribeSystemAbility` 函数级加锁，"判空 + 赋值"必须原子）。`listenerMutex_` 禁止与 `proxyMutex_` 嵌套——`GetIObjectEditorManager` 在 `proxyMutex_` 临界区**外**调用 `SubscribeSystemAbility`（同时避免持 `proxyMutex_` 跨 samgr 订阅调用）。锁链单向：listener `mutex_`（OnRemove）→ `proxyMutex_`（SARegCleanUp，即释放）→ `listenerMutex_`（Unsubscribe），禁止任何反向获取。
20. **Extension 死亡通知调度纪律**：`OnRemoteDied` 解引用 `proxy_` 前必须在共享 `ExtensionDeathCtx`（`ObjectEditorClient::GetOrCreateExtensionDeathCtx` 按 proxy 发放，同一 proxy 的**所有** recipient 实例共享一个 ctx——重复 StartWork 会产生多实例，per-recipient 状态会漏掉旧实例的在途回调）内完成"快照 + `dispatchCount++`"；用户回调与 IPC 锁外执行；销毁路径 `OH_ContentEmbed_DestroyExtensionProxy` 先过 `PrepareExtensionDeathCtxForDestroy`（在既有 `PrepareForDestroy` 之前，拒绝须零副作用）——`dispatchCount>0` 时**拒绝**（`CE_ERR_PARAM_INVALID`，语义对齐回调路径，禁止用等待：`onErrorFunc` 重入销毁会自死锁），否则置 `invalidated` 再 `delete proxy`。协调状态禁止只挂 `proxy->deathRecipient` 字段（`StopWork` 成功后清空它）；`extensionDeathCtxMutex_ → ctx->mutex` 是唯一允许嵌套方向，与其余 client 锁（`proxyMutex_`/`listenerMutex_`/`callbackMutex_`）禁止嵌套。
21. **SA 连接池 check-then-insert 原子性**：`ConnectObjectEditorExtAbility` 的"`CheckConnectionLimit` 查表 → `StartConnect` → `connectionMap_` 插入"复合操作必须在**同一把 `connectMutex_` 临界区**内完成（锁序单向 `connectMutex_ → connectionMapMutex_`，后者只在 check/insert 两处短暂持有）；并发 `StartObjectEditorExtension` 对同一 extension 的第二个请求因此命中第一个连接并复用。禁止恢复"check 解锁后、插入前无锁"的窗口——双连接互相覆盖 map 条目，被覆盖连接的孤儿 `timerThread_` 在 20s 空闲后会对真实 extension 误断连。`connectionMapMutex_` **禁止跨 `StartConnect`/`DoConnect` 的 binder 等待持有**（`OnAbilityDisconnectDone` 先同步回调后 notify，持 map 锁等待会级联阻塞 erase/stop/idle 全部路径）；`StopObjectEditorExtension` 持 map 锁调 `StopConnect()` 属既有现状，禁止扩大该模式到新代码。
22. **Extension 回调族字段读取锁对称**：`OH_ContentEmbed_Extension_CallbackToOnUpdate/OnError/OnEditingFinished` 读取 `object->clientCb`（sptr，内部 `refs_` 指针+引用计数非原子）与 `object->document`（unique_ptr）前必须先取 `object->ceInstance->objectsMutex`，在临界区内拷贝快照（sptr 拷贝构造即 `IncStrongRef`，锁外执行即数据竞争——UAF/泄漏），随后**锁外**调用客户端 binder 回调（`OnUpdate` 等可能重入 extension 并获取 `objectsMutex`，持锁调用自死锁）。`CallbackToOnExtensionStopped` 的 map 快照与每个对象的 `clientCb` 拷贝必须在**同一**临界区完成。写端（`CreateObject` 的字段填充）当前都在对象发布前完成，读端对称持锁是防御任何未来发布后写路径（如 Close 清字段）的强制不变量。`object->ceInstance` 为 null：该字段唯一写者是 `CreateObject` 构造期赋值、发布后从不清空，故此类句柄必然未经生产路径发布——无实例锁可取、亦无生产写者。三个 `CallbackToOn*` 在读取 `ceInstance` 之前对 `object->clientCb` 做**前置纯空比较**（`sptr::operator==` 只读 `refs_`，无拷贝构造/`IncStrongRef`/解引用，不属本条约束的拷贝构造；该 pre-lock 读与宪法 24 已知边界的 `ceInstance` 前置读同窗口同类）：null → `CE_ERR_CLIENT_CALLBACK_NOT_REGISTERED`（调用方可观测状态）；非 null 而后 `ceInstance` 为 null → 损坏句柄返回 `CE_ERR_NULL_POINTER`（守卫保留）。真实已发布句柄路径（锁内快照 + 宪法 24 pin）不受前置检查影响。
23. **StreamImpl entry_ 读取锁对称**：`StreamImpl` 解引用 `entry_`（指向 `DirTree::entries_` 内元素的裸 `DirEntry*`）的一切公有路径（`Read/Write/Getch/Seek/Size/Path` 与构造期 `Init`）必须在 `streamMutex_` 之外**全程同时持 `StorageIO::ioMutex_`**（经 `friend class StreamImpl` 授权访问）——`DirEntry` 的 `size_/start_/name_` 全部写者（`ExtendEntry`、DirTree create 的槽位复用赋值/push_back、`DeleteEntry` 失效化、Flush 序列化）都在 `ioMutex_` 下运行，读端无锁即数据竞争：`Size`/`Start` 快照对撕裂会走错块链（跨 4096 阈值的小/大块切换改写 `start_` 时尤其）。`ioMutex_` 递归，锁内嵌套 `io_->` 调用（`GetHeader`/`Follow*BlockTable`/`Load/SaveBlock`/`ExtendEntry`，以及本身无锁的 `SbBlocks()` 引用读）安全重入；持 `ioMutex_` 期间禁止回调上层或反向获取 `streamMutex_`/`Storage::mutex_`（锁序 `Storage::mutex_ → streamMutex_ → ioMutex_` 单向，StorageIO 不引用上层类型，天然无反向边）。禁止只锁"快照片段"而不覆盖整段决策——`PrepareRead`/`RefreshBlocks`/`EnsureWriteCapacity`/小大块 dispatch 必须同一临界区，否则 Size/Start/链快照可跨写交错。`std::deque` 端部插入不失效元素引用（报告的 push_back 迁移机制不成立），真实失效向量是构造期 `Load`/`Clear`（仅构造时可达）与槽位复用赋值（由宪法 16 的 Close-first 挡住）；本条是读端与写端的**对称持锁**纪律。
24. **CallbackToOnUpdate 句柄生命周期 pin**：`objects` map 是 `ContentEmbed_Object` 唯一长期强引用持有者，`Close`/CreateObject rollback 的 erase 释放最后引用即销毁对象——`CallbackToOnUpdate` 的锁内快照只解决字段撕裂、不延长对象生命周期，`ceDocument` 裸快照在 [解锁→binder 回调完成] 毫秒级窗口内可悬垂。修复不变量：**先扫描 map（只触 map 内 shared_ptr）、命中后 pin `objectRef`（拷 `shared_ptr<ContentEmbed_Object>` 局部）才允许读 `object->clientCb`/`document` 字段，`objectRef` 活过整个 `OnUpdate` binder 调用；扫描 miss = stale 句柄（已 Close/未发布）——`OBJECT_EDITOR_LOGW` 告警 + `CE_ERR_PARAM_INVALID` 拒绝，且 miss 路径禁止解引用 `object`**（对象可能已释放，读即 UAF）。顺序是强制不变量：任何"先读字段再查 map"的写法都把 miss 路径变成 UAF。修改本函数时保持：字段读与 map 扫描同一 `objectsMutex` 临界区、binder 回调在锁外（宪法 22 两段式不破坏）。已知边界：函数入口 `object->ceInstance` 读与 `clientCb` 前置纯空比较（宪法 22）仍在锁外——整句柄 pre-lock 窗口需 P2 token 化（API 演进）；`OnError`/`OnEditingFinished` 无锁后 document 解引用（只传标量）不适用本条；`GetDocument` 出参与 `SetSnapshot` 无锁读为同族残余。
25. **Stream 共享所有权**：`Storage::GetStream` 返回 `std::shared_ptr<Stream>`（`streams_` 为 `list<shared_ptr<Stream>>`）；`DeleteEntry`/`~Storage` 只 `Close()` 并放弃自身引用，调用方持有的副本使已关闭流继续存活并快速失败（`closed_` 短路使悬垂 `entry_/io_` 无害）。禁止把流所有权回收为独占（unique_ptr/裸指针返回值）；缓存流句柄必须持 `shared_ptr` 副本，禁止缓存裸 `Stream*`（`DeleteEntry` 的 `remove_if` 后即 UAF）。
26. **数据库 store_ 快照纪律**：`store_` 只在 `storeMutex_`（shared_mutex，mutable，叶子锁）下读改——读侧经 `SnapshotStore()` 拷 `shared_ptr` 副本，赋值点持 unique_lock 短临界区（锁内禁 RDB/IPC 调用）。所有流程入口取一次快照并**显式传参**给 `DoInsert/DoDeleteBundle/QueryBySql/HasRegisteredOEFormat/ExecuteTransactionSql/GetBundleNameAndCreateTime/PrepareRefreshDb/RefreshDb/CreateDefaultTable`，禁止辅助函数直读 `store_`（事务必须落在同一 store 实例）。`OpenDb` 先在局部 store 建表验证、成功后才发布。
27. **FileWatcher 线程回收纪律**：`threadCreated_` 只能在 `pthread_create` 成功后、同一 `mutex_` 临界区内置位（禁止先置位后建线程——Stop 会 join 未初始化 tid）。`Stop` 判定基于 `threadCreated_` 而非 `running_`：锁内 `ClaimJoinTask()` 原子领取 join 任务（置空 `watchThread_` + 复位 `threadCreated_`，防双 join UB），**join 一律在锁外**（watcher 线程在 `ReadEvents` 持锁 select）；自停路径（`pthread_equal` 命中）只置 `running_=false`，残留由后续 Stop/Start/析构回收。`Start` 遇未回收残留：**fd 设置成功后**才在锁内领取 tid、锁外 join 旧线程、再建新线程（fd 失败早退路径禁止已领取的 tid——领取后丢弃会把残留变成永久不可回收僵尸）；**`running_` 的重新武装只能在 create 临界区内、join 完成之后**——被领取的残留线程可能仍在 WatchLoop 内、仅凭"循环检查处观测 `running_==false`"退出，join 前翻回 true 会造出永不退出的"永生线程"，使 Start 的无条件 join 永久挂起；`Start` 全程持 `starting_` 单飞闩锁（CAS 获取、RAII 释放）排除并发 Start 在 join 窗口内挤入重复建线程；create 前锁内重查 `inotifyFd_ < 0` **且** `threadCreated_`。
28. **DirTree current_ 游标纪律**：禁止在共享 `Storage` 上做多步游标复合操作（save→`EnterDirectory`→`ListEntries`→restore）——每步独立持锁，步骤间 `current_` 无保护，并发交错互相污染。按路径列举目录一律用 `ListEntriesAt(path, result)`（Storage/StorageIO/DirTree 三层：解析路径到 entry 后取 Children，全程不读写 `current_`；StorageIO 层持 `ioMutex_` 与并发 `EnterDirectory` 互斥）。`ListEntriesAt` 的相对路径锚定**根**而非当前游标。
29. **Proxy 回调字段锁纪律**：`ContentEmbed_ExtensionProxy` 的四个回调字段（`onUpdateFunc`/`onErrorFunc`/`onEditingFinishedFunc`/`onExtensionStoppedFunc`）的一切写（`OH_ContentEmbed_Proxy_Register*`）与读（`StartWork` 的注册完整性判空、`ObjectEditorExtensionDeathRecipient::NotifyExtensionAbnormalExit`——`OnRemoteDied` 的死亡分发助手）都必须在 `ObjectEditorClient` 的 `callbackMutex_` 下进行——统一经 `GetInstance().AcquireCallbackLock()` 取短临界区，与 binder 分发侧（`ObjectEditorClientCallback`）的持锁读配对。死亡分发路径（宪法 20）中 proxy 指针在 `ctx->mutex` 下快照、`onErrorFunc` 在 `callbackMutex_` 下快照——两锁禁止嵌套、各取独立短临界区，错误回调必须在两锁外调用。新增 proxy 级 Register API 或新增读这些字段的路径时必须同样持锁；禁止在持 `callbackMutex_` 时调用任何用户回调（回调内重注册会自死锁）。
30. **Extension object 级回调字段锁纪律**：`ContentEmbed_Object` 的 object 级回调字段（`onGetCapabilityFunc` 等）的写入必须经 `SetObjectCallbackLocked`——在 `object->ceInstance->objectsMutex` 短临界区内赋值；`ceInstance` 为 null 的对象从未发布进任何 `objects` map、没有读者，模板内保持裸写以兼容既有语义。读取侧（`GetSnapshot`/`DoEdit`/`GetCapability` 等 handler）必须在 `objectsMutex` 临界区内把函数指针拷贝到局部变量，锁外只调用局部快照——**禁止释放锁后重读字段再调用**。回调一律锁外执行（防重入死锁，与宪法 17 的 onAttach/onDetach 锁外原则一致）。
31. **object 级回调全字段锁覆盖**：宪法 30 的纪律覆盖全部五个字段——`onWriteToDataStreamFunc`/`onGetSnapshotFunc`/`onDoEditFunc`/`onGetEditStatusFunc`/`onGetCapabilityFunc` 的 Register 写入一律经 `SetObjectCallbackLocked`；读取侧含两类快照：单对象 handler 锁内拷局部变量，`GetExtensionEditStatus` 的 map 级快照必须同时携带 `shared_ptr` 与函数指针（`vector<pair<shared_ptr<ContentEmbed_Object>, FuncT>>`）；`CreateObject` 的 WriteToDataStream 读点在锁内取快照后、检查与调用（含回滚 erase 的重入锁）只用快照。新增 object 级回调字段或读取点必须同构处理，且新 Register 的公开头文件（`content_embed_extension.h`）必须同步声明线程安全契约（说明可从任意线程并发调用、注册原子生效、允许重注册替换）。
32. **Connection 定时器线程事务原子性**：`ResetStopExtensionTimer` 的"`timerRunning_` CAS → `timerThread_.join()` → `timerThread_` move 赋值"整段必须持 `mutexTimerRunning_`（临界区覆盖整个 if/else，析构函数的 join 序列同锁）——CAS 的"独占声明"可被旧定时器线程退出时的 `timerRunning_.store(false)` 覆写（无 happens-before 边，RAPID locId 1075），不能替代锁来阻止两个调用方并发 join/move 同一 `std::thread` 对象（双 join → `std::terminate`，SA 崩溃且 auto-restart=false）。锁内 notify 必须配 `cvTimer_` 自身的 `mutexTimer_`（与 else 分支同款；禁止用 `mutexTimerRunning_` 配 cv notify——丢失唤醒会使 join 空转至 20s 超时）。被 join 的旧线程退出路径不得获取 `mutexTimerRunning_`（退出 store 后仅 return，天然满足）。锁序单向 `extensionProxyMutex_ → mutexTimerRunning_ → mutexTimer_`，禁止反向。
33. **Package watcher 回调锁外纪律**：`ObjectEditorPackage` 的 FileWatcher 回调（`OnWatchedFileChanged`）在 `mutex_` 临界区内只做字段快照（`packageData_`/`document_`/`clientCb_` 拷局部强引用），`SaveData`/`LoadFromFile` 文件 IO 与 `OnUpdate` 跨进程回调必须锁外执行（宪法 4 在 SA 包对象的实例）——锁内长 IO 阻塞同实例全部包 IPC 方法，锁内 `OnUpdate` 被客户端重入 `Close` 即自死锁（`mutex_` 非递归）。`DoEdit` 的 `OpenFile`（StartAbility binder）同样锁外执行（锁内快照 `fileUri` 后释放再调用）。`packageData_` 为 `shared_ptr` 支撑锁外快照生命周期；watcher 回调线程由 Close/析构既有"锁内置空 `watcher_` → 锁外 `Stop()` join → 再销毁成员"顺序保活。

**反模式**: 改 IDL 期望重新生成 stub（IDL 无人消费）· 按命令枚举推断 SA 行为（部分命令无 case 或空实现）· 在 `callbackMutex_` 锁内调用户回调 · detach 线程捕获 this · 绕过 `PrepareForDestroy` 强删分发中的 proxy · 把 OEID 当文件头 CLSID 读 · 后缀字符串直接拼 SQL · 客户端回调内做同步反向 IPC · `OnRemoteDied` 无 `ExtensionDeathCtx` 协调直接解引用 `proxy_` · 用等待代替拒绝处理在途死亡回调（重入销毁自死锁）· `CheckConnectionLimit` 查表与 `connectionMap_` 插入之间不持 `connectMutex_`（check-then-insert 必须原子）· 持 `connectionMapMutex_` 跨 `StartConnect`/`DoConnect` binder 等待（级联阻塞 erase/stop/idle）· `CallbackToOn*` 族无锁读 `object->clientCb`/`document`（sptr 撕裂 → UAF/泄漏，读端必须与写端对称持 `objectsMutex`；三个函数入口对 clientCb 的**前置纯空比较**除外——无拷贝构造/解引用，见宪法 22）· 持 `objectsMutex` 调用客户端 binder 回调（`OnUpdate` 重入 extension 取锁自死锁）· StreamImpl 无锁解引用 `entry_`（读写锁不对称 → `Size`/`Start` 撕裂走错块链）· 持 `ioMutex_` 期间反向获取 `streamMutex_`/`Storage::mutex_`（锁序倒置）· CallbackToOnUpdate 未 pin `objectRef` 跨锁使用 `ceDocument`（Close 可在 binder 期间释放对象）· stale 句柄路径先读字段再查 map（miss 路径即 UAF——扫描必须先行）。

## 编译与测试

`./build.sh` 是 **OpenHarmony 源码树顶层脚本，不在本仓**。GN/build 命令须从源码树根执行，本仓检出路径必须为 `foundation/officeservice/object_editor`（`object_editor.gni` 的 `object_editor_path` 指向它）。GN 标签以前缀 `//foundation/officeservice/object_editor/...` 引用兄弟模块。

```bash
# 从 OpenHarmony 源码树根，不是本仓：
./build.sh --product-name {product_name} --ccache --build-target object_editor
# 64 位 ARM：
./build.sh --product-name {product_name} --ccache --target-cpu arm64 --build-target object_editor
# 单个测试套（套名见 test/unittest/<module>/BUILD.gn）：
./build.sh --product-name {product_name} --build-target object_editor_client_test
```

组件默认编译；退出需改源码树 `productdefine/common/inherit/rich.json`（移除 `object_editor`）。特性开关：`object_editor_dlp_part_enabled`（`object_editor.gni`，默认 true，无 dlp part 时 false）、`object_editor_feature_coverage`（`resources/config/build/BUILD.gn`，默认 false）、`is_emulator`（GN 内建，定义 `IS_EMULATOR`，放宽 linking 路径校验）。

**服务身份**（调试时相关）: SA 66528，进程 `object_editor_service`（`sa_main` 启动），UID/GID `object_editor_service`，SELinux `u:r:ohos_object_editor_service:s0`，APL `system_basic`，权限 `GET_BUNDLE_INFO_PRIVILEGED`/`GRANT_URI_PERMISSION_PRIVILEGED`/`GET_DEFAULT_APPLICATION`/`START_ABILITIES_FROM_BACKGROUND`/`MANAGE_LOCAL_ACCOUNTS`，数据目录 `/data/service/el2/public/object_editor_service`（init job 只建顶层，`database/<userId>/` 由 `HandleOpenDb` 创建）。`bindercall` 按需拉起、`auto-restart=false`（崩溃后靠客户端 `LoadSystemAbility` 恢复）；**空闲自退出**：600s 无 IPC 且无活跃连接 → `UnloadSystemAbility`（`OnIdle()` 为空实现，不依赖 samgr idle）；Extension 空闲 20s 停用；停止原因查询窗口 60s。

**测试体系**:
- 单测：40 个 `ohos_unittest` target，`module_out_path = "object_editor/object_editor"`，按模块分布 `test/unittest/<module>/`（client 5、common 5、database 3、document 8、extension_ability 2、frameworks/extension 3、frameworks/ndk 3、package 3、system_ability 4、utils 4 套）。
- Fuzz：18 个 fuzzer，仅覆盖 NDK proxy 入口（`test/fuzztest/frameworks/ndk/proxy/`），目录名 `ohcontentembed*_fuzzer`、内部 cpp 为 `oh_contentembed_*.cpp`。
- **mock 复用**：`test/mock/` 已有三种机制——链接期符号抢占（`message_parcel/`、`ability_manager_client/`、`system_ability/`、`access_token/`、`ipc_skeleton/`、`hisysevent/`）、gmock（`bundle_mgr/`、`rdb/`、`resource_manager/` 及各接口 mock）、二进制补桩（`stub.h`，mprotect 改代码段）。优先复用，勿手搓替代。注意 `mock_object_editor_client.h`/`mock_object_editor_extension_proxy.h` 文件名与实际 mock 内容不符，用前先读。
- **`private=public` 约定是有意为之，不是坏味道**：多数 system_ability 测试 target 设 `defines = ["private=public"]`；共享 `testcase_flags`（`-Wall -Werror -g3 -Dprivate=public -Dprotected=public`）仅被 unittest 引用（fuzz 不引用）。NDK 测试另有源内局部 `#define private public` 只包特定 include；mock `final` 类依赖 `#define final` 空宏。
- 覆盖率由 `object_editor_feature_coverage` 开关（`resources/config/build:coverage_flags`）。
- DLP 分支在单测中不可达（无测试 target 定义 `WITH_DLP`），相关单测恒走 false 分支。

**README.md 是面向用户的规范**（中文）：服务生命周期、OE Extension 注册、文档嵌入、文档编辑四大流程及 `OH_ContentEmbed_*` API 时序以它为准；官方文档在 `docs/zh-cn/application-dev/content-embed/`（本机 `/home/wxg/docs/`）。本仓无 `opencode.json`。

## Git 提交规则

- **需用户批准**：`git commit` 前先询问；批准后使用 `git commit -s`。
- **Angular 格式**：`type(scope): subject`（feat/fix/docs/style/refactor/test/chore）。
- **共同署名**：每个提交信息追加 `Co-Authored-By: Agent`。

**完成标准**: 报告完成前：(1) 展示编译退出码 0（或说明未编译及原因）；(2) 展示受影响的 `object_editor_*_test` 套通过（或说明未运行）；(3) 若改了 IPC/错误码/DFX 路径，核对宪法 1/2/11 条同步情况；(4) 无法运行验证时，明确列出已验证/未验证项与残留风险。
