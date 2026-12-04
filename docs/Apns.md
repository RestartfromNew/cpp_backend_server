# APNs：安装登记、推送绑定与 Redis 生命周期

更新日期：2026-12-03。

本文记录第一版设计：使用 `installation_id + installation_secret` 证明安装记录的控制权，数据库保存持久化状态，Redis 为多进程推送提供共享查询，推送任务异步执行。安装记录不参与聊天密钥、Double Ratchet 或消息排序。

## 1. 当前实现与本文范围

检查当前代码：

- `main.cpp` 已创建 `ApnsService`。
- `ApnsService` 已读取 APNs 环境变量并通过 OpenSSL 加载私钥，具有成功与失败日志。
- 用户已通过独立 Python 脚本验证 VoIP 推送接收。该结果不代表普通消息通知或 C++ 推送发送链路已完成。
- 已接入公开的 `POST /register_installation`：Handler → ApnsService → ApnsRepository → `app.installations`，main 已完成依赖注入。表需按 SQL 在目标数据库单独创建并授权，程序不自动迁移。
- 已接入受保护的 `POST /binding_apns_token`：Handler → ApnsService → ApnsRepository事务 → app.push_bindings。验证secret、账号及设备，保存绑定并刷新last_seen，见第5.1节。部署需执行database/migrations/006_push_bindings.sql。
- 已接入设备Set索引、缓存未命中查库回填及实际普通alert发送：main → Dispatcher首次落库成功 → 业务线程池 → pushApnsAlert → sendApnsAlert。重复消息不重复推送，单绑定发送失败不影响其余绑定。
- redis_synced表示绑定缓存同步结果；持久化outbox、恢复、发送重试、独立解绑和最终授权隔离仍未完成。本文后续完整状态机属于目标设计，不能全部当作现有能力。

第一版先实现普通聊天消息提醒。普通通知与 VoIP 分别登记 token、分别发送；未来共用安装身份和账号切换规则。

## 2. 标识与职责

| 标识 | 含义 | 生命周期 |
|---|---|---|
| `user_id` | 业务账号 | 由现有认证体系管理 |
| `device_id` | 某账号下的业务设备及密码身份 | 不随切号转移给另一账号 |
| `installation_id` | App 本地实例的关联编号 | 跨账号保留，不是硬件序列号或秘密 |
| `installation_secret` | 安装控制凭据 | 客户端保存原文，服务端只保存摘要 |
| APNs token | Apple 的投递地址 | 可能变化，不是账号身份或安装控制证明 |
| `binding_id` | 一次推送授权的随机版本标识 | 授权重建、归属变化或 token 替换时更新 |
| `revision` | 数据变更的递增顺序号 | 防止旧事件、旧查询覆盖新状态 |

`binding_id` 使用随机 UUID，不能比较大小判断新旧；`revision` 才用于排序。知道安装 ID 或 token，不代表有权修改关联。

一台物理 iPhone 可以先后使用账号 A、B；它们对应不同的业务设备身份，但可以共用同一个安装记录。备份恢复、重装、凭据丢失会影响本地标识，因此不把安装 ID 当作不可复制的物理设备证明。

## 3. 数据模型

### 3.1 installations

| 字段 | 建议类型 | 规则 |
|---|---|---|
| `installation_id` | UUID，主键 | 服务器生成 |
| `secret_hash` | BYTEA | 高强度随机 secret 的摘要，不存原文 |
| `state` | TEXT | `active` / `revoked` |
| `revision` | BIGINT | 同一安装实例变更的持久化递增序号，可为各渠道提供共同排序依据 |
| `created_at` | TIMESTAMPTZ | 服务器创建时间 |
| `last_seen_at` | TIMESTAMPTZ | 最近一次成功验证安装凭据并办理登记、刷新或绑定业务的时间 |
| `revoked_at` | TIMESTAMPTZ，可空 | 安装凭据撤销时间 |

