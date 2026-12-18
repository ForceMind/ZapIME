# ZapIME 独立密文同步服务

独立开发的 Go/PostgreSQL 服务，不复制 `msime-cloud` 实现。当前是 M3 的服务端切片：密文持久化、事务修订、幂等重试、冲突返回、设备令牌、撤销、账号隔离、只创建一次的公开密钥身份与数据库迁移。不是已经接通四端的云产品。

## 内置账号与同步

新安装向导启用 `ZAPIME_BUILTIN_ACCOUNTS=1` 和自动设备登记，提供 HTTPS 来源、独立主密钥文件与首管。注册默认关闭，管理员可开启。用户中心位于 `/console/`，后台为 `/console/admin/`。内置账号可在不设置外部 OIDC 时运行。schema 8 新增独立账号、限流、设置与一次性令牌表。旧账号保留原 UUID。升级前保留数据库、对象、配置和独立主密钥，恢复后重新登录。

密码为 12–128 个字符。未启用邮件时由管理员重新核验本人密码，再给用户签发一次性入口。邮件模式需同时设置 `ZAPIME_LOCAL_MAIL_ENDPOINT` 和 `ZAPIME_LOCAL_MAIL_TOKEN`。由站点控制的 HTTPS 投递服务接收带 Bearer 的 JSON POST，字段为 `to`、`purpose`（verify 或 reset）与 `url`。不可记录含令牌的链接。只有已验证邮箱可自助找回。请求受理不保证投递成功。重置入口有效期 30 分钟，成功后原网页会话和设备凭据失效。

原生端配置取自安装向导。内置授权码只适用于当前服务进程，交换前重启需重新登录。勾选类别后使用托管密钥与分类拉取。持有主密钥的服务器可解密，管理员访问计入审计。只开启确实需要同步的类别。

## 外部 OIDC 与旧设备接口

使用外部身份时，账号由管理员预置 OIDC 主体或 CLI 创建，账号 UUID 贯穿设备。Android 登录与自动同步的实际范围见 [A3 记录](../../docs/ANDROID_ACCOUNT_SYNC_IMPLEMENTATION.md)。可选浏览器用户中心沿用相同 OIDC，支持明确开启托管后的资料管理。默认设备协议仍不接收根密钥；托管使用独立确认入口和外部主密钥保护，不把设备访问令牌当成解密密钥。设备配对及完整四端验收仍分别交付。

## 公开密钥身份与升级

新增 `GET/PUT /v1/key-descriptor`：owner在空历史账号上明确登记一次 `{version:1,key_id,material_sha256}`；相同描述符重试幂等，不同描述符拒绝。member只能读取和核对。描述符不含根密钥、恢复码或恢复包，不会自动创建客户端材料或配对。登记后的新Push必须使用同key ID，旧API不能绕过登记写入另一套key。已有历史但没有描述符的账号保留旧v1操作兼容，但不能自动登记新根；legacy迁移、密钥轮换和客户端HTTP编排仍未完成。

schema 7 在 schema 6 的账号封禁、浏览器会话、查看审计和托管材料之上，为操作增加类别索引和身份令牌使用记录。升级前保存成套备份。升级会读取旧对象校验类别，缺失或损坏则回滚。恢复旧库先导入对象再迁移，禁止直接降级。R2 对象 `storage_version=2`、客户端 SQLite 和原 HTTP v1 保持原格式。密钥身份接口见[密钥身份说明](../../docs/SYNC_KEY_DESCRIPTOR.md)。

W8 使用 `GET /v1/changes/scoped?kind=1&after=0&limit=50`。1、3、4 分别对应个人词库、短语和收藏。每类有独立的 after、next_cursor、head，记录 revision 仍为账号全局修订。客户端不得把分类游标用于旧接口。

`POST /v1/account/devices/revoke` 同时检查 X-ZapIME-Device 的本机令牌和 Authorization Bearer 中重新登录的 OIDC 访问令牌。请求体为目标 device_id。OIDC 需提供最近五分钟的 auth_time 和新 jti，直接用于本次撤销。只可撤销本账号其他普通设备，拒绝本人当前设备、所有者和跨账号操作。响应中断先重读设备列表。

