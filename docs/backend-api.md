# 服务器后端接口文档

更新时间：2026-12-08（iOS Noise/WebRTC完整接入、权限、媒体采集与自动状态指南）。

English version: [Backend API Documentation](backend-api.en.md)。

> 头像接口见 [第 23 节（上传）](#23-上传或替换当前头像)和 [第 24 节（下载）](#24-下载头像)。头像删除和聊天加密附件见 [文件设计](file-storage/README.md) 与 [附件协议草案](file-storage/attachment-protocol.md)。

本文描述当前源代码已经实现的 HTTP 与 WebSocket 接口，而不是计划中的最终设计。根据 `main`、Router、Handler、认证服务、Repository 和 HTTP 解析/响应实现整理。2026-10-16 已根据用户提供的运行输出记录部分设备 HTTP 接口实测结果，范围和未验证项见 20.1；不代表所有接口均已实测。部署的可执行文件若未重新编译，行为可能与当前源码不同。

## 1. 访问地址与通用约定

| 场景 | 基础地址 | 说明 |
| --- | --- | --- |
| 域名入口（本文默认） | `https://aittelegramapi.uk` | 用户已配置的 HTTPS 域名；本次未在线核验 DNS、证书或代理配置 |
| Windows 本地通过 Nginx 访问 WSL | `http://localhost:8088` | 保留为本地调试入口，不是公网客户端应使用的地址 |
| 直接访问 C++ 服务 | `http://localhost:8081` | 当前服务器端口为 `8081`；systemd部署副本的实际端口以部署二进制/配置为准 |

以下接口路径拼接在基础地址之后，例如 `https://aittelegramapi.uk/login_by_email`。当前代码没有 `/api` 或 `/v1` 前缀。基础地址不包含 `/login_by_email`；该部分是登录接口路径。原有认证示例使用域名入口，第 12 节的 PowerShell 好友示例使用本地 8081 端口。

- JSON 请求使用 `Content-Type: application/json`，请求体必须是 JSON 对象，不接受数组、字符串或 `null`。当前 Handler 实际按请求体解析，没有强制验证 Content-Type。
- 字段名区分大小写；额外 JSON 字段目前被忽略。
- 路由按方法和路径精确匹配。多一个结尾 `/` 或附带查询字符串，可能导致匹配失败；当前没有独立解析 query 参数。
- 未匹配到方法和路径时返回 404，当前未区分 405 Method Not Allowed。
- 普通HTTP接口每次响应后关闭连接，响应带 `Connection: close`；Nginx 到客户端的连接策略可能不同。
- 带请求体的请求应提供正确的 `Content-Length`，curl 会自动生成。当前解析器没有实现 chunked 请求体。
- 普通 HTTP 请求体上限为 1,048,576 字节，头像上传为 262,144 字节。声明长度超限时，解析器返回 413。代理也可能先拒绝请求。

### 请求头大小写的当前限制

解析器识别 Content-Length 时忽略大小写。头像上传的 Authorization、Content-Type 和 Content-Encoding 也按不区分大小写处理，且拒绝重复字段。其他路由的部分 Handler 仍按原始大小写查找请求头，联调时可以使用：

```http
Content-Type: application/json
Content-Length: 123
authorization: Bearer ACCESS_TOKEN
X-User-Email: alice@example.com
```

其中 `Content-Length` 由客户端计算。普通受保护路由可使用 `authorization` 或 `Authorization`，并使用精确前缀 `Bearer `。

## 2. 接口总览

| 方法 | 路径 | 认证方式 | 当前用途 |
| --- | --- | --- | --- |
| POST | `/binding_apns_token` | 必须 | APNs绑定落库及Redis同步；客户端接入见第27节 |
| GET | `/own_avatar` | 必须 | 查询当前用户的头像 |
| GET | `/prekey_inventory` | 必须 | 查询当前用户设备的可用prekey数量，见第28节 |
| POST | /get_email_verification_code | 不需要 | 申请注册邮箱验证码 |
| POST | /get_reset_email_code | 不需要 | 申请找回密码验证码 |
| POST | /verify_reset_email_code | 不需要 | 验证找回密码验证码 |
| POST | /reset_passwords | 不需要 | 重置密码 |
| POST | `/register_by_email` | 不需要 | 邮箱密码注册 |
| GET | /check_registration_availability | 不需要 | 查询邮箱或用户名是否已注册 |
| POST | `/login_by_email` | 不需要 | 验证密码并签发一次性login_ticket |
| POST | `/register_device` | login_ticket | 登记设备并完成登录 |
| POST | `/device_verification` | login_ticket | 验证已有设备并完成登录 |
| POST | `/revoke_device` | 必须 | 密码确认后撤销本人设备；支持重复请求 |
| POST | `/upload_one_time_prekeys` | 必须 | 上传 1～10 个设备一次性公钥 |
| POST | `/get_one_time_prekey` | 必须 | 领取好友设备的一次性预密钥 |
| POST | `/user_devices` | 必须 | 拉取本人或好友的 active 设备 |
| POST | `/friend_devices` | 必须 | 兼容旧入口，必须指定目标 |
| POST | `/get_device_key_bundle` | 必须 | 获取好友设备的带签名预密钥资料 |
| POST | `/verify_access_token` | 必须 | 验证 Access Token，成功后进入受保护 Handler |
| GET | `/refresh_token` | 不需要 | 验证 Refresh Token 并签发新的 Access Token |
| GET | `/user` | 不需要 | 旧版按邮箱查询用户的调试接口，不建议继续依赖 |
| GET | `/find_user_by_username` | 必须 | 按用户名查找用户，要求 JSON Body |
| GET | `/find_user_by_email` | 必须 | 按邮箱查找用户，要求 JSON Body |
| POST | `/request_friendship` | 必须 | 创建好友申请 |
| GET | `/fetch_unprocessed_friend_request` | 必须 | 拉取收到的待处理申请，无需 Body |
| POST | `/process_friendship_request` | 必须 | 接受、拒绝或取消申请 |
| GET | `/fetch_friends` | 必须 | 拉取当前用户的好友列表，包含可空的 `avatar_id`，无需 Body |
| POST | `/upload_avatar` | 必须 | 上传 512×512 JPEG 并替换当前头像 |
| POST | `/get_avatar` | 必须 | 根据 `avatar_id` 下载当前头像，成功时返回 JPEG |

表中“必须”指Authorization中的正式Access Token；login_ticket表示JSON请求体认证，不能用普通Bearer Token替代。

注意：`/refresh_token` 当前确实注册为 GET，且要求 JSON 请求体。本文忠实记录此行为，不代表推荐这样设计；后续应改为 POST。

## 3. 通用错误格式

由 `ErrorResponseMaker` 产生的错误响应使用 JSON：

```json
{
  "error": {
    "code": "device_not_owned",
    "message": "Device does not belong to this login"
  }
}
```

客户端根据 HTTP 状态码和 `error.code` 判断，不应依赖英文 message 的大小写或措辞。 密码登录例外：读取顶层code；客户端可使用error?.code或code统一分支，但不要假定所有失败都有message。

### 请求体通用错误

以下错误码适用于要求JSON请求体的接口，但结构有区别：/login_by_email在Handler中统一返回顶层code，不含error/message；其他接口通常返回error.code/message。HTTP解析器在进入Handler前产生的错误仍是通用error对象。

| HTTP 状态 | code | message | 条件 |
| --- | --- | --- | --- |
| 400 | `missing_request_body` | Request body is required | 请求体为空 |
| 400 | `invalid_json` | Request body must be a valid JSON object | JSON 解析失败或顶层不是对象 |

### 基础设施错误

| HTTP 状态 | code | 条件 |
| --- | --- | --- |
| 400 | `invalid_http_request` | HTTP 解析器返回错误，例如 Content-Length 无效或重复 |
| 413 | `request_body_too_large` / `avatar_too_large` | 声明的请求体长度超出对应路由的上限 |
| 404 | `route_not_found` | 方法和路径未匹配任何路由 |
| 503 | `service_unavailable` | 请求处理过程中出现 DatabaseErrorKind::Connection |
| 500 | `internal_server_error` | 未被业务处理的数据库查询、约束、数据转换错误或其他标准异常 |

这些是后端应用的主要错误映射；Nginx 自己生成的 502、504 等响应不保证使用上述 JSON 格式。网络断开等情况也不保证能收到响应。

## 4. 邮箱密码注册

### 4.1 申请注册邮箱验证码

POST /get_email_verification_code 为公开接口，无需 Access Token。请求使用 Content-Type: application/json。

~~~json
{"email":"alice@example.com"}
~~~

服务端去除邮箱首尾普通空格并转小写，再检查邮箱格式和不超过 254 字节的长度。注册时使用相同的规范化邮箱。

HTTP 200 表示 SMTP 服务接受了邮件提交，实际收件可能稍后完成。

~~~json
{
  "success": true,
  "code": "verification_code_sent",
  "expires_in": 300,
  "resend_after": 60
}
~~~

| HTTP | code | 含义 |
|---|---|---|
| 400 | missing_request_body / invalid_json | 缺少正文，或不是合法 JSON 对象 |
| 400 | missing_email / invalid_email | 邮箱缺失、类型错误、为空或格式不合法 |
| 409 | email_already_exists | 邮箱已经注册 |
| 429 | too_many_requests | 同一规范化邮箱在一分钟内已经创建注册验证码记录 |
| 503 | verification_email_send_failed | SMTP 初始化或提交失败 |
| 503 | database_unavailable | 数据库连接不可用 |
| 500 | verification_code_failed | 数据库查询或其他内部操作失败 |

429 响应带 Retry-After: 60。限流依据记录创建时间，SMTP 失败或结果不确定时也可能已经产生记录，仍需等待。成功后客户端启动 60 秒重发倒计时；收到 429 时按响应头等待。HTTP 响应不包含验证码或摘要。

验证码为六位数字字符串，可能以 0 开头。每条记录从数据库插入时起有效 5 分钟；expires_in 表示配置有效期，邮件传输会消耗其中一部分时间。默认每条记录最多尝试 5 次。

### 4.2 携带验证码注册

POST `/register_by_email`

无需 Access Token。

```json
{
  "email": "alice@example.com",
  "verification_code": "482917",
  "password": "TestPass123!",
  "username": "alice_chat01",
  "display_name": "Alice"
}
```

| 字段 | 类型 | 必填 | 当前规则 |
| --- | --- | --- | --- |
| email | string | 是 | 非空；去除首尾普通空格、转为小写，再进行正则校验 |
| password | string | 是 | 去除首尾普通空格后，6～20 个 ASCII 测试字符范围内满足密码正则；至少有小写字母、大写字母、数字、非字母数字且非空白的字符，整体不能含空白 |
| display_name | string | 是 | 去除首尾普通空格后，1～50 个 Unicode 码点；支持中文、大小写、符号、空格和表情；不能全为空格或包含 NUL |
| username | string | 是 | 去除首尾普通空格，自动转 ASCII 小写后，3～30 个字符；允许 a-z、0-9、点、下划线和短横线，符号位置和重复次数自由；用户名唯一 |
| verification_code | string | 是 | 邮件里的六位 ASCII 数字，保留开头的 0，按收到的原值提交 |

这里的“去除空格”仅指代码移除首尾的 ASCII 空格，不是所有 Unicode 空白字符。当前密码也会被去除首尾空格，这应在后续修正；客户端暂时不要使用带首尾空格的密码。非 ASCII 密码的长度/字符分类不应按 Unicode 字符数理解，当前实现未定义完善的 Unicode 密码规则。

当前邮箱正则：

```text
^[a-zA-Z0-9_+&*-]+(?:\.[a-zA-Z0-9_+&*-]+)*@(?:[a-zA-Z0-9-]+\.)+[a-zA-Z]{2,10}$
```

当前密码正则：

```text
^(?=.*[a-z])(?=.*[A-Z])(?=.*\d)(?=.*[^A-Za-z0-9\s])\S{6,20}$
```

### 成功响应：201 Created

```json
{
  "id": "33e76cf5-fc26-4fff-9f88-d08690ffb863",
  "display_name": "Alice",
  "username": "alice_chat01"
}
```

`id` 是 UUID 字符串。注册在同一事务内创建用户和密码凭据；注册成功不返回 Token，也不等于已经登录。

### 业务错误

| HTTP 状态 | code | 条件 |
| --- | --- | --- |
| 400 | `missing_register_email` | email 缺失、不是字符串或原始值为空字符串 |
| 400 | `missing_register_password` | password 缺失、不是字符串或原始值为空字符串 |
| 400 | `missing_register_display_name` | display_name 缺失、不是字符串或原始值为空字符串 |
| 400 | `missing_register_username` | username 缺失、非字符串或为空 |
| 400 | `invalid_user_name` | username 格式错误或匹配到用户名 CHECK 约束失败 |
| 400 | `invalid_email` | 规范化后邮箱不符合规则 |
| 400 | `invalid_password` | 规范化后密码不符合规则 |
| 400 | `invalid_display_name` | 规范化后名称不符合规则 |
| 409 | `email_already_exists` | 邮箱唯一约束冲突且被服务层识别 |
| 409 | `username_already_exists` |用户名唯一约束冲突且被服务层识别 |
| 500 | `register_failed` | 注册服务返回注册失败 |
| 400 | missing_verification_code | 字段缺失、类型错误或空字符串 |
| 400 | verification_code_mismatch | 无可匹配的有效记录，非空验证码格式错误，或匹配记录已消费 |
| 400 | verification_code_expired | 没有未消费且未过期的注册验证码，或选中的记录在创建账号前过期 |
| 429 | verification_code_attempts_exceeded | 尚有未消费且未过期记录，但次数全部耗尽，需要重新申请 |

多个字段同时错误时，只返回首先检查到的一个错误。重复邮箱映射依赖数据库错误码 `23505` 和约束名称 `password_credentials_login_email_unique`，数据库结构必须与代码一致。

### 4.3 验证、次数与事务规则

按用户规则，同一规范化邮箱的任意一条注册验证码记录，只要未消费、未过期、还有剩余次数且摘要匹配，就可通过。重新申请不会立即使旧的有效验证码失效。

客户端提交验证码明文字符串。服务端使用 EMAIL_CODE_HMAC_KEY，将 register 用途、规范化邮箱和验证码计算为 HMAC-SHA256，与存储摘要比较。客户端无需计算或提交摘要。

attempt_count 表示已用次数，剩余次数为 max_attempts 减 attempt_count。非空的错误验证码或格式错误验证码，会使该邮箱所有仍有效候选记录的 attempt_count 各加 1，即剩余次数各减 1。错误计数会正常提交，不因注册失败回滚。最后一次允许的错误仍返回 verification_code_mismatch；之后所有可用记录次数耗尽时返回 verification_code_attempts_exceeded。缺失、类型错误和空字符串在 Handler 阶段拒绝，不进入尝试计数。用户名、密码等字段也先于验证码验证。

匹配后先返回记录 ID。注册事务重新锁定并检查这条记录，设置 consumed_at，创建用户和密码凭据，并设置 email_verified_at。以上一起提交，用户名重复或插入失败时一起回滚，因此验证码仍可在有效期和剩余次数内重试。同一条记录的并发复用无法创建两个账号。

收到 201 后按现有登录及设备完成流程继续，注册响应不返回 access_token 或 refresh_token。验证码不匹配时允许修改输入，过期或耗尽时提示重新获取，并遵守重发倒计时。修改邮箱后应为新邮箱重新申请验证码。

### 4.4 后端部署前提

数据库需有 app.email_verification_codes，包含 code_digest、attempt_count、max_attempts、expires_at 和 consumed_at 等字段，运行角色需要 SELECT、INSERT、UPDATE 权限。默认表结构的 attempt_count 为 0，max_attempts 为 5；密码凭据表需有 email_verified_at。

EMAIL_CODE_HMAC_KEY 为固定保存的 64 位十六进制字符串，对应 32 随机字节。发信与注册必须使用同一把密钥。另需配置 SMTP_URL、SMTP_USERNAME、SMTP_PASSWORD、SMTP_FROM 和 SMTP_FROM_NAME。

当前发信在请求处理期间同步执行，SMTP 传输超时设置为 30 秒，另有数据库耗时。客户端与代理需留出相应等待时间。网络失败无法确认发送结果时，避免立即重复请求，已有记录仍可能触发一分钟限流。完整注册及实际收件仍需在部署环境验收。

### 4.5 查询邮箱或用户名是否可注册

GET /check_registration_availability，无需 Access Token。当前实现从 JSON 正文读取字段，客户端需发送 Content-Type: application/json。

查邮箱：

~~~json
{"email":"alice@example.com"}
~~~

查用户名：

~~~json
{"username":"alice_chat01"}
~~~

每次建议提交一个字段。如果 email 是非空字符串，优先查 email；否则尝试 username。两个字段都缺失、类型错误或为空时，返回 missing_register_information。选中的值去除首尾 ASCII 空格并转小写，全空格值也返回该错误。

成功统一返回 HTTP 200、Content-Type: application/json 和 Cache-Control: no-store。

~~~json
{"available":true}
~~~

available 为 true 表示当前未被注册占用，false 表示已经占用。响应字段拼写为 available。邮箱查询密码凭据表，用户名查询用户表；停用账号仍占用邮箱和用户名。当前接口只检查占用情况，完整格式规则由注册接口验证。

| HTTP | code | 含义 |
|---|---|---|
| 400 | missing_request_body | 没有请求正文 |
| 400 | invalid_json | 无效 JSON 或不是对象 |
| 400 | missing_register_information | 缺少可用的 email / username 字符串，或选中值全为空格 |
| 503 | database_unavailable | 数据库连接不可用 |
| 500 | registration_availability_failed | 数据库查询失败 |

客户端收到 available=false 时提示已被占用。available=true 是查询时的结果，正式注册仍可能因并发请求返回 409。修改输入后，应将异步响应与当次查询值关联，避免旧请求覆盖新输入状态。

当前方法是带 JSON 正文的 GET，接入前需确认客户端和代理能发送、转发这类请求。仅在 URL 中添加查询参数无法被当前 Handler 读取。

Windows PowerShell 联调示例：

~~~powershell
$bodyFile = Join-Path $env:TEMP ("availability-" + [guid]::NewGuid().ToString("N") + ".json")
try {
    [System.IO.File]::WriteAllText($bodyFile, '{"username":"alice_chat01"}')
    curl.exe -i --request GET "https://aittelegramapi.uk/check_registration_availability" --header "Content-Type: application/json" --data-binary "@$bodyFile"
}
finally {
    Remove-Item -LiteralPath $bodyFile -ErrorAction SilentlyContinue
}
~~~
### 4.6 找回密码

三个接口均为公开 POST，使用 HTTPS 和 `Content-Type: application/json`，无需 Access Token。客户端依次显示邮箱、验证码、新密码三个页面。请求与对应的 HTTP 200 响应如下。

#### 第一步　POST /get_reset_email_code

```json
{"email":"alice@example.com"}
```

```json
{"success":true,"code":"verification_code_requested","expires_in":300,"resend_after":60}
```

提示“如果该邮箱已注册，请查收验证码”，60 秒后允许重发。未注册或处于冷却期也返回相同结果，不会发新邮件。300 秒从验证码创建时开始计算，重复请求不会延长旧码有效期。不要先查邮箱可注册性。注册验证码不能用于找回密码。

#### 第二步　POST /verify_reset_email_code

```json
{"email":"alice@example.com","verification_code":"012345"}
```

```json
{"success":true,"verification_id":"e81eb092-b63b-4f02-9afc-4852633b3425"}
```

使用第一步的邮箱，服务端去除首尾普通空格并转小写。验证码须为六位数字字符串，保留前导零。错误的非空字符串会消耗尝试次数。重发后可能有多条有效记录，输错一次会扣减所有可尝试记录的次数。

成功后立即清除验证码，只在内存中暂存返回的 `verification_id`。它可以直接授权改密，禁止记录到日志、分析事件或 URL。服务端记录首次验证时间，同一记录无法再次验码。若响应丢失、应用重启或用户切换邮箱，清除本次流程数据，冷却结束后重新申请。

#### 第三步　POST /reset_passwords

```json
{"verification_id":"e81eb092-b63b-4f02-9afc-4852633b3425","new_password":"Example!839a"}
```

```json
{"success":true}
```

路径末尾有 **s**。使用上一步返回的 UUID，无需再传邮箱或验证码。自验证成功起 10 分钟内提交。客户端本地确认两次输入一致，原样提交新密码。按 UTF-8 字节计 6–20 字节，至少含 ASCII 大写、小写、数字和一个特殊字符（如 `!`），禁止空白和 NUL，且不得与当前密码相同。

提交时禁用重复点击。服务端按验证记录确定账号。HTTP 200 表示改密事务已提交，响应仍只有 `{"success":true}`。接口不会签发新凭据，也不返回设备列表。清除密码和验证 ID，返回第 5 节重新登录。若响应丢失，先用新密码尝试登录，必要时重新找回。

#### 改密成功后，所有设备如何退出登录

同一事务会消费验证记录、更新密码和改密时间、使该账号未使用的有效 Login Ticket 失效，并撤销该账号所有设备的有效 Refresh Token。改密前签发的旧验证码不能再用于改密。设备登记和密钥保留。

事务提交后，服务器向该账号当前能定位到的在线设备投递以下 WebSocket 文本帧，随后发送 Close 帧，关闭码为 `4002`，原因为 `password_changed`。HTTP 成功不保证每台设备收到通知。投递失败不会回滚改密，也不会使已提交的改密返回失败。

```json
{"type":"auth.session_revoked","payload":{"reason":"password_changed"}}
```

1. 收到上述事件或 Close 码 `4002`，任一即可触发退出，无需等待另一帧或发送 ACK。执行改密的客户端收到 HTTP 200 后，若当前仍登录着该账号的旧会话，也执行同一流程。HTTP 和 WebSocket 的到达顺序不固定。
2. 仅处理对应账号的旧会话。将该会话标记为失效，停止自动重连、刷新和通话恢复，结束本地通话并释放连接。忽略重复事件、旧连接回调和在途刷新结果，避免覆盖后续新登录。
3. 清除该会话的 Access Token、Refresh Token、Login Ticket 和缓存的认证头，保留聊天记录、设备 ID 和加密私钥。提示“密码已修改，请重新登录”。不要调用设备撤销接口。
4. 离线或漏收通知时，已签发的 Access Token 仍可能使用到自然过期。设备验证或登记返回 `401 invalid_login_ticket` 时丢弃旧票据，重新登录。刷新返回 `401 invalid_refreshToken` 时清理对应会话并返回登录页，不循环重试。普通断网或 5xx 不能据此判定密码已修改。

#### 错误处理

按 HTTP 状态和 `error.code` 分支。

| 步骤 | HTTP | error.code | 客户端处理 |
| --- | --- | --- | --- |
| 全部 | 400 | `invalid_json` | 检查 JSON 对象。空请求体在前两步返回 `missing_request_body` |
| 1、2 | 400 | `missing_email`、`invalid_email` | 检查邮箱格式，最长 254 字节 |
| 1 | 503 | `verification_email_send_failed` | 稍后重发，冷却可能已开始 |
| 2 | 400 | `missing_verification_code`、`verification_code_mismatch` | 允许重新输入，避免自动重试 |
| 2 | 400 / 429 | `verification_code_expired` / `verification_code_attempts_exceeded` | 冷却结束后重新申请 |
| 3 | 400 | `invalid_verification_id`、`invalid_or_expired_verification` | 检查 UUID，失效或已使用则重新申请 |
| 3 | 400 | `missing_new_password`、`invalid_password`、`same_password` | 留在改密页，有效期内沿用原验证 ID |
| 全部 | 503 | `database_unavailable` | 服务暂不可用 |
| 1、2 / 3 | 500 | `verification_code_failed` / `password_reset_failed` | 提示操作失败，避免循环重试 |

部署时除第 4.4 节外，还需要 `app.email_verification_codes.verified_at`（可空 timestamptz），用途约束允许 `reset_password`，运行角色可更新 `app.password_credentials.password_hash` 和 `password_changed_at`。

运行角色还需有权限查询并更新 `app.login_tickets.consumed_at` 和 `app.refresh_tokens.revoked_at`，以及查询 `app.user_devices`。

## 5. 邮箱密码登录：取得一次性 login_ticket

### POST `/login_by_email`

公开接口，不需要Authorization。请求只需email、password；旧device_id字段不参与登录校验。注册账号不会签发ticket，注册成功后仍须调用本接口。

```json
{"email":"amy_chat01@example.com","password":"TestPass123@"}
```

| 字段 | 规则 |
|---|---|
| email | 非空字符串，沿用现有trim和小写规范化 |
| password | 非空字符串，当前仍沿用conversionInput处理，不在本次文档更新中改变密码规范化 |

成功200：

```json
{"code":"login_success","login_ticket":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","expires_in":300,"id":"0776df58-9cbe-4f81-b613-4439f6c3b566","email":"alice@example.com","display_name":"Alice","username":"alice_chat01"}
```

ticket示例仅说明64个小写hex字符的格式，不是可用凭据。客户端必须使用本次响应中的真实值。expires_in单位为秒，期限由数据库签发时刻决定，不会因客户端收到较晚而顺延。成功响应返回数据库确认的 `id`、`email`、`display_name` 和 `username`。`id` 为用户 UUID，`email` 来自密码凭据中的登录邮箱，名称字段来自用户表，仅密码及账号校验成功后返回。原有 ticket 字段保留，正式 Token 和 device_status 仍在后续设备登录完成时返回；Auth 和设备验证响应保持原样。

| HTTP | code | 条件 |
|---|---|---|
| 400 | missing_request_body | 空请求体 |
| 400 | invalid_json | 非法JSON或非对象 |
| 400 | missing_register_email | email缺失、非字符串或空；保留旧错误码拼写 |
| 400 | missing_register_password | password缺失、非字符串或空 |
| 401 | invalid_credentials | 账号不存在或密码不匹配，统一处理 |
| 403 | account_disabled | 账号无效，或签发ticket前复查账号失败 |
| 503 | service_unavailable | 数据库连接故障 |
| 500 | internal_error | 其他SQL、约束、转换或内部处理失败 |

所有上述Handler失败只有顶层code，例如 `{"code":"internal_error"}`，不是error对象。该500证明已到登录Handler，不等于路径错，也不等于密码错误；新增ticket表缺失/权限不足的排查见22节。TooManyRequests枚举尚无实际限流实现，不能据此假定登录已有频率保护。

已有设备下一步POST /device_verification；新设备下一步POST /register_device，两者均提交login_ticket。ticket不能当作Access Token或Refresh Token，也不能建立WebSocket连接。完整设备登录见21节。

## 6. 验证 Access Token

### POST `/verify_access_token`

```http
POST /verify_access_token HTTP/1.1
Host: aittelegramapi.uk
authorization: Bearer ACCESS_TOKEN
Content-Length: 0
```

无需 JSON 请求体。不要把 Refresh Token 放到这里。

### 成功响应：200 OK

**当前响应体为空**，虽然 main 设置了 `Content-Type: application/json`。Handler 中构造的 `{"success":"success"}` 没有写入 `response.body`，因此客户端目前不能直接把成功响应作为 JSON 解析。

此接口证明 Token 通过验证，并进入受保护 Handler；它没有进一步查询用户当前是否存在、是否已禁用，也不返回用户资料。

### 认证错误

| HTTP 状态 | code | 条件 |
| --- | --- | --- |
| 401 | `invalid_access_token` | 缺少认证头、Bearer 格式错误、Token 不合法或验证失败 |
| 401 | `access_token_expired` | 认证服务明确返回 Expired |

当前验证码先处理 JWT 库的验证错误，再手动检查过期时间，因此过期 Token 也可能被归类为 `invalid_access_token`；客户端不能假设所有过期情况都必然返回 `access_token_expired`。当前 401 响应未设置 `WWW-Authenticate`。

### 内部调用关系

`HttpSession → Router::route → Router::protected_route → AuthMiddleWare::authenticate → AccessTokenService::verify → protected_handler(request, userId)`。

不需要先调用此接口再访问其他受保护接口；未来每个受保护接口应在自己的请求入口执行同样的认证。当前 main 中只有这个接口注册为受保护路由。

## 7. 使用 Refresh Token 获取新的 Access Token

### GET `/refresh_token`

改密后旧 Refresh Token 返回 `401 invalid_refreshToken`。客户端退出流程见第 4.6 节。

无需 Access Token，但必须在 JSON 请求体提交 Refresh Token 明文：

```json
{
  "refreshToken": "REFRESH_TOKEN"
}
```

注意输入是驼峰字段 `refreshToken`，不是设备登录完成响应里的 `refresh_token`。不能把数据库保存的哈希当成 Token 提交，也不用提交 user_id。

服务端对明文计算相同哈希，用哈希找到唯一记录，然后检查撤销和过期状态，并从该记录取得 user_id。

### 成功响应：200 OK

```json
{
  "id": "33e76cf5-fc26-4fff-9f88-d08690ffb863",
  "access_token": "NEW_ACCESS_TOKEN",
  "refresh_token": "REFRESH_TOKEN"
}
```

- 返回的 Refresh Token 与本次提交的相同，**没有轮换，也没有延长数据库中的过期时间**。
- 新 Access Token 的有效期从本次生成时起计算 15 分钟。
- 当前成功响应没有显式设置 `Content-Type: application/json`，尽管响应体是 JSON 文本。
- 当前刷新只验证 Token 记录，不查询用户的 is_active 状态。

### 业务错误

| HTTP 状态 | code | message / 条件 |
| --- | --- | --- |
| 400 | `missing_refreshToken` | Missing refresh token；字段缺失、非字符串或为空 |
| 401 | `invalid_refreshToken` | Invalid refresh token；找不到哈希对应记录 |
| 401 | `invalid_refreshToken` | Refresh token is expired；已过期或已撤销 |

已过期或已撤销的 Refresh Token 不能继续刷新，应重新登录。当前遇到过期且未撤销的记录，会先调用 Repository 标记撤销；若这次写数据库失败，可能返回基础设施错误，而不是上述 401。

GET 请求体不适合普通浏览器前端调用；迁移到 POST 后，应同步修改 main 的路由注册、客户端请求和本文。不要在尚未改代码时直接使用 POST，也不要为了绕过 GET 请求体把 Token 放到 URL 查询参数里。

RefreshTokenRepository查询现在JOIN user_devices和users，要求Token绑定设备属于该用户、设备active且账号有效；不满足时表现为401 invalid_refreshToken。Token仍是数据库保存哈希、客户端提交原文；没有把login_ticket当刷新凭据，也没有刷新时延长有效期或轮换Token。Refresh响应不包含device_id，客户端保留完成设备登录时保存的device_id。

## 8. 旧版查询用户接口

### GET `/user`

```http
GET /user HTTP/1.1
Host: aittelegramapi.uk
X-User-Email: alice@example.com
```

这是公开调试接口，没有 Access Token 校验。

| HTTP 状态 | code / 响应 | 条件 |
| --- | --- | --- |
| 400 | `missing_user_email` | 缺少 X-User-Email 或值为空 |
| 404 | `user_not_found` | 查询正常完成但没有用户 |
| 200 | 包含 id、display_name 的 JSON | 查询和序列化成功 |
| 500 | `internal_server_error` | SQL 与当前数据库结构不匹配等 |

目前 Repository 仍执行 `SELECT id, username, email FROM users WHERE email = $1`，与新的 `app.users` / `app.password_credentials` 结构不一致，实际结果还受数据库 search_path 和是否保留旧表影响。

此外，这里直接把 UUID 对象赋给 JSON，没有像注册/设备登录完成响应一样显式转换成字符串；不要依赖其 id 字段已有统一的字符串格式。该接口尚不适合作为正式用户资料接口，本文不提供稳定的成功响应契约。

## 9. Windows PowerShell：完成已有设备登录

以下是PowerShell代码，不是CMD命令。baseUrl必须为纯URL字符串，不能写成Markdown链接 `[http://localhost:8081](...)`。先替换账号和该账号已有active设备；首次使用没有device_id时，不要执行设备验证，按13节登记新设备。

```powershell
$ErrorActionPreference = 'Stop'
$baseUrl = 'http://localhost:8081'

# Existing active device of this account; replace before executing.
$deviceId = 'f7ab7d41-9955-4a73-922d-7b7a80ebdac4'
$password = [System.Net.NetworkCredential]::new('', (Read-Host 'Password' -AsSecureString)).Password

$loginBody = @{ email = 'alice_chat01@example.com'; password = $password } | ConvertTo-Json -Compress
$loginArgs = @{
    Method = 'Post'; Uri = "$baseUrl/login_by_email"
    ContentType = 'application/json; charset=utf-8'
    Body = [System.Text.Encoding]::UTF8.GetBytes($loginBody)
    TimeoutSec = 20; ErrorAction = 'Stop'
}
$login = Invoke-RestMethod @loginArgs
if ($login.code -ne 'login_success' -or -not $login.login_ticket) { throw 'Password login did not issue a ticket' }

$verifyBody = @{ login_ticket = $login.login_ticket; device_id = $deviceId } | ConvertTo-Json -Compress
$verifyArgs = @{
    Method = 'Post'; Uri = "$baseUrl/device_verification"
    ContentType = 'application/json; charset=utf-8'
    Body = [System.Text.Encoding]::UTF8.GetBytes($verifyBody)
    TimeoutSec = 20; ErrorAction = 'Stop'
}
$verified = Invoke-RestMethod @verifyArgs
if (-not $verified.access_token -or -not $verified.refresh_token) { throw 'Device login did not issue tokens' }
$accessToken = $verified.access_token
$refreshToken = $verified.refresh_token
$userId = $verified.id
$deviceId = $verified.device_id
Write-Host "Login complete: user=$userId device=$deviceId"
# Do not log the credential objects in normal client code.
```

新设备：先执行上面登录部分，然后用同一ticket和13节的公开密钥字段POST /register_device。成功后使用其响应的id/device_id/access_token/refresh_token。只有密码登录成功不会产生Refresh Token记录。

## 10. 当前边界与后续修改清单

下面不是已实现能力，而是根据当前源码列出的后续工作：

1. 修复请求头大小写处理，避免合法认证头或 Content-Length 被遗漏。
2. 给 `/verify_access_token` 写入明确的 JSON 成功响应；给刷新成功响应补 Content-Type。
3. 将刷新接口改为 POST，并统一 refresh_token 字段和错误码命名。
4. 正确区分 JWT 过期与其他验证错误；测试过期分支。
5. 停止修改用户输入的密码（当前会 trim）；制定已有账号兼容策略再修改。
6. 明确用户禁用后现存 Token 的处理策略；当前登录和Refresh查询检查账号有效性，Refresh查询还检查设备归属及active；单纯Access Token签名验证不查询数据库，仍需区分各业务接口。
7. 修复或下线旧 `/user`；正式用户接口应考虑鉴权和统一 UUID 序列化。
8. 本文没有把 Refresh Token 轮换、退出登录、全部设备退出、第三方登录、邮箱验证、自动 Token 清理、限流、CORS 预检写成可用接口：当前 main 未提供这些对应入口或完整链路。Repository 中有函数不等于 HTTP 功能已经接通。

已按用户提供的域名更新访问示例，但域名和 HTTPS 配置不代表应用已满足生产安全要求。上述限制仍需处理；公开部署前还需要独立核验 TLS 证书、网络暴露范围、请求限制和认证安全。本次文档修改没有对公网服务发送注册、登录或其他测试请求。

## 11. 维护文档时对应的代码位置

| 内容 | 代码 |
| --- | --- |
| 端口、公开/受保护路由注册 | [main.cpp](../src/main.cpp) |
| 路由匹配与认证错误响应 | [Router.cpp](../src/handler/Router.cpp) |
| 注册、登录、旧查询、验证成功响应 | [UserHandler.cpp](../src/handler/UserHandler.cpp) |
| 刷新请求和响应 | [RefreshTokenHandler.cpp](../src/handler/RefreshTokenHandler.cpp) |
| 读取 Bearer 认证头 | [AuthMiddleWare.cpp](../src/http/AuthMiddleWare.cpp) |
| Access Token 生成和校验 | [AccessTokenService.cpp](../src/Auth/AccessTokenService.cpp) |
| Refresh Token 生成、哈希和有效性校验 | [RefreshTokenService.cpp](../src/Auth/RefreshTokenService.cpp) |
| 注册校验规则 | [RegisterService.cpp](../src/service/RegisterService.cpp) |
| 登录流程 | [LoginService.cpp](../src/service/LoginService.cpp) |
| 用户查询、好友及设备撤销 | [UserRepository.cpp](../src/repository/UserRepository.cpp) |
| ticket生成与最终Token签发 | [LoginTicketService.cpp](../src/service/LoginTicketService.cpp) |
| ticket持久化与一次性消费事务 | [LoginTicketRepository.cpp](../src/repository/LoginTicketRepository.cpp) |
| Refresh Token插入、查询与有效期 | [RefreshTokenRepository.cpp](../src/repository/RefreshTokenRepository.cpp) |
| 完成登录的响应与错误映射 | [LoginTicketResponse.h](../include/handler/LoginTicketResponse.h) |
| HTTP 请求解析 | [HttpParse.cpp](../src/http/HttpParse.cpp) |
| 通用异常到 HTTP 错误的转换 | [HttpSession.cpp](../src/http/HttpSession.cpp) |

接口路径、参数、状态码或响应结构改变时，应在同一次修改中更新本文，并重新执行注册→登录→受保护访问→刷新的测试链路。

## 12. 用户查找与好友接口

本节接口都要求小写认证头 `authorization: Bearer ACCESS_TOKEN`。认证失败返回 401：
`invalid_access_token` 或 `access_token_expired`，以中间件实际分类为准。
操作者 ID 来自 token，不从 Body 获取。UUID 在 JSON 中表示为字符串。
本次仅核对源码和文档，没有运行接口测试。

### 12.1 GET `/find_user_by_username`

当前要求 JSON Body，不使用查询参数：

```json
{"username":"bob_chat01"}
```

成功为 200：

```json
{"id":"0776df58-9cbe-4f81-b613-4439f6c3b566","username":"bob_chat01","display_name":"Bob"}
```

按用户名精确查询，不自动转换大小写。错误：

| HTTP | code | 条件 |
| --- | --- | --- |
| 400 | missing_request_body / invalid_json | Body 为空或不是合法 JSON 对象 |
| 400 | missing_username | username 缺失、非字符串或为空 |
| 400 | cannot_find_myself | 查找当前用户自己 |
| 404 | user_not_found | 未找到用户 |

数据库异常由 HTTP 层统一处理。GET Body 的兼容性有限，属于当前实现而非推荐的长期接口设计。

### 12.1.1 GET `/find_user_by_email`

与用户名查询一致，需要 `Authorization: Bearer <access_token>`。设置 `Content-Type: application/json`，参数放在 JSON Body 中，不使用查询参数：

```json
{"email":"bob@example.com"}
```

成功返回 200，字段与用户名查询相同，不返回邮箱：

```json
{"id":"0776df58-9cbe-4f81-b613-4439f6c3b566","username":"bob_chat01","display_name":"Bob"}
```

查询时去除邮箱首尾空格，并忽略大小写。

| HTTP | code | 条件 |
| --- | --- | --- |
| 400 | missing_request_body / invalid_json | Body为空或不是合法JSON对象 |
| 400 | missing_email | email缺失、非字符串或为空 |
| 400 | cannot_find_myself | 查找当前用户自己 |
| 404 | user_not_found | 未找到用户 |

缺失或无效access token按统一认证规则返回；数据库异常由HTTP层统一处理。GET Body的兼容性限制与用户名查询一致。

### 12.2 POST `/request_friendship`

```json
{"friend_id":"0776df58-9cbe-4f81-b613-4439f6c3b566","message":"Hi Bob, I am Alice!"}
```

friend_id 是目标用户 UUID；message 可省略，当前非字符串或空值也按空字符串处理。
成功返回 **200、空响应体**，表示申请已保存，不表示已成为好友或通知已送达。

| HTTP | code | 条件 |
| --- | --- | --- |
| 400 | missing_request_body / invalid_json | Body 错误 |
| 400 | missing_friend_id | friend_id 缺失、非字符串或为空 |
| 400 | cannot_request_friendship_myself | 向自己申请 |
| 409 | request_already_exists | 双方已有 pending 申请且唯一索引错误被识别 |
| 503 | request_friendship_failed | 当前 Handler 捕获的服务异常 |

当前非法 UUID 转换在 try 外，可能返回通用 500；不存在的目标可能因外键错误返回 503，并非 404。
好友申请说明是服务端可读文本，不是端到端加密聊天正文。

申请成功入库后，Handler 尝试调用 push_To_User 通知接收者的在线设备；构造或投递通知抛出异常时只记录日志，仍返回200空响应体，不会把已保存申请改为503。离线或漏收后通过 /fetch_unprocessed_friend_request 补取。推送不代表好友关系已建立，也不使用密文信封ACK。

通知type为friend.request.received，unprocessed_requests为单项数组，字段与待处理申请列表一致：request_id和id为UUID字符串，id表示申请者，message为申请附言。Pool将同一通知分别投递到接收用户每个有在线索引的设备，跨Worker使用原任务队列。客户端按request_id去重/更新，避免推送和列表拉取重复显示；重新上线或漏收时拉取待处理列表。一次通知包含一项，不代表完整列表；它不走chat.envelopes.ack。

```json
{
  "type": "friend.request.received",
  "unprocessed_requests": [
    {
      "request_id": "efbd99da-b38f-4ee9-9c70-6a2ef96c2820",
      "id": "85467846-84e3-4bcb-b3f9-a4f5dd1cd492",
      "display_name": "Alice",
      "username": "alice_chat01",
      "message": "Hi Bob, I am Alice!"
    }
  ]
}
```


Repository 内部的 request_time 已从数据库 created_at 转换为 system_clock::time_point，创建返回和列表读取统一采用Unix纪元微秒，保留数据库时间精度。HTTP列表和当前推送均未输出request_time，不新增客户端时间字段。


### 12.3 GET `/fetch_unprocessed_friend_request`

无需 Body。查询当前用户作为接收者的 pending 申请，按创建时间及申请 ID 倒序。

```json
{
  "unprocessed_requests": [
    {
      "request_id": "efbd99da-b38f-4ee9-9c70-6a2ef96c2820",
      "id": "85467846-84e3-4bcb-b3f9-a4f5dd1cd492",
      "username": "alice_chat01",
      "display_name": "Alice",
      "message": "Hi Bob, I am Alice!"
    }
  ]
}
```

request_id 是申请 ID；id 是申请者用户 ID。处理申请时使用前者。
当前无申请返回 `{"unprocessed_requests":"None"}`，尚未统一为空数组。
成功为 200；当前捕获异常返回 503 `fetch_new_request_failed`。
已处理申请不在此列表，响应当前不包含申请时间。

### 12.4 POST `/process_friendship_request`

```json
{"request_id":"efbd99da-b38f-4ee9-9c70-6a2ef96c2820","process":"accepted"}
```

| process | 允许操作人 | 效果 |
| --- | --- | --- |
| accepted | 接收者 | 接受，并在同一事务建立双向好友关系 |
| rejected | 接收者 | 拒绝，不建立关系 |
| cancelled | 发起者 | 取消，不建立关系 |

不提交 requester_id 或 friend_id；双方 ID 从申请记录取得。
成功为 200：

```json
{"request_id":"efbd99da-b38f-4ee9-9c70-6a2ef96c2820","status":"accepted","already_processed":false}
```

重复同一操作返回 200、already_processed=true，不重复写入关系，也不恢复后来删除的关系。
同一申请的操作使用行锁串行处理；接受操作中任一数据库步骤失败则事务回滚。
连接断开时提交结果可能无法确认，应以同一 request_id 和 process 重试。

| HTTP | code | 条件 |
| --- | --- | --- |
| 400 | missing_request_body / invalid_json | Body 错误 |
| 400 | invalid_request_id | 缺失、非字符串、空或非法 UUID |
| 400 | invalid_process | 缺失、类型错误或不属于三个允许值 |
| 403 | friend_request_forbidden | 当前用户无权执行该操作 |
| 404 | friend_request_not_found | 申请不存在 |
| 409 | friend_request_already_processed | 申请已处于另一最终状态 |
| 503 | database_unavailable | 数据库连接错误 |
| 500 | process_friend_request_failed | 其他数据库错误 |

尚未接入实时通知、屏蔽或账号禁用校验。申请结果保留在数据库中，但本次未提供通知列表接口。

### 12.5 GET `/fetch_friends`

无需 Body、无需查询参数。只查询认证用户自己的好友，不允许通过提交别人的 user_id 改变查询身份。
从 app.friend_relation 关联 app.users 返回公开资料，按 username、用户 ID 排序。

成功为 200：

```json
{
  "friends": [
    {
      "id": "0776df58-9cbe-4f81-b613-4439f6c3b566",
      "username": "bob_chat01",
      "display_name": "Bob",
      "avatar_id": "a7c2d8e1-4f56-47b9-8a31-2d6e390bc123"
    }
  ]
}
```

无好友时返回 `{"friends":[]}`，不是 404，也不是字符串 "None"。
每个好友都包含 `avatar_id`。如果当前绑定的头像有效、未撤销且好友账号启用，返回头像 UUID 字符串。没有符合条件的头像时返回 JSON `null`，好友仍保留在列表中。客户端可以显示默认头像，有 UUID 时按需调用 [头像下载接口](#24-下载头像)。
当前返回全部好友，不分页，不按 is_active 过滤已有关系；不返回邮箱、密码哈希或 token。
前提是好友表只包含已建立关系，不能遗留旧 pending 数据。

| HTTP | code | 条件 |
| --- | --- | --- |
| 401 | invalid_access_token / access_token_expired | 认证失败 |
| 503 | database_unavailable | 数据库连接错误 |
| 500 | fetch_friends_failed | 其他数据库错误 |

未被 Handler 捕获的其他异常仍由 HTTP 层转换为 500 `internal_server_error`。

### 12.6 Windows PowerShell 联调

以下不是 CMD 命令。反引号续行符后面不能有空格。使用一次性测试账号，不公开真实 token。

```powershell
# Bob 登录
$loginBody = @{
    email = "bob_chat01@example.com"
    password = "TestPass123@"
} | ConvertTo-Json -Compress

$login = Invoke-RestMethod -Method Post `
    -Uri "http://localhost:8081/login_by_email" `
    -ContentType "application/json" -Body $loginBody

$verified = Invoke-RestMethod -Method Post -Uri 'http://localhost:8081/device_verification' -ContentType 'application/json' -Body (@{
    login_ticket = $login.login_ticket
    device_id = '6b73d84c-f23f-4932-8b4c-d320913914e3'
} | ConvertTo-Json -Compress)
$bobToken = $verified.access_token

# 拉取待处理申请，复制所需的 request_id
Invoke-RestMethod -Method Get `
    -Uri "http://localhost:8081/fetch_unprocessed_friend_request" `
    -Headers @{ authorization = "Bearer $bobToken" } |
    ConvertTo-Json -Depth 10

# 用户确认后接受指定申请；替换为真实申请 ID
$processBody = @{
    request_id = "REPLACE_WITH_REQUEST_UUID"
    process = "accepted"
} | ConvertTo-Json -Compress

Invoke-RestMethod -Method Post `
    -Uri "http://localhost:8081/process_friendship_request" `
    -Headers @{ authorization = "Bearer $bobToken" } `
    -ContentType "application/json" -Body $processBody

# 拉取好友
Invoke-RestMethod -Method Get `
    -Uri "http://localhost:8081/fetch_friends" `
    -Headers @{ authorization = "Bearer $bobToken" } |
    ConvertTo-Json -Depth 10
```

验收应覆盖：无好友空数组、双方接受后互相可见、拒绝/取消不新增好友、
无 token 返回 401、不能通过 Body 读取他人列表、重复接受不产生重复关系。


## 13. 使用登录凭据登记新设备

### POST `/register_device`

请求体携带login_ticket，不再凭普通Bearer Token登记。用户由ticket记录确定，body.user_id即使提供也不参与身份判断。

```json
{
  "login_ticket": "64_LOWERCASE_HEX_CHARACTERS",
  "device_name": "Alice phone",
  "protocol_suite": "TEST-X25519-XEdDSA-HKDF-SHA256-v1",
  "identity_public_key_hex": "64_HEX_CHARACTERS",
  "signed_prekey_id": "42",
  "signed_prekey_public_hex": "64_HEX_CHARACTERS",
  "signed_prekey_signature_hex": "128_HEX_CHARACTERS"
}
```

示例公钥/签名为占位符。原字段校验保留：公钥32字节hex，签名64字节hex；signed_prekey_id为非负BIGINT十进制字符串；设备名和协议不能为空白。这里只验证编码长度，不代表完成密码学签名验证。

同一事务锁定并消费ticket、插入active设备与初始bundle、写入绑定设备的Refresh Token；任一步失败全部回滚。成功返回201：

```json
{
  "id": "85467846-84e3-4bcb-b3f9-a4f5dd1cd492",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "device_status": "active",
  "access_token": "ACCESS_TOKEN",
  "refresh_token": "REFRESH_TOKEN"
}
```

| 请求字段 | 类型与规则 |
|---|---|
| login_ticket | 非空字符串；真正消费前要求64个小写hex字符，且存在、未用、未过期 |
| device_name | 非空、非全空白字符串 |
| protocol_suite | 非空、非全空白字符串；尚无协议白名单 |
| identity_public_key_hex | 32字节公钥的64个hex字符，无前缀 |
| signed_prekey_id | 0至9223372036854775807的十进制字符串；不接受JSON数字 |
| signed_prekey_public_hex | 32字节公钥的64个hex字符 |
| signed_prekey_signature_hex | 64字节签名的128个hex字符 |

原字段的400错误使用invalid_字段名，例如invalid_signed_prekey_id。缺失/错误类型/空ticket为401 invalid_login_ticket；有ticket但公钥字段格式错误时，可能先返回400，而不进入ticket数据库校验。登记返回500 register_device_failed包含事务冲突等非连接错误，不等同于设备验证接口的503 retry_later映射。

不再仅返回device_id。客户端保存新设备ID及正式Token，然后上传一次性预密钥并连接WebSocket。一次ticket只能完成登记或验证之一；重放返回401 invalid_login_ticket，不会重复登记。新ticket重试登记仍可能新增设备，客户端需明确处理响应丢失。错误及部署要求见21节。

### 14. 上传一次性预密钥

`POST /upload_one_time_prekeys`，受保护路由；请求头 `authorization: Bearer <access_token>`。
设备必须属于令牌对应的用户且状态为 `active`。客户端保留私钥，只上传公钥。

```json
{
  "device_id": "c3939b6f-ee63-4448-b6ae-949a8bf47d49",
  "prekeys": [
    {"prekey_id": 1001, "public_key_hex": "06625dca527fc9b0fcad1acf661c5fed1e1cf85f25f403fa629b3e24b125d24a"}
  ]
}
```

每次 1～10 条；编号是 JSON 整数，范围 0～2147483647（当前 Repository 使用 C++ int）。
公钥是 64 个十六进制字符，表示 32 字节。示例公钥只演示格式，实际须使用客户端生成的一次性公钥。
同批编号不能重复；同设备已有编号不可覆盖或重新变为 available。
Repository 在同一事务中插入整个批次，失败全部回滚。

成功返回 `201`：
```json
{"device_id":"c3939b6f-ee63-4448-b6ae-949a8bf47d49","uploaded_count":1}
```

失败沿用 `{"error":{"code":"...","message":"..."}}`：

| HTTP | code | 原因 |
|---|---|---|
| 400 | missing_request_body / invalid_json | 请求体缺失或不是 JSON 对象 |
| 400 | invalid_device_id | 缺少 UUID 字符串或格式错误 |
| 400 | invalid_prekeys / invalid_prekey | 批次不是 1～10 条数组或条目不是对象 |
| 400 | invalid_prekey_id / invalid_public_key_hex | 编号或公钥格式错误 |
| 400 | duplicate_prekey_id | 同批编号重复 |
| 401 | 现有鉴权错误 | 未通过访问令牌验证 |
| 403 | device_unavailable | 设备不属于当前用户、不存在或不是 active |
| 409 | prekey_already_exists | 数据库已有同设备同编号 |
| 503 | database_unavailable | 数据库连接不可用 |
| 500 | upload_prekeys_failed | 其他内部错误 |

Windows PowerShell 调用（先设置 `$accessToken` 和实际登记返回的 `$deviceId`）：
```powershell
$body = @{
    device_id = $deviceId
    prekeys = @(@{
        prekey_id = 1001
        public_key_hex = "06625dca527fc9b0fcad1acf661c5fed1e1cf85f25f403fa629b3e24b125d24a"
    })
} | ConvertTo-Json -Depth 5
Invoke-RestMethod -Method Post -Uri "http://localhost:8081/upload_one_time_prekeys" -Headers @{ authorization = "Bearer $accessToken" } -ContentType "application/json" -Body $body
```

本接口验证格式和设备归属，不证明客户端持有对应私钥。插入事务会再次校验 active 设备归属及账号状态，并通过 FOR SHARE 锁与设备撤销互斥。


## 15. 领取本人或好友设备的一次性预密钥

`POST /get_one_time_prekey`，受保护路由，请求头 `authorization: Bearer <access_token>`。
此接口会消耗一条 available 预密钥，仅在建立新会话需要它时调用。

```json
{"friend_id":"3755178b-3b3d-4cf4-9e61-0aba62fb2875","device_id":"6b73d84c-f23f-4932-8b4c-d320913914e3"}
```

target_user_id（兼容 friend_id）是目标用户 UUID；device_id 必须是该用户的 active 设备。省略目标用户时默认本人。
调用者来自访问令牌，不接受请求体中的 my_id/user_id 作为调用者身份。
目标为别人时 Service 检查好友关系和设备归属，Repository 在同一事务内再次校验并锁定好友关系；目标为本人时仅跳过好友关系要求。两种情况均以 FOR SHARE 锁定目标设备与账号，要求 active。
然后用 FOR UPDATE SKIP LOCKED 选择一条 available 记录，UPDATE 标记 claimed 并写入 claimed_at。
提交成功之后才返回 HTTP；未通过权限检查不会领取预密钥。

200 响应：
```json
{"friend_id":"3755178b-3b3d-4cf4-9e61-0aba62fb2875","device_id":"6b73d84c-f23f-4932-8b4c-d320913914e3","prekey_id":1001,"public_key_hex":"810a4c056c3f9c06bc7befa1851916f55c6cfed29730f8a24efe503e2ede8511"}
```

| HTTP | code | 原因 |
|---|---|---|
| 400 | missing_request_body / invalid_json | 请求体缺失或不是 JSON 对象 |
| 400 | invalid_friend_id / invalid_device_id | UUID 字段缺失、类型或格式不正确 |
| 401 | 现有鉴权错误 | 访问令牌无效或过期 |
| 403 | not_friends | 调用者与目标用户没有好友关系 |
| 403 | device_unavailable | 目标设备不存在、归属不符、非 active 或双方账号已停用 |
| 404 | prekey_unavailable | 当前没有可领取的预密钥，包括剩余记录正在被其他事务锁定 |
| 503 | database_unavailable | 数据库连接不可用 |
| 500 | claim_prekey_failed | 其他内部错误 |

Windows PowerShell 示例：使用 Alice 设备验证/登记完成返回的 $verified.access_token，领取 Bob 的设备预密钥。
```powershell
$claimBody = @{
    friend_id = "3755178b-3b3d-4cf4-9e61-0aba62fb2875"
    device_id = "6b73d84c-f23f-4932-8b4c-d320913914e3"
} | ConvertTo-Json -Compress
Invoke-RestMethod -Method Post -Uri "http://localhost:8081/get_one_time_prekey" -Headers @{ authorization = "Bearer $($verified.access_token)" } -ContentType "application/json" -Body $claimBody
```

示例 friend_id 须替换成好友列表实际返回的账号 UUID（测试密钥文件中的账号编号不一定等于数据库账号编号）。
返回内容只有一次性公钥资料，并非完整会话公钥包；建立会话还需要身份公钥、带签名预密钥及其签名。
本接口没有请求幂等记录；重复调用会领取不同记录。响应丢失也不得将已 claimed 的记录重新投入库存。
当前没有领取限流，上线前须增加以防好友耗尽库存。


## 16. 拉取本人或好友的全部 active 设备

受保护接口 `POST /user_devices`，请求头 `authorization: Bearer <access_token>`。

- 查询本人：请求体 `{}`。
- 查询本人或好友：`{"target_user_id":"目标用户UUID"}`。
- 兼容旧字段 `friend_id`；两个字段同时传入时必须表示同一个 UUID。
- 旧路由 `POST /friend_devices` 保留，但仍要求显式传入目标字段。

调用者身份始终来自 Token。本人不需要好友关系；其他用户仍必须是好友。Repository 在查询中再次校验权限，要求账号 active，仅返回目标用户的 active 设备，不包含 pending/revoked。按 created_at、device_id 排序，不分页；没有有效设备时返回 `devices: []`。

列表可能包含当前设备，iOS 建立设备间加密会话时需要自行排除当前 device_id。

本人设备响应示例（UUID、公钥为占位值）：
```json
{
  "target_user_id": "本人用户UUID",
  "friend_id": "本人用户UUID",
  "is_own_device": true,
  "devices": [{
    "device_id": "本人另一台设备UUID",
    "user_id": "本人用户UUID",
    "is_own_device": true,
    "device_name": "我的iPad",
    "status": "active",
    "identity_public_key_hex": "64个十六进制字符",
    "protocol_suite": "TEST-X25519-XEdDSA-HKDF-SHA256-v1"
  }]
}
```
好友列表中 `is_own_device` 为 false。该字段由服务器计算，不接受客户端传入值作为权限依据。保留的 `friend_id` 是目标用户的兼容字段，即使查询本人也会返回。
列表不消耗一次性预密钥。

| HTTP | code | 原因 |
|---|---|---|
| 400 | missing_request_body / invalid_json | 必须提供 JSON 对象；查询本人也需要发送 {} |
| 400 | invalid_target_user_id / conflicting_target_user_id | 目标 UUID 格式、类型、非零校验失败，或两个目标字段冲突 |
| 400 | invalid_friend_id | 旧 /friend_devices 路由未指定目标 |
| 401 | 现有鉴权错误 | Token 无效或过期 |
| 403 | not_friends | 目标不是本人也不是好友 |
| 503 | database_unavailable | 数据库连接不可用 |
| 500 | fetch_user_devices_failed | 内部错误 |

PowerShell（按实际服务端口设置 baseUrl）：
```powershell
$baseUrl = "http://localhost:8081"
$headers = @{ Authorization = "Bearer $accessToken" }
$ownDevices = Invoke-RestMethod -Method Post -Uri "$baseUrl/user_devices" -Headers $headers -ContentType "application/json" -Body '{}'
$friendBody = @{ target_user_id = $friendId } | ConvertTo-Json -Compress
$friendDevices = Invoke-RestMethod -Method Post -Uri "$baseUrl/user_devices" -Headers $headers -ContentType "application/json" -Body $friendBody
$ownDevices | ConvertTo-Json -Depth 5
```

## 17. 获取本人或好友设备的带签名预密钥资料

受保护接口 `POST /get_device_key_bundle`，请求头 `authorization: Bearer <access_token>`。
```json
{"friend_id":"好友账号UUID","device_id":"好友设备UUID"}
```
调用者来自访问令牌。Repository 的查询要求目标是本人或好友、账号 active、设备属于目标用户且 active、bundle 是当前版本且未过期。
200 响应：
```json
{"friend_id":"好友账号UUID","device_id":"好友设备UUID","signed_prekey_id":42,"signed_prekey_public_hex":"64个hex字符","signed_prekey_signature_hex":"128个hex字符","is_current":true}
```
BYTEA 编码为小写 hex。本接口按当前 DeviceKeyBundle 类型返回带签名预密钥及签名，不含一次性预密钥，不会消耗库存。身份公钥和 protocol_suite 从 /user_devices 获取；当前类型未返回 key_version、published_at、expires_at。本响应单独不足以构成完整会话初始化包。
400: missing_request_body / invalid_json / invalid_friend_id / invalid_device_id；401: 现有鉴权错误；404: key_bundle_unavailable（统一表示关系、归属、状态或资料不可用）；503: database_unavailable；500: fetch_key_bundle_failed。

```powershell
$bundleBody = @{ friend_id = $friendId; device_id = $friendDeviceId } | ConvertTo-Json -Compress
$bundle = Invoke-RestMethod -Method Post -Uri "http://localhost:8081/get_device_key_bundle" -Headers @{ authorization = "Bearer $($verified.access_token)" } -ContentType "application/json" -Body $bundleBody
$bundle | ConvertTo-Json -Depth 5
```



两个密钥接口均支持 `target_user_id`（兼容 `friend_id`）；两个字段均省略时默认本人。例如 `{"device_id":"本人另一台设备UUID"}`。目标冲突返回 400 `conflicting_target_user_id`，格式/类型/非零校验失败返回 400 `invalid_target_user_id`。成功响应在原字段外增加 `target_user_id`、`is_own_device`，保留 `friend_id`；不会返回任何私钥。

## 18. WebSocket API（当前实现）

本节按当前 HttpSession、WebsocketWorker、WebSocketSession、WebSocketHandler、WebSocketDispatcher、ChatService 和 EnvelopeRepository 整理。它描述当前代码，而非最终规划。当前支持单目标信封存储、按设备游标分页同步、批量接收确认，以及握手和业务报文 Token 验证。支持接收设备在线推送，包括跨Worker投递；客户端处理见18.13。

### 18.1 地址、握手与身份验证

本地测试地址：`ws://127.0.0.1:8081/`。当前服务器使用 8081 端口。公网应通过已配置的 TLS 代理使用 WSS；本文未验证代理 WebSocket 路由配置。

标准客户端发送升级请求，例如：

```http
GET / HTTP/1.1
Host: localhost:8081
Upgrade: websocket
Connection: Upgrade
Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==
Sec-WebSocket-Version: 13
Authorization: Bearer ACCESS_TOKEN
deviceID: 6b73d84c-f23f-4932-8b4c-d320913914e3
```

示例Key来自固定测试向量，实际客户端应每次生成新的16字节随机值并Base64编码。

```http
HTTP/1.1 101 Switching Protocols
Upgrade: websocket
Connection: Upgrade
Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=
```

上面响应只展示关键头，不是完整的响应头集合。握手Accept通过客户端Key与WebSocket固定GUID拼接后SHA-1和Base64得到；它不是消息加密。

HttpSession 检测 Upgrade:websocket 后转交 Worker，不通过 HTTP Router 验证路径。Worker 在返回101之前验证请求头中的 Access Token；缺失或无效返回 HTTP401，JSON错误码为 invalid_access_token，过期为 access_token_expired，并关闭连接。Sec-WebSocket-Key 按头名称大小写不敏感查找且必须非空；当前没有完整检查方法、Connection、Version和Key长度。

每条业务JSON仍需包含 authorization 或 Authorization 字符串，值为精确前缀 Bearer 加一个空格及有效Token。两者同时存在优先小写字段；类型错误不会回退大写字段。握手验证不替代报文验证，连接已绑定验证后的user_id和device_id；握手必须另带deviceID头，X-Device-Id不能替代它。设备归属和有效状态在业务事务中验证。

### 18.1.1 认证在哪个阶段执行

| 阶段 | 当前检查 | 执行位置 |
|---|---|---|
| HTTP 升级前 | Authorization 的 JWT 签名、声明和有效期；设备归属、设备 active、账号有效 | WebsocketWorker::acceptingSessions；设备验证会查库，成功才返回 101 |
| 每条业务 JSON 入队前 | payload 对象、Token 字符串、JWT 验证、Token 用户与 Session 用户相同、type 为字符串 | Dispatcher；JWT 验证本身不查库，仍在当前 Worker 调用路径 |
| 已识别路由的 Task 开始 | validateSessionRequest 验证 Session 设备归属/状态，并检查请求设备等于 Session 设备 | ServiceThreadPool 的业务线程；设备验证仍查库 |
| 业务数据库事务 | 存储、同步、ACK 各自的权限和数据约束 | Service / Repository；没有因前面的检查而移除 |

聊天相关路由（含 chat.newTextMessage_Test）均在 Task 内进行设备身份检查。发送使用 sender_device_id；撤回、同步和 ACK 使用 device_id。不能通过 A1 的连接操作 A2。测试路由没有请求设备字段比对，但仍验证 Session 设备。未知字符串 type 仍不排任务、不回复。

本次只移动了报文设备验证的执行位置，没有减少每条业务消息的设备查库次数，也没有引入 Redis 或设备状态缓存。握手查库仍在 Worker；不能据此认为网络线程的全部数据库操作都已移除。JWT 在入队前验证，Task 使用捕获的 AuthResult，不再次验证 JWT 时间；当前没有基于 Token 到期时间主动关闭已建连接的定时器，下一条报文仍需有效 Token。

### 18.1.2 握手与测试流程

1. POST /login_by_email，取得 code=login_success、login_ticket、expires_in=300；此步不返回正式 Token。
2. 有本机 device_id：POST /device_verification，JSON 提交 login_ticket 和 device_id。没有设备：POST /register_device，提交 login_ticket 及第 13 节公钥资料。
3. 完成接口成功后保存 id、device_id、access_token、refresh_token；握手使用 access_token，不能使用 login_ticket 或 refresh_token。
4. 对根路径 GET / 发起 HTTP Upgrade，带 Authorization、deviceID、Sec-WebSocket-Key 和 Sec-WebSocket-Version: 13。deviceID 是 HTTP 头名称，JSON 设备字段仍用各路由规定的名称。

| 测试输入 | 预期 HTTP | error.code |
|---|---|---|
| 缺少/无效 Access Token | 401 | invalid_access_token |
| 验证器识别为过期的 Token | 401 | access_token_expired |
| 有效 Token、设备不存在 | 403 | device_not_found |
| 有效 Token、设备/账号不可用 | 403 | device_not_active |
| 有效 Token、设备属于其他用户 | 403 | device_not_owned |
| 有效 Token、属于本人且有效的设备 | 101 | 无 JSON 业务响应体，开始 WebSocket 通信 |

失败握手的 JSON 形如 {"error":{"code":"invalid_access_token","message":"Invalid or missing access token"}}，发送后关闭 HTTP 连接。deviceID 缺失、UUID 格式错误或握手查库抛异常目前不保证返回结构化响应。Token 过期也可能由底层 JWT 验证器先归入 invalid_access_token，客户端应对两种 Token 错误都执行刷新/重新登录。

本地 test 项目已支持以下 Linux/WSL 命令（重新编译后执行）：

```bash
export ALICE_DEVICE_ID='YOUR_EXISTING_ACTIVE_DEVICE_UUID'
./test 127.0.0.1 8081 --handshake-only
```

使用已有 Alice 测试账号；可用 ALICE_EMAIL / ALICE_PASSWORD 覆盖默认凭据。未设置 ALICE_DEVICE_ID 时会登记新测试设备并打印 ID；设置后走 device_verification。该模式无需 Bob/好友关系，依次断言无 Token 401、错误 Token 401、不存在设备 403、有效握手 101，然后发送 Close；不检查 Close 回包。省略参数则保留原两分钟发送测试，需要 Bob 好友和有效设备。2026-10-20 的检查使用模拟网络与依赖，尚未真实服务器联调，不能作为部署通过的证明。

### 18.2 Frame与JSON编码约定

| 项目 | 当前行为 |
|---|---|
| 业务帧 | FIN=1、opcode=Text(0x1)，payload是UTF-8 JSON对象 |
| 客户端mask | 必须有mask，未mask会作为协议错误处理 |
| 服务端mask | 不使用mask |
| RSV位/压缩 | RSV必须为0，未实现permessage-deflate |
| 单帧payload上限 | 1,048,576字节，包含整份JSON而不只是packet |
| 长度编码 | 支持7/16/64位长度，拒绝非最短编码及非法64位长度 |
| 分片 | 不支持FIN=0数据帧或Continuation，不能把一个JSON拆成多个Frame |
| TCP拆包 | 支持等待不完整Frame；它与WebSocket消息分片不同 |
| Binary | 可解析，但payload变为字节数组，无法通过当前业务对象检查 |
| 非JSON Text、数组、标量、null | 返回invalid_payload |

客户端直接发送应用JSON，不要自行套服务器内部的 `header/payload_format/payload` 包装。ApplicationParse只在服务端添加这些字段。未知type或缺少type不属于上表的“非对象”情况，见18.7。

### 18.3 正式存储：chat.newTextMessage

每次只提交一个目标设备。请求示例中的UUID是假定值，须替换为实际设备和客户端生成的消息编号：

```json
{
  "type": "chat.newTextMessage",
  "authorization": "Bearer ACCESS_TOKEN",
  "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "recipient_device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "protocol_version": "TEST-OPAQUE-v1",
  "packet_base64": "AQID"
}
```

| 字段 | 类型 | 必须 | 规则 |
|---|---|---|---|
| type | string | 是 | 精确为chat.newTextMessage，区分大小写 |
| authorization | string | 是 | Bearer Token，也接受Authorization |
| sender_device_id | string | 是 | 36字符UUID，不可nil；实际归属由数据库验证 |
| message_id | string | 是 | 客户端稳定UUID，不可nil；不是数据库生成的envelope_id |
| recipient_device_id | string | 是 | 36字符UUID，不可nil，不能等于发送设备 |
| protocol_version | string | 是 | 非空、非纯空白、最多128字节；目前不做算法白名单或包内版本比对 |
| packet_base64 | string | 是 | 标准Base64，长度为4的倍数，不允许空白，需正确padding；解码后1～65536字节 |

Base64输入最多87,384字符；解码器还检查实际输出上限和完整消费输入。额外字段忽略。目前没有request_id、conversation_id、seq输入或envelopes批量数组；客户端即使传seq，也不会采用它。

AQID是测试字节01 02 03，不是有效加密包。服务器将Base64解码后原样存储BYTEA，不检查棘轮、公钥或认证标签，也不能证明接收端会解密。packet必须由客户端真实协议实现生成，才能进行实际E2EE通信。

#### 18.3.1 客户端协议 v1 · 表情反应、引用回复和编辑

三种操作都作为一条新消息发送。复用普通消息的发送队列、设备会话、WebSocket、离线同步和 ACK。客户端只需在加密前构造操作，在认证解密后分发操作。服务端照常保存新信封，不修改原信封，也不解析操作。

**第一步：选中原消息，构造明文**

假设 A 发了一条“明天两点见”，它的逻辑 `message_id` 是下面的目标 UUID。B 可以添加表情或引用回复，A 可以编辑自己的原文。以下是三次独立操作，每次只序列化一个对象为 UTF-8 JSON。

```json
{
  "version": 1,
  "type": "message.emoji_reaction",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "content": {"emoji": "👍", "action": "add"}
}
```

```json
{
  "version": 1,
  "type": "message.reply_to_message",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "content": {"text": "好的，明天见！"}
}
```

```json
{
  "version": 1,
  "type": "message.edit",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "content": {"text": "明天下午三点见。"}
}
```

- `version` 固定为整数 1，`type` 区分大小写，`content` 必须是对象。明文版本独立于外层加密协议 `protocol_version`。
- `target_message_id` 必须是同一会话内目标消息的非零 UUID。使用原消息的 `message_id`，不能用某个设备的 `envelope_id`、本地行号或 `seq`。再次编辑仍指向原消息。引用回复本身是新消息，若要对回复加表情，目标填回复的 `message_id`。
- `emoji` 为单个完整表情字符串，保留肤色、组合字符等。撤销时发送新操作，沿用目标和表情，将 `action` 改为 `"remove"`。只接受 `add` 和 `remove`，不要使用切换操作。
- `text` 为非空、非纯空白字符串。回复填自己的新内容，编辑填替换后的完整正文。空字符串不代表删除。引用附件时只引用消息 ID，无需重新上传文件或复制文件密钥。

**第二步：复用普通发送函数**

1. 为这次操作生成新的非零 UUID 作为外层 `message_id`。本机按该 ID 记录待发操作，可先预览，失败时标记或撤销预览。不要覆盖原消息的发送记录。
2. 沿用普通消息的设备列表和密钥准备流程。向 B1、B2 和自己的 A2 同步时，共用这次操作 ID，按目标设备分别认证加密、分别发送。当前设备 A1 本地处理，不给自己发。服务端不会替客户端广播。同步给自己的设备时沿用普通消息的会话归属信息，无法确定原会话时先暂存。
3. 将上面的 UTF-8 字节交给现有消息加密函数，将完整加密包做标准 Base64。下面以 A1 编辑后发给 B1 为例，两个尖括号占位符需替换为实际值。禁止直接 Base64 编码明文，也不要把操作字段放在外层。

```json
{
  "type": "chat.newTextMessage",
  "authorization": "Bearer ACCESS_TOKEN",
  "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "recipient_device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "message_id": "d11c9c76-88ce-4fed-b085-81720a4cbb17",
  "protocol_version": "<SESSION_PROTOCOL_VERSION>",
  "packet_base64": "<BASE64_OF_AUTHENTICATED_PACKET>"
}
```

4. 每个目标保存实际发出的协议版本和密文。按普通消息处理 `newTextMessage.result`，成功仅说明该目标信封已落库。超时重试同一设备时复用相同设备对、操作 ID、版本和原密文，重新加密可能触发 `envelope_conflict`。`duplicate=true` 按成功处理，不再应用一次。下一次编辑或撤销表情需要新 ID。

**第三步：在线和离线走同一个收信函数**

1. 在线取 `Online_Sync.envelope`。启动、重连或补拉时按 18.10 发送 `chat.sync.envelope`，逐条把 `chat.sync.envelope.result.envelopes[]` 交给同一函数。无需按操作类型另行拉取。
2. 校验收件设备，按 `envelope_id` 去重，可靠保存信封和待确认记录。按 18.11 用信封 ID 发 `chat.envelopes.ack`，核对 `acknowledged_ids`。ACK 表示已保存，即使原消息还没到也可确认。按分页已保存的每个发送设备最大 `seq` 更新游标，保留其它游标，`has_more=true` 时继续拉取。不要用在线单条推送跳过未拉取的历史。
3. 复用普通消息的 Base64 解码、设备会话选择和认证解密。已成功解密的重复信封不再推进棘轮。认证失败不能执行操作或当作明文展示。用已验证的发送设备所属账号识别操作者，不能信任正文自报的身份。
4. 在同一会话内按操作者和操作 `message_id` 去重，包括本机预览与同步回来的副本。目标缺失时持久化待处理操作，按目标 ID 在原消息入库后重试。目标冲突、跨会话或权限不符时不修改消息。将应用结果和已处理标记一起保存，避免重启后重复执行。

**第四步：按解密出的 type 更新本地聊天记录**

| type | 客户端处理 | 聊天列表 |
|---|---|---|
| `message.emoji_reaction` | 按目标、操作者账号、表情维护集合。add 加入，remove 仅移除自己的反应。重复添加不累加，移除不存在的项无效果 | 刷新目标气泡，不新增消息或未读 |
| `message.reply_to_message` | 用本次操作 ID 创建普通文本消息，保存目标 ID，展示原文摘要，点击跳转。目标缺失时先显示回复和“原消息暂不可用”，补齐时只刷新引用 | 按回复自己的 `created_at` 排序，沿用普通未读规则 |
| `message.edit` | 仅允许原作者账号修改自己的文本或回复正文，保留引用关系，标记已编辑。不能改作者、附件或反应 | 保留原 ID、原 `created_at` 和位置，不新增气泡或未读 |

**兼容与验收**

- 保留旧文本和附件解码器。新操作使用独立的结构化消息编码分支；若旧文本允许任意 JSON，应在加密前用客户端已有的内容类型标记区分文本和操作。没有标记时无法可靠区分完全相同的 JSON 与用户粘贴的示例，先约定区分方式再启用，不要仅凭出现 `type` 执行。普通文本和附件保持原格式。已识别为操作但版本未知、类型未知或字段错误时，保留原包并显示不支持或忽略，不修改目标。
- 新客户端可操作已有稳定 `message_id` 和可信作者的历史消息。旧客户端可能显示原始 JSON 或无法识别。要求旧端正常展示时，仅在相关设备都支持后启用，否则退回普通文本回复或禁用相应操作。当前接口不协商能力。服务端仍可能对编辑和表情发送普通 APNs 提醒。
- 同一发送设备对同一目标的连续编辑或同一表情变更，按该设备对的 `seq` 防止旧操作覆盖新操作，移除后也保留最后序号。跨设备的 `seq` 不可比较，解密时间也不能用于排序。v1 不保证多端并发编辑的最终顺序一致。
- 联调时让 B1 在线、B2 离线。A 编辑后 B1 应原位更新，B2 上线补拉后得到相同正文。让 B1 回复并添加、撤销表情，再重复拉取同一页，应只有一条回复、无残留反应。模拟先收到编辑再收到原文，验证恢复后仍显示编辑结果。B 尝试编辑 A 的消息必须被忽略。

#### 18.3.2 撤回已发送的消息 · chat.deleteMessage

**接入前先改收信模型。** 在线推送和同步分页都可能包含没有密文的撤回信封。先读 `event_type`，再决定是否要求 `packet_base64`。旧客户端若强制解码所有密文，可能整页同步失败。建议先发布兼容读取的客户端，再开放撤回入口。

**1. 发起撤回**

用户长按自己发出的消息，选“为所有人撤回”。仅在本机隐藏消息时不要调用此接口。原消息至少应有一个已提交的投递记录；先停止该消息其余待发和重试任务。对原消息只发一次请求，不按设备循环。使用当前已认证的 WebSocket，字段平铺在顶层，无 `payload`，不经过聊天加密函数。

```json
{
  "type": "chat.deleteMessage",
  "authorization": "Bearer ACCESS_TOKEN",
  "request_id": "11111111-1111-4111-8111-111111111111",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e"
}
```

- 三个 ID 都是非零 UUID。`device_id` 是当前会话设备，可由同账号另一台有效设备撤回。`request_id` 由客户端生成并随待处理请求持久化。
- `target_message_id` 是聊天气泡原始的逻辑 `message_id`。编辑后仍用原 ID；撤回一条引用回复用回复自身 ID。不要传编辑操作 ID、被引用消息 ID、`envelope_id` 或 `seq`。
- 服务端按原作者账号和目标 ID 匹配所有原信封，不按会话进一步筛选。每条逻辑消息应生成全新 UUID，仅同一条消息的多设备副本和重试共用。当前无撤回时限。无需传收件人、密文或附件列表。

**2. 请求设备处理回执**

```json
{
  "type": "chat.deleteMessage.result",
  "success": true,
  "request_id": "11111111-1111-4111-8111-111111111111",
  "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "duplicate": false
}
```

点击后标记“撤回中”。按 `type`、`request_id` 和目标匹配回执，不能假设下一帧就是结果。成功即在本机执行第 5 步，不等自己的推送，不对结果帧发 ACK。服务端事务已提交，只表示撤回事件已保存，不能据此显示所有设备已清除。

- `duplicate=true` 也算成功。服务端按账号和目标检查已有撤回事件，不重新推送。`request_id` 仅用于关联。断线或超时保留待处理状态，重连后沿用原请求 ID 和目标重试；如果推送已生效，不要恢复正文。
- `success=false` 读取 `error.code`。`message_unavailable` 表示目标不存在或无权撤回，不自动当作成功。`invalid_request` 检查字段，`session_device_mismatch` 检查当前连接绑定的设备。`server_busy` 或 `internal_server_error` 可有限退避重试，不能据此断定数据库一定回滚。
- 早期失败可能缺少请求或目标 ID，鉴权错误也可能是顶层 `type=error`。建议同连接串行撤回。令牌过期按既有流程刷新，无法关联的错误不要修改其他气泡。

**3. 在线接收**

```json
{
  "type": "Online_Sync",
  "success": true,
  "duplicate": false,
  "recipientDeviceId": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "seq": 14,
  "created_at": 1797463030000,
  "envelope": {
    "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeee01",
    "message_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
    "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
    "recipient_device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
    "event_type": "revoke",
    "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
    "seq": 14,
    "created_at": 1797463030000
  }
}
```

Worker 按信封收件设备转发。只向原投递路径追加事件，跨设备撤回时还会通知原发送设备。不会遍历双方所有新设备，也不触发普通 APNs 提醒。请求端也可能收到事件，顺序不保证。取 `Online_Sync.envelope` 进入第 5 步。离线或错过推送由同步补齐。

**4. 离线、重连和分页补拉**

启动、重新上线或需要补齐历史时按 18.10 拉取。首次传 `cursors: []`，之后携带所有已保存的发送设备游标。示例中上次同步到 12，原消息 13 已被删除，直接收到 14 是正常的。

```json
{
  "type": "chat.sync.envelope",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "cursors": [
    {
      "peer_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
      "after_seq": 12
    }
  ]
}
```

```json
{
  "type": "chat.sync.envelope.result",
  "success": true,
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "count": 1,
  "has_more": false,
  "envelopes": [
    {
      "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeee01",
      "message_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
      "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
      "recipient_device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
      "event_type": "revoke",
      "target_message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
      "seq": 14,
      "created_at": 1797463030000
    }
  ]
}
```

逐条把 `envelopes[]` 交给同一收信函数。可靠保存整页及待处理操作后，按各 `sender_device_id` 推进到该页已保存的最大 `seq`，保留其他游标。`has_more=true` 时继续拉取。不要等待缺号，也不要用单条在线推送、发送回执或 ACK 跳过未拉取的历史。

**5. 共用收信与本地处理**

1. 校验收件设备，按 `envelope_id` 去重。缺省、空值或 `message` 走普通密文路径；仅服务器信封层的 `revoke` 进入撤回逻辑。未知类型保留待处理，不执行删除。用户发送的聊天正文即使形似撤回 JSON 也不能触发删除。
2. 撤回信封省略 `packet_base64`、`protocol_version` 和 `attachment_ids`。不解密、不推进棘轮、不生成新气泡或未读。事件的 `message_id` 标识本次撤回，真正要清除的是 `target_message_id`。`sender_device_id` 是投递路径的起点，未必是点击撤回的设备。
3. 结合当前账号、可信发送设备归属和原消息作者定位目标，禁止跨作者误删。如原消息缺失或归属未确定，持久化待匹配墓碑，等原文到达且身份匹配后再抑制展示。不要按陌生 UUID 全局删除。事件没有原消息时间，不能用事件时间伪造原气泡位置。
4. 在本地事务中保存墓碑、已处理标记和待 ACK 项。清除原文、编辑版本、反应、搜索索引和列表预览；保留独立回复，引用摘要改为“原消息已撤回”。已有气泡保留原时间和位置。重复回执、重复推送或迟到的编辑不得恢复正文。完成异步解密准备写入时再次检查墓碑。
5. 落盘后按 18.11 确认**撤回信封自己的 envelope_id**。重复收到也可再次确认。校对 `acknowledged_ids`。若旧原信封已物理删除，其 ID 可能不再返回，确认对应撤回后清理该旧待确认项，不要无限重试。

```json
{
  "type": "chat.envelopes.ack",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "envelope_ids": [
    "eeeeeeee-eeee-4eee-8eee-eeeeeeeeee01"
  ]
}
```

**联调与边界**：A1 发送，B1 在线、B2 离线，A2 发起撤回。验证 A2 通过回执清除，A1、B1 在线更新，B2 补拉后即使没有原文也能保存墓碑并 ACK。重复请求应成功且不再推送。再发送一条普通消息，验证跳过已删除密文后仍可正常解密。服务端只删除目标 ID 的原始信封；独立编辑密文、引用副本和附件文件不会随之物理删除。客户端应按墓碑过滤历史重放，无法保证旧客户端或已导出的副本被清除。

### 18.4 保存权限与序号

服务端从Token获得user_id；客户端sender_device_id只是申请使用的设备，不是可信身份。Repository保存事务检查并锁定：发送设备属于该user_id、双方设备active、双方账号active、不同账号时两方向好友关系均存在。同账号的不同 active 设备可直接通信，不要求好友关系；禁止给当前设备自身投递。sender_device_id 必须等于当前 WebSocket 会话设备。

设备对排序后获得事务级advisory lock，seq按该设备对的MAX(seq)+1分配；A1→B1与B1→A1共享序列。不同设备对各自从1开始。seq是整数顺序，不是时间、不参与解密、也不是所有会话共用的同步水位。

数据库提交后才给发送端成功回复。Bob 离线也能存储，在线投递见 18.13。部署前必须核对seq、外键和索引，见 [prepare-envelope-message-storage.sql](prepare-envelope-message-storage.sql)。message_id不再引用app.message(id)，否则可能发生23503并映射为internal_server_error。本文只改文档，不执行迁移。

### 18.5 成功、重复和冲突

新信封存储成功：

```json
{
  "type": "newTextMessage.result",
  "success": true,
  "duplicate": false,
  "message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee",
  "seq": 1
}
```

重复请求成功：

```json
{
  "type": "newTextMessage.result",
  "success": true,
  "duplicate": true,
  "message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
  "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee",
  "seq": 1
}
```

重试键为(sender_device_id, recipient_device_id, message_id)。已保存的protocol_version及解码后的packet完全相同才判为重复；返回原envelope_id/seq，不插入、不递增。不同内容返回envelope_conflict。message_id给不同目标设备属于不同请求范围。

success只表示持久化完成，不代表对方收到、解密或已读。权限先于重试识别，撤销设备/删除好友后重试仍可能被拒绝；拒绝不代表此前未保存。对同一设备对不要删除最高seq记录，否则MAX+1可能重用序号，历史清理需另设计水位。

### 18.6 失败响应：两种实际结构

公共对象/鉴权错误不含success和message；可能在入队前或 Task 内返回：

```json
{"type":"error","error":{"code":"missing_authorization"}}
```

| code | 触发情况 |
|---|---|
| invalid_payload | payload不是JSON对象 |
| missing_authorization | authorization/Authorization缺失或非字符串 |
| invalid_access_token | 字符串为空、Bearer前缀不符、签名/Token校验失败 |
| access_token_expired | Token过期 |
| accessToken_do_not_match_session | Token 用户不同于连接绑定用户；保留代码中的大小写 |
| device_do_not_match_session | Task 查库发现 Session 设备不存在、非本人或设备/账号不可用 |
| invalid_request | type 缺失或非字符串；有效 Token 检查之后返回 |
| database_unavailable | Task 身份检查数据库连接故障或 SQLSTATE 08 类 |
| retry_later | Task 身份检查遇到 40001 / 40P01；本阶段直接返回，不进行 Service 的事务重试 |
| internal_server_error | Task 身份检查的其他数据库或标准异常 |

请求设备 UUID 缺失/无效返回对应路由的 `.result`、success=false、invalid_request；设备 UUID 有效但不等于 Session 设备时返回 session_device_mismatch，message 为 Request device must match this WebSocket session。同步和 ACK 使用各自的 result 类型，不会返回 newTextMessage.result。公共身份错误不含请求关联 ID；客户端也必须处理 type=error，而不只监听某一路由的 result。

正式消息字段或业务错误：

```json
{
  "type":"newTextMessage.result",
  "success":false,
  "error":{"code":"send_permission_denied","message":"Sender or recipient is not permitted"}
}
```

| code | message/含义 |
|---|---|
| invalid_request | 字段解析时具体说明；Service校验失败时Invalid message fields |
| send_permission_denied | Sender or recipient is not permitted；设备、账号或好友权限不满足 |
| envelope_conflict | Message identifier already exists with different content |
| database_unavailable | Retry later with the same message identifier and packet |
| retry_later | Retry later with the same message identifier and packet；有限事务重试耗尽 |
| server_busy | Service task was not queued；正式消息任务入队失败 |
| internal_server_error | Missing storage result / Unable to save message / Unable to process message / Unable to parse message等安全描述 |

应用消息没有HTTP状态码。失败一般不带message_id/envelope_id/seq，也没有request_id关联字段；并行发送多个请求时不能假定失败可按UUID直接对应。message仅供展示，客户端逻辑应按code判断。失败不必然表示一定没有写入，尤其COMMIT连接故障；超时也不能证明未保存。

连接/数据库临时故障重试保持原message_id、目标、协议版本及packet；不要重新加密后沿用旧编号。Service对40001、40P01和识别到的主键UUID碰撞最多进行3次整事务尝试；其他数据库错误不直接透露SQLSTATE给客户端。envelope_conflict不能靠无脑换UUID绕过去。

### 18.7 测试路由与当前不完备行为

```json
{"type":"chat.newTextMessage_Test","authorization":"Bearer ACCESS_TOKEN","id":"test-1","message":"hello"}
```

```json
{"type":"newTextMessage.result","success":true,"id":"test-1"}
```

测试路由先在 Task 内验证 Session 设备，成功后仅调用printId，不持久化信封、不分配seq，不验证sender_device_id或好友关系。id/message应为字符串；代码直接转换字段，未提供完整格式错误回复，异常可能只有线程池日志而没有应用响应。

未知字符串 type 在 switch 的 UnKnown 分支直接 return，**当前没有 unsupported_type 回复**。type 缺失/非字符串在有效 Token 及 Session 用户匹配检查后返回公共 error / invalid_request。测试路由入队失败同样返回 newTextMessage.result、success=false、server_busy。

### 18.8 Ping、Pong、Close与断线

Pong 超时后的通话探测和退出流程见第 29.16 节。

| opcode | 当前处理 |
|---|---|
| Ping 0x9 | 立即排队同payload的Pong，不进入业务鉴权 |
| Pong 0xA | 清除等待Pong状态并记录活动；目前不核对payload对应关系 |
| Close 0x8 | 排队同payload的Close回复，然后关闭连接 |

控制帧必须FIN=1、payload≤125字节；Close长度为1非法。网络协议错误、无mask、非法RSV、超长或不支持分片会走协议错误关闭路径，不能期待JSON错误报文。

服务端每5秒检查一次心跳。空闲超过30秒且没有等待Pong时发送空payload Ping；发送后等待Pong达到10秒即移除连接。检查粒度会使实际时刻延后。普通消息可以刷新活动时间，但不替代已经等待的Pong确认；客户端应响应真正的WebSocket Ping，不能发送JSON字符串“pong”代替。

回复被投递回原连接Worker，并核对fd和session_id以避免fd重用误投。若连接已关闭，结果可能无法送达；使用稳定消息编号重试，而不是推断未保存。

### 18.9 客户端推荐调用顺序与未实现项

HTTP登录→取得login_ticket→验证/登记设备→保存access_token→确认Alice发送设备有效→fetch_friends获取Bob实际id→friend_devices获取目标设备→按需获取bundle/prekey并在客户端加密→WebSocket升级→发送chat.newTextMessage→处理result或error。Token过期后通过现有HTTP刷新/登录取得新Token，下一条报文使用新Token；没有WebSocket refresh路由。

接收流程：HTTP登录→带Token握手→发送 chat.sync.envelope→持久化保存信封及对应设备游标→发送 chat.envelopes.ack→核对 acknowledged_ids→has_more=true 时携带更新后的全部游标继续同步。未知发送设备不必预先加入 cursors。

已实现在线设备目录和跨Worker推送。尚未实现批量提交信封和已读/解密确认；设备撤销已增加全 Worker 关闭与有界完成确认，见第 19 节。设计文档中的其他示例类型不是当前路由的别名。

当前Worker仍会打印包含authorization的应用报文；日志脱敏不属于本次文档更新。

### 18.10 分页同步信封：chat.sync.envelope

请求：

```json
{
  "type": "chat.sync.envelope",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "cursors": [
    {"peer_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4", "after_seq": 12}
  ]
}
```

| 字段 | 规则 |
|---|---|
| device_id | 当前用户的有效接收设备，非零UUID字符串 |
| cursors | 必填数组，首次同步传[]，最多1000项 |
| peer_device_id | 发送方设备非零UUID，同一请求不能重复，不能等于device_id |
| after_seq | 0到9223372036854775807的JSON整数；不接受字符串、浮点数或负数 |

服务端只返回 recipient_device_id=device_id 且 seq 大于该发送设备 after_seq 的信封。未提供的发送设备默认 after_seq=0，因此可发现第一次发消息的设备；显式0也会拉取该设备全部已存信封。同步验证账号有效、设备active且属于认证用户，不再次要求当前好友关系，避免删除好友后无法同步已接受的消息。

成功响应：

```json
{
  "type": "chat.sync.envelope.result",
  "success": true,
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "count": 1,
  "has_more": false,
  "envelopes": [
    {
      "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee",
      "message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
      "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
      "recipient_device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
      "protocol_version": "TEST-OPAQUE-v1",
      "created_at": 1797463022460,
      "packet_base64": "AQID",
      "seq": 13
    }
  ]
}
```

count等于本页envelopes数量；无消息也是success=true、count=0、envelopes=[]、has_more=false。固定最多100条，并按估算的Base64 JSON大小约512KiB限制页大小，不能指定limit。按sender_device_id、seq、envelope_id排序，不是跨用户时间线。packet_base64为完整协议包的标准Base64，示例AQID仅为测试字节。每条信封返回整数 created_at，单位为 Unix 毫秒，取自数据库信封创建时间。聊天界面可按 created_at、message_id 排序，同步分页仍按 seq 游标处理。文本与附件信封使用同一字段。

has_more=true时，保存本页后，对每个发送设备将游标推进到本页已保存的最大seq，保留其他设备游标，再请求下一页。seq在双向设备对中共享，所以接收序号可以有空洞；不要用自己发送成功的seq推进接收游标。has_more=false表示本次查询没有更多匹配消息，不代表以后没有新消息。

同步不自动设置received_at，也不按received_at筛选；同一组游标可重复返回已确认的信封，客户端以envelope_id去重。客户端应将信封及游标可靠持久化，崩溃后恢复未完成的ACK；ACK成功不会推进服务器同步游标。

#### 客户端开发提示：消息存储与隐私

**建议展示给用户的文案**

> **消息存储与隐私**
>
> 消息采用端到端加密传输。您的设备确认接收后，服务器会在 7 天后逐步清理已送达的加密消息副本。此操作不会删除设备上的聊天记录。
>
> 聊天记录主要保存在您的设备上。卸载应用、更换设备或清除本地数据后，历史消息可能无法恢复。

**展示时机**

- 首次注册成功、首次在新设备登录时，展示一次简短提示。
- 用户清除本地聊天记录前，在确认框中明确说明可能无法恢复，允许取消。
- 在「设置 → 聊天 → 消息存储」中长期展示完整说明。无需在每条消息下重复提示。

**客户端实现**

1. 在线推送和离线拉取都要先可靠保存信封及待确认记录，再发送 `chat.envelopes.ack`。ACK 表示设备已接收，不代表已读、解密成功或附件下载完成。
2. 每台收件设备独立计时。服务器从首次 ACK 写入的 `received_at` 起算，满 7 天后可分批清理普通信封（含文件消息）。重复 ACK 不延长保留期。此任务保留未确认的副本、每对设备最高 `seq` 的信封和撤回事件，不删除附件文件。客户端不要据此定时删除本地记录，也不要承诺第 7 天立即清除所有副本。
3. 按发送设备保存同步游标，按已持久化的同步页推进。允许序号有空缺，不要因缺号重置游标或仅凭在线推送跳过旧页。设备对双向共用 `MAX(seq) + 1`。例如游标已到 100，若服务端清空该设备对的信封并从 1 重新编号，`seq > 100` 就会漏掉新消息。这是保留最高序号信封的原因。
4. 清理后，服务器可能无法再次确认旧信封、识别重复发送或向该设备路由撤回。不要通过重发原消息来补救 ACK 缺失，也不要将撤回成功视为所有设备都已删除本地副本。

### 18.11 批量接收确认：chat.envelopes.ack

客户端持久化保存后发送；确认收到不等于解密成功或已读。

```json
{
  "type": "chat.envelopes.ack",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "envelope_ids": ["eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"]
}
```
```json
{
  "type": "chat.envelopes.ack.result",
  "success": true,
  "device_id": "947b5e0c-4a11-56d9-8eb0-d16f22edfe24",
  "count": 1,
  "acknowledged_ids": ["eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"]
}
```

envelope_ids必填，每次1–100个不重复的非零UUID字符串。事务验证设备属于认证用户、设备active且账号有效，然后只更新发给该设备的信封。received_at使用服务端CURRENT_TIMESTAMP；COALESCE保留首次时间。事务提交后才回复成功，重复确认仍返回匹配ID，不修改decrypted_at。

不存在或属于其他设备的ID不会更新，也不会返回；count可能为0，部分匹配仍success=true。acknowledged_ids顺序不保证与请求一致，客户端按集合核对，不能只看success。数据库故障或结果不确定时用相同ID重试。历史确认不再要求好友关系。

### 18.12 同步与确认错误

```json
{"type":"chat.envelopes.ack.result","success":false,"error":{"code":"ack_permission_denied","message":"Device must belong to the authenticated user and be active"}}
```

同步失败type为chat.sync.envelope.result，确认失败type为chat.envelopes.ack.result；均含success=false及error.code/message。路由前鉴权错误仍使用18.6中的type=error结构。

| code | 适用及含义 |
|---|---|
| invalid_request | 两接口：字段缺失、类型、范围或重复ID不合法 |
| sync_permission_denied | 同步：设备不属于用户、设备非active或账号无效 |
| ack_permission_denied | 确认：同上 |
| database_unavailable | 两接口：数据库连接不可用；稍后重试同一请求 |
| retry_later | 两接口：事务冲突或死锁；重试原游标/确认ID |
| internal_server_error | 两接口：其他存储或处理异常 |
| server_busy | 两接口：任务未能入队 |

两个接口没有request_id，建议同一连接按请求—响应顺序执行同步及确认，避免同时请求时无法关联错误。

### 18.13 在线推送：客户端接收与处理

#### 建立接收连接

客户端先通过HTTP登录取得login_ticket，再验证/登记设备取得access_token和device_id，再连接本地 `ws://localhost:8081/`；公网使用部署的WSS入口，例如 `wss://aittelegramapi.uk/`。握手请求必须带 `Authorization: Bearer ACCESS_TOKEN` 和 `deviceID: 当前设备UUID`。当前代码读取的是deviceID头，不是X-Device-Id；经过代理时需确保该头被转发。 请求头名称按大小写不敏感比较，推荐统一写deviceID；旧device_id头不再作为握手设备头。登录、发送、同步和ACK的JSON字段仍使用device_id或各接口定义的sender_device_id/recipient_device_id，不随请求头改名。

服务器验证Token得到user_id，再验证设备归属、active状态及账号有效性，成功后创建绑定user_id/device_id的Session并登记在线目录。客户端不传user_id作为身份依据。Token错误返回401；设备不存在、非active/账号无效、归属错误分别返回403及device_not_found、device_not_active、device_not_owned。缺失或格式错误的device_id以及数据库异常，目前只由握手异常边界记录并关闭，不能保证有结构化HTTP错误响应。

客户端保持一个持续接收循环；发送、同步和ACK期间也不能停止接收。使用WebSocket库处理Ping/Pong，定时重连不能代替控制帧响应。

#### 实际推送报文

服务器在新信封事务提交成功后主动发送下列Text JSON报文，不要求接收者先发同步请求：

```json
{
  "type": "Online_Sync",
  "success": true,
  "duplicate": false,
  "recipientDeviceId": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "seq": 13,
  "envelope": {
    "message_id": "4ffded1c-d415-4adb-a888-703116dc192e",
    "envelope_id": "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee",
    "sender_device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
    "recipient_device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
    "protocol_version": "TEST-OPAQUE-v1",
    "created_at": 1797463022460,
    "packet_base64": "AQID",
    "seq": 13
  }
}
```

| 字段 | 客户端解释 |
|---|---|
| type | 当前发送值严格为Online_Sync；内部Worker也识别online_sync，但服务器不会主动改成该值 |
| success / duplicate | 新存储信封推送当前固定true / false，不代表已收到、解密或已读 |
| recipientDeviceId | 顶层接收设备ID，与envelope.recipient_device_id一致 |
| seq | 顶层序号，与envelope.seq一致 |
| envelope.envelope_id | 信封唯一ID，客户端本地去重键和ACK标识 |
| envelope.message_id | 发送者重试标识；不要用它代替跨设备信封去重键 |
| envelope.sender_device_id / recipient_device_id | 发送及接收设备；接收设备必须等于当前连接的本地设备 |
| envelope.protocol_version | 客户端选择协议解析方式的版本 |
| envelope.packet_base64 | 标准Base64编码的完整协议字节包；AQID为测试字节，不是可解密示例 |
| envelope.seq | 双向设备对中的顺序号，不是全局序号或棘轮计数 |

推送不包含access_token、私钥、明文、received_at、decrypted_at。数据库提交成功后，发送者另收到newTextMessage.result，接收者收到Online_Sync；两者是不同目标的报文。重复提交同一消息目前只给发送者返回duplicate=true，不再次推送。

#### 接收循环按type分发

| type | 处理 |
|---|---|
| Online_Sync | 读取单个envelope，进入本地收信流程 |
| chat.sync.envelope.result | 成功时逐个处理envelopes，随后处理分页及游标 |
| newTextMessage.result | 更新本机发送状态；不是对方收到的证明 |
| chat.envelopes.ack.result | 按acknowledged_ids清理待确认记录 |
| error | 根据error.code处理Token/公共格式错误 |

在线推送可能穿插在同步或ACK响应之间。不能将“发送请求之后收到的下一条JSON”直接当作该请求响应；必须先按type分发。同步及 ACK 没有 request_id，建议同步和ACK请求各保持清晰的顺序，避免多个同类型请求并发无法关联错误。

#### 保存、去重、解密和确认

1. 验证JSON字段和目标设备，按envelope_id检查本地是否已保存。
2. 先检查 event_type。revoke 直接按 18.3.2 处理，跳过密文解码和解密。普通消息 Base64解码packet_base64得到原始字节。与同步信封使用同一个保存/处理函数，避免两套行为。
3. 在本地事务中可靠保存完整信封及待ACK记录；已存在的信封不重复展示或重复执行棘轮解密，但可再次确认。
4. 根据协议和sender_device_id找到会话，必要时按首次消息协议创建会话；服务器不解析或建立客户端加密会话。协议可能允许解密乱序，必须使用协议库规则。
5. 保存成功后发送ACK，可立即确认单封，也可合并1–100封；无需等待解密成功。仅保存到内存或仅收到网络帧时不要确认。

```json
{
  "type": "chat.envelopes.ack",
  "authorization": "Bearer ACCESS_TOKEN",
  "device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "envelope_ids": ["eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"]
}
```

收到chat.envelopes.ack.result后按集合检查acknowledged_ids，只删除已确认项的本地待ACK记录。失败、超时或断线时保留记录并用相同ID重试；重复确认不会改变首次received_at。解密失败可保留密文并记录错误，received_at不是解密成功证明。

#### 推送不能直接推进同步游标

在线推送和历史同步可能交错，而且并发消息的推送入队顺序不保证与seq一致。比如本地同步游标是12，先收到推送15，数据库中可能还有尚未保存的13、14；直接把after_seq改成15会跳过它们。

建议分别保存“本地已收到信封”和“通过分页同步确认的水位”。在线推送可保存、展示和ACK，但不要仅按推送最大seq推进同步水位。连接建立及重连后仍从原水位执行18.10的同步，去重后按已完成处理的页面推进游标。seq可能有来自自己发送方向的空洞，不能简单要求所有整数连续，也不能用发送回执推进接收水位。

#### 断线、重连与服务端保证

在线目录通过Pool定位目标Worker，发送Task在目标Worker内检查fd、session_id和设备ID后进入输出缓冲。接收者离线、连接正在关闭或任务执行时断线，推送可被丢弃；不会回滚已提交信封，也不会自动设置received_at。即使发送者已拿到成功回执，接收者也可能需要通过同步补取。

客户端启动/重连顺序：取得有效Token→带deviceID请求头握手→立即开启接收循环→从持久化游标分页同步→去重保存→发送/重试ACK。以后有新消息时实时处理推送，并在需要补齐时再次同步。

当前同一设备只有一个目录索引，新连接覆盖旧索引；旧连接不会因此自动被关闭，不保证向同一设备所有连接广播。这是单在线目标策略，不是多连接订阅。连接Token过期目前不主动触发断线，但同步/ACK等请求仍验证Token；通过HTTP刷新并为后续请求提供新Token，重连也使用新Token。撤销现已向所有 Worker 请求关闭同设备连接并有界等待，重复撤销也会重新关闭。main 已完成依赖接线，详见第 19 节的 200/202 与 websocket_closed 语义。

## 19. 撤销设备

### POST /revoke_device

受保护接口，要求 `Authorization: Bearer ACCESS_TOKEN`。用户身份来自 Token，不接受请求体指定 user_id。当前仅撤销本人 active 设备，不删除设备、历史密钥或信封。

请求字段区分大小写：这里保留 `deviceID`，不是 `device_id`；响应沿用设备接口的 `device_id`。

```json
{
  "deviceID": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "password": "YOUR_CURRENT_PASSWORD"
}
```

password 必须是非空字符串，按原值验证，不去除空格；deviceID 必须是标准带连字符的非零 UUID。额外字段忽略。

撤销且服务端关闭已确认返回 200；尚未确认关闭返回 202。Content-Type 为 application/json：

```json
{
  "device_id": "6b73d84c-f23f-4932-8b4c-d320913914e3",
  "status": "revoked",
"already_revoked": false,
  "websocket_closed": true
}
```

已撤销设备再次请求仍需验证密码和归属，返回相同结构、already_revoked=true，不改变首次 revoked_at。超时或提交结果不确定时，可用相同设备 ID 重试。

| HTTP | error.code | 含义 |
| --- | --- | --- |
| 400 | missing_request_body | 请求体为空 |
| 400 | invalid_json | 无效 JSON 或不是对象 |
| 400 | missing_password | 密码缺失、非字符串或空 |
| 400 | missing_deviceID | deviceID 缺失、非字符串或空 |
| 400 | invalid_deviceID | UUID 格式错误或全零 |
| 401 | invalid_access_token / access_token_expired | 由认证中间件拒绝，未进入 Handler；过期分类受现有验证器实现影响 |
| 403 | invalid_password | 密码验证失败 |
| 403 | device_not_owned | 设备不属于当前用户 |
| 404 | user_not_found | 没有对应密码登录记录 |
| 404 | device_not_found | 设备不存在 |
| 409 | device_not_active | pending 等非 active、非 revoked 状态 |
| 503 | database_unavailable | 数据库连接故障，提交结果可能不确定 |
| 503 | retry_later | 事务序列化冲突或死锁，可重试 |
| 500 | revoke_device_failed | 其他数据库或内部错误 |

错误响应使用第 3 节的统一 error 对象。格式检查通过后先验证密码，再判断设备归属和状态。

#### 并发和当前限制

撤销事务锁定设备行并更新 status/revoked_at；预密钥上传和信封写入在事务内锁定设备并检查 active。已先取得锁的写入可以在撤销之前完成；撤销提交后的新操作不能通过状态检查。这不是禁止任意直接 SQL 写入的数据库触发器。

**本接口不是全局 Access Token 黑名单机制。** Refresh Token 已绑定设备，并随设备撤销；已签发 Access Token 不会立即失效。撤销会等待本进程所有 Worker 确认关闭，200 表示服务端关闭已确认，202 表示尚未确认；关闭前已缓冲的数据可能到达；账号级 Bearer 接口仍可能接受旧 Token；新设备登记要求 login_ticket。新握手和有设备状态检查的业务会拒绝已撤销设备。

#### Windows PowerShell 测试

只对测试设备执行，撤销不可通过本接口恢复。以下示例使用域名；直连当前 main 可改为 http://localhost:8081。

```powershell
$baseUrl = "https://aittelegramapi.uk"
$token = Read-Host "Access Token"
$deviceId = Read-Host "Test device UUID to revoke"
$securePassword = Read-Host "Current password" -AsSecureString
$password = [System.Net.NetworkCredential]::new("", $securePassword).Password
$body = @{ deviceID = $deviceId; password = $password } | ConvertTo-Json -Compress
try {
    Invoke-RestMethod -Method Post -Uri "$baseUrl/revoke_device" -Headers @{ Authorization = "Bearer $token" } -ContentType "application/json" -Body $body
    # 重复请求：预期 already_revoked=true。
    Invoke-RestMethod -Method Post -Uri "$baseUrl/revoke_device" -Headers @{ Authorization = "Bearer $token" } -ContentType "application/json" -Body $body
} finally {
    Remove-Variable password, body, token, securePassword -ErrorAction SilentlyContinue
}
```

验收还需覆盖：空请求体、坏 JSON、非法 UUID、错误密码、他人设备、不存在设备、pending 设备、数据库失败，以及撤销与预密钥上传/消息写入的并发。本文示例未对在线服务执行。

### 19.1 关闭完成结果与调用链

首次成功和重复撤销均执行：数据库确认 revoked → Pool 向所有 Worker 投递任务 → 每个 Worker 扫描本人该设备的全部 Session → 停止业务收发 → 发送 Close 帧 → 关闭连接并完成 promise → Pool 汇总结果 → HTTP 响应。

main 已调整构造顺序并传入 Pool 引用。Pool 等待时不持有自己的锁；避免 Worker 清理在线索引时死锁。无匹配连接也视为已关闭。

- HTTP 200：status=revoked，websocket_closed=true；所有 Worker 确认匹配连接已从服务端清除，或本来没有连接。
- HTTP 202：status=revoked，websocket_closed=false；撤销已提交，但关闭因停止、投递失败或等待超时尚未确认。不得继续使用该设备；可以用相同设备 ID 和密码重试，重复撤销也会重新发起关闭。
- Pool 共享等待上限为 8 秒（任务投递之外）。Worker 为慢连接设置 2 秒关闭期限，由现有 5 秒定时器检查；正常事件调度下可能到下一次定时检查才强制关闭，Worker 阻塞时不保证准时。
- Close 采用应用私有码 4001，UTF-8 reason 为 device_revoked。帧先加入输出缓冲，排空后关闭 socket；不是等待客户端登出 ACK 的完整远程注销协议。超时、网络故障或本来已进入其他关闭流程时，原因不保证送达。
- 已有同设备旧连接也会扫描关闭，而非只处理在线索引里最新一条。任务与握手在同一 Worker 串行执行；已在执行的握手会先登记再被扫描，之后的握手依赖已提交的数据库 revoked 检查。
- 关闭期间拒绝新的业务读取、推送和普通业务回复；撤销前已提交业务不回滚，原输出缓冲的数据可能先于 Close 帧送达。
- websocket_closed 仅确认本进程服务端连接清理；不确认 iOS 已收到原因、已退出或已删除凭证。运行多个后端实例时，尚无跨实例通知机制。

关闭未确认示例（202）：

```json
{"device_id":"6b73d84c-f23f-4932-8b4c-d320913914e3","status":"revoked","already_revoked":false,"websocket_closed":false}
```

### 19.2 iOS 必须执行的登出流程

**被撤销的 iOS 设备在确认撤销且 WebSocket 已关闭或本地已终止后，必须 log out，删除本次登录会话的 Access Token 和 Refresh Token，包括内存及 Keychain 等持久化存储。**

- 本机发起撤销：200/202 中 status=revoked 都代表设备已撤销。立即停止发送、刷新、重连和自动登录；200 确认服务端关闭，202 则由客户端有界等待并主动取消本地连接，不能无限等待或继续用旧 Token。
- 接收 Close code=4001、reason=device_revoked：对对应连接的当前登录会话执行本地终止和凭证清理，提示“设备已撤销，请重新登录”。不得让旧连接回调清理后来新登录的会话。
- 收到 `auth.session_revoked`（`password_changed`）或 Close 码 `4002` 时，按第 4.6 节处理改密退出。`4001` 仍表示设备撤销。
- A 撤销 B：HTTP 响应只给 A；不得清理 A 的凭证。B 通过自己的关闭通知处理；A 只能显示服务器连接清理结果，不能声称 B 已清除凭证。
- Close 原因丢失时，普通断线不能视为撤销。需要通过明确的设备身份拒绝恢复判断；当前握手 device_not_active 同时覆盖多种无效状态，且未验证 iOS 能否读取失败握手 JSON。专用状态查询仍未实现。
- 停止接收任务并释放本地 WebSocket；删除两种 Token 和请求头缓存；取消刷新/重连任务；用会话代次阻止在途刷新重新写入 Token；然后显示登录页。凭证删除失败应记录、重试，且不得恢复使用。
- 可以在确认撤销时提前清理 Token。不要自动删除聊天历史或加密私钥；这是独立的数据保留策略。
- B 离线/未运行时不能立即执行本地删除。客户端本地清理不等于服务端 JWT 或 Refresh Token 撤销，后者仍未实现设备绑定。

验收：两条同设备连接都关闭、重复撤销、设备本来离线、慢客户端强制关闭/202、安全的 fd 复用、HTTP 与断线顺序不同、普通网络故障不误退出、A 撤销 B 不影响 A、迟到刷新不能恢复凭证。构建和真实双端验收仍待执行。

## 20. 同账号设备的加密会话与收发

1. A1 调用 POST /user_devices，传 {}，获取本人 active 设备并排除 A1 自身。
2. 针对 A2 获取 bundle，仅在需要建立新会话时领取预密钥。iOS 验证公钥资料并在本地建立 A1↔A2 的加密会话。这不是再与 A2 建立 WebSocket：每台设备仍用自己的 deviceID 连接后端。
3. A1 为 A2 单独加密，用 chat.newTextMessage 投递，sender_device_id=A1、recipient_device_id=A2。服务端不会重加密或自动广播。给 Bob 发送并同步给自己的 A2，需要分别生成目标设备密文。原有幂等键和设备对 seq 规则不变。
4. 在线仍通过 Online_Sync 按目标设备推送。离线 chat.sync.envelope 和 chat.envelopes.ack 仍仅操作当前收件设备的信封，同账号发来的信封自动包含其中；不是按 user_id 拉取所有设备的信封。
5. 发送的 sender_device_id、拉取和 ACK 的 device_id 必须与当前 WebSocket 会话设备相同。不匹配返回对应 result 类型、success=false、error.code=session_device_mismatch；缺失/格式错误返回 invalid_request。A1 不能冒用 A2 的身份拉取或确认。
6. iOS 可用 is_own_device 区分自身同步与好友消息，但仍需正常验证密钥并解密，避免将同步消息循环转发。本功能不自动迁移旧聊天历史；pending/revoked 设备不开放收发。

部分 HTTP 接口已实测，详情见下节；真实双设备 WebSocket、消息投递与密码学验收仍待执行。隔离测试及完整验收清单见 [测试说明](../tests/message_storage_isolated/README.md)。

### 20.1 设备接口实测记录（2026-10-16）

依据：用户提供的 Windows PowerShell 运行输出，服务地址为 `http://localhost:8082`，Alice 登录成功，使用 [user_devices_test.ps1](../tests/user_devices_test.ps1)。结果：**PASS=87、FAIL=0、SKIP=3**。87 是断言数量，不是 HTTP 请求数；本记录不代表代理重新运行了测试，也不证明隔离 C++ 测试或完整构建已通过。

已验证：

- 默认本人查询、显式 target_user_id 查询、旧 /friend_devices + friend_id 查询、两个相同目标字段查询均返回 200。
- 四种查询各返回 4 台设备；返回设备的用户归属、active 状态、UUID 唯一性、顶层及逐项 is_own_device=true、公钥 hex 格式和非空协议名称均通过断言。
- 冲突目标字段返回 400 conflicting_target_user_id。
- 非法 UUID、全零 UUID、数字类型目标返回 400 invalid_target_user_id。
- 随机未知目标返回 403 not_friends；旧路由缺失目标返回 400 invalid_friend_id；缺失 Token 返回 401。

| 跳过项 | 原因及下一步 |
|---|---|
| 好友设备列表 | 未传 FriendUserId；提供实际已建立好友关系的用户 UUID 后验证 is_own_device=false |
| 本人设备 bundle | 脚本选中的第一台设备返回 key_bundle_unavailable；需准备当前且未过期的 bundle。不能据此认定其他设备都无 bundle，也不能确定具体是哪项查询条件未满足 |
| WebSocket 会话绑定 | 未传 SessionDeviceId；提供 Alice 的实际 active 设备 UUID，验证发送、拉取、ACK 的身份冒用被拒绝 |

复测（在 Windows PowerShell 中执行文件，不要把 param/try/catch/finally 分段粘贴）：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "D:\projects\cpp_backend_server\tests\user_devices_test.ps1" -BaseUrl "http://localhost:8082"
```

追加好友与会话隔离测试：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File "D:\projects\cpp_backend_server\tests\user_devices_test.ps1" `
  -BaseUrl "http://localhost:8082" `
  -FriendUserId "0776df58-9cbe-4f81-b613-4439f6c3b566" `
  -SessionDeviceId "替换为Alice的active设备UUID"
```

前提是该 Bob UUID 在当前数据库中存在且与 Alice 已是好友。密码通过交互输入，不写入文档或输出 Token。

验证边界：返回项均为 active 不等于已用 pending/revoked 测试数据验证过滤。密钥真实性、一次性预密钥领取、成功投递、Online_Sync、离线拉取、ACK 持久化、重复投递及撤销竞争仍需独立验收。脚本本身不会注册/撤销设备、消耗预密钥或写入消息，不验证完整端到端加密。

## 21. login_ticket完整流程、设备验证及重试

### 21.1 三类凭据与顺序

| 凭据 | 来源 | 用途 | 生命周期 |
|---|---|---|---|
| login_ticket | POST /login_by_email | 完成一次已有设备验证或新设备登记 | 5分钟，一次性 |
| access_token | POST /device_verification或/register_device；之后可刷新 | 普通受保护HTTP接口、WebSocket握手及业务报文 | 当前15分钟 |
| refresh_token | 设备登录完成 | GET /refresh_token换取Access Token | 当前7天，绑定设备；刷新不延期 |

新账号：POST /register_by_email→POST /login_by_email→POST /register_device→保存Token及device_id。已有设备：POST /login_by_email→POST /device_verification→保存新Token。ticket只放两个完成接口的JSON请求体，不放URL，也不作为普通Bearer Token。只有user_id或device_id不是身份凭据。

### 21.2 POST `/device_verification`

公开路由，内部强制ticket认证；旧GET方式不再注册。请求：

```json
{
  "login_ticket": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4"
}
```

ticket示例为格式占位，不能直接使用。device_id必须为标准36字符非零UUID字符串；缺失、非字符串、格式不合法、nil都返回400 invalid_device_id。服务器从ticket取user_id，忽略body.user_id，验证设备归属、状态及账号。成功200返回：

```json
{
  "id": "7a29cba5-cfd4-41c2-b805-2f9782d5dffc",
  "device_id": "f7ab7d41-9955-4a73-922d-7b7a80ebdac4",
  "device_status": "active",
  "access_token": "ACCESS_TOKEN",
  "refresh_token": "REFRESH_TOKEN"
}
```

新设备登记返回同结构但HTTP201。两个接口不再需要额外GenerateTokenPairs调用，也不接收账号密码。

### 21.3 完成接口错误

```json
{"error":{"code":"invalid_login_ticket","message":"Login ticket is invalid, expired or already used"}}
```

| HTTP | code | 适用/处理 |
|---|---|---|
| 400 | missing_request_body / invalid_json | 两完成接口，修正请求 |
| 401 | invalid_login_ticket | 两接口，缺失/格式/未知/过期/重放统一；过期或已用时重新密码登录 |
| 403 | account_disabled | ticket关联账号不可用 |
| 400 | invalid_device_id | 设备验证的UUID错误 |
| 404 | device_not_found | 设备验证：设备不存在，可在ticket仍有效时选择登记新设备 |
| 403 | device_not_owned | 设备验证：不属于该ticket用户，不能靠改body.user_id绕过 |
| 403 | device_not_active | 设备验证：非active；不自动恢复撤销设备 |
| 503 | database_unavailable | 设备验证：连接类/08开头SQLSTATE；登记：Connection类；结果可能不确定 |
| 503 | retry_later | 仅设备验证：40001/40P01，可重试原ticket |
| 500 | verification_device_failed | 设备验证其他异常 |
| 500 | register_device_failed | 登记其他异常；保留13节字段400规则 |

不同接口Handler错误映射不完全相同，客户端读取HTTP和code，不依赖message逐字匹配；多个字段错误时只返回先检测到的一个。

### 21.4 原子性、并发和响应丢失

ticket为256位随机数，数据库保存带login-ticket-v1用途前缀的BLAKE2b哈希，原文只返回客户端。LoginTicketRepository在事务中锁ticket行FOR UPDATE，从记录取可信用户，锁账号/设备并检查active，在取得锁后用clock_timestamp复查过期，标记消费，再写设备/bundle（仅登记）和绑定设备的Refresh Token。RefreshTokenRepository::insertRefreshToken接收同一个DatabaseConnection，不重新借连接、不提交。数据库失败回滚整组写入。

校验失败一般不消费ticket；格式不合法的HTTP请求也不会触发消费。并发提交同一ticket至多一次成功；过期即使未清理也不能使用。成功只表示事务已提交，不代表客户端已保存Token。

提交成功后响应丢失，再用同ticket返回401；连接类错误可能无法判断是否已提交。客户端重新验证密码取得新ticket。已有设备继续验证同一个device_id；新设备因UUID由服务器生成，丢失登记响应不具有恢复或幂等重放接口，新ticket再次登记可能产生另一个设备，禁止盲目无限重试。Access Token签名在提交后生成，签名失败同样需要重新登录。不要把捕获到500/超时视为事务一定未提交。

### 21.5 iOS接入顺序

1. 登录成功只保留短期ticket，不能此时连接WebSocket或上传预密钥。
2. 本机有device_id时POST验证；没有时本地生成并保存真实私钥、公钥资料，POST登记。
3. 成功后可靠保存正式Token和device_id；普通接口用access_token，刷新用refresh_token。
4. WebSocket使用Authorization和deviceID握手头，业务JSON仍按18节带设备字段及有效Token；ticket不参与后续消息。
5. 设备撤销会撤销其Refresh Token并关闭连接；已签发JWT不是立即全局失效，不能把签名验证成功当作设备仍有效。

当前登记仍只验证密钥编码/长度，不证明签名密码学有效；测试随机占位公钥不适合真实加密。ticket不是邮件验证码或设备私钥所有权证明；它证明持有人刚通过密码检查。生产使用TLS，不记录凭据原文。

[部署与登录500排查](#22-部署迁移授权和登录500排查)

## 22. 部署迁移、授权和登录500排查

### 22.1 数据库前置条件

后端实际使用的每个数据库都必须应用 [002_login_tickets.sql](../database/migrations/002_login_tickets.sql)。已有users、user_devices、device_key_bundles和refresh_tokens为前置表。迁移增加/保证：

| 对象 | 规则 |
|---|---|
| app.login_tickets.ticket_hash | TEXT主键，只允许64个小写hex字符；保存哈希而非ticket原文 |
| user_id | UUID非空，引用app.users(id) |
| created_at / expires_at | TIMESTAMPTZ非空，expires_at晚于created_at |
| consumed_at | TIMESTAMPTZ可空，非空表示已消费 |
| login_tickets_expiry_idx | 按expires_at的维护索引 |
| refresh_tokens.device_id | UUID非空，与user_id构成外键指向同一user_devices记录 |
| refresh_tokens_validate_device | 插入/修改归属时检查设备active；后续状态变化仍靠刷新时检查和撤销事务处理 |

迁移是事务性的，不自动删除凭据；存在device_id为空的历史Refresh记录时会失败并回滚。只将旧记录标记revoked不能通过NOT NULL检查；必须由管理员明确清理或根据可信设备归属迁移，不能随机生成UUID回填。

### 22.2 Ubuntu/WSL使用超级用户执行

psql是客户端命令，默认数据库超级用户通常为postgres，不是psql。以下示例连接backend_dev，实际必须与后端DATABASE_URL数据库一致，DEV/TEST/PROD分别执行：

```bash
cd /mnt/d/projects/cpp_backend_server
sudo -u postgres psql -d backend_dev -v ON_ERROR_STOP=1 < database/migrations/002_login_tickets.sql
```

不加-h时使用本地Unix socket；认证策略仍以该实例pg_hba.conf为准。若实际库不是backend_dev，替换后再执行。给运行角色授权，例如后端确实使用back_dev_app时：

```bash
sudo -u postgres psql -d backend_dev -v ON_ERROR_STOP=1 -c 'GRANT USAGE ON SCHEMA app TO back_dev_app; GRANT SELECT, INSERT, UPDATE ON app.login_tickets TO back_dev_app;'
```

如果运行角色是backend_manager或其他角色，请替换授权对象，不要仅给DBeaver管理员授权。既有设备、密钥及refresh_tokens权限仍需保留。没有新增环境变量，仍使用DATABASE_URL、JWT_SECRET。先迁移/授权，再构建部署新二进制并更新客户端；本地示例为8081，部署服务端口以实际配置为准。详细测试命令见 [部署说明](login-ticket-deployment.md)。

### 22.3 区分请求错误与内部失败

| 现象 | 意义/下一步 |
|---|---|
| PowerShell无效URI/未能解析主机名 | 请求尚未发出；baseUrl应是纯http://localhost:8081字符串 |
| 404 route_not_found | HTTP方法或路径错误，或请求到其他/旧二进制 |
| 注册409后登录401 invalid_credentials | 注册冲突不能证明此邮箱属于预期账号，核对账号密码 |
| 登录500、顶层code=internal_error | 已进入登录Handler；检查ticket表、权限、当前数据库和其他内部异常，尚未进入/register_device |
| 设备完成401 invalid_login_ticket | 可能格式不符、过期或已用；重新登录拿ticket，不能靠换user_id解决 |
| 设备完成500/超时 | 结果可能不确定，按21.4处理，不能直接假定可无限重放 |

以与后端相同的数据库/运行角色执行只读检查：

```sql
SELECT current_database(), current_user;
SELECT to_regclass('app.login_tickets') AS ticket_table;
SELECT
    has_table_privilege(current_user, to_regclass('app.login_tickets'), 'SELECT') AS can_select,
    has_table_privilege(current_user, to_regclass('app.login_tickets'), 'INSERT') AS can_insert,
    has_table_privilege(current_user, to_regclass('app.login_tickets'), 'UPDATE') AS can_update;
```

ticket_table为NULL表示此连接看不到该表；权限为false需要授权。以postgres运行时得到的true不能证明应用角色也有权限。常见SQLSTATE：42P01表不存在；42501权限不足（包括FOR SHARE相关权限）；42703字段不存在。不能只凭客户端internal_error确定具体哪一种。

```bash
sudo journalctl -u cpp-backend-test.service -n 80 --no-pager
```

登录Handler目前将异常转换为code但没有打印具体SQLSTATE，因此日志可能没有细节。诊断日志应只补错误码/阶段，不能输出密码、ticket、Token或带凭据的DATABASE_URL。文档不会把客户端500当作已确认的数据库故障。

### 22.4 验证与维护范围

仓库有login_ticket_isolated_test，覆盖模拟依赖下的过期、并发一次消费及回滚；tests/login_ticket_http_test.py可对已迁移的测试服务器执行真实HTTP验收。未配置测试URL和账号时该脚本跳过，不代表真实数据库测试成功。本次只核对源码和文档，没有执行目标数据库迁移、授权或部署。

清理任务尚未自动调度。维护角色可按审计保留策略删除过期ticket；未清理不会让过期ticket恢复有效。API不会返回数据库ticket_hash，也没有ticket查询/续期/重放取回Token接口。

## 23. 上传或替换当前头像

`POST /upload_avatar` 需要 `Authorization: Bearer <access_token>`。使用 `/login_by_email` 取得 `login_ticket` 后，通过 `/device_verification` 或 `/register_device` 完成登录并取得 Access Token。

| 请求项 | 要求 |
| --- | --- |
| `Content-Type` | `image/jpeg` |
| 正文 | 原始 JPEG 二进制，宽高都必须是 `512` 像素，大小为 `1` 至 `262144` 字节 |
| `Content-Length` | JPEG 正文的实际字节数。`curl.exe --data-binary` 会自动设置 |
| `Content-Encoding` | 可省略，也可使用 `identity` |

客户端先裁剪、缩放并编码成 JPEG，然后直接发送文件字节。后端用 TurboJPEG 检查实际格式、尺寸和解码完整性，通过后同步保存原始 JPEG。账号归属取自已认证身份。文件写完并发布、数据库绑定提交成功后才返回 `200 OK`。每次替换生成新头像 ID，并撤销上一张头像。

在 Windows PowerShell 中，使用同一窗口里完成设备登录后取得的 `$accessToken` 执行上传。将 `$avatarPath` 改为本地测试图的完整路径。

```powershell
$baseUrl = 'http://127.0.0.1:8081'
$avatarPath = 'C:\path\to\avatar-512.jpg'
curl.exe -i --request POST "$baseUrl/upload_avatar" `
    --header "Authorization: Bearer $accessToken" `
    --header 'Content-Type: image/jpeg' `
    --data-binary "@$avatarPath"
```

成功响应使用 `application/json`。

```json
{"avatar":{"id":"a7c2d8e1-4f56-47b9-8a31-2d6e390bc123","size_bytes":18675}}
```

| HTTP 状态 | `error.code` | 条件 |
| --- | --- | --- |
| 400 | `invalid_http_request` | 请求头或消息长度无效，包含重复关键请求头或 `Transfer-Encoding` |
| 400 | `missing_request_body` | 正文为空 |
| 400 | `invalid_avatar_jpeg` | JPEG 头或图像解码失败 |
| 401 | `invalid_access_token` / `access_token_expired` | 缺少、无效或过期的 Access Token |
| 403 | `avatar_user_unavailable` | 账号不存在或未启用 |
| 413 | `avatar_too_large` | 正文超过 256 KiB |
| 415 | `unsupported_avatar_content_type` | 缺少 `image/jpeg` 媒体类型或类型不符 |
| 415 | `unsupported_avatar_content_encoding` | 使用了非 `identity` 的 HTTP 内容编码 |
| 422 | `invalid_avatar_dimensions` | JPEG 宽或高不等于 512 |
| 500 | `avatar_storage_failed` | 文件写入、同步或发布失败 |
| 500 | `avatar_save_failed` | 数据库保存失败 |
| 503 | `avatar_decoder_unavailable` | JPEG 解码器初始化失败 |
| 503 | `database_unavailable` | 数据库连接异常，保存结果可能需要核对 |

### 23.1 test 环境核对

部署前确认数据库已有 `app.avatars` 和 `app.user_avatars`，后端数据库角色有对应权限。test 运行单位是 `cpp-backend-test.service`，已配置从 `/etc/cpp-backend-test-storage.env` 读取 `FILE_STORAGE_ROOT=/home/developer/.local/share/cpp-backend-test/files`。存储根目录须已存在，服务账号须能进入该路径并写入头像的临时目录与正式目录。JPEG 发布到根目录下的 `objects/avatars/<UUID前两位>/<接下来两位>/<UUID>.jpg`。

替换构建产物后重启 `cpp-backend-test.service`。可用 `cmp` 比较本次构建产物与该服务 `MainPID` 的 `/proc/<PID>/exe`。访问 `/` 返回 `404 route_not_found` 仅验证 HTTP 服务可达。头像上传需另外通过以上带认证的请求验证。

```bash
sudo journalctl -u cpp-backend-test.service -n 50 --no-pager
```

出现 `avatar_storage_failed` 时检查服务日志中的 `code` 和 `reason`。

## 24. 下载头像

`POST /get_avatar` 需要 `Authorization: Bearer <access_token>`。发送 `Content-Type: application/json`，正文包含字符串类型的 `avatar_id`。这个 UUID 可取自好友列表的 `avatar_id`，或本人上传成功响应中的 `avatar.id`。

```json
{"avatar_id":"a7c2d8e1-4f56-47b9-8a31-2d6e390bc123"}
```

后端从 Token 取得请求者身份。头像必须是启用账号当前绑定且未撤销的有效头像，请求者必须是头像所属用户或其当前好友。头像不存在、已替换、已撤销或无权查看时统一返回 `404 avatar_not_found`。

成功时返回 `200 OK`，`Content-Type` 为 `image/jpeg`，`Content-Length` 为响应的字节数。响应体是原始 JPEG 字节，可直接解码成图片。错误响应使用 JSON。

在已完成登录的 Windows PowerShell 会话中，将 `$avatarId` 换成实际返回的头像 UUID。

```powershell
$baseUrl = 'http://localhost:8082'
$avatarId = 'a7c2d8e1-4f56-47b9-8a31-2d6e390bc123'
$body = @{ avatar_id = $avatarId } | ConvertTo-Json -Compress
Invoke-WebRequest -UseBasicParsing -Method Post -Uri "$baseUrl/get_avatar" `
    -Headers @{ Authorization = "Bearer $accessToken" } `
    -ContentType 'application/json' -Body $body `
    -OutFile (Join-Path $env:TEMP 'downloaded-avatar.jpg')
```

| HTTP | code | 条件 |
| --- | --- | --- |
| 400 | `missing_request_body` | 请求体为空 |
| 400 | `invalid_json` | 请求体无法解析为 JSON 对象 |
| 400 | `invalid_avatar_id` | 缺少 `avatar_id`、类型错误或 UUID 格式无效 |
| 401 | `invalid_access_token` / `access_token_expired` | 认证失败或 Token 过期 |
| 404 | `avatar_not_found` | 头像不可用或当前用户无权访问 |
| 500 | `avatar_fetch_failed` | 数据库查询失败 |
| 500 | `avatar_read_failed` | 文件无法打开、读取失败或文件为空 |
| 503 | `database_unavailable` | 数据库连接错误 |

## 25. WebSocket 上传头像与好友同步

### 25.1 上传

建立已绑定活动设备的 WebSocket 后，发送一条 JSON 文本消息。服务端会校验消息中的 Bearer Token、连接的用户和设备，以及请求里的 `device_id`。

```json
{
  "type": "user.upload_avatar",
  "authorization": "Bearer <access_token>",
  "device_id": "<当前 WebSocket 设备 UUID>",
  "jpeg_base64": "<标准 Base64 编码的 JPEG>"
}
```

`jpeg_base64` 使用标准 Base64，按需带 `=` 填充。直接发送编码后的字符串，省略 `data:image/jpeg;base64,` 前缀和换行。解码后必须是完整的 512×512 JPEG，最大 256 KiB。WebSocket 和 [HTTP 上传](#23-上传或替换当前头像)共用校验、保存和头像替换逻辑。

```json
{
  "type": "user.upload_avatar.result",
  "success": true,
  "avatar": {
    "id": "a7c2d8e1-4f56-47b9-8a31-2d6e390bc123",
    "size_bytes": 18675
  }
}
```

上传失败时，同一结果类型返回 `success: false` 和 `error.code`。Base64 格式错误用 `invalid_avatar_base64`，超限用 `avatar_too_large`，设备 UUID 缺失或无效用 `invalid_request`，设备与连接不一致用 `session_device_mismatch`，任务入队失败用 `server_busy`。图片校验和存储错误码见第 23 节。公共认证或连接绑定校验失败时，客户端也要处理 `type: "error"`。

### 25.2 在线推送与重连补齐

Alice 通过 HTTP 或 WebSocket 更换头像后，服务端在数据库提交成功后，向当前好友已建立 WebSocket 的设备投递变更事件。

```json
{
  "type": "user.avatar_changed",
  "user_id": "<Alice 的用户 UUID>",
  "avatar_id": "a7c2d8e1-4f56-47b9-8a31-2d6e390bc123"
}
```

事件仅携带 ID。在线客户端将事件作为资料变更信号，可合并短时间内的多条事件，再通过好友列表确认当前 ID，避免并发换头像时被晚到的旧事件覆盖。事件尽力投递，离线时通过以下同步流程补齐。

**B 的 WebSocket 每次断线重连成功后，iOS 必须拉取 `GET /fetch_friends`，按好友 `id` 比较服务端和本地的 `avatar_id`。**

| 比较结果 | iOS 行为 |
| --- | --- |
| ID 相同 | 复用该 ID 对应的缓存。图片未缓存且需要显示时按需下载。 |
| ID 变为另一个 UUID | 更新期望 ID。先查新 ID 的缓存，未命中且需要显示时调用 `POST /get_avatar`。旧图保留到新图解码完成，再局部替换。 |
| 服务端返回 `null` | 清除该好友的当前头像关联，并显示默认头像。 |

缓存按 `avatar_id` 索引，界面按好友 `id` 绑定。异步下载完成后，确认该好友的期望 ID 仍等于请求的 ID，再更新界面。如果头像下载返回 `404 avatar_not_found`，同步好友列表并以最新 ID 为准。

## 26. WebSocket 申请聊天附件上传许可

使用已绑定活动设备的 WebSocket 发送 JSON 文本消息。账号和设备取自已认证的会话。

```json
{
  "type": "file.upload.request",
  "authorization": "Bearer <access_token>",
  "request_id": "4ae3f215-7c68-49b9-9e1f-c19f9446a107",
  "size_bytes": 182430
}
```

- `file.upload.permission` 是兼容请求名。两种请求都返回 `file.upload.request.result`。
- `request_id` 是客户端生成的非零 UUID，同一设备重试同一申请时复用。
- `size_bytes` 是密文字节数，必须是正整数且在 PostgreSQL `BIGINT` 范围内。
- `sha256_hex` 可省略。提供时必须是密文 SHA-256 的 64 个十六进制字符。

### 26.1 首次成功与重试

```json
{
  "type": "file.upload.request.result",
  "request_id": "4ae3f215-7c68-49b9-9e1f-c19f9446a107",
  "success": true,
  "attachment_id": "09ecaabc-31b3-4167-b65c-d3747e268200",
  "upload_id": "712f090e-025a-488c-a0d7-813716afc4aa",
  "upload_state": "authorized",
  "expires_at": "2026-11-11T22:10:00.000000Z",
  "upload_url": "/upload_file",
  "upload_token": "<短期凭据原文>",
  "credential_version": 1,
  "method": "PUT",
  "required_headers": {"Content-Type": "application/octet-stream"}
}
```

服务端在一个事务内创建附件和上传任务，首次许可有效期为 10 分钟，数据库保存上传凭据的哈希。相同设备以相同 `request_id`、大小和摘要重试时，返回已有的附件 ID、任务 ID、状态和截止时间。重试响应省略上传凭据及上传地址，任务仍为 `authorized` 且未过期时带 `requires_renew: true`。同一个请求 ID 换了大小或摘要会返回冲突。

`requires_renew` 表示原任务符合续签条件。续签、状态查询、取消和文件发布仍见[附件协议草案](file-storage/attachment-protocol.md)。

### 26.2 错误响应

申请失败返回 `file.upload.request.result`、`success: false` 和 `error: {code, message}`。如果已解析出有效的 `request_id`，会把它带回。公共 Token 和会话检查还可能返回 `type: "error"`，客户端也需要处理。

| `error.code` | 条件 |
| --- | --- |
| `invalid_request` | 请求 ID、大小或摘要无效 |
| `upload_permission_denied` | 事务内校验发现账号或设备无效，或设备归属不符 |
| `upload_request_conflict` | 同一设备以同一个请求 ID 提交了不同的大小或摘要 |
| `server_busy` | 业务任务未能入队 |
| `database_unavailable` / `retry_later` | 数据库连接故障或可重试的事务冲突，使用原请求 ID 重试 |
| `upload_permission_failed` / `internal_server_error` | 创建许可时遇到其他数据库错误或意外异常 |

### 26.3 HTTP 上传入口与许可校验

客户端从 HTTPS API 基址解析许可响应中的 `upload_url`。当前返回相对路径 `/upload_file`，使用 `PUT` 请求，携带以下请求头。

| 请求头 | 值 |
| --- | --- |
| `Authorization` | `Bearer <access_token>` |
| `X-Upload-ID` | 许可响应中的非零 UUID `upload_id` |
| `X-Upload-Token` | 许可响应中的 64 字符十六进制 `upload_token`，原样发送 |
| `Content-Type` | `application/octet-stream` |
| `Content-Length` | 密文长度，与申请许可时的 `size_bytes` 一致 |

正文采用原始密文字节。上传解析器要求明确的 `Content-Length`，并拒绝 `Transfer-Encoding`、`Expect` 和重复请求头。Reactor 从 Access Token 取得账号身份，后台校验任务归属、凭据哈希、有效期、任务与附件状态、账号与绑定设备状态，以及声明长度。

| HTTP | `error.code` 示例 | 条件 |
| --- | --- | --- |
| 400 | `missing_upload_id` / `invalid_upload_id` / `missing_upload_token` / `invalid_upload_token_format` / `upload_content_length_mismatch` | 缺少凭据、格式不符或长度与许可不符 |
| 401 | `invalid_access_token` / `access_token_expired` | Access Token 无效或过期 |
| 403 | `upload_permission_denied` | 许可不可用或身份、凭据不匹配 |
| 405 | `upload_method_not_allowed` | 请求方法为 `PUT` 以外的方法 |
| 411 / 415 | `missing_upload_content_length` / `invalid_upload_content_type` | 缺少长度或媒体类型不匹配 |
| 500 / 503 | `upload_verification_failed` / `upload_verification_unavailable` | 校验抛出异常或任务无法入队 |

数据库提交后返回 HTTP `200 OK`。响应中的状态表示附件已发布，可以提交引用它的聊天信封。摘要不匹配返回 `400 upload_digest_mismatch`，正文未收齐时按 EOF 或超时分别返回 `400 incomplete_upload_body` 或 `408 upload_body_timeout`。文件发布或完成事务失败返回 `500 upload_finalization_failed`。

```json
{
  "success": true,
  "code": "upload_completed",
  "upload_id": "712f090e-025a-488c-a0d7-813816afc4aa",
  "attachment_id": "09ecaabc-31b3-4167-b65c-d3747e268200",
  "size_bytes": 182430,
  "upload_state": "completed",
  "attachment_state": "ready"
}
```

### 26.4 Nginx 转发与连通性检查

后端进程启动时在 `127.0.0.1:8084` 开启上传监听。在现有 HTTPS `server` 块中添加下面的精确路径匹配，和 `location /` 同级。`20m` 为示例代理上限。

```nginx
location = /upload_file {
    client_max_body_size 20m;
    proxy_pass http://127.0.0.1:8084;
    proxy_http_version 1.1;
    proxy_request_buffering off;
    proxy_set_header Host $host;
    proxy_set_header Connection close;
}
```

```bash
sudo nginx -t && sudo systemctl reload nginx
sudo ss -ltnp 'sport = :8084'
curl --noproxy '*' -i --max-time 5 http://127.0.0.1:8084/upload_file
curl -i --max-time 5 https://aittelegramapi.uk/upload_file
```

两条 GET 探测都返回 `405 upload_method_not_allowed` 时，说明直连和反向代理都已到达上传 Reactor。

### 26.5 iOS 发送附件

1. **生成密文文件。** 客户端使用附件协议的文件密钥和认证加密，将图片或文件写成可重读的本地密文文件。用密文长度填写 `size_bytes`，可选的 `sha256_hex` 也对同一份密文计算。保留密文和此次申请的 `request_id`，供后续查询或重试。
2. **申请许可。** 在当前活跃设备的 WebSocket 发送 `file.upload.request`，按 `request_id` 匹配结果。首次成功后保存 `upload_id`、`attachment_id`、`upload_token` 和 `expires_at`。上传凭据只用于这笔上传，避免写入日志。
3. **上传密文。** 将 `upload_url` 相对 HTTPS 基址解析为 URL。可用 `URLSession.uploadTask(with:fromFile:)` 直接上传本地密文文件。设置 `PUT` 和第 26.3 节的请求头，正文长度以密文文件为准。上传进度只表示客户端发送进度。
4. **确认后端发布。** 收到 HTTP `200` 后，检查 `code == "upload_completed"`、`upload_state == "completed"` 和 `attachment_state == "ready"`，再核对响应里的两个 UUID 和字节数与本次上传一致。Reactor 收齐 Content-Length 声明的字节并确认最后一块写入成功后，立即开始最终校验。约 30 秒空闲超时只适用于正文尚未收齐的连接。
5. **发送消息信封。** 将 `attachment_id`、原始文件名、文件类型、文件密钥和解密参数放入消息明文，使用现有设备会话对每个目标设备分别做认证加密，得到各自的 `packet_base64`。文件密文只需上传一次。对每个设备沿用 `chat.newTextMessage`，附件信息统一放在加密 packet 正文中。

```json
{
  "type": "chat.newTextMessage",
  "authorization": "Bearer <access_token>",
  "message_id": "<logical_message_uuid>",
  "sender_device_id": "<current_device_uuid>",
  "recipient_device_id": "<recipient_device_uuid>",
  "protocol_version": "<existing_envelope_protocol_version>",
  "packet_base64": "<recipient-specific encrypted envelope>",
  "attachment_ids": []
}
```

同一逻辑消息使用稳定的 message_id，向同一目标设备重试时保留原密文包和协议版本。附件描述全部加密进 packet，外层 attachment_ids 省略或使用空数组。服务端按设备和好友关系验证信封投递，只存取加密 packet。当前发送信封不会改变附件保留期。上传完成设置 unreferenced_expires_at 为完成后 1 天；下载检查该期限和已有 expires_at，任一期限到达即拒绝读取。上传许可 expires_at 是上传截止时间，与下载有效期分别处理。

### 26.6 iOS 接收附件与失败恢复

- 在线接收从 `Online_Sync.envelope` 取信封，断线后使用 `chat.sync.envelope`。两种路径返回 `packet_base64` 和 `created_at`，客户端解密后取得附件信息。兼容字段 `attachment_ids` 统一为空数组。信封可靠保存后可继续使用现有 ACK。
- 接收端认证解密 packet_base64，从明文取得附件描述，再按第 26.7 节下载密文。可靠保存信封后可以 ACK，文件下载独立进行。断线补拉和在线接收使用同一套附件处理代码。
- 上传响应丢失或超时后，使用原 `request_id`、`size_bytes` 和原摘要重新发送 `file.upload.request`。如果返回原任务 `completed`，可用原 `attachment_id` 继续发送信封。如果仍是 `receiving`，等待后再查询，避免并发重发 PUT。任务失败或许可失效后，使用新的 `request_id` 重新申请。对于仍为 `authorized` 的任务，若原 token 丢失，当前没有续签接口可恢复原 token，可用新请求 ID 重新申请。
- 当前信封仅保存加密 packet；附件描述由客户端解密取得。外层 attachment_ids 为兼容空数组。

### 26.7 下载附件密文与 iOS 接入

#### 26.7.1 地址与请求

生产环境使用 GET https://aittelegramapi.uk/download_file。后端下载 Reactor 监听 127.0.0.1:8085，由 Nginx 转发。手机使用可达的 API 域名；手机上的 localhost 指向手机本身。

请求没有正文，每次下载一个完整密文文件。成功状态为 HTTP 200。

| 请求头 | 必填 | 来源与含义 |
|---|---|---|
| Authorization | 是 | Bearer 加当前 access_token |
| deviceID | 是 | 当前登录、下载所用的活跃设备 UUID |
| X-Attachment-ID | 是 | 认证解密信封后取得的附件 UUID |
| X-Uploader-ID | 是 | 原始上传者的用户 UUID，从可信的解密描述或发送者信息取得，与数据库 uploader_id 一致 |
| Accept | 否 | 可填写 application/octet-stream |

三个 UUID 都必须有效且非全零。兼容旧 attachment_id / uploader_id 请求头，经过代理时推荐 X- 前缀，只发送一套头名。

~~~http
GET /download_file HTTP/1.1
Host: aittelegramapi.uk
Authorization: Bearer <access_token>
deviceID: <current_device_uuid>
X-Attachment-ID: <attachment_uuid>
X-Uploader-ID: <uploader_user_uuid>
Accept: application/octet-stream

~~~

deviceID 标识当前下载设备，X-Uploader-ID 标识附件原始上传者。客户端自行管理文件密钥、nonce、原始文件名及本机保存路径。

#### 26.7.2 信封与附件描述

在线收到 Online_Sync.envelope 或离线取得 chat.sync.envelope 后，先认证解密 packet_base64。附件描述的字段名由客户端加密消息协议约定，服务器按不透明 packet 保存。

附件描述需能提供附件 ID、上传者用户 ID、密文长度、文件密钥、加密方案与参数、原始文件名和媒体类型。建议携带密文 SHA-256，以便核对发送与下载的密文。编码和文件加密格式沿用现有客户端协议。

外层 attachment_ids 是兼容字段，响应统一为空数组。客户端从认证解密的正文取得附件信息。用逻辑消息 ID 和附件 ID 关联记录，防止在线推送和离线补拉触发重复下载。

#### 26.7.3 服务端检查与权限边界

服务器验证 access_token，然后在 DiskPool 任务中查库，确认账号有效、deviceID 属于认证用户且 active。附件 ID 和上传者 ID 必须匹配，附件必须 ready，且未删除、未超过 expires_at 或 unreferenced_expires_at。

接收关系保存在加密 packet 内。有效账号的活跃设备持有正确附件 ID 和上传者 ID 即可下载密文，内容的可读性由文件密钥和认证解密保证。下载开始时检查设备状态，当前已开始的下载没有逐块设备撤销复查。

打开文件后 fstat 核对文件类型和磁盘大小。成功响应 Content-Length 取自数据库 size_bytes。

#### 26.7.4 iOS 下载步骤

1. 认证解密信封、校验附件描述，可靠持久化后按现有规则 ACK。附件状态设为待下载，消息 ACK 与文件下载完成分别记录。
2. 使用当前 token、当前 deviceID 和两个附件相关 ID 构造无正文 GET。采用落盘下载，例如 URLSession 下载任务，将密文写入应用管理的临时位置，控制大文件内存占用。
3. 收到响应先判断 HTTP 状态，HTTP 200 才进入文件处理。错误通常为 JSON，代理也可能返回 HTML，解析失败时仍按 HTTP 状态处理。
4. 以已接收字节数和 Content-Length 显示传输进度。网络任务成功结束并通过核验后，再标记下载完成。
5. 比较临时文件实际长度、响应 Content-Length 和信封描述中的密文长度。描述包含 SHA-256 时，对原始密文字节计算摘要并比较。传输中断、短文件或摘要不一致时清理临时结果，重新完整下载。
6. 使用信封取得的文件密钥和参数认证解密。只有认证通过后，才将明文发布到正式缓存、缩略图或预览。失败时丢弃不可用输出并显示失败状态。
7. 以 attachment_id 关联本地缓存，以解密后的原始文件名显示。原始文件名需规范化后用于本机保存，实际磁盘命名可采用本机生成的 ID。
8. 下载内部块大小由服务器管理。iOS 发起一次请求，HTTP 客户端负责持续接收，无需逐个请求服务器内部的 8192 字节块。

同一附件可合并并发下载任务，页面再次展示时查询已验证的本地缓存。当前没有 Range、206、ETag 或断点续传协议，重试从头 GET。

#### 26.7.5 响应、错误和重试

~~~http
HTTP/1.1 200 OK
Connection: close
Content-Type: application/octet-stream
Content-Length: 42294

<42294 bytes of ciphertext>
~~~

成功正文为原始密文，没有 JSON 包装和原始文件名。成功响应头发出后若读盘失败或连接中断，服务端关闭连接；客户端需要识别传输错误或未达到 Content-Length 的短文件。

下载前的错误响应示例：

~~~json
{"error":{"code":"download_permission_denied"}}
~~~

| HTTP | error.code | 客户端处理 |
|---|---|---|
| 400 | missing_attachment_id / invalid_attachment_id | 检查附件描述和请求字段 |
| 400 | missing_uploader_id / invalid_uploader_id | 检查原始上传者 UUID |
| 400 | missing_device_id / invalid_device_id | 检查当前设备 UUID |
| 400 | unexpected_download_body | 使用无正文 GET |
| 401 | access_token_expired / invalid_access_token | 按现有刷新流程取得新凭据，有限重试；刷新失败进入重新登录 |
| 403 | download_permission_denied | 账号无效、设备不属于用户或非 active，停止自动重试并同步设备状态 |
| 404 | file_not_found | 附件不存在或附件与上传者 ID 不匹配 |
| 404 | route_not_found | 检查路径和代理 |
| 405 | download_method_not_allowed | 使用 GET，响应带 Allow: GET |
| 409 | file_not_ready | 尚未 ready 或已失败，核对上传结果，避免无限重试 |
| 410 | file_expired / file_deleted | 标记附件不可用，保留聊天记录 |
| 500 | download_open_failed | 查询、文件打开或大小检查失败，有限退避重试 |
| 503 | download_disk_busy | 队列暂时繁忙，有限退避重试 |

请求头解析失败还可能返回共享 HTTP 解析器的错误码。附件和上传者字段先于 token 检查，设备字段在 token 通过后检查。测试 401 时先提供格式正确的附件和上传者 ID。数据库记录存在但磁盘文件缺失，当前返回 500 download_open_failed。

重试保留附件描述，使用最新 token 重新构造请求。403、404、409、410 按具体原因处理。认证解密失败需核对密钥和加密协议。信封发送不会自动延长附件下载期限。

#### 26.7.6 Windows PowerShell 联调

将占位值替换为真实凭据和附件信息。下面下载结果仍是密文。

~~~powershell
$baseUrl = "https://aittelegramapi.uk"
$accessToken = "<access_token>"
$deviceId = "<current_device_uuid>"
$attachmentId = "<attachment_uuid>"
$uploaderId = "<uploader_user_uuid>"
$outputPath = Join-Path $env:TEMP "$attachmentId.bin"

curl.exe --silent --show-error --fail --connect-timeout 5 --max-time 120 --header "Authorization: Bearer $accessToken" --header "deviceID: $deviceId" --header "X-Attachment-ID: $attachmentId" --header "X-Uploader-ID: $uploaderId" --output "$outputPath" "$baseUrl/download_file"

if ($LASTEXITCODE -eq 0) {
    Get-Item -LiteralPath $outputPath | Select-Object FullName, Length
    Get-FileHash -LiteralPath $outputPath -Algorithm SHA256
} else {
    Write-Warning "Download failed; discard any partial output before retrying."
    Remove-Item -LiteralPath $outputPath -ErrorAction SilentlyContinue
}
~~~

Length 和 SHA256 应与发送时的密文一致。curl 成功后，仍需客户端执行认证解密。

#### 26.7.7 代理与部署核对

在现有 HTTPS server 块内添加：

~~~nginx
location = /download_file {
    proxy_pass http://127.0.0.1:8085;
    proxy_http_version 1.1;
    proxy_buffering off;
    proxy_connect_timeout 5s;
    proxy_read_timeout 60s;
    send_timeout 60s;
    proxy_set_header Host $host;
    proxy_set_header Connection close;
}
~~~

~~~bash
sudo nginx -t && sudo systemctl reload nginx
sudo ss -ltnp 'sport = :8085'
curl --noproxy '*' -i --max-time 10 http://127.0.0.1:8085/download_file
curl -i --max-time 10 https://aittelegramapi.uk/download_file
~~~

两条探测缺少附件参数，应返回 400 missing_attachment_id。部署验收还需验证有凭据的完整下载、密文长度、摘要和客户端解密，并测试过期 token、非活跃设备、错误上传者、附件过期和下载中断。

本节依据当前源码整理。Linux 编译及真实设备端到端验收尚待部署环境确认。
注册名称规则更新对应 database/migrations/005_registration_names.sql。部署前执行迁移以允许用户名短横线。display_name 长度按 Unicode 码点计算，一个组合表情可能占多个码点；保留用户输入的大小写和符号。用户名不允许空格或非 ASCII 字符，示例 Alice-01 注册后保存为 alice-01，连续符号和首尾符号均可使用。数据库迁移不改写既有用户名；大小写归一化仅应用于新注册。新 display_name 长度约束以 NOT VALID 添加，保留既有长名称，对后续写入生效。

## 27. APNs token绑定

### 27.1 地址与实现范围

`POST /binding_apns_token`，携带 `Authorization: Bearer ACCESS_TOKEN` 和 `Content-Type: application/json`。

Handler解析请求，ApnsService计算安装secret摘要、组织业务，ApnsRepository在一个事务内验证凭据并落库。user_id来自认证参数，body.user_id不能覆盖身份。部署前由数据库管理员执行 `database/migrations/006_push_bindings.sql`，前提是已有app.installations表；程序不自动迁移。

### 27.2 请求

```json
{
  "installation_id": "22222222-2222-4222-8222-222222222222",
  "secret": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "device_id": "33333333-3333-4333-8333-333333333333",
  "environment": "sandbox",
  "push_kind": "alert",
  "token": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
}
```

示例均为占位值，不是真实凭据。先通过POST /register_installation取得安装凭据，保存其installation_id及installation_secret；在本请求中将后者放入名为 **secret** 的字段。

| 字段 | 类型 | 规则 |
|---|---|---|
| installation_id | string，必填 | 36字符带连字符UUID，不能全零 |
| secret | string，必填 | 精确64个小写hex字符，保持原文，不trim、不改大小写 |
| device_id | string，必填 | 36字符带连字符UUID，不能全零；必须是当前用户的活跃设备 |
| environment | string，必填 | 精确sandbox或production |
| push_kind | string，必填 | 精确alert或voip |
| token | string，必填 | 非空、偶数长度、最多1024字符hex；接受大小写并转成小写；不接受空格、尖括号、Base64 |

请求体上限16384字节，必须是JSON对象。额外字段目前忽略，user_id不能改变认证身份；binding_id、revision或请求幂等字段尚未解析。普通通知使用普通APNs token，voip使用PushKit token，不能混用。当前格式检查不能验证token是否实际属于对应渠道、环境或安装。

### 27.3 成功响应

**创建、更新、重复登记：数据库提交成功后统一返回HTTP 200。** created字段区分是否新建记录。

```json
{"installation_id":"22222222-2222-4222-8222-222222222222","binding_id":"44444444-4444-4444-8444-444444444444","device_id":"33333333-3333-4333-8333-333333333333","environment":"sandbox","push_kind":"alert","state":"active","revision":1,"updated_at":1796086800,"created":true,"changed":true,"redis_synced":false}
```

updated_at为Unix秒。200表示数据库已提交；Redis同步失败不再把这次已提交操作变成500。不回显secret或token。

| 响应字段 | 客户端如何理解 |
|---|---|
| created | true为数据库新增渠道，false为更新已有渠道 |
| changed | 绑定授权资料是否变化；false也可能刷新时间和revision |
| binding_id | 服务端决定的授权编号，客户端保存响应值，不自行生成 |
| revision | 服务端版本，客户端只读；不需要放回请求 |
| redis_synced | true表示本次涉及的绑定Hash及停用Hash同步、暂停解除成功；false表示数据库已提交但缓存未确认完成 |

redis_synced=true也不代表Apple接受或手机收到通知，不代表完整通知业务链路已完成；C++普通alert发送已进入测试，见第27.11节。false时保存数据库成功结果并标记缓存待同步，不创建新installation、不撤销登录、不无限重发。当前持久化恢复尚未完成，必要时由服务端排查；后续可在应用前台以有限次数重试最新资料。

主键是(installation_id, environment, push_kind)。相同资料重复登记保留binding_id并返回changed=false，但每次成功登记仍递增installation.revision，刷新last_seen_at及绑定时间。token替换、归属变化、重新启用会生成新binding_id。切换账号或业务设备时，同一安装下归属旧账号/设备的其他active渠道一起停用；客户端需分别重新登记所需渠道。

### 27.4 错误和当前边界

| HTTP | error.code | 条件 |
|---|---|---|
| 401 | invalid_access_token / access_token_expired | Router认证失败 |
| 400 | missing_request_body / invalid_json | 空body或不是合法JSON对象 |
| 413 | request_body_too_large | body超过16384字节 |
| 400 | missing_FIELD / invalid_FIELD | 六个必填字段缺失、类型或格式错误 |
| 403 | invalid_installation_credentials | 安装不存在或secret错误 |
| 403 | installation_revoked | 安装已撤销 |
| 403 | device_unavailable | 设备不属于当前用户，或设备/账号未激活 |
| 409 | push_token_conflict | 同环境、同渠道token已绑定其他安装 |
| 409 | binding_conflict | 数据库唯一约束冲突 |
| 503 | database_unavailable / retry_later | 连接故障或可重试事务冲突 |
| 400 | invalid_request | Service参数校验失败 |
| 500 | apns_binding_failed | 提交前错误、暂停获取失败等未完成请求；提交后的Redis异常改为200且redis_synced=false |

Handler响应设置Cache-Control: no-store；Router认证响应沿用原有头。凭据错误不会刷新last_seen_at。事务失败时绑定、revision、last_seen修改一起回滚。

当前已实现：安装级暂停标记、Lua原子检查operation_id及revision后写Hash、缓存TTL、同步停用渠道、按操作编号解除暂停。普通及停用Hash均为300秒TTL，每次成功发布刷新；缓存过期不删除数据库绑定，也不要求客户端每300秒刷新。读端缓存未命中应查数据库，不能直接当成无绑定。暂停标记不自动过期。

已加入设备Set索引及普通alert发送函数，当前测试范围见第27.11节。已实现索引未命中及Hash过期时的查库回填和继续发送；尚未实现持久化outbox/后台恢复、独立解绑、APNs失效反馈及完整生产发送保障。Redis在事务前暂停失败时仍会阻止落库；“200”只承诺已提交。请求预期版本/幂等协议也未实现，迟到的旧账号请求仍可能重新覆盖数据库归属；客户端串行化是降低风险的措施，不能替代服务端协议。当前多key Lua适用于现有单机Redis；Redis Cluster需要先统一key槽位设计。

隔离验证使用模拟数据库和Redis，未完成完整Linux构建、真实PostgreSQL/Redis及iPhone端到端验收。

### 27.5 Ubuntu调用示例

```bash
curl -i -X POST 'https://aittelegramapi.uk/binding_apns_token' \
  -H "Authorization: Bearer $ACCESS_TOKEN" \
  -H 'Content-Type: application/json' \
  --data-binary @binding-request.json
```

binding-request.json按上述格式填写并妥善保管。认证过期时先刷新登录凭据。不能把redis_synced=false理解为已具备通知投递能力。

### 27.6 iOS端应分别管理哪些信息

| 信息 | 来源、保存和切号规则 |
|---|---|
| installation_id + installation_secret | 首次需要时调用POST /register_installation取得，配对存入Keychain；正常切号保留，不为每个账号新建安装。安装凭据不是登录身份 |
| Access Token / Refresh Token | 当前账号登录及设备认证产生；切号后只用B的凭据，不把A的凭据用于B |
| device_id | 当前账号已登记/验证的业务设备ID；同一iPhone切号不能直接把A的device_id当成B的设备 |
| 普通APNs token | 系统注册回调取得，只提交push_kind=alert |
| PushKit VoIP token | PushKit回调取得，只提交push_kind=voip |
| environment | 来自实际签名/推送环境：development entitlement映射sandbox，production映射production；与后端是test还是正式部署无关 |
| binding_id / revision / 同步状态 | 按当前账号、device_id、environment、push_kind记录服务端响应；切号时清理旧账号的本地绑定成功标记 |

Token是Apple投递地址，不是登录凭据；切号时可能完全不变。即使token字节没变，新账号也必须登记。不要用token当用户ID、device_id或installation_id。

Apple要求每次启动向系统注册获取当前普通APNs token，不把本地持久化token当作权威值。客户端可用本次进程内的最新回调值协调登录与上报；下次启动重新取得。安装凭据则需安全持久化，两者不能混淆。[Apple注册说明](https://developer.apple.com/documentation/usernotifications/registering-your-app-with-apns)

不要在测试/生产、不同App Bundle ID、普通通知/VoIP之间混用token。环境应核对实际aps-environment签名权限，不能仅用DEBUG宏推断。[Apple环境权限](https://developer.apple.com/documentation/bundleresources/entitlements/aps-environment)

### 27.7 获取Apple token与编码

普通通知通过UIApplication.registerForRemoteNotifications注册，在下面回调取得Data：

```swift
func application(_ application: UIApplication,
                 didRegisterForRemoteNotificationsWithDeviceToken deviceToken: Data) {
    let token = deviceToken.map { String(format: "%02x", $0) }.joined()
    // 把token交给本进程的绑定协调器；push_kind为alert。
    // 只有当前账号和业务设备认证完成后才能请求绑定接口。
}
```

弹窗/声音/角标授权通过UNUserNotificationCenter管理，系统返回token不等于用户已经允许弹窗；本接口也不代表通知权限状态。

VoIP通过PKPushRegistry登记.voIP，在pushRegistry(_:didUpdate:for:)中取pushCredentials.token，用相同hex方式编码并提交push_kind=voip。收到didInvalidatePushTokenFor时停止使用该渠道的旧token；当前服务器尚无独立失效上报/解绑接口，应标记待处理，不提交空token或假token。VoIP专用于来电，不用它替代普通聊天通知。[Apple PushKit说明](https://developer.apple.com/documentation/pushkit/supporting-pushkit-notifications-in-your-app)

不要使用Data.description产生的尖括号字符串，不使用Base64，不假定token固定长度。使用实际Data字节编码，当前接口限制hex长度最多1024字符。日志不打印secret、登录凭据或真实token。

### 27.8 首次启动、登录及后续更新

1. 本地无完整安装凭据时调用POST /register_installation，安全保存返回的一对凭据；超时不要无限创建新安装。
2. 向Apple注册渠道，等待当前有效token；未登录时只在本进程内等待，不发受保护的绑定请求。
3. 完成现有登录和register_device/device_verification，取得当前账号的Access Token和有效device_id。仅有login_ticket不能调用绑定接口。
4. installation凭据、账号设备凭据、Apple token三者都准备好后，调用POST /binding_apns_token。
5. alert、voip各调用一次；按安装串行提交，等前一个响应后再提交另一个，避免竞争安装级暂停标记。
6. 200后保存本账号本渠道的响应信息；redis_synced=false记录为待同步，不误判为注册失败。
7. Apple回调新token时，使用当前账号及设备重新调用同一接口；重新启动/重新登录取得token后也可重报，不依赖“token是否变化”判断是否需要新账号绑定。Access Token刷新、WebSocket重连本身不需要新建安装。

### 27.9 同一iPhone从账号A切换到B：必须遵守的顺序

1. **先停止A的绑定任务**：禁用A的自动重试、token更新上报及待发送绑定队列。为本地登录状态增加一代编号，例如accountGeneration；切号时递增，回调/响应若属于旧代次立即丢弃。
2. 尽量等A已发出的绑定请求结束再继续。取消URLSession请求不保证服务器没有执行；不能仅依赖取消请求来防止旧A覆盖B。
3. 退出A的本地会话，关闭A的WebSocket，清理A的本地绑定成功标记及相关已展示/待展示通知。保留安装凭据；不要期待卸载或重新生成安装ID能够解绑A。
4. 正常完成B登录及设备登记/验证，取得**B的**Access Token和device_id。
5. 获取/使用本次进程最新的Apple token。即使与A相同，也用B的认证提交alert绑定。
6. 等alert返回200，再提交B的voip绑定（如果应用提供来电渠道）。两次请求共用installation_id和secret，push_kind和token分别对应各自渠道。
7. B首次绑定成功时，数据库会更新当前渠道，并停用同安装下属于A/旧业务设备的其他active渠道。因此只登记B的alert不会自动恢复B的voip。
8. 只接收当前登录代次的绑定响应。新token回调交给同一串行协调器，发送时读取当前账号，不能继续使用回调产生时捕获的A凭据。

例：原来alert=A、voip=A；B的alert登记后变成alert=B(active)、voip=A(disabled)；B的voip再登记后两条均属于B(active)。若任一步redis_synced=false，只能确认数据库阶段已完成，不保证旧Redis授权已清理。

### 27.10 退出、凭据丢失和异常处理

**当前缺少独立解绑接口。** 仅清除本地登录信息、关闭WebSocket、停止系统注册，不会自动把数据库绑定disabled。A退出但还没有B接管时，旧绑定可能仍active；不能向用户承诺退出后服务器已停止该设备推送。现有revoke_device也没有接入本模块的缓存同步，不能当作完整APNs解绑流程。接入正式私密通知前应补齐服务端解绑/撤销链路及发送端授权检查。

| 情况 | 客户端操作 |
|---|---|
| HTTP200、redis_synced=true | 保存数据库成功结果；表示Hash同步完成，不表示通知已投递 |
| HTTP200、redis_synced=false | 保留成功结果，标记待同步；有限前台重试或服务端排查，不无限重放绑定 |
| 401 | 只刷新当前登录代次的认证，再以最新账号/设备/token重试；切号后不刷新A来重放旧请求 |
| 403安装凭据错误/撤销 | 停止该凭据重试，进入凭据修复；重新登记安装不是旧绑定迁移或解绑 |
| 403 device_unavailable | 重新核对当前用户的设备登记/验证，不能伪造device_id |
| 409 push_token_conflict | token在其他安装仍active，停止自动重试并排查旧安装绑定；重复新建安装不能解决 |
| 500/503 | 当前请求未确认完成，退避并限制次数；已有暂停可能不会自行消失，需要服务端恢复 |
| 请求超时或网络断开 | 数据库可能已提交；保持同一安装，当前账号没变时可有限重报最新资料，不认为服务器一定回滚 |
| Apple暂未返回token | 等系统回调，不发空token；不要用旧账号队列冒充当前绑定 |
| 用户关闭通知权限/VoIP token失效 | 更新本地状态，停止依赖旧渠道；后端主动禁用入口尚待实现 |

客户端应统一串行化绑定请求，退避重试，禁止旧账号任务复活。服务端尚无请求预期版本协议、持久化恢复及注销解绑，所以这些客户端措施只能减少竞态，不构成严格的切号隔离保证。

验收至少覆盖：alert/voip分别登记、token不变切号、token变化、A请求未完成时切B、Redis故障返回200且false、退出不登录其他账号、安装凭据丢失、环境不匹配。真实推送验收需另外验证APNs发送、通知权限和终端接收。

### 27.11 普通alert弹窗测试：客户端接入通知（2026-12-03）

**当前进入普通APNs alert弹窗联调阶段。** 已有C++发送函数sendApnsAlert(token, environment)，以及pushApnsAlert(device_id)从设备索引读取绑定后调用发送的路径。现已通过main注入的回调接入WebSocket Dispatcher的chat.newTextMessage：首次落库成功后，单独投递业务线程池任务调用pushApnsAlert(接收设备ID)，再由该函数调用发送函数。不等待Apple响应就返回消息落库结果。重复请求、权限失败或落库失败不触发；APNs发送/入队失败只记日志，不把已提交消息改成失败。当前为测试阶段，无论WebSocket在线还是离线都尝试alert。没有新增公开HTTP测试发送接口，绑定成功本身不触发通知。

本轮只测试普通通知，不测试PushKit VoIP/CallKit。POST /binding_apns_token格式不变：客户端登录并验证设备后，用普通APNs token登记push_kind=alert，environment匹配实际签名环境。请勿提交PushKit token、把环境猜成后端test环境，或因未弹窗而反复创建installation。

客户端准备：

1. Xcode启用正确Bundle ID的Push Notifications能力，确认签名、Team及aps-environment正确。
2. 通过UNUserNotificationCenter请求alert、sound、badge权限，并检查实际notificationSettings；已拒绝时需引导用户去系统设置，provisional权限可能只安静送达。
3. 注册普通远程通知，在didRegisterForRemoteNotificationsWithDeviceToken取得最新Data，编码为hex，再完成alert绑定。需要服务端测试人员确认绑定的设备ID、渠道和环境；不要在公开日志或聊天中粘贴真实token/secret。
4. 绑定接口HTTP200表示落库成功；redis_synced=false时先排查同步，当前发送优先读取Redis；设备Set为空或Hash缺失/格式错误时，会按目标设备和alert渠道查库回填，再重新读取并统一校验。暂停/版本检查拒绝回填时不直接使用查询结果发送。
5. 前台也希望显示横幅时，设置UNUserNotificationCenter.current().delegate；代理对象需由应用保留，并实现下面回调（iOS14及以上示例）。

```swift
func userNotificationCenter(
    _ center: UNUserNotificationCenter,
    willPresent notification: UNNotification,
    withCompletionHandler completionHandler: @escaping (UNNotificationPresentationOptions) -> Void
) {
    completionHandler([.banner, .list, .sound])
}
```

前台展示选项说明见[Apple前台通知文档](https://developer.apple.com/documentation/usernotifications/handling-notifications-and-notification-related-actions)。仅获取token/上传绑定，不代表已经有弹窗权限。

服务端当前本地化通知正文（2026-12-04更新）：

```json
{
  "aps": {
    "alert": {
      "title-loc-key": "APNS_NEW_MESSAGE_TITLE",
      "loc-key": "APNS_NEW_MESSAGE_BODY"
    },
    "sound": "default",
    "mutable-content": 1
  }
}
```

发送参数为apns-push-type: alert、apns-topic: 应用Bundle ID、apns-priority:10、apns-expiration:0。按绑定的environment选择sandbox/production，失败后不自动更换环境或重试。通知不含聊天明文、message_id、envelope_id或指定会话路由，也不设置角标数字。

验收建议：设备先联网，将App置后台或锁屏，由另一账号向该接收设备发送一条全新的chat.newTextMessage；再测试前台代理是否显示横幅。建议分别测试绑定后立即发送，以及超过300秒缓存过期后的发送；过期后服务端会查库安全回填并继续处理，不要求客户端每300秒重新绑定。实际展示仍受系统通知权限、专注模式及摘要设置影响，不能保证每次立即显示。当前expiration=0表示APNs不存储待离线投递的通知；手机测试时需在线，错过的消息仍应通过既有envelope同步恢复。

日志判定：apns_accepted表示Apple返回HTTP200，不等于手机已展示；apns_rejected查看status/reason（例如BadDeviceToken、DeviceTokenNotForTopic、TopicDisallowed）；apns_transport_failed查看网络/HTTP2支持情况。通知点击只作为唤起App的提示，客户端重新校验当前账号、恢复连接并走已有信封同步，不把这个通用提醒直接当成一条已解密聊天消息。

当前限制：已接入首次落库成功的新消息触发；尚无持久化发送重试/恢复、token失效自动停用及完整切号发送授权保障。先使用测试账号和通用提醒做联调，不将本节视为完整生产通知交付承诺。

### 27.12 本轮全面检查后的客户端约定与限制（2026-12-03）

本轮未新增或更名HTTP接口，请求及响应字段保持不变。已接通：安装登记 → 登录设备绑定 → 数据库事务 → Redis Hash及设备Set → 新消息首次提交后的业务任务 → HTTP/2 APNs alert。

客户端应按以下规则接入：

| 情况 | 当前行为与客户端操作 |
|---|---|
| 创建或更新绑定成功 | HTTP200；保存created/changed/binding_id/revision。redis_synced反映本次Hash、索引操作及暂停处理是否确认完成，不是送达凭据 |
| 普通新消息首次保存成功 | 针对recipient_device_id排队尝试alert；在线/离线WebSocket均尝试，消息结果不等待Apple |
| 相同消息重试命中重复 | 返回消息成功及duplicate=true，不再次发alert；不能为了补弹窗随意生成新message_id重复发送聊天消息 |
| Redis绑定缓存超过300秒 | 服务端按设备查库，回填并重新读取验证后发送；客户端不需要周期性重绑维持TTL |
| 一条安装绑定被Apple拒绝 | 记录错误，继续尝试同一设备的其他绑定；不自动重试或禁用该token |
| 手机未显示通知 | 先查权限/前台代理/专注模式及服务端日志；不能只凭绑定200或消息success判断显示成功 |
| 点击通用提醒 | 当前没有message_id/会话路由，先校验当前登录账号，再同步和解密envelope |
| 用户退出/切号/撤销设备 | 正常B接管会更新绑定、停用旧渠道并维护索引；但独立退出解绑、撤销缓存联动及严格竞态隔离尚未完成，不保证立即停止旧账号通知 |

**仍需服务端完善的边界，不是客户端改参数能解决：**

- 暂停标记没有TTL，事务回滚、进程退出或缓存同步失败可能留下标记；持久化恢复尚未完成。重复绑token不保证能解除，不能无限重试。
- Hash与设备Set修改、SADD与EXPIRE仍是分开命令；失败或并发时可能留下不完整索引。Set非空但只包含部分绑定时，当前读端不能确认列表完整。
- 缓存命中不重新查询账号/设备撤销状态；安装暂停检查也不是与Apple发送原子执行。注销或切号瞬间仍存在旧通知窗口，设备撤销不能当作完整推送解绑。
- 无持久化发送队列/重试；进程在消息提交后、alert入队前退出可能漏提醒。离线消息仍保存在envelope中，靠同步恢复，不依赖通知可靠送达。
- 每条实际发送同步占用业务线程，单次HTTP超时10秒；并发量大时会竞争现有业务线程池，尚无专用推送池/连接复用策略。
- 只按绑定记录的environment选择Apple地址；topic使用服务器统一APNS_BUNDLE_ID。单部署不支持同一绑定接口登记多个Bundle ID；不能混用其他App的token。

建议验收：首次绑定、同资料重复绑定、token更换、alert/voip切号停用、缓存完全过期、Set存在而Hash过期、单条token被拒但其他绑定继续、Redis同步失败仍返回200/false、新消息重复提交不重复alert、前台/后台/锁屏表现、退出/撤销边界。

本轮重新检查了实际新消息分支、发送函数及缓存发送流程，共51项隔离检查通过；Redis/数据库/APNs传输或JWT签名依赖存在模拟替代。未完成完整Linux构建及真实Apple/iPhone端到端验收，不能把此结果视为生产交付验证。

### 27.13 APNs本地化与通知扩展/角标（2026-12-04）

通知alert由title-loc-key/loc-key指定资源名，iOS按App可用语言及用户系统/App语言偏好解析。后端不要求客户端新增language参数，token绑定接口格式不变。客户端需要先在主App的Localizable.strings（或等效String Catalog）加入以下键，并配置默认语言及希望支持的翻译；未提供的语言使用App资源回退规则，不是服务器自动翻译。旧版客户端若没有这些键，不能保证正常文案，发布前应先配齐资源并联调。

```text
// zh-Hans.lproj/Localizable.strings
"APNS_NEW_MESSAGE_TITLE" = "新消息";
"APNS_NEW_MESSAGE_BODY" = "你收到了一条新消息";

// en.lproj/Localizable.strings
"APNS_NEW_MESSAGE_TITLE" = "New message";
"APNS_NEW_MESSAGE_BODY" = "You have a new message";
```

字段正确拼写是 **mutable-content**，值是整数1，位于aps下；不是mutable-cotent、不是字符串"1"，也不是content-available。它让符合条件的alert交给随App部署的UNNotificationServiceExtension处理，不会自动增加角标。

客户端已自行维护角标时，由Notification Service Extension设置修改后通知content.badge，再调用contentHandler。后端不掌握完整客户端未读数，所以本次不发送aps.badge，也不固定设置为1；badge=1表示绝对值1，不是加1。若扩展需要读取主App未读状态，应正确配置App Groups共享存储并处理并发、切号、去重；当前payload无message_id，不能仅凭通知次数保证准确未读数。

请确认扩展target已打包/签名，能够收到本条alert；所有分支及时调用contentHandler，超时处理保留可展示的内容。扩展如主动改写title/body，应使用本地化结果而不是硬编码中文；若它自行读取资源，还需将对应语言资源加入扩展target。未运行或处理超时时，不能假定角标已被更新。

本轮只修改通用alert文案和mutable-content；不添加聊天明文、消息路由或新的推送种类。验证中文/英文、App独立语言设置、前台/后台/锁屏、扩展未运行/超时、角标与App内未读数和切号后的清理。

参考：[Apple通知本地化与字段](https://developer.apple.com/documentation/usernotifications/generating-a-remote-notification)、[Notification Service Extension](https://developer.apple.com/documentation/usernotifications/modifying-content-in-newly-delivered-notifications)。

## 28. 查询当前设备可用prekey数量

### 28.1 请求

```http
GET /prekey_inventory
Authorization: Bearer ACCESS_TOKEN
deviceID: 22222222-2222-4222-8222-222222222222
```

受保护接口，必须使用完成登录/设备验证后取得的Access Token；login_ticket不能替代。无请求体，不接收好友ID或body.user_id。deviceID指定当前账号自己的业务设备，不是installation_id；请求头名称大小写不敏感，值必须是36字符带连字符的非零UUID。Header缺失、格式错误或不同大小写重复传入均拒绝。

调用链：main受保护GET路由 → UserHandler::getPrekeyNumber → UserService::getPrekeyNumber → UserRepository::getPrekeyNumber。

### 28.2 成功响应

HTTP 200，Content-Type: application/json，Cache-Control: no-store。

```json
{
  "device_id": "22222222-2222-4222-8222-222222222222",
  "available_count": 6
}
```

available_count为非负整数，只统计app.device_one_time_prekeys中该device_id且state='available'的记录；claimed不计入，其他设备的库存也不计入。合法设备库存为空时返回200和0，不返回404。

同一条SQL中验证设备属于Access Token对应用户、设备status='active'且用户is_active=true。不读取或返回公钥内容，不修改或锁定库存，不自动生成密钥。数量是查询时的快照，不是预留保证；并发领取可能使数量马上变化。暂时被其他事务锁住、但快照中仍为available的记录可能计入数量，因此数量大于0不保证领取接口此刻必定成功。

### 28.3 错误

沿用通用error.code/message格式：

| HTTP | error.code | 条件 |
|---|---|---|
| 401 | invalid_access_token / access_token_expired | 缺失、无效或过期Access Token，由Router处理 |
| 400 | unexpected_request_body | GET携带非空body |
| 400 | missing_device_id | 缺少deviceID请求头 |
| 400 | invalid_device_id | 空值、非UUID或全零UUID |
| 400 | duplicate_device_id | Handler看到大小写不同的重复deviceID头 |
| 403 | device_unavailable | 设备不存在、不属于当前用户、设备非active或用户非active；不区分以避免泄露他人设备信息 |
| 503 | database_unavailable | 数据库连接不可用 |
| 500 | prekey_inventory_failed | 其他查询或结果解析错误 |

Handler产生的成功和失败响应均no-store，Router提前返回的认证错误沿用原有响应头。未通过格式校验不查库。

### 28.4 客户端补充流程

1. 完成当前账号和设备认证后，用自己的device_id查询；应用回前台、建立新会话后可按需刷新，避免持续高频轮询。
2. 本地可采用“低于10个时补到30个”的策略，这是客户端建议，不是服务器强制阈值。
3. 客户端生成全新的prekey及不重复的prekey_id，先在本地安全保存对应私钥，再通过POST /upload_one_time_prekeys上传公钥。
4. 上传接口每批只允许1～10条，超过10要拆批；await每批响应，避免同一设备多个补充任务同时生成重复编号。
5. 例：查到6个，需要补24个，分成10+10+4三批。领取可能并发进行，所以完成后可以重新查询，不要求数字严格等于30。
6. 上传409 prekey_already_exists不能视为整批成功；当前整批事务回滚。超时则结果不确定，先核实/协调上传，不能丢弃可能已上传公钥对应的本地私钥。
7. 切号后取消旧账号库存补充队列，只用新账号的认证及业务设备；不能将A设备私钥或device_id用于B。

本接口只提供库存查询，不解决客户端重复领取、设备目标错误或暂时锁定造成的prekey_unavailable。

### 28.5 Ubuntu调用

```bash
curl -i --max-time 10 \
  'https://aittelegramapi.uk/prekey_inventory' \
  -H "Authorization: Bearer $ACCESS_TOKEN" \
  -H "deviceID: $DEVICE_ID"
```

无需新表或迁移，使用现有users、user_devices、device_one_time_prekeys。应用数据库角色需有SELECT权限。实现已进行20项模拟数据库/UUID的隔离边界检查；完整Linux构建、真实数据库和手机联调仍需部署验收。


## 29. 通话来电通知联调（2026-12-07）

### 29.1 当前可以测试什么

当前实现：A通过已有WebSocket发起请求 → 创建app.call_records → 查询B的有效设备和有效VoIP绑定 → Pool保存内存通话 → 在线设备收到WebSocket来电，离线设备通过业务线程池发送APNs VoIP。

本节是当前实现的协议，不代表完整通话已完成。接听接口call.answerCall已接入，见第29.9节；结束、拒接和取消统一使用call.endCall，见第29.10节。Noise握手和SDP/ICE转发见第29.11节；双方媒体就绪声明使用call.connected（第29.12节）；尚无响铃确认或通用状态查询。不要自行发送call.accept、call.end或call.ringing_ack并期待服务器处理，也不要把来电弹窗展示成功当作音视频可用。

第27.11节原有“只测试普通通知”描述限于普通alert测试；现在新增本节VoIP来电通知测试，普通消息协议不变。

### 29.2 客户端事先准备

1. A、B分别登录并使用各自的有效device_id建立现有WebSocket连接；握手方式沿用第18节。A发送业务请求时仍要在消息中带access token，不能只依赖握手认证。
2. B在线测试不需要VoIP绑定，但需要客户端处理call.incoming。
3. B离线测试需要已登记installation，并在B当前账号登录后调用POST /binding_apns_token登记PushKit token，字段如下。device_id必须属于B，环境必须匹配App实际签名；alert token不能代替VoIP token。

```json
{
  "installation_id": "55555555-5555-4555-8555-555555555555",
  "secret": "替换为登记installation时获得的64位小写十六进制installation_secret",
  "device_id": "44444444-4444-4444-8444-444444444444",
  "environment": "sandbox",
  "push_kind": "voip",
  "token": "替换为PushKit回调返回的token字节编码的十六进制字符串"
}
```

绑定是HTTP接口，需Authorization: Bearer <B_ACCESS_TOKEN>；示例中的文字占位符必须替换，不能原样提交。详细字段和切号规则见第27节。正常退出WebSocket不等于注销账号；离线测试应保留B的有效账号、设备及绑定。

VoIP来电路径直接查询数据库中的绑定，不要求Redis命中；redis_synced不等于推送送达结果。普通alert路径的Redis行为仍见第27节。

### 29.3 A发起通话：call.requestCall

在现有WebSocket上发送下面这个JSON对象本身，不要再套header/payload_format/payload外壳。这些包装由服务器ApplicationParse内部生成。

```json
{
  "type": "call.requestCall",
  "authorization": "Bearer <A_ACCESS_TOKEN>",
  "request_id": "11111111-1111-4111-8111-111111111111",
  "receiver_id": "33333333-3333-4333-8333-333333333333",
  "caller_device_id": "22222222-2222-4222-8222-222222222222",
  "call_type": "audio"
}
```

| 字段 | 规则 |
|---|---|
| type | 固定call.requestCall |
| authorization | 当前A账号Access Token，Bearer格式；Authorization大小写形式也兼容 |
| request_id | 客户端生成的非零UUID，用来对应这次请求的响应 |
| receiver_id | B的用户UUID，不是B的device_id |
| caller_device_id | A当前WebSocket绑定的非零设备UUID，必须与Session一致 |
| call_type | audio或video；省略时默认audio |

caller_id从认证结果获取，不接受客户端指定身份。UUID字段必须有效且非零。当前没有按request_id落库去重：丢失响应后重发，即使request_id相同也可能新建另一条通话，因此不要无条件自动重试。

### 29.4 A收到的响应

成功通过A原WebSocket返回，不是HTTP响应：

```json
{
  "type": "call.requestCall.result",
  "success": true,
  "request_id": "11111111-1111-4111-8111-111111111111",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

客户端用request_id找到本地请求，再保存服务端call_id。success=true表示数据库记录已创建、Pool已保存并尝试投递通知；不保证存在有效接收设备、不保证后台任务投递成功，也不保证Apple接受或B收到。离线APNs发送异步进行，可能在A收到成功之前或之后完成。B也可能先收到来电，再由A收到请求结果。

失败通常为以下结构；更早的认证/Session失败可能返回通用type=error，应统一处理。

```json
{
  "type": "call.requestCall.result",
  "success": false,
  "request_id": "11111111-1111-4111-8111-111111111111",
  "error": {"code": "invalid_request", "message": "请求错误说明"}
}
```

| error.code | 客户端处理 |
|---|---|
| invalid_request | 检查UUID、call_type及必填字段；不要原样循环重试 |
| session_device_mismatch | caller_device_id与当前WebSocket不一致，检查账号/设备上下文 |
| device_do_not_match_session | 账号或设备状态校验未通过，重新核对登录设备 |
| missing_authorization / invalid_access_token / access_token_expired / accessToken_do_not_match_session | 补充或刷新匹配当前Session用户的Token |
| database_unavailable / retry_later / server_busy / call_create_failed / internal_server_error | 本轮显示请求失败；存在部分落库或结果不确定的可能，不自动无限重放 |
| call_participant_unavailable | 数据库参与者外键等条件不满足，检查用户资料 |

解析失败时可能没有request_id；任务入队失败server_busy响应也可能不带request_id。创建记录与查询设备、保存Pool不是同一个数据库事务，后续步骤失败时数据库中可能已有记录。

### 29.5 B在线：WebSocket来电格式

```json
{
  "type": "call.incoming",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "caller_id": "77777777-7777-4777-8777-777777777777",
    "caller_device_id": "22222222-2222-4222-8222-222222222222",
    "receiver_id": "33333333-3333-4333-8333-333333333333"
  }
}
```

注意方向差异：A发出的请求字段在顶层；B收到的来电字段在payload中。按通知的payload.receiver_id确认对应当前账号，使用call_id作为本地来电标识和去重依据，同一通话不重复创建UI。caller_id可用于查询/匹配本地联系人；当前不附带display_name。

当前通知没有call_type、截止时间、剩余响铃秒数、SDP或ICE。虽然请求支持video且数据库保存类型，客户端暂时不能从来电通知判断是否视频；本轮先显示通用来电，不默认打开摄像头。收到通知不需要发送聊天信封ACK，call.ringing_ack也尚未实现。

### 29.6 B离线：PushKit来电格式及处理顺序

服务器请求Apple使用目标绑定的environment，apns-push-type=voip、apns-topic=<实际Bundle ID>.voip、apns-priority=10、apns-expiration=0；JWT沿用现有.p8配置。配置APNS_BUNDLE_ID本身不要加.voip。手机收到的用户信息如下：

```json
{
  "aps": {},
  "type": "call.incoming",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "caller_id": "77777777-7777-4777-8777-777777777777",
    "caller_device_id": "22222222-2222-4222-8222-222222222222",
    "receiver_id": "33333333-3333-4333-8333-333333333333"
  }
}
```

1. Xcode启用Push Notifications及Background Modes中的Voice over IP；配置CallKit，持有PKPushRegistry并注册.voIP。后台实际通话音频另需Audio后台模式。
2. PushKit回调中解析type及payload，使用现有call_id作为CallKit UUID，不另生成一个无法关联的通话编号。PushKit唤醒不等于WebSocket自动连接。
3. 按Apple要求及时调用reportNewIncomingCall并正确完成PushKit completion；不要先等待登录、查库、建立WebSocket或WebRTC握手再报告。对重复/陈旧来电也需正确履行PushKit/CallKit处理要求，不能简单忽略回调。
4. **客户端收到VoIP来电后，必须主动建立或恢复与服务器的认证WebSocket，不要等用户点击接听才开始建连。** PushKit只负责唤醒和递送来电，不会自动创建WebSocket。若已有当前账号、当前设备的可用连接则复用；否则恢复对应账号凭据，必要时先刷新Access Token，再按第18节完成握手。及时报告CallKit与建连应并行进行，不能等待建连后才报告来电。服务器只能通过已注册的在线连接发送call.callpicked等后续通知；建连失败时按系统允许的后台执行时间有限重连，不得假定通知一定送达。当前没有通话状态查询、离线通知补取或重连状态核对接口，已错过的通知不会因建连而自动重放。
5. 用户接听时通过已认证WebSocket发送call.answerCall，处理顺序见第29.9节。拒接、取消和挂断通过call.endCall提交，见第29.10节；正确完成CallKit action并提供断线/漏收时的本地清理。接听成功只进入连接中，不能表示媒体已接通。VoIP通知由PushKit+CallKit处理，不依赖普通通知的Notification Service Extension或mutable-content。
6. 本地维护以call_id为键的统一来电管理，在线/离线入口交给同一套逻辑；切号时清理旧账号来电UI、串行登记新账号绑定。通知中的receiver_id是账号核对信息，不是认证凭证。

普通新消息通知的本地化、角标、mutable-content规则仍见第27.13节，不套用于本节VoIP来电。Apple接收成功并不保证手机展示；VoIP只用于真实来电，不能用作取消、聊天或保活通知。参见[Apple PushKit来电处理](https://developer.apple.com/documentation/pushkit/responding-to-voip-notifications-from-pushkit)。

### 29.7 建议联调顺序与验收

| 步骤 | 操作 | 预期 |
|---|---|---|
| 1 | 编译部署当前服务端；确认B账号、设备、installation、voip binding有效且环境匹配 | 服务启动成功，绑定接口200 |
| 2 | B保持WebSocket在线，A发送audio请求 | A收到success及call_id，B收到同一call_id的call.incoming |
| 3 | B主动关闭WebSocket但保留登录及绑定，等待服务器移除在线索引 | 不用注销/撤销设备来模拟离线 |
| 4 | A发起新请求，使用新的request_id | 服务端记录APNs发送结果，B的PushKit收到JSON并及时展示CallKit |
| 5 | B有多台有效设备，分别保持在线/离线 | 在线走WebSocket，离线且有有效VoIP绑定的设备收到来电推送 |
| 6 | 设备没有有效VoIP绑定 | 离线设备不会收到推送；A仍可能得到成功，这不是送达保证 |

使用真机并测试与绑定相符的sandbox/production环境。首次在线联调让A、B连接同一服务器进程；当前在线索引与CallMap都是进程内数据，不能把单进程成功当作跨进程路由已完成。

服务端观察命令：

```bash
sudo journalctl -u cpp-backend-test.service -f -o cat
```

| 日志事件 | 含义 |
|---|---|
| push_enqueued | 已排入WebSocket Worker，尚非客户端收到 |
| apns_accepted | Apple返回成功，尚非手机显示 |
| apns_rejected | 查看status和reason，核对token、环境、Topic及密钥 |
| apns_transport_failed | HTTP/TLS/网络发送失败 |
| call_voip_send_failed | 单条离线绑定发送失败，其他任务继续 |
| call_voip_enqueue_failed | 业务线程池未接收该任务，通话记录仍可能已成功保存 |

### 29.8 当前限制与测试收尾

- Pool仅在创建时判断在线。看似在线却收不到、在线判断后断线，目前不会转VoIP；没有送达ACK和延迟补发。
- 服务端设置30秒响铃截止时间，并由计时线程每轮等待1秒检查Ringing通话；超时后发送call.timeout，异步落库成功后清理CallMap。检查可能延迟，不保证精确在第30秒通知。详见第29.14节。
- 已实现单进程内B多设备抢接及其他在线设备的call.callpicked通知；主叫取消和被叫拒接已通过call.endCall接入；握手和SDP/ICE已接入透传；仍无断线恢复、通话忙线和持久化推送重试。CallKit测试界面需本地清理；不要发送额外VoIP推送模拟取消。
- 当前没有通话业务级好友/忙线检查；调用者身份和设备有效性检查不能代替这些规则。
- VoIP任务发送前检查通话快照，不保证检查到APNs发送之间的状态变化完全无竞争；绑定也可能在查库后发生切号或撤销，本轮不具备严格发送栅栏。
- 每次发起请求会创建新记录；显式call.endCall后异步更新数据库，确认成功才清理对应CallMap。未主动结束、落库失败或进程提前退出仍会留下记录；服务重启只清空内存，不自动修复数据库。
- 目前通过的是隔离模拟检查，未完成完整Linux构建、真实数据库及真机端到端验收。在线WebSocket及离线VoIP来电已由用户真机确认；接听及结束流程仍需完整Linux/数据库/真机验收，媒体协商待实现。


### 29.9 接听接口与接听后的客户端流程

**现在可以测试“B接听抢接成功 → A获知接听设备 → B其他在线设备关闭弹窗”。成功状态是Connecting（连接中），还没有SDP/ICE转发或音视频接通。**

B从call.incoming中保存call_id。若由PushKit唤醒，先按第29.6节及时报告CallKit，并行恢复认证WebSocket；用户提前点击接听时，本地保存待接听动作，待连接认证可用后发送一次请求，不要重新调用call.requestCall。

客户端实现顺序应为：

```text
收到PushKit VoIP
    ├─ 及时向CallKit报告来电，并正确完成PushKit回调
    └─ 主动恢复当前被叫账号的认证WebSocket（已有可用连接则复用）
          ↓
       握手成功，启用call.incoming / call.answered / call.callpicked事件处理
          ↓
       用户点击接听 → 通过该连接发送call.answerCall
```

用户若在握手完成前点击接听，只保留一个待发送动作，连接认证完成后发送一次；连接失败不能显示接听成功。其他B设备也应在VoIP唤醒后主动建连，才能及时收到call.callpicked并结束自身来电。**建立连接只能让设备具备接收后续通知的条件，不保证补收到建连前已发生的抢接结果**；当前仍需要本地超时和清理，不能用额外VoIP推送替代取消通知。

#### B发送call.answerCall

消息本身为WebSocket文本JSON，字段在顶层：

```json
{
  "type": "call.answerCall",
  "authorization": "Bearer <B_ACCESS_TOKEN>",
  "request_id": "88888888-8888-4888-8888-888888888888",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "receiver_device_id": "44444444-4444-4444-8444-444444444444"
}
```

| 字段 | 要求 |
|---|---|
| request_id | 本次接听操作的非零UUID，独立于A发起来电时的请求编号 |
| call_id | 沿用来电通知中的通话编号，不新建 |
| receiver_device_id | 当前B设备的有效UUID，必须匹配当前WebSocket Session |
| authorization | B当前账号的Access Token；不能使用A的Token |

不需要发送receiver_id、caller_id、caller_device_id或call_type。receiver_id从认证结果取；Pool还会确认当前用户是原通话被叫、接听设备在该通话创建时的有效设备列表中、状态仍是Ringing且未到30秒截止时间。单进程内这些检查和Ringing→Connecting更新在同一条通话锁内完成，只有一个设备成功。

#### B接听设备收到结果

```json
{
  "type": "call.answerCall.result",
  "success": true,
  "request_id": "88888888-8888-4888-8888-888888888888",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

B成功后停止本机响铃，切到“正在连接”，保留该call_id和本机设备身份。按CallKit规则完成接听action及后续音频会话管理；不要显示已建立媒体，也不要开始按实际通话计时。此时Pool已记录胜出设备；接听不会直接写数据库，后续结束时才异步保存已有的接通时间（若存在）。

失败示例：

```json
{
  "type": "call.answerCall.result",
  "success": false,
  "request_id": "88888888-8888-4888-8888-888888888888",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "error": {
    "code": "call_answer_unavailable",
    "message": "Call cannot be answered"
  }
}
```

| error.code | 当前含义与客户端处理 |
|---|---|
| invalid_request | 缺少字段、类型错误、UUID无效或全零，修正请求 |
| session_device_mismatch / device_do_not_match_session | 设备/账号与Session不符，核对当前登录身份 |
| 通用认证错误 | 沿用原WebSocket Token处理；只有明确在认证阶段拒绝的请求才可在刷新后重新提交 |
| call_answer_unavailable | 通话不存在、用户/设备不符、超时或已经不在Ringing；统一失败，不能据此断言一定被其他设备接听 |
| call_answer_failed | 回调缺失或处理异常；可能已改变状态但通知失败，不能直接认定未接听 |
| server_busy | 接听任务入队失败，响应可能不含request_id/call_id |

当前**不支持接听幂等重试**：同一胜出设备重复提交，也因状态已为Connecting返回call_answer_unavailable。客户端应禁止重复点击、协调CallKit/UI两个入口只发送一次；成功状态不要被重复请求的失败覆盖。超时或断线丢失响应时结果不确定，受限状态查询见29.15，不要无限重试或自动创建新通话。尚无足够信息判断answeredElsewhere的失败，可做通用本地测试清理；只有明确收到其他设备接听通知才按该语义结束。

#### A原主叫设备收到call.answered

```json
{
  "type": "call.answered",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "receiver_device_id": "44444444-4444-4444-8444-444444444444"
  }
}
```

A核对call_id为当前呼叫，停止回铃，保存胜出receiver_device_id，显示“正在连接”。使用第29.11节的call.handshake和call.signal向该设备交换握手与加密SDP/ICE，不另造消息类型。此通知仅投递到发起通话的A设备，不广播A的全部设备。

#### B其他在线设备收到call.callpicked

注意type的实际拼写是**call.callpicked**：

```json
{
  "type": "call.callpicked",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "receiver_device_id": "44444444-4444-4444-8444-444444444444"
  }
}
```

其他B设备按call_id关闭自己的来电UI；CallKit使用answeredElsewhere语义结束该来电。receiver_device_id指胜出设备，不是当前接收通知的设备。该通知只通过WebSocket投递，没有VoIP取消补发或离线保存；设备若仍离线/重连后漏收，当前只能依赖本地清理，尚无服务器状态补取。

#### 时序、测试与边界

```text
B1点击接听 → call.answerCall
服务器对该通话原子判定：Ringing → Connecting，记录B1
    → A收到call.answered
    → B2、B3等其他在线设备收到call.callpicked
    → B1收到call.answerCall.result，success=true
```

服务器先安排通知，再生成B1成功响应；不同Worker和网络之间没有全局到达顺序保证。各端按call_id处理，并允许结果/通知先后交错或重复；不要等待其他设备确认关闭后才显示连接中。通知投递成功不是对方已收到，通知失败也不会撤销已抢接状态。

建议使用A和B1/B2三台设备测试：正常接听、B1/B2同时抢接（一个成功）、超过30秒接听（失败）、非被叫设备请求（拒绝）、重复点击（不得新建通话）。确认A拿到胜出设备，另一台在线B设备关闭弹窗。A、B必须路由到同一进程拥有的通话状态；当前不是跨进程原子抢接。

接听成功后仍为Connecting；信令见第29.11节，双方就绪上报和Calling转换见第29.12节；结束接口及其通知、时长字段和异步落库见第29.10节。


### 29.10 结束、拒接和取消：call.endCall（2026-12-08）

#### 客户端提交格式

A取消未接听呼叫、B拒接来电、A或胜出B设备结束Connecting/Calling，都发送同一条WebSocket请求：

```json
{
  "type": "call.endCall",
  "authorization": "Bearer <当前操作者ACCESS_TOKEN>",
  "request_id": "99999999-9999-4999-8999-999999999999",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "device_id": "44444444-4444-4444-8444-444444444444"
}
```

消息字段在顶层，不套内部payload包装。request_id是这次结束操作的非零UUID；call_id沿用原通话；device_id是当前操作设备，必须匹配当前已认证WebSocket。**这里字段叫device_id，不是receiver_device_id，也不是sender_device_id。** 用户身份从Access Token取得；不要提交sender_id、状态、结束时间、duration或reason来控制服务器判断。

#### 服务器状态转换和权限

| 原状态 | 允许的操作设备 | 结果 | end_reason落库值 |
|---|---|---|---|
| Ringing | A的原主叫设备 | A取消，整通电话结束 | cancelled |
| Ringing | B在该通话目标列表中的任一设备 | B拒接，整通电话结束，不只关闭这台设备 | refused |
| Connecting / Calling | A的原主叫设备或B已抢接成功的设备 | 挂断，整通电话结束 | hangup |
| CallEnded / 已从Map删除 / 不存在 | 任意设备 | 返回call_end_unavailable，不重复结束 | 不重新写入 |

用户和设备必须同时匹配；B其他未胜出的设备不能结束已进入Connecting/Calling的通话。检查和状态修改在该通话记录锁内完成，与抢接竞争同一把锁：拒接/取消先成功则后续接听失败；抢接先成功则之后按Connecting权限判断，其他B设备不能再拒接整通电话。

当前EndCall不额外检查ring_deadline，因此超过30秒但仍停留在Ringing的记录，合法设备仍可显式结束；不要把接听超时规则误套为结束接口拒绝规则。

#### 发起结束请求的设备收到结果

```json
{
  "type": "call.endCall.result",
  "success": true,
  "request_id": "99999999-9999-4999-8999-999999999999",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

成功表示内存通话已进入CallEnded、同步通知投递流程完成，不保证对方收到，不表示数据库已保存。数据库任务入队/执行失败也不把这个结果改为失败。结束通知可能先于本响应到达；客户端按call_id与request_id分别管理终态和请求状态。

失败示例：

```json
{
  "type": "call.endCall.result",
  "success": false,
  "request_id": "99999999-9999-4999-8999-999999999999",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "error": {"code": "call_end_unavailable", "message": "Call cannot be ended"}
}
```

| error.code | 解析/处理 |
|---|---|
| invalid_request | 缺字段、类型错误、UUID格式错误或全零 |
| session_device_mismatch / device_do_not_match_session | 当前设备或账号与WebSocket身份不符 |
| missing_authorization / invalid_access_token / access_token_expired / accessToken_do_not_match_session | 走现有认证处理；确认在认证阶段拒绝才可在刷新后重新提交 |
| call_end_unavailable | 不存在、已结束、已清理、用户/设备无权操作或状态不允许；不能据此精确判断是哪一种 |
| call_end_failed | 回调缺失或异常；可能状态已结束但通知投递异常，不能当成通话仍进行中 |
| server_busy | 结束业务Task未入队；响应可能不含request_id/call_id |

解析早期错误也可能不带request_id，认证可能返回通用type=error。**当前结束接口不幂等**：成功后重发（即使request_id相同）通常会返回call_end_unavailable。不要自动无限重试，不要因重复请求失败恢复已结束UI。超时/断线导致响应丢失时结果不确定，现在可按29.15使用受限状态查询，仍无离线事件补取。

#### 响铃阶段的通知：按接收角色解析

| 谁操作 | 谁收到 | JSON顶层type | 客户端动作 |
|---|---|---|---|
| B1拒接 | B1 | call.callrefuseAccepted | 确认本机拒接，结束本地来电 |
| B1拒接 | A原主叫设备 | call.refused | 显示对方拒接，停止回铃 |
| B1拒接 | B其他目标设备 | call.refusedInOtherDevices | 显示其他设备已拒接并关闭来电 |
| A取消 | A原主叫设备 | call.callrefuseAccepted | 确认本机取消，停止呼叫 |
| A取消 | B全部目标设备 | call.callerEndedTheCall | 显示主叫取消，关闭来电 |

**大小写及拼写必须原样匹配**，尤其call.callrefuseAccepted、call.refusedInOtherDevices、call.callerEndedTheCall。call.callrefuseAccepted同时用于A取消和B拒接，只确认当前操作；客户端结合本地角色/待结束操作解释，不要一律显示“被叫拒接”。

这五种消息的payload结构相同，仅type不同，例如：

```json
{
  "type": "call.refusedInOtherDevices",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666"
  }
}
```

这些通知没有request_id、duration、reason或操作人字段。不能按call.answerCall.result的顶层字段方式解析；从payload.call_id找到本地通话，停止响铃、移除待接听动作并进入本地终态。其他设备拒接不是answeredElsewhere，不要沿用call.callpicked的“已在别处接听”文案；CallKit按真实结束语义处理。收到服务器结束通知后只做本地清理，不再回发call.endCall形成循环。

所有通知只向各目标设备当前在线WebSocket投递，离线者不会收到，也没有额外VoIP取消推送或持久化通知重放。

#### Connecting / Calling阶段：call.ended

原主叫设备和胜出B设备都收到：

```json
{
  "type": "call.ended",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "duration": 65
  }
}
```

duration为非负整数，单位秒，取整后的服务端时长；未设置connected_at时为0。只有双方通过call.connected报告就绪后才设置connected_at；此前结束为0，不能从接听成功就推断产生了通话时长。Ringing阶段的五种通知不含duration，不要把缺字段视为协议错误。

此阶段没有额外call.callrefuseAccepted，发起者也收到call.ended和自己的call.endCall.result。双方停止本地采集/播放、关闭媒体连接（若客户端已创建）、停止计时、清理UI并结束CallKit。该通知不包含挂断人或reason，不能区分哪一方主动挂断；也不发给B其他未胜出设备。

#### 客户端本地状态与乱序规则

推荐本地状态由客户端自行命名，如Ringing/Connecting/Ending/Ended；Ending不是服务端新增枚举。

```text
本机点击拒接/取消/挂断
    → 本地立即停止响铃或媒体，进入Ending，发送一次call.endCall
    → 收到成功结果或适用结束通知 → Ended

收到对端/其他设备结束通知
    → 按call_id本地清理 → Ended，不回发结束请求
```

- 统一维护以call_id为键的通话对象；请求结果用顶层call_id/request_id，通知用payload.call_id。
- 结束处理必须本地幂等：相同通知、通知+成功响应都只清理一次；不重复完成CallKit action。
- 已Ended后，迟到的call.answered或call.callpicked不能让通话回到Connecting。保留短期已结束ID用于去重；收到迟到PushKit仍须履行系统来电处理要求，再正确结束，不能简单忽略回调。
- UI点击与CallKit结束动作统一到一次本地结束流程，避免产生两次请求。明确的输入错误修正后再提交；结果不确定时保持本地清理，不无限重放或自动恢复媒体。
- 接听/结束的通知在解锁后投递，不保证不同线程/Worker上的全局到达顺序；客户端终态不能被迟到非终态覆盖。
- 所有决定仍为进程内状态；多进程需让同一call_id进入拥有它的进程，当前没有跨进程通话路由/恢复。

#### 异步落库与内存清理

EndCall在记录锁内计算结束结果，锁外投递业务池 → CallService::finishCall → CallRepository::finishCall，更新app.call_records：

| 字段 | 内容 |
|---|---|
| ended_at | 服务器结束时的实际日期时间，TIMESTAMPTZ |
| connected_at | 若内存有接通时间则转换保存；否则不填，已有数据库值保留 |
| duration_seconds | 单调时钟计算的整秒时长；未接通为0 |
| end_reason | cancelled（A响铃时取消）/ refused（B响铃时拒接）/ hangup（Connecting或Calling结束） |

数据库确认更新成功后，服务端独占Map锁并核对对象身份，再删除对应call_id。数据库失败、更新未确认或任务入队失败时保留CallEnded内存记录，当前没有自动重试。此保留记录不会重新进入响铃或可接听状态；重新发送call.endCall也不会自动重投落库任务。SQL允许相同结束数据任务再次写入，但这不等于客户端请求幂等。

客户端不需要等待落库回执，也没有这样的回执接口。日志call_end_save_failed、call_end_save_not_confirmed、call_end_enqueue_failed由服务端排查；响应成功不证明历史记录已持久化。当前已实现Ringing阶段的自动超时结束（第29.14节）；仍无Connecting等待超时、进程崩溃恢复和持久化任务队列。

#### 联调验收

1. B1响铃时拒接：B1收到确认，A收到refused，B2在线时收到refusedInOtherDevices，全部本地终止。
2. A响铃时取消：A收到确认，所有在线B设备收到callerEndedTheCall。
3. 接听进入Connecting后A或胜出B挂断：双方收到call.ended（当前通常duration=0）；其他B设备不能挂断。
4. B1/B2并发拒接、或接听与拒接并发：只有一个合法终态/抢接转换先成功；重复结束失败不能使UI复活。
5. 非参与用户、A其他设备、未胜出B设备在Connecting请求结束：拒绝，不改变原通话。
6. 查询call_records，确认ended_at、duration_seconds、end_reason；正常数据库成功后内存记录删除。真实数据库约束/权限需在部署环境确认。
7. 模拟数据库或队列失败：客户端仍结束，服务端日志报错并保留终态记录；不期待自动重试或新的客户端通知。

本轮复核通过解析、结束通知、Service/Repository参数与任务清理的隔离检查；完整Linux构建、真实SQL执行和真机结束场景仍需验收。


### 29.11 Noise握手与统一SDP/ICE转发（2026-12-08）

现已接入call.handshake和call.signal，接法均为Dispatcher认证解析 → Worker提供的回调 → Pool核对参与设备 → 锁外WebSocket转发。不查库、不保存握手/SDP/ICE、不转发authorization；成功仅表示通过检查并尝试投递，不代表对端收到、解密成功或媒体接通。没有离线补取、自动重发或幂等去重。

握手入口call.handshake要求request_id、call_id、device_id、authorization和packet_base64，不要求step/flag；仅允许Connecting。客户端用Noise库执行握手、核对设备身份和上下文；服务器不验证Noise消息语义，不标记握手完成。

SDP offer/answer及ICE共用以下请求，直接发送JSON本身：

```json
{
  "type": "call.signal",
  "authorization": "Bearer <ACCESS_TOKEN>",
  "request_id": "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "device_id": "22222222-2222-4222-8222-222222222222",
  "signal_type": "offer",
  "packet_base64": "AQID"
}
```

signal_type只能为offer、answer、ice，大小写固定。request_id/call_id/device_id必须是有效非零UUID，device_id匹配Session；发送用户从认证取得。packet_base64使用标准带padding的Base64规则（长度须为4的倍数；恰好整组时无需=），解码后非空且最多64KiB。AQID仅表示格式示例的三个字节，不是真实密文；实际上传Noise握手完成后加密的信令封包，Base64本身不提供加密。

Pool仅允许原主叫设备与胜出被叫设备互发：A→B1、B1→A。call.signal允许Connecting和Calling（为后续候选/重新协商预留），但不改变服务器状态；接听、握手成功、SDP交换均不自动设置connected_at。offer/answer是SDP协商，不是身份公钥交换。

发送者收到：

```json
{
  "type": "call.signal.result",
  "success": true,
  "request_id": "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa",
  "call_id": "66666666-6666-4666-8666-666666666666"
}
```

对方收到：

```json
{
  "type": "call.signal",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "sender_device_id": "22222222-2222-4222-8222-222222222222",
    "signal_type": "offer",
    "packet_base64": "AQID"
  }
}
```

转发通知没有request_id/signal_id，不是逐条对端收讫回执。客户端核对call_id和sender_device_id为预期对端，先由密码层验证/解密，再按signal_type处理。建议将call_id、双方设备、方向和signal_type绑定到认证加密上下文，避免类型/通话替换；具体密文格式、nonce/计数器约定仍需两端统一，不由服务器生成。

加密前的内容可按下表约定（这不是直接发送给服务器的明文）：

| signal_type | 解密后的内容及处理 |
|---|---|
| offer | {type:offer,sdp:...}，调用WebRTC设置远端描述，再生成answer |
| answer | {type:answer,sdp:...}，设置远端answer |
| ice | candidate、sdpMid、sdpMLineIndex等候选字段，调用addIceCandidate；未设置远端描述时先排队 |

服务器不验证密文内部字段；客户端应验证外层类型与解密内容一致。ICE收集结束标识及ICE重启代次需两端明确约定，不能把空packet_base64当结束标识。

错误使用call.signal.result、success=false、error.code/message；解析/认证早期错误可能缺少关联字段或为type=error。invalid_request表示类型/UUID/Base64错误；call_signal_unavailable表示通话不存在、状态不允许、设备不属于双方或目标设备为空；call_signal_failed表示回调/转发异常；server_busy表示任务未入队。Session/Token错误沿用已有机制。握手对应call.handshake.result以及call_handshake_unavailable、call_handshake_failed。

当前业务Task可能并行执行，**尚无同一通话信令的严格排序队列**。双方本地串行处理Noise/信令；握手按固定A发起、B响应流程推进，不能靠服务器成功回执当Noise成功。若密码层要求严格消息序号，客户端封包/重排必须正确处理网络转发乱序，或后续补服务端顺序队列后再作为完整可靠信令验收。不要因为SDP/ICE透传已接通就认为音视频握手、防重放、重连恢复都已经完成。

本轮解析边界检查和Pool双向路由隔离检查通过，依赖中的UUID/Base64/网络发送为模拟；完整Linux构建及两台设备的加密/WebRTC联调仍待验收。


### 29.12 双方连接就绪：call.connected（2026-12-08）

客户端应在本机WebRTC PeerConnection进入connected、完成本次通话所需身份/密钥校验后上报；不是收到SDP、Noise握手完成或ICE刚开始检查就上报。本接口只接收认证参与设备的声明，服务器不能独立证明手机媒体真的正常。

```json
{
  "type": "call.connected",
  "authorization": "Bearer <ACCESS_TOKEN>",
  "request_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "device_id": "22222222-2222-4222-8222-222222222222",
  "ok": true
}
```

直接发送顶层JSON。UUID须有效且非零；device_id匹配当前Session；ok必须是布尔true，不接受false、1或字符串。用户身份从认证结果取得，不能上传用户ID或双方flag来替别人确认。仅A原主叫设备、B胜出接听设备可上报，Ringing/CallEnded/不存在的通话均拒绝。

第一个就绪设备收到：

```json
{
  "type": "call.connected.result",
  "success": true,
  "request_id": "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "waiting_for_peer": true,
  "state": "connecting"
}
```

这表示本机就绪已记录、等待另一端；Pool分别设置caller_connected或receiver_connected。任何一端先到都可。不要把这次success=true当成整通通话已进入Calling。

第二端上报后，服务器在同一条记录锁内确认两个flag均true，设置state=Calling、首次记录steady_clock的connected_at，然后锁外向A原主叫设备和B胜出设备各发送一次：

```json
{
  "type": "call.established",
  "payload": {
    "call_id": "66666666-6666-4666-8666-666666666666",
    "state": "calling"
  }
}
```

第二端的请求结果为：

```json
{
  "type": "call.connected.result",
  "success": true,
  "request_id": "cccccccc-cccc-4ccc-8ccc-cccccccccccc",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "waiting_for_peer": false,
  "state": "calling"
}
```

两端收到call.established，或自己收到state=calling的成功结果后，可将本地业务状态转为通话中。媒体无需等待服务器回执才传输；通知是业务状态/服务端计时的统一点。通知未携带绝对开始时间，客户端按接收时开始UI计时可能有小偏差；结束的duration以服务端值为准。

规则和异常：

- 单方重复上报返回等待；已Calling时同一合法端重复上报返回calling，不重新设置connected_at、不再次广播。Ended或Map已删除后返回失败，不能复活通话。
- 回复type=call.connected.result，失败含success=false和error.code/message。invalid_request表示格式/ok错误，call_connected_unavailable表示通话/状态/身份不适用，call_connected_failed表示处理异常，server_busy表示任务未入队；Token/Session失败沿用已有处理，关联字段可能缺失。
- 前一端的等待响应可能晚于双方就绪通知到达；本地Calling不能被迟到state=connecting降级。若call.ended先到，迟到call.established或成功回执也不能复活本地终态。
- 通知投递异常记录call_established_notify_failed，不回滚Calling；没有离线重放或自动重广播。合法端可在超时后有限重报自身就绪获取当前结果，但这不是通话状态查询，结束后仍会失败。
- 没有双方就绪等待超时、掉线自动降级或新的连接代次；断线重连不能重复开始计时，后续若需要重建一轮媒体连接应另设计代次协议。
- connected_at从第二端首次就绪开始计时；EndCall沿用它计算duration，结束时异步保存connected_at、ended_at和时长。就绪阶段不立即查库或落库。

本轮20项解析边界隔离检查，以及单方等待、B先到、双线程同时上报、重复不重计时、终态拒绝、通知失败不回滚检查通过；未完成完整Linux构建和真机连接就绪验收。


### 29.13 iOS客户端完整实施指南：Noise、WebRTC、权限与自动状态管理

本节是客户端开发要求，基于第29.3～29.12节已经存在的服务器接口。服务器已具备消息透传和业务状态转换，**没有替客户端安装Noise/WebRTC库、验证设备公钥、执行媒体协商或启动摄像头/麦克风**。下面定义的客户端封包规范也需要客户端实际实现，不能把文档存在视为代码已经完成。

#### A. 客户端组件和依赖

建议建立一个按call_id管理的CallCoordinator（Swift actor或专用串行队列），统一接收UI、CallKit、PushKit、WebSocket及WebRTC回调。组件职责：

| 组件 | 必须实现的职责 |
|---|---|
| CallCoordinator | 状态转换、角色/账号/设备核对、去重、超时、串行自动推进、统一结束 |
| NoiseSession | 握手读写、静态身份绑定验证、双向CipherState、计数器/密钥清理 |
| WebRTCSession | PeerConnection、SDP、ICE、音视频轨道、远端渲染、连接回调 |
| MediaPermissionManager | 麦克风/摄像头权限、前后台可用性、授权拒绝后的UI |
| CallKitBridge | 报告来电、Answer/End action及音频激活/停用回调 |
| SignalingTransport | 已有认证WebSocket及call.*消息解析，不持有媒体或私钥 |

客户端必须引入原生WebRTC iOS SDK和支持Noise XX的成熟库。固定依赖版本/来源，用SPM、CocoaPods或审核后的XCFramework按实际包支持方式集成；本文不假设某个未经验证的Swift包存在。若需要C库桥接，封装在NoiseSession内。不能用自己写的X25519几次调用代替完整Noise状态机，也不能把libsodium的crypto_kx直接当Noise XX。

Noise库验收：支持Noise_XX_25519_ChaChaPoly_SHA256、初始化prologue、读写三条握手消息、获取/验证对端静态公钥、区分握手完成与普通读写成功、获得两个方向的transport状态、验证失败终止、清除临时私钥。先用固定测试向量验证两端互通，再接服务器。WebRTC固定同一套编解码/Unified Plan配置，避免一端依赖更新导致行为不一致。

#### B. 权限与音频会话：什么时候允许真正采集

Info.plist加入本地化的NSMicrophoneUsageDescription、NSCameraUsageDescription。前台首次进入通话功能时进行权限说明并按需要申请；检查AVCaptureDevice.authorizationStatus(for: .audio/.video)，notDetermined时requestAccess，denied/restricted不反复弹请求，提供设置入口。**语音通话只申请麦克风，视频通话才申请摄像头；不能因收到VoIP或WebSocket来电就直接开启采集。** [Apple媒体授权](https://developer.apple.com/documentation/avfoundation/requesting-authorization-to-capture-and-save-media)

| 时机 | 允许的动作 |
|---|---|
| A主动拨号前 | 在前台确认用户选择audio/video并申请对应权限；拒绝则不发起或由用户明确选择降级 |
| B收到来电、尚未接听 | 及时报告CallKit、主动建连、准备状态；不自动启动摄像头或录音 |
| B按下接听 | 验证已授予所需权限；没有权限且无法在当前系统状态完成授权时，按CallKit规则失败/结束并提示前台处理，不无限等待 |
| B抢接成功 / A获知胜出设备 | 创建PeerConnection和轨道，启动Noise；实际音频采集/播放等待CallKit音频激活及应用门禁 |
| 需要发送本地视频 | 用户同意视频、摄像头权限已获准、App/系统允许采集后，启动RTC摄像头采集器 |
| Ended、拒接或取消 | 立刻停止采集、释放媒体和密钥，不等待服务器落库 |

CallKit模式下将AVAudioSession配置为适合双向通话的playAndRecord及voiceChat/videoChat模式，路由/蓝牙选项按所选SDK与系统版本配置。协调RTCAudioSession（如使用useManualAudio），初始关闭实际音频单元；在provider(_:didActivate:)将激活事件交给WebRTC并在权限/通话状态满足后启用音频，在didDeactivate中停用。不要在每次WebSocket消息处理里反复setActive(true)，避免与CallKit争抢。所有UI和CallKit action需在要求的队列/生命周期内完成；失败分支也必须完成或fail该action。[Apple激活回调](https://developer.apple.com/documentation/callkit/cxproviderdelegate/provider(_:didactivate:))、[WebRTC RTCAudioSession接口](https://webrtc.googlesource.com/src/+/eddc465338ebef0993ffc71f607a1b6e6d6f070e/sdk/objc/components/audio/RTCAudioSession.h)

将“创建音轨/视频轨道”和“实际采集设备启动”分开。Offer/Answer前准备好需要协商的轨道/transceiver，但权限、接听及音频会话未就绪时保持采集门禁关闭；不能等双方call.established后才添加初始轨道，否则会漏掉初始SDP协商。摄像头后台/锁屏访问取决于系统和设备能力，第一版前台开启摄像头、后台停止视频采集，音频按系统规则继续；后续有需求再检测多任务摄像头支持并适配，不能假设VoIP后台模式就能随时开启摄像头。[Apple后台摄像头限制](https://developer.apple.com/documentation/avfoundation/avcapturesession/interruptionreason/videodevicenotavailableinbackground)

**当前协议缺口：call.incoming没有call_type。** 初始CallKit只显示通用来电；不要猜测它是视频。第一轮先验收audio；视频可以在身份认证且解密后的offer内容中携带media_kind，并由B明确同意后开启摄像头，设置hasVideo等UI信息。若要在响铃前区分视频，需后续给WebSocket和VoIP通知增加同一版本的字段，本节没有修改服务器通知。

#### C. 自动管理接听后的状态，不让用户手动点“握手/交换ICE”

本地可用以下细分状态，名字不要求与服务器枚举一致：

```text
Incoming/OutgoingRinging
  → AnswerPending / WaitingForSelectedDevice
  → NoiseHandshaking
  → NegotiatingSDP
  → ConnectingTransport
  → LocalReadyWaitingPeer
  → InCall
  → Ending → Ended
```

创建/连接回调必须回到同一CallCoordinator串行执行。每次异步回调检查call_id及本地generation（实例代次），已Ended或已被新对象替换则丢弃业务动作并清理资源；Ended是不可逆终态。本地generation不是现有服务器字段，不要擅自添加必须由服务器解析的参数。

| 输入事件 | 自动动作 |
|---|---|
| B收到call.incoming/PushKit | 复用或恢复认证WebSocket、按call_id去重、报告CallKit；预建轻量本地对象 |
| B用户接听 | 发送一次call.answerCall；若socket未认证则暂存一个待发送动作 |
| B收到answer结果success=true | 标记自己是胜出设备，建立Noise响应方和WebRTC对象；不能显示已通话 |
| A收到call.answered | 固定胜出B设备，建立Noise发起方和WebRTC对象，自动发送Noise消息1 |
| call.callpicked | 非胜出B设备终止来电和所有准备任务，CallKit answeredElsewhere；不参与Noise |
| call.handshake | 核对call/device并交给NoiseSession，按其状态自动生成下一条握手消息 |
| Noise完成并验证身份 | A生成offer；B等待解密offer，不能双方同时生成初始offer |
| 本地ICE candidate回调 | 若Noise尚未完成先有界暂存；完成后加密，通过call.signal/ice发送 |
| call.signal | 经排序与认证解密后交给WebRTC，不把*.result当远端数据 |
| 本机PeerConnection connected | 条件满足后上报一次call.connected，ok=true |
| 等待结果 | waiting_for_peer=true仅表示自己就绪，不重建PeerConnection、不重复Noise握手 |
| call.established或成功state=calling | 进入InCall，开始业务UI计时；媒体不必等待这个通知才传输 |
| 结束类通知/本地主动结束 | 统一进入Ending/Ended，完整清理，见第29.10节 |

不同设备回执没有全局顺序保证：B的Noise消息可能先于B的answer结果到达，先暂存，不创建第二条通话；A的call.answered也可能先于A的requestCall结果，暂存到call_id与当前拨号绑定后再推进。不要依据未知call_id的推送直接启动摄像头。调用成功与通知都只触发同一次状态转换；迟到waiting响应不能把InCall降级，迟到answered/established不能复活Ended。

#### D. Noise握手与身份绑定

角色固定：A为initiator，胜出的B1为responder。每通call_id创建新的Noise实例和临时密钥，不复用聊天Double Ratchet状态，不领取聊天一次性预密钥来给每条通话信令加密。使用固定套件Noise_XX_25519_ChaChaPoly_SHA256，不接受对方任意降级算法。

通过现有/user_devices获取身份公钥与protocol_suite，必要时/get_device_key_bundle获取带签名资料，并按现有客户端密码协议验证。当前示例suite是X25519/XEdDSA体系，不能把32字节长度相同当成Ed25519或Noise静态密钥可直接互用。Noise对端静态公钥必须与已信任的设备身份绑定：兼容时经明确审查复用对应静态身份；否则用现有受信任签名机制认证专用Noise公钥，并在握手payload中传递绑定证据。不要改聊天预密钥角色或发送私钥。未知/变化的身份按现有信任策略确认，不能静默接受服务器刚发来的公钥就宣称抗服务器替换攻击。

绑定未设计/验证完成前，Noise只证明对方持有某把私钥，不证明对方就是预期用户。本节不宣称现有iOS已实现该绑定，也不新增服务器公钥登记接口。

双方使用完全相同的prologue字节。建议本客户端版本固定为以下有序JSON数组的紧凑UTF-8编码，UUID小写、无空格、固定顺序；每项都从已确认的通话上下文取值：

```json
["call-signal-v1","66666666-6666-4666-8666-666666666666","77777777-7777-4777-8777-777777777777","22222222-2222-4222-8222-222222222222","33333333-3333-4333-8333-333333333333","44444444-4444-4444-8444-444444444444"]
```

数组依次为协议标签、call_id、A用户、A设备、B用户、B胜出设备。B设备不根据A的任意包改变身份；A的目标必须与call.answered一致。Noise握手包是库生成的原始二进制，直接Base64后走call.handshake，不添加step/flag、不自制公钥拼接格式：

```text
A WriteMessage → 消息1 → B ReadMessage
B WriteMessage → 消息2 → A ReadMessage
A WriteMessage → 消息3 → B ReadMessage
两端完成握手与静态身份验证 → 使用Noise Split所得双向transport状态
```

A创建消息3后可进入本地transport状态，但B必须先处理并验证消息3；提前到达的call.signal先有界暂存。任何握手/身份/认证失败都停止媒体准备并通过call.endCall清理，不降级到明文、不回退到聊天棘轮。服务器handshake.result.success只表示尝试转发，不是Noise成功。[Noise规范](https://noiseprotocol.org/noise.html)

#### E. 当前服务端会乱序：客户端信令封包v1

**下面是本节要求两端一起实现的客户端profile，不是服务器新增字段。** 服务端将packet_base64当不透明字节；原有“直接Base64裸Noise transport密文”的客户端必须一起升级，不能两端混用。握手仍采用D中的裸Noise握手包。

服务端业务Task可能乱序，Noise默认transport读写通常按隐含nonce顺序工作。因此call.signal的packet_base64解码后，约定为：

```text
8字节无符号大端序seq  ||  Noise加密后的transport消息
```

每个发送方向独立seq，从0开始严格递增，调用一次Noise transport写入产生一份密文；接收方按seq缓存，只把下一条连续密文交给Noise库读取。明文内部也包含相同seq和上下文，解密后逐项核对；seq是十进制字符串，避免跨语言数字精度差异。示例加密前offer：

```json
{
  "v": 1,
  "seq": "0",
  "call_id": "66666666-6666-4666-8666-666666666666",
  "sender_device_id": "22222222-2222-4222-8222-222222222222",
  "signal_type": "offer",
  "body": {"type": "offer", "sdp": "v=0\r\n...", "media_kind": "audio"}
}
```

answer的body为type=answer和sdp；ice的body包含candidate、sdpMid、sdpMLineIndex。外层call.signal的signal_type必须与认证解密后的值一致，call_id和发送设备也必须一致，失败则终止此轮信令。seq前缀本身不可信，只有解密成功并与明文seq一致后才算接受；不要因看见大seq就无限分配缓存或跳过库的nonce。

已成功消费过的seq丢弃；等待缺号时设有界缓存（第一版可限制128包/总1MiB、缺号等待5秒，按实际网络调优），越界/超时终止本次通话，不把后续密文直接喂给预期nonce不同的Noise状态。不要盲目重试加密写入、重置nonce或复用同nonce加密不同数据；若以后重传，只能按明确定义重发原密文字节并做去重。当前没有对端消息ACK或自动补包协议。

客户端v1将加密前单条JSON限制为32KiB，给加密标签及seq前缀留足空间；服务器解码后上限仍为64KiB，Noise库本身上限也需遵守。超限报错结束，不在未定义协议下自行分片。服务端request_id只关联发送结果，接收通知没有request_id/signal_id；接收排序依靠这个封包seq。此profile需通过两端对照测试后才可宣称可靠加密信令；更高层可靠重连/ICE代次不在本轮。

#### F. WebRTC自动协商顺序

PeerConnection必须配置可用的STUN/TURN。仅同Wi-Fi成功不能证明公网可用；第一版应具备带短期凭据的TURN配置并测试强制relay。当前服务器没有提供TURN凭据或ICE服务器配置接口，客户端从部署方提供的配置获取；不要把TURN长期管理密钥硬编码进App。

1. Noise完成后，双方创建/复用每通电话唯一的PeerConnection，并提前注册ICE、连接状态、远端track回调。
2. 在初始SDP生成前添加所需audio/video track或transceiver，采集仍受B中的门禁控制。A按照本地audio/video选择创建offer → setLocalDescription成功 → 加密offer → call.signal/offer。
3. B解密并核对offer内容、媒体模式及SDP，setRemoteDescription成功后再createAnswer → setLocalDescription成功 → 加密answer → call.signal/answer。视频需要额外授权/确认时在正确前台环境处理，不能用服务器success代替同意。
4. A解密answer → setRemoteDescription成功。每一步异步操作都检查错误和当前call generation；失败不继续进入下一步。
5. 本地candidate逐条发送，不等待全部ICE收集完成。候选早于Noise完成时先缓存；远端candidate早于对应remote SDP安装完成时先缓存，之后按序调用addIceCandidate。
6. candidate结束、空candidate及ICE重启的表示必须由两端统一（可在加密ice body里约定end_of_candidates:true）；不是向服务器发送空packet。初版只做一轮协商，ICE重启/重协商不能无版本地清空Noise计数器。
7. PeerConnection connected且身份校验完成后上报call.connected。不要用signalingState=stable、收到answer、onTrack或ICE gathering complete替代整体连接成功。实际扬声器、麦克风、视频首帧还需分别验证。

```mermaid
sequenceDiagram
    participant A as A主叫
    participant S as WebSocket服务器
    participant B as B胜出设备
    B->>S: call.answerCall
    S-->>A: call.answered
    S-->>B: answerCall.result success
    A->>S: Noise消息1
    S->>B: call.handshake
    B->>S: Noise消息2
    S->>A: call.handshake
    A->>S: Noise消息3
    S->>B: call.handshake
    A->>S: 加密offer
    S->>B: call.signal offer
    B->>S: 加密answer
    S->>A: call.signal answer
    Note over A,B: 双向逐条交换加密ICE，媒体走直连或TURN
    A->>S: call.connected ok=true
    S-->>A: waiting_for_peer=true
    B->>S: call.connected ok=true
    S-->>A: call.established
    S-->>B: call.established
```

上述时间线是逻辑关系，不保证不同连接上的所有消息按图到达，仍须处理C/E中的缓冲和终态优先。WebRTC自带媒体DTLS-SRTP；Noise用于认证加密SDP/ICE和绑定其指纹，不能拿Noise信令密钥手写替代WebRTC媒体加密。[WebRTC协商与ICE指南](https://webrtc.org/getting-started/peer-connections)

#### G. 自动失败处理和资源释放

每通电话配置有限的建连、Noise握手、SDP/ICE及等待对端就绪超时；这些是客户端计时器，服务器目前不提供对应超时广播。媒体临时disconnected可给短暂恢复窗口，failed或本地超时进入统一结束，不靠无限重建socket/PeerConnection恢复。当前无连接代次/完整重协商恢复，第一版失败后结束，由用户另起通话。

本地hangup/refuse/cancel：先停止本机采集及UI，按第29.10节发送一次call.endCall；远端结束通知只做本地清理，不能回发End形成循环。清理包括停摄像头采集器、禁用音频单元、移除renderer/track、close PeerConnection、销毁Noise实例和临时密钥、取消ICE重排/超时队列、清除待接听操作和一次性回调。调用CallKit对应结束路径，避免重复完成同一个action；被其他设备接听与被其他设备拒绝的语义不同。

当前call.endCall不幂等，结束结果丢失不能无限重放；已Ended后任何成功结果、候选、Noise包、call.established均不能复活实例。异步数据库保存不阻塞资源释放，duration最终以服务端为准。

#### H. 客户端验收顺序

1. Noise库本地测试向量、双方静态身份验证、错误公钥/篡改包/跨call替换/重复seq拒绝。
2. 真机权限允许/拒绝、首次授权、设置撤销、前后台切换；没有来电就启动采集属于失败。
3. 同Wi-Fi先跑通纯audio，确认双向声音、静音、扬声器/蓝牙路由及CallKit音频激活。
4. 一端蜂窝一端Wi-Fi、强制TURN relay，确认不依赖同网段。
5. 前台双方明确同意后加入视频，确认首帧、切换摄像头、权限拒绝与后台停止视频。
6. B1/B2抢接、PushKit唤醒建连、接听早于socket可用、握手包早于answer结果、ICE早于SDP。
7. 人为乱序/重复/丢失信令，确认seq重排有界且缺号超时结束，不能解密失败后降级明文。
8. 双方就绪顺序反转/重复、结束与established乱序、拒接/取消/挂断后完全释放采集和密钥。

这些是客户端必须新增并联调的工作，服务端已有的隔离测试不替代Noise真实实现、系统权限、CallKit和WebRTC真机验收。本节只修改文档，没有安装客户端库或修改iOS项目。

### 29.14 响铃超时通知：call.timeout（2026-12-14）

这是服务器通过已认证WebSocket主动发送的事件，不是客户端请求接口，也不是某次request_id的响应。无需新增HTTP调用。

**触发条件和状态：** 创建通话时，以服务器单调时钟设置30秒响铃截止时间。Pool计时线程每轮等待1秒后扫描，只处理仍为Ringing且已到截止时间的通话。等待、扫描和发送耗时可能使事件延迟，不能将30秒视为精确送达保证。Connecting和Calling不受这个响铃计时器影响。

接听与超时均在同一条通话锁内检查和更新状态。接听先成功则进入Connecting，不再触发响铃超时；超时先成功则进入CallEnded，之后的接听返回现有call_answer_unavailable。即使计时扫描尚未执行，超过截止时间的接听也会被拒绝。

服务器尝试向A发起通话的设备，以及本次通话记录中B的所有目标设备发送相同事件（不是A的全部登录设备）：

```json
{
  "type": "call.timeout",
  "payload": {
    "call_id": "550e8400-e29b-41d4-a716-446655440000",
    "state": "timeout"
  }
}
```

- type固定为call.timeout；payload.call_id用于定位本地通话；payload.state固定为timeout。
- 没有success、request_id、duration或end_reason字段。timeout是事件中的终止原因标记；服务器内存状态实际为CallEnded，不是新增一个可继续接听的状态。
- A停止回铃，展示“无人接听”；B停止铃声并关闭来电界面，可在本地展示“未接来电”。不要将其解释成对方主动拒接或其他设备已接听。
- iOS若已向CallKit上报这通来电，应使用相同的本地UUID映射报告通话结束；按客户端角色选择适当结束原因，被叫未接可使用unanswered。完成待处理系统操作，停止媒体采集并释放PeerConnection、Noise临时密钥和本地计时器。
- 收到事件后无需回复ACK，也不要再发送call.endCall。相同call_id的重复终止事件应安全忽略；已结束通话不能被迟到的incoming、answered或established重新打开。不要影响其他call_id的通话。

**投递和落库限制：** 通知在通话锁外发送；单台设备发送异常不阻止其他设备。仅能投递到当前可路由的WebSocket设备，没有取消来电的VoIP推送和离线重放；原通话设备的受限重连状态查询见29.15。收到VoIP后仍应主动建立认证WebSocket；客户端必须保留本地响铃超时兜底，不能依赖必收call.timeout。迟到的VoIP也不能保证仍可接听。

服务器将结束记录异步交给业务线程池：end_reason=timeout、duration_seconds=0、connected_at为空。确认落库成功后才删除对应内存记录；投递或保存失败会记日志，当前没有自动重试。客户端收到call.timeout不代表数据库已经提交，不需要等待落库再关闭界面。自动响铃超时与第29.10节的主动取消、拒接、挂断通知分别处理。

客户端验收：无人接听超过30秒后双方结束；B多个在线设备同时关闭；截止时间附近接听只出现一种有效结果；已接听超过30秒不被此计时器结束；重复及迟到事件不复活通话；离线设备未收到通知时能够本地清理。


### 29.15 客户端主动中断上报和单端恢复（2026-12-15）

本节介绍客户端主动上报媒体断开后的恢复。Pong 超时触发的服务端探测和双方离线结束见第 29.16 节。恢复限于原主叫和实际接听设备，当前缺少跨进程恢复、离线重放及恢复代次隔离。

#### 1. A发现媒体中断，主动上报

WebSocket仍可用的一端向服务器发送以下完整JSON（这两个新接口使用外层type及内层payload；不要据此更改旧接口格式）：

```json
{"type":"call.mediaState","payload":{"authorization":"Bearer <ACCESS_TOKEN>","request_id":"请求UUID","call_id":"通话UUID","device_id":"本设备UUID","report_seq":1,"media_state":"disconnected"}}
```

当前media_state仅支持disconnected；report_seq为正整数，按每通电话、每个上报设备分别递增。相同上报重发保留原序号；重建WebSocket不能将同一通话的序号归零。服务器只处理比该设备上次序号更大的上报。不能以新序号不断重报来延长恢复时间。

服务器验证认证、Session设备及通话参与者。首次进入本轮恢复时，清除caller_connected/receiver_connected，将状态改为Connecting、reconnect=true，设置30秒截止时间，保留首次connected_at。同一轮新上报不会再次清空就绪标记或延长截止时间。上报者signaling=true；对方按当前在线目录设为true或false。在线目录是观察值，不能保证设备下一刻仍在线。

上报回执为call.mediaState.result，request_id/call_id/success在顶层。success=true只表示void回调正常返回；重复、未找到等无操作情况也可能返回true，不证明恢复启动或媒体已恢复。错误可能是invalid_request、server_busy、call_media_state_failed，认证/Session错误使用通用type=error。

对方WebSocket离线时，服务器向上报者发送：

```json
{"type":"call.reconnecting","payload":{"call_id":"通话UUID","report_seq":1,"reason":"peer_signaling_offline","reconnect_timeout_seconds":30}}
```

此时显示等待对方恢复；不要重复requestCall或answerCall。30是本轮预算，不是每条事件到达后都重置的本地倒计时，通知没有返回服务器剩余时间。

对方WebSocket在线时，服务器向对方发送：

```json
{"type":"call.peerMediaDisconnected","payload":{"call_id":"通话UUID","sender_device_id":"上报设备UUID","report_seq":1,"reconnect_timeout_seconds":30}}
```

对方检查媒体状态，并用下一节查询确认当前通话仍允许恢复。接收此通知不要立即与另一方同时创建offer。

#### 2. B重新上线，查询当前通话

先恢复原账号、原device_id的认证WebSocket，再发送：

```json
{"type":"call.callState","payload":{"authorization":"Bearer <ACCESS_TOKEN>","request_id":"请求UUID","call_id":"通话UUID","device_id":"本设备UUID"}}
```

内存中处于Connecting/Calling、参与设备匹配且未过恢复期限时：标记查询者signaling=true，并返回如下事件。本轮reconnect=true时，也通知对方同样的alive事件，让A可以启动恢复协商：

```json
{"type":"call.reconnecting","payload":{"call_id":"通话UUID","state":"alive","reconnecting":true}}
```

alive只表示内存记录仍可继续，不表示媒体已恢复；普通尚存的Connecting/Calling查询也可收到它。它不延长截止时间、不清空就绪标记，也不重新计时。无request_id、无剩余秒数，客户端按call_id串行处理查询，不能要求每次都有同名.result成功回执。

内存不可恢复或未命中时，Pool异步查库，仅查询当前用户参与且当前设备有效的已结束记录：

```json
{"type":"call.callState.result","success":true,"payload":{"call_id":"通话UUID","state":"ended","reconnecting":false,"caller_id":"A用户UUID","receiver_id":"B用户UUID","call_type":"audio","started_at":1800000000000,"connected_at":1800000001000,"ended_at":1800000061000,"duration_seconds":60,"end_reason":"timeout"}}
```

时间均为Unix毫秒；未接通connected_at=null；历史end_reason可能为空。查库成功/业务错误通知没有request_id。查不到、未落库、无权限或尚未结束时返回success=false及call_state_unavailable；这不能证明已结束或允许恢复。查库失败为call_state_query_failed；提交任务失败也可能返回server_busy或call_state_query_failed。不要盲目创建新通话，可在有限等待范围查询一次以消除异步落库窗口，仍失败则安全清理本地通话。

#### 3. 复用原信令及双方就绪流程

1. B收到alive后进入恢复等待；A收到恢复通知并确认对端在线后，由**原caller A唯一发起offer**。不能双方都发offer。重复事件不能触发第二轮并行协商。
2. 保留既有Noise传输状态及递增nonce/信令seq，用call.signal发送加密offer/answer/ice，按29.11/29.13处理；可采用WebRTC ICE restart。不得将旧密钥计数器清零，不得降级明文。服务端在Connecting时也可转发call.handshake，但没有自动决定何时重新握手；不要一收到alive就无协调地重建Noise。若原Noise状态丢失、协商代次无法区分或无法安全续用，第一版结束该通话，再由用户发起新通话。
3. 各端只有本机WebRTC再次满足连接就绪后才上报原call.connected（按29.12的旧格式），不因alive就报ok。第一端得到waiting_for_peer=true，第二端就绪且双方signaling=true后，服务器进入Calling，清除reconnect及截止时间，向双方重新发送call.established。恢复成功不重置首次connected_at，不重新answerCall。
4. 收到call.established才结束恢复UI；重复回执不重启通话计时。挂断/超时等终止事件优先，迟到alive/established不能复活已结束通话。

**当前限制：没有恢复generation，迟到的旧call.connected或旧信令不能由服务器区分。客户端必须串行恢复、抑制旧回调及旧就绪任务；不能据此声称任意乱序、多轮恢复或双方同时断连已可靠支持。**

#### 4. 恢复超时和结束

计时线程每轮等待1秒扫描Connecting/Calling且reconnect=true、截止时间已到的通话。锁内结束并清除connected/reconnect标记，锁外通知原A设备和胜出B设备：

```json
{"type":"call.ended","payload":{"call_id":"通话UUID","duration":60,"reason":"reconnect_timeout"}}
```

双方关闭对应CallKit/通话UI、采集、PeerConnection和临时密钥，不再回发endCall。duration为秒，当前包含等待重连的时间；数据库end_reason仍为timeout，不能仅依赖历史记录区分响铃/重连超时。异步保存成功后删Map；保存失败没有持久化重试保障。断网设备可能错过事件，需要上线查询及本地超时兜底。

验收顺序：A在线/B离线→B恢复WebSocket→查询alive→A offer/B answer/ICE→双方connected→established；双方WebSocket在线但媒体中断；单方就绪不能误恢复；重复上报不延长期限；恢复成功后不再触发旧超时；超时后查到历史记录；非参与者不能查询。服务端探测和双方离线结束的验收见第 29.16 节。

### 29.16 Pong 超时与服务端媒体探测

客户端通过 WebSocket 库处理 Ping/Pong 控制帧。Worker 每 5 秒检查一次心跳，空闲超过 30 秒时发送 Ping，等待 Pong 达到 10 秒后关闭连接。实际检测时刻受扫描间隔和调度影响。服务端通过设备 ID、Worker、文件描述符和 Session ID 核对本次删除对应当前在线连接，成功移除后才触发通话检测。普通 Close、网络 I/O 错误和设备撤销使用各自的会话清理路径。

探测适用于已接听的原主叫和胜出被叫设备，通话状态为 Connecting 或 Calling。发现一方下线后，服务器将该端 signaling 设为 false。若对端仍在线且当前未在重连，服务器向在线设备发送：

```json
{"type":"call.mediaProbe","payload":{"call_id":"通话UUID","probe_id":1,"response_timeout_seconds":5}}
```

客户端应立即检查本机当前的 WebRTC 媒体连接状态，用同一个 probe_id 回应。以下示例用 connected 表示媒体正常，检测到媒体断开则填 disconnected：

```json
{"type":"call.mediaState","payload":{"authorization":"Bearer <ACCESS_TOKEN>","request_id":"请求UUID","call_id":"通话UUID","device_id":"当前设备UUID","probe_id":1,"media_state":"connected"}}
```

- probe_id 使用服务端下发的正整数。探测回复仅接受当前探测目标设备在截止前提交的结果，旧编号和过期回复会被拒绝。主动上报媒体断开仍使用第 29.15 节的 report_seq 格式。
- 服务端返回 call.mediaState.result。有效的 connected 回复清除当前回复期限和连续超时计数，保留通话状态。如果对端持续离线，15 秒后再次探测。双方都在线时，定时循环清理待探测状态。
- 有效的 disconnected 回复终止探测并进入第 29.15 节的 30 秒重连流程。在线设备收到 call.reconnecting，payload 带 probe_id、reason=peer_signaling_offline 和 reconnect_timeout_seconds=30。掉线端恢复认证 WebSocket 后发送 call.callState，再复用原主叫发起的信令交换及双方 call.connected 流程。
- 第一次 5 秒未回复时，服务器用新 probe_id 补发一次，再给 5 秒。第二次仍未回复且一端仍在线时，结束通话，发送 call.ended，payload 中的 reason 为 probe_timeout，数据库 end_reason 也是 probe_timeout。Pool 每轮等待约 1 秒扫描，实际触发会受扫描与调度影响。
- Pong 超时触发通话检测时，如果双方已都离线，服务端立即结束并清理设备通话索引，异步使用 end_reason=timeout 落库。日志记录 call_both_devices_offline。设备重新上线后用 call.callState 查询，落库前可能暂时返回 call_state_unavailable。客户端仍须有本地结束兜底。

探测报文和结束通知通过当前在线 WebSocket 投递。验证时按 call_id 关联日志，关注 call_media_probe_sent、call_media_probe_timeout、call_reconnect_report、call_reconnect_completed 和 call_both_devices_offline。建议分别测试 Pong 正常、一次超时后第二次回复、两次超时、媒体正常后复查、媒体断开后恢复、双方离线结束，以及旧 Session 超时但新 Session 已注册。

### GET `/own_avatar`

需要 `Authorization: Bearer <access_token>`，请求体留空。HTTP 200 返回 `avatar_id`（UUID）和 `updated_at`（Unix 毫秒）。用户没有头像时两个字段均为 null。设备重新上线后可以比较本地缓存的 `avatar_id`，变化时调用现有头像下载接口。请求携带正文时返回 HTTP 400 和 `unexpected_request_body`。