`last_seen_at` 默认服务器当前时间。成功更新绑定时，与绑定更新放在同一数据库事务中刷新；相同资料的有效重复登记也刷新。非法请求、错误 secret、旧版本请求、服务器主动发推送不刷新。

它不代表 WebSocket 在线，也不是每条消息都要更新的心跳字段。首次匿名登记后没有登录的实例可以存在，不能因此建立私人消息绑定。

### 3.2 push_bindings

| 字段 | 建议类型 | 规则 |
|---|---|---|
| `installation_id` | UUID，外键 | 引用安装记录 |
| `environment` | TEXT | `sandbox` / `production` |
| `push_kind` | TEXT | `alert` / `voip` |
| `user_id` | UUID | 从认证上下文取得 |
| `device_id` | UUID | 必须属于当前账号且有效 |
| `token` | TEXT | 校验为合法编码，不硬编码固定长度 |
| `binding_id` | UUID | 服务器生成的授权版本 |
| `revision` | BIGINT | 本行最近一次变更取得的安装递增版本 |
| `state` | TEXT | `active` / `disabled` / `invalid` |
| `created_at` / `updated_at` | TIMESTAMPTZ | 服务器时间 |
| `token_registered_at` | TIMESTAMPTZ | 最近成功登记当前 token 的时间，辅助判断迟到的失效结果 |

第一版只服务一个已配置的 Bundle ID，可采用联合主键：

```sql
PRIMARY KEY (installation_id, environment, push_kind)
```

同一组合最多一行，不只是“最多一个 active”。切号更新原行；不为每个旧 `binding_id` 保存历史行。不需要额外的行主键。若以后同表服务多个 App，将 `bundle_id` 纳入唯一键及 Redis 命名空间。

同一安装实例可以同时有两行：

| installation_id | environment | push_kind | token |
|---|---|---|---|
| I1 | sandbox | alert | 普通通知 token |
| I1 | sandbox | voip | PushKit VoIP token |

对同一 App、环境、类型的相同有效 token，应防止它同时挂在多个账号的有效绑定下。该约束不等于“谁提交 token 谁就可以接管”：来自另一安装记录的冲突不能无条件覆盖，必须按明确的恢复/控制权验证流程处理。

## 4. 首次启动：创建安装记录

选定流程允许首次启动、尚未登录时进行匿名登记。也可推迟到首次设备登录完成后，以减少匿名滥用；两种时机不改变后面的模型。

1. 客户端先读取本地安装凭据；已有完整凭据则复用，不因启动或退出而重新登记。
2. 没有凭据时，通过 HTTPS 调用安装创建入口。
3. 服务器生成随机 UUID，以及密码学安全随机的 32 字节 secret；采用明确编码返回客户端。
4. 数据库保存 secret 摘要，创建 `active` 安装记录，初始化创建时间和 `last_seen_at`。
5. 客户端将凭据保存到 Keychain。明确是否迁移、同步和备份的策略；不要假定 Keychain 在卸载时一定清空。
6. 此时不创建用户推送绑定，不允许凭安装凭据读取消息、登录或访问聊天私钥。

安装创建接口只新建，不接受客户端指定旧 ID 来覆盖。响应使用 `Cache-Control: no-store`，日志不记录 secret、完整响应或认证头。高熵随机 secret 可保存 SHA-256 等密码学摘要并恒定时间核验；它不是低熵用户密码，不需要照搬密码的校验方式。

匿名接口需要限速、请求大小限制和闲置记录清理。连续错误 secret 只触发限速，不能让任意请求直接撤销别人安装。

登记响应丢失后可重新创建，旧的无绑定记录后续清理。不提供“仅凭 installation_id 找回 secret”的接口。

### 4.1 已接入的安装创建接口

`POST /register_installation`，不要求登录。请求体可为空或空 JSON 对象 `{}`；非对象/非法 JSON 返回 400 `invalid_json`，包含任意字段返回 400 `invalid_request`，不接受客户端指定旧安装 ID 或 secret。入口创建新记录，不提供恢复、覆盖或幂等找回。