A3 预置身份由管理员在服务运行环境内用 `zapime-sync bind-oidc-subject <account-uuid> <issuer> <subject>` 绑定到现有账号。参数是事先核实的签发者与主体，邮箱仅用于展示。相同绑定允许重试，改绑已关联主体会拒绝。映射表随 PostgreSQL 完整备份保存。[A3 执行记录](../../docs/ANDROID_ACCOUNT_SYNC_IMPLEMENTATION.md)

`GET /v1/account-login` 是启用后才开放的账号身份查询，返回协议号和既有账号 UUID。启用时一并设置 `ZAPIME_OIDC_ISSUER`、`ZAPIME_OIDC_AUDIENCE`、`ZAPIME_OIDC_CLIENT_ID`、`ZAPIME_OIDC_JWKS_FILE`。密钥文件只包含部署者审核的公开 JWK，配置变更或签名密钥轮换后重启服务。访问令牌须有专用受众、`zapime.device_enrollment` 范围和至多五分钟有效期。资料接口继续使用独立设备凭据。

### 设备登记协议

账号查询同时返回 `subject_fingerprint`，客户端据此将待领取凭据绑定到经过服务核实的主体。SHA-256 输入依次为 `zapime-account-login-v1`、issuer、subject、受众和账号 UUID，各字段先写四字节无符号大端 UTF-8 长度，再写字段字节。响应只返回小写十六进制摘要。

配置 `ZAPIME_OIDC_AUTO_ENROLL=1` 的部署可在登录后自动授权已绑定账号的设备。`POST /v1/device-enrollment/automatic` 使用同一短时 OIDC 令牌，提交 `device_id`、`account_id`、`name`、`public_key`、`token_sha256`、`signature`。客户端先持久保存本机 P-256 安装密钥和随机设备凭据。响应是 `/v1/session` 同格式的普通成员会话，服务只保存凭据摘要。重复使用同一安装、设备 ID 和凭据会返回原身份。过期身份可通过同一安装和新的登录授权续期，撤销仍生效。自动与人工登记共用 issuer 与令牌 ID 的互斥检查。

自动登记签名使用与下文相同的四字节大端长度编码。先计算字段 `zapime-auto-device-v1`、issuer、受众、账号 UUID、设备 UUID、账号查询返回的小写十六进制 `subject_fingerprint`、设备名、公钥 DER、凭据 SHA-256 的摘要。对 `zapime-auto-device-sign-v1`、该原始摘要、当前访问令牌 SHA-256 三个字段使用 `SHA256withECDSA`。公钥采用标准 P-256 SPKI DER，公钥、凭据摘要和签名在 JSON 中均使用无填充 Base64URL。

空账号的合格自动设备可用独立 `PUT /v1/key-descriptor/initialize` 登记首个公开描述符。服务在账号事务中复验设备、撤销、初始化资格及空历史。并发登记只保留首个描述符，相同请求可核对；人工 `PUT /v1/key-descriptor` 继续由 owner 使用。自动授权角色为普通成员，客户端负责生成和持有根密钥。

以下为管理员设备登记协议，用于既有部署和兼容性验收。

| 接口 | 授权 | 请求和结果 |
| --- | --- | --- |
| `POST /v1/device-enrollment` | 绑定已有账号的短时 OIDC 访问令牌 | 提交 `enrollment_id`、`account_id`、`name`、`deadline`（Unix 秒）、`public_key`、`token_sha256`、`signature`，返回相同 ID、期限及完整十六进制 `fingerprint`。同一令牌 ID 只能登记同一完整请求。 |
| `POST /v1/device-enrollment/approve` | 同账号当前有效的 owner 设备凭据 | 核对并明确批准 `enrollment_id` 和完整的 `fingerprint`，返回 204。批准与该 owner 当前凭据绑定。 |
| `POST /v1/device-enrollment/claim` | 同一 issuer、subject 和受众的有效访问令牌及原设备私钥 | 提交 `enrollment_id`、`account_id`、`signature`。等待 owner 时返回 409 `enrollment_pending`，成功时返回与 `/v1/session` 相同的公开设备身份。 |

客户端先以密码学随机源生成格式为 `zap1_` 加 32 字节无填充 Base64URL 的凭据，安全保存后才申请。申请使用 P-256 公钥的 SPKI DER。公钥、凭据 SHA-256 和 ASN.1 DER 签名采用无填充 Base64URL。登记上限为每账号八个未领取的有效请求，期限不超过十分钟。设备激活占用既有 32 个有效设备限额，有效期为 30 天。被撤销的批准、轮换过的批准凭据或已撤销的申请设备均不能用旧请求激活。

每个签名前消息的字段均以四字节无符号大端长度开头。文本使用 UTF-8，指纹、凭据摘要、公钥和访问令牌摘要按原字节拼接。指纹是字段 `zapime-enrollment-v1`、issuer、受众、账号、申请 ID、设备名、十进制 deadline、公钥 DER、凭据摘要依序编码的 SHA-256。签名输入是用途 `zapime-enrollment-begin-v1` 或 `zapime-enrollment-claim-v1`、原始指纹、当前访问令牌的 SHA-256 三个字段；使用 `SHA256withECDSA`。申请设备自己计算并核对返回的完整指纹，再交给 owner 核对。领取发起时可以使用同一身份新签发的访问令牌。

服务器原子激活凭据摘要并消费批准，设备 ID 等于申请 ID。回执丢失时可用原有本机凭据请求 `GET /v1/session`，核对账号、设备与 `member` 角色。领用响应只包含公开身份。账号查询和设备登记均无需端到端材料或密文资料。

## 一键服务器部署与 R2

新增私有 S3/R2 密文对象后端及一条命令的服务器安装入口，操作见 [SERVER_DEPLOY.md](../../docs/SERVER_DEPLOY.md)。数据库仅保存新对象的账号/哈希引用；旧内联记录兼容读取。使用官方 AWS SDK v2 的 SigV4、条件创建和逐对象 SHA-256 校验；R2 不可用时同步失败，不返回空页假成功。

## 本地开发

需要 Go 1.27.5+、PostgreSQL 16。Docker 镜像构建与 GitHub CI 使用同一最低 Go 版本。使用专门的开发数据库，设置连接信息后运行：

```sh
cd services/sync
export DATABASE_URL='postgres://zapime@127.0.0.1:5432/zapime?sslmode=disable'
# PGPASSWORD 通过进程环境提供，不写入源码或 shell 历史。
go run ./cmd/zapime-sync
```

默认仅监听 `127.0.0.1:8787`。`/healthz` 只返回协议版本和数据库就绪状态；普通日志不打印请求正文、授权头、连接串或设备令牌。

用另一个终端显式创建账号和首个 owner 设备：

```sh
go run ./cmd/zapime-sync provision '我的首个设备'
```

命令向标准输出显示一次账号 ID、设备 ID、30 天有效的高熵令牌和到期时间。请将输出保存在受保护的位置，不要粘贴到 Issue、日志或普通数据导出。数据库只保存令牌 SHA-256，既不保存令牌明文，也不保存端到端根密钥。

初始 owner 丢失或令牌到期时，持有数据库管理权限的操作者可以执行 `zapime-sync recover-device <设备 UUID>`，使旧令牌立即失效并重发访问凭据。此命令可重新启用指定设备，属于显式管理员恢复；**不会恢复解密密钥**，也没有通过网络暴露。恢复 E2EE 数据仍需要用户自持恢复包和恢复码。

## Docker Compose 与 HTTPS

在本目录创建未提交的 `.env`，设置自己的强随机 `POSTGRES_PASSWORD`。不要使用文档中的占位内容作真实密码。然后运行：

```sh
docker compose up -d --build
docker compose exec sync zapime-sync provision '我的首个设备'
```