成功返回 HTTP 201、`Content-Type: application/json`、`Cache-Control: no-store`：

```json
{
  "installation_id": "服务器生成的UUID",
  "installation_secret": "32字节安全随机数编码成的64个小写hex字符"
}
```

实现使用 OpenSSL `RAND_bytes` 生成 secret，并对返回的 **64 字符 ASCII secret 原样做 SHA-256**；未来验证也采用相同规则，不先解 hex。Repository 接收32字节摘要，以参数化SQL的 `decode(hex, 'hex')` 写入 BYTEA，不存64字符原文或其可逆加密。创建时 state=active、revision=0，created_at和last_seen_at由数据库时间初始化。

数据库连接故障返回503 `database_unavailable`，40001/40P01返回503 `retry_later`，其他创建失败返回500 `installation_create_failed`。失败响应不含安装凭据，并同样设置no-store。仅在INSERT完成后生成成功响应；响应丢失后的新请求会创建新的实例，不能取回上一次secret。

本次没有增加匿名限流和自动清理实现。正式部署前需按第4节配置入口限流；初次注册也不创建推送绑定或Redis记录。不要在测试命令中输出或分享响应凭据。

## 5. 登录后：登记或更新推送绑定

前置条件是用户已经完成现有登录和设备认证，取得有效业务身份。只拿到初步登录 ticket 时不登记绑定。

建议使用一个 upsert 业务入口处理新增、更新和重复登记。示意请求字段：

```json
{
  "installation_id": "安装UUID",
  "secret": "安装凭据，即登记响应中的installation_secret",
  "device_id": "当前业务设备UUID",
  "environment": "sandbox",
  "push_kind": "alert",
  "token": "普通APNs token"
}
```

上例不是可直接执行的 API 合约。接口还要约定请求幂等编号和更新时的预期绑定版本。`user_id` 来自认证结果，Bundle ID 来自服务器允许的配置，不能任意相信 body。

服务端处理：

1. 验证账号登录、设备归属和 active 状态。
2. 验证安装存在、状态 active、secret 正确。
3. 协调同一安装实例的并发操作；在数据库事务中锁定安装和相关绑定，检查预期版本。
4. 对应联合主键不存在：INSERT，并生成 `binding_id`。
5. 已存在且完全相同：保持授权编号，只刷新登记时间及 `last_seen_at`。
6. token 替换或授权归属改变：UPDATE，生成新 `binding_id` 并推进 revision。
7. 变更事务同时刷新安装 `last_seen_at`，记录需要同步到 Redis 的事件。
8. 数据库提交后发布当前状态，完成后才声称绑定已准备就绪；同步未完成应返回明确的处理中/可重试语义。

重试相同请求不得反复切换授权编号。处理迟到登记请求时，不能仅验证账号和 secret 后盲目覆盖；需要请求去重和预期版本检查。Redis 不存在不是创建或覆盖授权。

### 5.1 当前落库接口：POST /binding_apns_token