`sync` 为无 root、只读文件系统容器；数据库端口不发布到宿主机，API 只发布在宿主回环地址。容器携带自身 GPL 与所有运行时 Go 模块的许可清单。服务不包含生产访问凭据。

如已拥有域名并将 DNS 指向服务器，设置 `.env` 中 `ZAPIME_HOST` 为该域名，然后运行 `docker compose --profile https up -d`，由 Caddy 获取证书并提供 HTTPS。未配置自有域名时不宣称已获得生产 HTTPS，也不假定 zapime.com/zapime.app 已归项目所有。生产部署还需防火墙、外层速率限制、监控、数据库备份及密钥恢复演练；此切片尚未在用户服务器部署。

Compose 内数据库连接走独立 Docker 网络且不发布端口；跨主机 PostgreSQL 必须配置证书校验 TLS，不能把示例中的 `sslmode=disable` 用于公网数据库。

### 可选浏览器用户中心

默认关闭。包含本次实现的新版本部署后，配置 OIDC 浏览器回调、管理员精确主体名单、`ZAPIME_CONSOLE_ORIGIN` 与独立的原始 32 字节主密钥文件，再启动服务。Compose 将密钥目录只读挂载到 `/run/zapime-console`，容器 UID/GID 为 `65532:65532`；缺文件、错误长度或 Linux 上过宽权限会拒绝启动，不生成替代密钥。主密钥既不是 OIDC/设备凭据，也不是客户端恢复码。

完整配置、Caddy/已有反代/Cloudflare Tunnel 入口、容器可读权限及恢复步骤统一见 [服务器部署 · 用户中心与管理后台](../../docs/SERVER_DEPLOY.md#用户中心与管理后台)。用户入口为 `/console/`，管理员入口为 `/console/admin/`。旧账户须持有原材料并明确迁移后才可读正文；不能用空列表冒充解密成功。

## 测试

```sh
export ZAPIME_TEST_DATABASE_URL='postgres://postgres@127.0.0.1:5432/zapime_test?sslmode=disable'
export ZAPIME_REQUIRE_DATABASE=1
go test -race -count=1 -v ./...
go vet ./...
```

没有测试数据库时普通运行只执行纯协议测试并显式跳过 PostgreSQL 测试；CI 设置 `ZAPIME_REQUIRE_DATABASE=1`，缺少数据库即失败。测试使用实际 PostgreSQL，不用内存仓库代替事务验证，所有账号和内容均为合成数据。

## 备份与新服务器恢复

数据库备份包含账号密钥身份、设备元数据、令牌摘要、密文、修订、操作历史和审计；已显式开启托管的账户还包含外部主密钥加密的材料。R2 模式新正文位于对象桶，必须同时保存 `.objects.tar` sidecar。成套备份不包含外部 Console 主密钥或客户端恢复包/恢复码，均按私密文件保管；托管主密钥须独立备份。

```sh
bash backup.sh /absolute/path/zapime-backup.dump
```

备份命令会同时生成同名 .objects.tar，必须成套保存。恢复时 sync 必须停止。新服务器先只启动空数据库 `docker compose up -d db`，在启动 sync 自动建表前运行：

```sh
bash restore.sh /absolute/path/zapime-backup.dump
docker compose up -d sync
```

恢复脚本拒绝已有 public 表的数据库，不执行 DROP/--clean；`pg_restore` 使用单事务，失败回滚。恢复后清除浏览器会话和待完成 OAuth 登录，撤销对应浏览器设备，用户须重新登录；手机设备及不可变同步历史保持。备份脚本使用私密临时文件和不覆盖目标的原子链接。开启 Console 的恢复部署须单独放回同一外部主密钥并核对只读挂载。生产恢复还应轮换设备凭据，并由客户端重新验证密文及恢复资料。

这条路径恢复的是同一账号/修订历史；空服务器上的个人数据重建、所有设备丢失后的客户端恢复以及四端重新配对尚待端到端验收。

协议与边界见 [SYNC_PROTOCOL.md](../../docs/SYNC_PROTOCOL.md)。