请求六字段及响应见[API第27节](backend-api.md#27-apns-token绑定)。user_id来自登录认证，secret由Service按原文计算SHA-256，Repository恒定时间比较摘要。Repository事务锁定安装行，确认安装active，验证设备归属及账号/设备active，检查token冲突，锁定已有绑定后才允许修改。

同安装、环境和渠道存在记录则更新，否则创建；数据库提交成功统一返回200，created字段区分新建和更新；后续缓存失败返回200且redis_synced=false。每次成功登记递增安装revision并刷新last_seen_at，包括资料完全相同的重复请求。重复请求保留binding_id；token、归属或授权状态变化时更换binding_id。切号会把该安装下旧账号/设备的其他活跃渠道一起disabled。绑定写入、停用、revision和last_seen在一个事务内提交或回滚。

主键为(installation_id,environment,push_kind)，另有同环境/渠道active token唯一索引。安装行锁协调同安装多进程登记，投递地址事务锁及唯一索引处理跨安装竞争。冲突返回409，不自动抢占其他安装的token。

**当前已接入Redis基础同步。** 通过Lua检查操作编号、版本并写入Hash，设置300秒TTL；提交后的缓存失败不改变数据库成功结果。请求预期revision、幂等校验尚未实现；锁能串行化，但无法识别后来到达的旧账号登记请求。后续补充这些协议字段后才能满足第5节完整并发设计。

### 5.2 学习用Redis TODO入口

入口位于src/service/ApnsService.cpp的bindIOSToken。Repository通过before_write回调提供“已验证并加锁、还未写库”的暂停时机；回调由Service实现，Repository不依赖Redis。

| 标记 | 时机及后续职责 |
|---|---|
| APNS-REDIS-PAUSE | 事务内验证通过、修改前；建立有operation_id的updating门禁，切号覆盖整个安装；失败应抛异常中止事务 |
| APNS-REDIS-CREATE | 事务已提交且新建渠道；用数据库返回值发布版本化快照和设备索引 |
| APNS-REDIS-UPDATE | 事务已提交且更新/重复登记；按revision更新快照，重复登记保留binding_id |
| APNS-REDIS-DISABLE | 发布disabled_bindings并清理旧用户索引，只发布各渠道最终状态 |
| APNS-REDIS-RESUME | 全部渠道及索引同步后，解除属于本操作的门禁 |
| APNS-REDIS-RETRY | 提交后同步失败；保持暂停，通过持久化事件重试，不能假称数据库回滚 |
| APNS-REDIS-RECOVER | 失败/提交结果不确定；按operation_id回查权威库，不能盲目恢复旧缓存 |
| APNS-REDIS-OUTBOX | Repository事务中持久化同步事件，解决提交后进程崩溃导致事件丢失；表和消费者均未实现 |

PAUSE、版本化Hash发布、DISABLE和RESUME已实现；设备Set索引已接入，但Hash/索引尚非一次原子修改；RETRY、RECOVER和OUTBOX仍未完成。完全相同的重复登记不走事务内PAUSE回调，但提交后也会取得暂停标记再发布。普通/停用Hash均300秒TTL，每次发布刷新；暂停标记不自动过期。Redis操作使用启动配置中的超时。隔离验证使用模拟依赖，完整Linux及真实数据库/Redis联调待验收。

客户端详细规则见[API第27.6—27.10节](backend-api.md#276-ios端应分别管理哪些信息)。同一安装保留凭据，切号后使用新账号的认证和业务设备分别登记alert、voip，按安装串行化并废弃旧账号重试。当前没有独立解绑及token失效上报接口，退出本地账号不会自动禁用数据库绑定。

### 5.3 当前发送读取与全面检查结果

设备索引为push:device:device_id:alert，不带environment，成员为各环境的push:binding:installation_id:environment:alert。Hash含安装/绑定/用户/设备ID、环境、渠道、token、授权状态、installation_state、revision、updated_at。两类缓存TTL为300秒；安装暂停key不自动过期。

索引为空或Hash缺失/解析失败时，Repository按UUID设备和渠道查询，联合验证安装、设备和账号有效性，返回所有环境的BindingRecord。PublishBinding复用publishHashIfCurrent：空operation_id表示仅在无暂停且缓存无更新版本时回填。随后重新读取缓存、验证目标设备/渠道/状态/key及暂停，再发送，不能直接拿查库结果绕过检查。

检查发现仍需完善：暂停失败恢复、Hash/Set整体原子同步及索引完整性、账号/设备撤销缓存联动、发送前切号最终授权、持久化发送待办/重试。Lua检查只协调Redis局部操作，不代表跨数据库和APNs发送的原子性。详细客户端约定与验收项见[API第27.12节](backend-api.md#2712-本轮全面检查后的客户端约定与限制2026-12-03)。

## 6. 账号、设备和 token 的生命周期

本节是完整目标设计；退出解绑、安装撤销联动、APNs失效反馈及后台回收等未全部实现。当前可调用能力以第5.1节和API第27节为准。

| 事件 | 安装记录 | 推送绑定 | binding_id |
|---|---|---|---|
| 首次启动登记 | 创建 active | 无 | 无 |
| 首次登录并登记 | 保持 active，刷新 last_seen | 创建 active | 新生成 |
| 相同资料重复登记 | 刷新 last_seen | 保持 active，刷新登记时间 | 不变 |
| access token 刷新 | 不因此修改 | 不因此修改 | 不变 |
| WebSocket 断开/重连 | 不因此修改 | 不变 | 不变 |
| APNs token 替换 | 刷新 last_seen | 更新 token，active | 新生成 |
| 用户退出 | 保留，成功验证安装操作时刷新 last_seen | 对应账号绑定 disabled | 可保留旧值 |
| 退出后重新授权 | 保留，刷新 last_seen | active | 新生成 |
| A 切换为 B | 同一安装保留，刷新 last_seen | 替换账号、业务设备；相关渠道协调停用/重建 | 新生成 |
| 设备撤销或账号禁用 | 一般保留 | 相关绑定 disabled | 旧版本不能发送 |
| APNs 明确判定 token 失效 | 保留，不因服务端回执刷新 last_seen | 匹配的当前 token 版本 invalid | 保留待核对 |
| 安装凭据撤销 | revoked | 其下全部 disabled | 全部不可发送 |

退出仅解除旧账号关联，不删除安装凭据。切号时 B 的合法登录身份加正确安装凭据授权修改该安装的归属，不转移 A 的业务设备密钥。

切号不能依赖“A 的退出请求一定先送达”。B 的请求需要在授权和版本检查后原子关闭旧归属、建立新归属。同一安装下未完成重新登记的其他渠道必须保持 disabled，不能让 alert 已切到 B 而 voip 仍为 A。

A 的延迟退出请求只能禁用与 A、设备和旧 binding_id 匹配的绑定，不能操作 B 的新绑定。旧的 APNs 回执也只能影响匹配 token、版本和登记时间的记录。

## 7. 安装与绑定的数据库状态机

### 7.1 Installation

| 状态 | 含义 |
|---|---|
| active | 安装凭据有效，可申请绑定操作 |
| revoked | 安装凭据已撤销，拒绝继续使用 |

```mermaid
stateDiagram-v2
    [*] --> Active: 首次登记
    Active --> Active: 验证成功的登记和绑定更新
    Active --> Revoked: 泄露或明确撤销
    Revoked --> [*]: 保留期结束后清理
```

revoked 不原地恢复；重新登记使用新 ID、secret。撤销在数据库事务中禁用其下绑定，并同步到共享发送状态。

卸载、重装或本地丢失凭据通常没有可靠的即时服务端通知。客户端创建新实例，旧记录由有效绑定、最近认证活动和保留策略管理。APNs token 失效不等同于安装失效，不能据此撤销整个安装。

无有效绑定且长期无活动的安装可先停用或按策略清理；没有固定统一期限。不要仅因用户未打开 App 就立刻删除有效凭据。删除后，不能接受只凭旧 ID 恢复旧记录。

### 7.2 PushBinding

| 状态 | 含义 |
|---|---|
| active | 当前授权和投递地址可用于发送 |
| disabled | 退出、撤销等业务停用 |
| invalid | 当前 token 已确认失效 |

```mermaid
stateDiagram-v2
    [*] --> Active: 验证通过并登记
    Active --> Active: token替换或切号，更新授权版本
    Active --> Disabled: 退出或撤销
    Active --> Invalid: 当前token被APNs确认失效
    Disabled --> Active: 重新授权，生成新binding_id
    Invalid --> Active: 重新登记有效token，生成新binding_id
    Disabled --> [*]: 按策略清理
    Invalid --> [*]: 按策略清理
```

重新激活必须验证安装 active、账号和设备权限。网络超时、429、Apple 临时故障不等于 token invalid。重复 token 登记需要刷新登记时间，不能被早于这次登记的 Unregistered 回执再次失效。

## 8. Redis 模型与发送查询

数据库是权威持久化来源，Redis 是多进程共享的当前发送视图。第一版允许缓存未命中时回源，不要求绝对零数据库查询。

示意 Key：

```text
push:binding:{installation_id}:sandbox:alert
push:installation:{installation_id}
push:device:{user_id}:{device_id}
```

前两类保存绑定快照、安装撤销及更新门禁；第三类提供目标业务设备到绑定 Key 的索引。实际需要 Redis Cluster 时，应单独设计 hash tag 和跨 Key 原子性，不能假设任意 Key 都能放进一次 Lua。

绑定快照包含：

```text
state
installation_state
user_id / device_id
token
binding_id
revision
updated_at
operation_id / operation_started_at（updating时）
```

secret、secret 摘要、APNs 私钥和 provider JWT 不进入推送绑定缓存。安装状态可以合并进快照以减少读取，但必须与安装级撤销门禁协调，不能留下旧快照可发送。

推送任务保存目标用户、设备、安装、渠道、binding_id 和消息去重标识；不要只携带裸 token 后直接发送。

```text
查询Redis
  active且安装有效、任务身份及版本匹配 -> 取当前token发送
  disabled / invalid / absent         -> 跳过APNs
  updating                           -> 延后、有限重试
  Key不存在                          -> 查询数据库并受保护地回填
  Redis访问失败                      -> 暂缓，不使用未经核对的旧token
```

回源得到无绑定时，短期缓存 `absent`；得到 disabled 或 invalid 时保留明确状态。查询异常不能当作不存在，也不能覆盖成 absent。没有推送绑定只跳过通知，不影响消息持久化和同步。

## 9. Redis 状态机

| 状态 | 含义 | 数据库是否使用此状态 |
|---|---|---|
| Key不存在 | 尚未加载、正常缓存过期或被清除 | 否 |
| active | 当前有效快照 | 是 |
| disabled | 业务停用快照 | 是 |
| invalid | token失效快照 | 是 |
| absent | 回源确认无绑定的短期负缓存 | 否 |
| updating | 变更门禁，暂时停止发送 | 否，作为协调状态管理 |

```mermaid
stateDiagram-v2
    state "Key不存在" as Missing
    [*] --> Missing
    Missing --> Active: 回源有效绑定
    Missing --> Disabled: 回源停用绑定
    Missing --> Invalid: 回源失效绑定
    Missing --> Absent: 回源确认无绑定
    Missing --> Updating: 新登记开始
    Absent --> Updating: 新登记开始
    Active --> Updating: 切号、token替换、退出、撤销
    Disabled --> Updating: 重新授权
    Invalid --> Updating: 重新登记
    Updating --> Active: 确认数据库有效新状态
    Updating --> Disabled: 确认数据库停用
    Updating --> Invalid: 确认数据库token失效
    Updating --> Absent: 确认数据库无绑定
    Active --> Missing: 正常快照过期
    Disabled --> Missing: 正常快照过期
    Invalid --> Missing: 正常快照过期
    Absent --> Missing: 短期负缓存过期
```

同一有效资料重复登记可保持 active，只更新时间；不必每次暂停。updating 不是无绑定，不允许普通回源绕过门禁。不要给它设置简单 TTL，到期就自动恢复旧发送资格；操作超时只能触发恢复核查。

## 10. 数据库与 Redis 变更协议

所有写入、缓存回填、后台事件和恢复任务使用同一套版本规则。只靠“双写”或一个随机 binding_id 不能保证一致性。

要求的正常顺序：

1. 完成请求身份和安装凭据校验。
2. 串行协调同一 installation 的变更，防止两个账号同时完成切换。
3. 对改变发送授权的操作，在 Redis 建立带 operation_id 的 updating 门禁，暂停受影响的旧渠道。
4. 在数据库事务中锁定安装和绑定，复查状态及预期版本，更新绑定、revision、last_seen_at，并写入持久化待同步事件（outbox）。
5. 提交成功后发布新快照及设备索引；仅当当前门禁仍属于该操作、版本符合条件时才解除暂停。
6. 标记同步事件完成，再向调用方确认绑定已准备就绪。

revision 必须持久化递增，不能在 Redis 删除、重启或数据库行删除重建后从旧值随意重用。每次影响发送资格的状态变化都推进版本，退出也不例外；相同资料重试不需要授权换代。

对安装撤销及账号切换，安装级门禁必须覆盖所有相关渠道。逐行更新 alert/voip 而没有共同门禁，不能宣称它们原子切换。

这是一致性契约，不是仅凭几条 SET 就能实现的算法。落地时需选定跨进程协调方案，例如数据库串行锁与操作记录结合。若采用带租约的分布式锁，还必须有 fencing/版本约束，防止租约失效后旧执行者继续提交。不能只依赖一个 SET NX 锁和超时。

### 10.1 回源保护

回源结果发布时检查当前门禁、操作代次和 revision，使用原子比较更新，不能 GET 后无条件 SET。

示例竞争：进程1读取 A 的旧状态，进程2将归属更新为 B；进程1迟到回填必须被拒绝。即使进程1回填的是 absent，也不能覆盖 B。

数据库查询开始前后需要可验证的缓存代次/协调条件。缓存整体丢失或 Redis 重启时，不存在的 Key 不携带历史版本，仅比较数字不足以判断旧结果；需要恢复期门禁、新代次或统一协调后重新读取数据库。缺失与负缓存回源均应防止高并发击穿。

### 10.2 失败与恢复

| 失败位置 | 处理 |
|---|---|
| 认证、secret、预期版本不通过 | 拒绝，不刷新last_seen，不建立或解除别人的门禁 |
| 无法建立共享暂停状态 | 暂不执行授权变更，返回可重试错误 |
| 数据库明确回滚 | 在同一协调规则下读当前状态，恢复对应快照；不能盲目恢复调用前的旧值 |
| 提交结果不确定 | 保持暂停，读取数据库确认operation/revision，再决定结果 |
| 数据库成功、Redis发布失败 | 保持暂停，outbox/恢复任务重试，不能继续使用旧授权 |
| 进程在门禁建立后崩溃 | 恢复任务确认操作及数据库状态后发布；未写outbox也要能发现超时门禁 |
| outbox乱序或重复 | 按revision、operation及幂等条件处理，不覆盖较新结果 |
| Redis重启或数据丢失 | 启动恢复协调，从数据库快照与outbox重建，丢弃旧代次的延迟回填 |
| Redis或数据库查询失败 | 暂缓、有限重试，不缓存为无绑定 |

Redis不可用时，聊天保存/同步不因此失败；通知可以延迟。绑定变更和发送必须遵循一致的降级策略，不能一处继续切号、另一处仍信任本地旧缓存。

## 11. 普通消息推送完整路径

```text
A提交加密聊天消息
    -> EnvelopeRepository事务成功
    -> WebSocket投递目标设备
    -> 根据通知策略提交异步推送任务
    -> 推送消费者查Redis，必要时回源
    -> 复查安装、绑定、账号设备、binding_id
    -> ApnsService发送HTTP/2请求
    -> 处理接受、失效或临时错误
    -> B打开App，沿用原有同步、解密、去重和ACK流程
```

不能在消息提交前发送通知。重复 envelope 请求不应重复产生推送任务，可按 envelope_id、目标设备及渠道去重。在线但未确认是否需要补发，应建立明确的客户端确认及超时机制；排入 socket 队列不等于已送达。

APNs 调用不占用 WebSocket Worker，不在持有状态锁时等待网络。使用独立有界队列、有限重试、JWT缓存及HTTP/2连接复用。未实现持久化推送队列前，进程崩溃可能丢失提醒，但已提交的聊天消息仍可同步。

发送、缓存读取和Apple回执均不刷新安装last_seen。失效结果更新也要经过绑定版本核对及统一同步流程。

## 12. 普通通知与 VoIP

| 项目 | 普通消息通知 | VoIP来电 |
|---|---|---|
| push_kind | alert | voip |
| token来源 | 普通远程通知注册回调 | PushKit回调 |
| apns-push-type | alert | voip |
| topic | personal-learning.Chat | personal-learning.Chat.voip |
| iOS处理 | UserNotifications | PushKit与CallKit |

Bundle ID 大小写按实际 App 精确配置。环境与 token、密钥权限匹配。服务端同一把 p8 能否覆盖两渠道取决于其授权范围；设备 token 不能混用。

通知第一版使用“你收到一条新消息”之类通用文案，不传聊天明文、文件密钥或聊天棘轮材料。普通通知用于提醒，不作为消息内容权威来源，也不推进棘轮。VoIP只用于真实来电，不作为普通消息的后台唤醒替代品。

APNs返回200只表示接受请求，不能作为手机已收到、消息已读或通话已响铃的依据。

## 13. 安全边界与客户端配合

- 安装secret是持有者凭据。ID与secret泄露后，仅靠它们不能区分原设备与复制者；业务登录和设备权限检查仍必需。
- 第一次匿名登记不证明正版App。App Attest是后续可选增强，不属于本版前置。
- 凭据丢失不提供按ID找回。新安装遇到已有token冲突时不能静默抢占；重新安装后的恢复验证必须单独设计并测试。
- 客户端账号切换应串行办理，取消旧账号待发送的绑定请求，妥善保留安装凭据与当前版本；迟到操作在服务端仍须被拒绝。
- APNs中已接受的在途通知无法可靠撤回。切号时清理本地旧账号通知，通知点击后按当前账号重新鉴权，不能直接展示原账号数据。
- 推送是否允许由共享授权状态决定，不等同于WebSocket在线目录。不同设备、不同渠道的状态分别管理。

## 14. 验收清单

1. 首次登记、凭据持久化、重复启动复用；无登录不能绑定私人消息。
2. 错secret、revoked安装、冒用设备、过期请求不修改数据，也不刷新last_seen。
3. 普通通知与VoIP分别登记；联合主键保证唯一，重复登记保持binding_id。
4. token更新使旧任务失效；过期Apple回执不能禁用新登记。
5. A切B与A延迟退出并发；同一安装不同渠道均不残留A的有效发送资格。
6. 两进程并发登记/切号、重复请求、旧版本请求得到一致结果。
7. Redis命中、回源、负缓存、查询失败、缓存击穿均按约定处理。
8. 旧active/absent回填不覆盖新状态，updating不能被普通回填绕过。
9. 在建立门禁、提交数据库、发布Redis各阶段故意中断，能恢复且不自动启用旧授权。
10. outbox重复乱序、Redis重启、协调者失去租约后恢复，旧执行者不能覆盖新版本。
11. 无绑定或推送故障不影响消息持久化、同步；客户端去重及账号隔离有效。
12. 日志中没有安装secret、完整token、provider JWT或私钥；安装与绑定清理不会导致旧凭据复活。

## 15. 官方参考

- [Apple：注册普通APNs通知](https://developer.apple.com/documentation/usernotifications/registering-your-app-with-apns)
- [Apple：发送APNs请求](https://developer.apple.com/documentation/usernotifications/sending-notification-requests-to-apns)
- [Apple：处理APNs响应](https://developer.apple.com/documentation/usernotifications/handling-notification-responses-from-apns)
- [Apple：处理VoIP来电推送](https://developer.apple.com/documentation/pushkit/responding-to-voip-notifications-from-pushkit)
- [Firebase：安装实例标识模型](https://firebase.google.com/docs/projects/manage-installations)
- [OneSignal：用户与订阅、账号切换](https://documentation.onesignal.com/docs/en/users)

installation_id、secret、binding_id、revision、Redis状态及协调流程是本项目设计，不是Apple规定的统一接口或字段。
