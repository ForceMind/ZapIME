# ZapIME 项目执行状态

**2026-12-20 · 管理员自动生成** `4318751` 已通过[标准验收](https://github.com/ForceMind/ZapIME/actions/runs/50645136917)与[双架构验收及签名发布](https://github.com/ForceMind/ZapIME/actions/runs/50645154283)。真实浏览器覆盖首次改名改密、冲突、重新登录及日常修改。PostgreSQL 验证重发与改密互斥及旧账号 9 → 10 迁移。隔离安装验证填域名后在注册选项中断，保留配置、主密钥、原数据卷、域名和端口继续，自动核验登录。正式版 0.1.0-server.50645154283.1 已核对公开入口、签名和双架构摘要。[安装及重发说明](SERVER_DEPLOY.md)。未操作上海服务器。

**2026-12-20 · 端口冲突续装** `ee15863` 实现宿主机选端口。前两轮分别遇到测试代理 443 和测试监听 8787 绑定失败，未发布。`93bb9cf` 调整测试套接字复用后，[标准验收](https://github.com/ForceMind/ZapIME/actions/runs/50616932550)与[双架构发布](https://github.com/ForceMind/ZapIME/actions/runs/50616950326)通过。实际监听 8787 后推荐 8788，拒绝非法和占用端口，手动 18787 在升级及中断恢复后保留。正式版 0.1.0-server.50616950326.1 已回读公开签名和入口。[原安装命令](SERVER_DEPLOY.md)可继续使用，上海服务器待用户执行。

**2026-12-20 · 服务端正式发布** [PR #149](https://github.com/ForceMind/ZapIME/pull/149) 的 `66fa1a3` 已通过[标准验收](https://github.com/ForceMind/ZapIME/actions/runs/50570556311)及[原生双架构安装、升级与发布验收](https://github.com/ForceMind/ZapIME/actions/runs/50570530411)。[正式包 0.1.0-server.50570530411.1](https://github.com/ForceMind/ZapIME/releases/tag/server-v0.1.0-server.50570530411.1) 已公开，六个资产与签名清单均已核对。国内加速下载 amd64 195728160 字节、arm64 188043770 字节，重试后两份 SHA-256 均匹配。正式公钥 SHA-256 为 `fbf362685a57980367f82121cfc98a4537472f0748ba011980aeeb4e5de37536`。两架构在隔离 Docker 环境使用合成密钥、临时下载替身和真实镜像验证空机、源码安装中断现场续装、受损包拒绝、同版不重装、升级中断后恢复和词库解密。正式版本使用同一运行包与镜像重新签名。正式入口已按资产原字节保存到 `deploy/install-online.sh`。上海主机、真实隧道和 R2 未操作，见[安装步骤](SERVER_DEPLOY.md)。

**2026-12-19 · 下载中断修复** 入口 `c3f07c6` 固定安装器 `3e6d330`。[隔离 Linux CI](https://github.com/ForceMind/ZapIME/actions/runs/50511492896) 注入 Git 传输中断、不支持浅拉取、备用包中断和错误摘要，验证重试上限、保留配置、真实 HTTPS 备用包下载、空机安装、续装登录和恢复。入口替身验证第三次成功、耗尽停止和校验拒绝。用户自行按[新命令](SERVER_DEPLOY.md)继续，未在上海服务器实测。

**2026-12-19 · 本地存储优先** [草稿 PR #148](https://github.com/ForceMind/ZapIME/pull/148) 从 S7 `fe2b1e2` 接续。产品 `ce5e4df` 的[标准验收](https://github.com/ForceMind/ZapIME/actions/runs/50434773240)和[双架构验收](https://github.com/ForceMind/ZapIME/actions/runs/50434790986)通过。预装 Docker 的 Ubuntu amd64、arm64 从空目录验证中文向导、先端口后域名、错误实例拒绝、续装、首位管理员登录、可选 OIDC、重复安装、签名包与词库解密恢复。存储页用 DOM 测试、Go race、真实 PostgreSQL 与隔离 MinIO 验证，浏览器验收覆盖内置登录。入口 `5270865` 固定安装脚本 SHA-256 `a68ce558d88e5c722940cc3496e53a07030dde9d35d0ce621d222ff61347ba6a`。下一步由用户按[部署文档](SERVER_DEPLOY.md)操作。未部署上海，未实测 Cloudflare 边缘及真实 R2。

**2026-12-18 · S7** 视觉稿 `5dca528` 已确认。[14 页双端交互线稿](design/s7-server-flow.pdf) 已导出并回读渲染，见[流程索引](DEVELOPMENT_PLAN.md#s7--自定义服务器)。交互稿 `e97bdac` 已确认。内置原生登录、匿名能力检测、改密后身份失效、仅登录零登记与剪贴板分类隔离已通过本地 PostgreSQL 17.12 专项。服务端以 `c144779` 为产品基线，Windows 从 `1e19926` 接续。双端设置、原生登录、按站点和账号分区及切换已接入，Android 共享层 4 项测试和 Windows 8 项资料测试通过，含升级后回执及冻结请求。Windows 真实客户端工作线程与两套 Go HTTPS 服务在临时证书隔离测试中通过登录、三类资料、切换无串传及切回。Android `385eac6` x86_64 产品与签名测试包已编译，首次普通和异步重启测试提取的 Java 片段缺少资料区条件。已同步夹具并增加不同资料区不保留组字的断言，`b125e58` 两项重启检查通过。桌面 JVM 的回环登录测试在原生 POST 失败，单独允许该测试进程发送 Origin，仍严格断言值。Windows `f321d2a` 已更新本地候选归属测试，待系统验收。

**S7 交付 · f3e44c5** [首装入口 d1cb0d2](SERVER_DEPLOY.md) 已从公开地址回读并比对，确认向导参数和摘要不符拒绝执行。 [API 28/35/36 账号](https://github.com/ForceMind/ZapIME/actions/runs/50378135601)、[amd64/arm64 向导](https://github.com/ForceMind/ZapIME/actions/runs/50378155123)及[重复安装和恢复](https://github.com/ForceMind/ZapIME/actions/runs/50378135221) 在网络故障后同提交重跑通过。API 35/36 公网使用原 Cloudflare Quick Tunnel，两个域名复用，保留默认 TLS。浏览器回跳、系统文件选择、内置账号短语上传、同包双站、切换失败保留和切回均通过，隧道清理完成。相较交付 APK c6888c2 仅修改验收、安装向导与文档，客户端及服务端业务源码未改。可用开发包见下方摘要，未在个人设备安装或发布。历史失败按时间保留。

**S7 双站** [50245c3](https://github.com/ForceMind/ZapIME/actions/runs/50374685459) API 28 和 35 通过，35 两个真实临时域名覆盖 OIDC、系统文件选择、内置登录和自动上传、双站同名账号切换与回退。36 首轮 DNS 不可用。服务向导在 `Console [READY]` 和管理员登录检查之间重复出现退出，状态命令仍会触发数据库迁移检查。调整为核对管理员身份完成后才提示登录，保留会话和审计校验，待双架构复验。

**S7 公网复验** [b89a965](https://github.com/ForceMind/ZapIME/actions/runs/50371689693) API 35 取得两个可解析的临时域名，浏览器 OIDC 及文件选择器实际通过。其后重新申请的内置登录及双站域名、API 36 域名均 DNS -2。API 28 双站和清理再次通过，另有离线切换检查失败。现代模拟器改为在同一轮复用两个域名，保留每个场景的独立服务和临时签名、全部验证和最终清理，总申请上限不变。

**2026-12-18 · S7 交接** [417fd79 账号复验](https://github.com/ForceMind/ZapIME/actions/runs/50366303350) API 28 在同一个无预配地址的 x86_64 testOnly APK 通过两台独立 Go 服务、同名错密回退、首次未勾选且零登记、仅短语自动上传、B 库为空及切回 A。TLS 前后拒绝、证书、hosts、反向端口、测试应用清理通过。API 35/36 各轮 Quick Tunnel 随机域名三次均报 DNS -2，隧道进程停止，未完成公网登录、回跳和文件选择器。需可解析的临时 HTTPS 入口恢复验证，保留默认系统信任。交付的 c6888c2 APK [原生输入](https://github.com/ForceMind/ZapIME/actions/runs/50353746300) 和[专项](https://github.com/ForceMind/ZapIME/actions/runs/50353746256) 通过。后续 417fd79 只变动 A3 测试及文档，重复作业的 API 35 输入和 API 36 同步准备在 adb root 失败，Apple 宿主任务取消。非全绿，未发布。

[8733fee 账号验收](https://github.com/ForceMind/ZapIME/actions/runs/50358566429) API 28 双站操作、TLS 前后拒绝和清理已通过，报告读取不存在的 OIDC 状态导致作业失败。分离报告逻辑后待复验。35/36 临时域名均报 gaierror -2，36 另在 emulator shutdown 超时。增加有界 DNS 就绪检查，沿用系统解析和证书。Android c6888c2 API 28/35/36 原生和 VoiceKey 全过。共享核心 [8733fee](https://github.com/ForceMind/ZapIME/actions/runs/50358566539) 跨平台通过。

本地开发包已核对 Actions 摘要。Windows 076c4be（合并测试构建 3d23ff0）ZIP SHA256 `1a5c44e81d4b456ff22dfb3d07cdb2118fde2d95d7e1b7c854e7cf8718de612b`，387 条清单逐项回读，安装器 `bb71e2bfabb3fedc821147d1da18d660e37e9a64de1516e3e46ef18b9c934d55`，清单 `255deb39ea2285944ec4cbdd2aa1b1035c4f58b3e79f87e09ff9f22606ed5a59`。Android c6888c2 arm64 APK SHA256 `6e602bab59d9e383d838362d31d2afae230fe1f216f7e791df35051105426995`。未安装到个人设备，未部署上海服务器。

Windows [076c4be](https://github.com/ForceMind/ZapIME/actions/runs/50353813691) 首轮 Chrome 未激活，同提交重跑全过，通用包 389 项。Android [c6888c2](https://github.com/ForceMind/ZapIME/actions/runs/50353746300) arm64 APK 签名、双 ABI 构建及 API 28 原生输入通过，两个通用包已下载并比对 Actions 摘要。服务端同名跨站拒绝、全套数据库和灾备通过。[账号验收](https://github.com/ForceMind/ZapIME/actions/runs/50353746203) API 28 旧登录通过，35/36 临时域名 HTTP 状态为 0，未进入新登录。增加无凭据网络分类，并在原有 API 28 两个测试域名和临时证书范围内增加独立双站测试，保留原验收。

服务端 `8c0b272` [双架构安装](https://github.com/ForceMind/ZapIME/actions/runs/50343059275) 使用隔离测试域名与 MinIO，amd64 首轮通过，arm64 首轮签名包向导未完成后台核对，同提交单独重跑成功，原因未定。在线入口本地已核对脚本摘要、参数和篡改拒绝。固定入口 `c5571ed` 已在线回读并验证篡改拒绝。Android `586764b` 回环登录及双 ABI 构建已通过。API 28 旧测试反射已移除的 alias(UUID) 失败，改为精确核对未绑定资料库原有的随机测试密钥别名及不可导出性，未改变产品密钥处理。`6e3bb17` API 28 已通过该检查，随后独立资料库的跨账号保护失败。AccountWorkspace 只解开自身 Scoped，保留传入的数据库和偏好配置目录，避免切为全局应用目录。已授权双站 CI，服务端增加同名同密码的跨站短时身份拒绝，本地 PostgreSQL 专项通过。

## 2026-12-18 · S1–S6 交付

[安装向导与操作步骤](SERVER_DEPLOY.md#内置账号首装)固定在 `303ccb9`，实际构建 [c308489](https://github.com/ForceMind/ZapIME/actions/runs/50309676546)。公开入口与安装脚本均已比对 Git 原件，验证向导参数和摘要不符拒绝执行。此后只改了验证脚本和文档。上海服务器由用户自行部署，未连接真实 R2 或生产邮件。

- [Android 2366db0](https://github.com/ForceMind/ZapIME/actions/runs/50315220829) API35/36 系统 Chrome 内置登录、已验证 App Link、自动登记和首次分类检查通过。仅选常用短语，保存前服务器零操作，保存后本机一条、PostgreSQL 仅一条 kind=3。临时进程及隧道清理通过。外部登录与文件恢复另测通过，API28 为原有验收。
- [Windows 1e19926](https://github.com/ForceMind/ZapIME/actions/runs/50306940083) 构建与系统验收通过。客户端合成登录、回环和双库联调与[服务端 Chrome 注册、登录及回环换码](https://github.com/ForceMind/ZapIME/actions/runs/50312631977)分开通过，未在用户电脑串联默认浏览器或安装新包。两端分别连接隔离服务，未用实体双机互传。
- [共享核心](https://github.com/ForceMind/ZapIME/actions/runs/50315220576) 三个平台通过。[Android 完整输入与 VoiceKey](https://github.com/ForceMind/ZapIME/actions/runs/50315220675) 六项通过，[同步服务](https://github.com/ForceMind/ZapIME/actions/runs/50315220621) 同提交复验通过。源码在草稿 PR [#144](https://github.com/ForceMind/ZapIME/pull/144) 和 [#143](https://github.com/ForceMind/ZapIME/pull/143)。未合并或发布正式版本。安装后按域名配置打包客户端。

### 实施与排查记录

**2026-12-18 · 内置账号** 从服务 `e98e6cd` 独立接续。`7459772` 两张效果图已确认。[S1–S6 八页交互线稿](DEVELOPMENT_PLAN.md#内置账号-s1s6) （`3bec64b`）已确认，S1 在本地 Go 1.27.5 与隔离 PostgreSQL 17.12 通过注册、重置、原生 PKCE 换码、两种回跳地址的设备登记及旧凭据失效测试。HTTP 测试尚不代表真实浏览器回跳。S1 提交 `0bd8a14`。S2 用户中心和管理员页面的 57 项 Node DOM 与请求测试通过，实际浏览器回跳和安装联调待验。Windows `5e509a2` 已用本地测试程序经临时证书固定的 Go HTTPS 服务、真实回环监听和 PostgreSQL 17.12 通过账号密码登录、仅登录不登记、双资料库三类同步、重启续传和排除学习词与临时剪贴板。合成登录请求替代浏览器启动，系统浏览器另验。S5 向导与签名包首次安装和升级已分开，8 项本地 Python 测试通过，12 项 Linux 专项待 CI。Android 已接入内置账号、独立类别选择、设备管理与冲突处理，API 35/36 的系统浏览器回跳待验。初验 `045b04d` 双架构原生首装、重复执行与内置管理员登录通过。可选外部身份初始化受空库限制，已调整为先绑定外部身份再开通内置管理员，待重测。`07ba850` 的 Chrome 注册、管理目录、Windows 回环回跳和 API28 旧链路通过。API35/36 新版已回跳，未观察到分类同步成功。已隔离分类游标、回执与旧绑定元数据，本地冲突和类别专项通过，待 CI 重验。Windows `1e19926` 与 Android 通过显式请求读取内置用户名，旧身份协议保持三字段。因原 VoiceKey 仓库返回 404，Android、候选、VoiceKey 和源码归档工作流仅检出时使用 DoingDog/voicekey，已取回固定提交 `3ba017826eef7fac405198510b03859eb5b6c8c4`，源码树 `1f916fd8553b78e31d4f36925cdfc3ce95689a4c` 与本地原副本一致。第二轮 `fede017` amd64 在线内置与外部身份均通过，签名包的测试代理被启动器固定 PATH 排除。arm64 退出码 0，但验收程序漏读终端尾部回执。调整仅限隔离夹具。`1618045` 共享核心三个系统、源归档通过，现代模拟器外部登录夹具在域名关联或受限路由检查阶段失败，仍需核验。[双架构安装验收](https://github.com/ForceMind/ZapIME/actions/runs/50309676546) 在 `c308489` 通过在线首装、外部 OIDC、签名安装、重复执行、升级与恢复，使用隔离 PostgreSQL 和 MinIO。Windows `1e19926` 五项检查通过。旧 W8 验收和安装入口不覆盖内置登录。`c308489` API35 已实测内置回跳、登记和首次分类同步，随后未定位短语控件。API36 未观察到回跳。改为验证浏览器焦点和明确回到首页后逐项记录操作阶段，仍要求数据库仅出现一条短语。`303ccb9` 固定入口已远程回读、比对和拒绝篡改。服务 CI 50312631977 通过。API35 在保存后未观察到上传，API36 临时关联文件未就绪。增加资料库就绪、字段及本机保存结果核验，保留独立的数据库上传判断。

**2026-12-18 · W8 客户端联调通过** Windows `654368b` 与服务 `a21e9f3` 在本地临时 TestWindowsWorkerInterop 中使用两个独立资料目录、Go 1.27.5、真实 PostgreSQL 17.12、内存对象替身。测试提供合成身份和密钥，通过回环 HTTP 适配器连接服务。实际执行 AccountWorker、DPAPI 重启读取、Transfer、Rust 数据进程和 SQLite。第二端只启用短语时没有词库和收藏，后续开启全部三类后内容一致。再启动同步后仅三条操作，未上传学习词和临时剪贴板。测试进程已退出。未验证正式 OIDC、产品 HTTPS 传输或实体双机。

<a id="w8-service-ci"></a>

验收边界：Go 测试阶段跳过三项需要提供方令牌的 TestProviderIssued* 和需要单独指定 Rust 可执行文件的 TestConsoleRustClientInterop。后续独立脚本通过隔离 OIDC 自动登记、数据库恢复和 Rust 密文互通，不能替代这四项专项或正式身份提供方实测。

**2026-12-18 · W8 服务 CI 已通过** [`fe548f5` 的服务作业](https://github.com/ForceMind/ZapIME/actions/runs/50275929750/job/155069716610) 用时 10 分 11 秒。仅同步服务作业限定检出固定的 vendor/msime，未修改 VoiceKey 或其他工作流。Go 和镜像使用 1.27.5，govulncheck 未发现漏洞。PostgreSQL 竞态、分类拉取、schema 6 迁移、S3 兼容存储、镜像、Rust 双设备密文交换、撤销及恢复通过。一键安装、重复安装、换库换桶恢复、schema 4 升至 7 保留原密文和拒绝降级通过。仅在隔离环境验收，未签发正式包，未部署上海服务器。

**2026-12-18 · W8 服务端** 从 `8e14764` 独立开发。[草稿 #140](https://github.com/ForceMind/ZapIME/pull/140) 的 `efac788` 已在隔离 PostgreSQL 17.12 运行 Go 测试，分类拉取、跨账户拒绝、重新认证、防重放、schema 6 历史迁移和升级前令牌拒绝均通过。对象测试使用合成实现。本机未开竞态检测，外部身份、Rust 互通及 S3 用例跳过。

[首次服务 CI](https://github.com/ForceMind/ZapIME/actions/runs/50229431519/job/154915687644) 在检出 VoiceKey 依赖时中断，已由上述修复解决。操作与恢复见 [服务说明](../services/sync/README.md)，Windows 接入见 [草稿 #141](https://github.com/ForceMind/ZapIME/pull/141)。

**服务器一键部署** 2026-11-25，Ubuntu amd64、arm64 已交付同一版本 `0.1.0-server-preview.45611015601.1` 的原生验收试装包，并回下载核对签名、镜像架构与摘要。正式签名发布及上海双机待验。[下载与证据](SERVER_DEPLOY.md#可下载的双架构试装包)

**2026-11-24 A3** `58ccfc7` 的 API28 新版自动流程已通过。 `b223e5f` 已在 API35/36 通过真实 Chrome 回跳、系统文件选择器取消及选文件、错码拒绝、原密钥恢复后自动加密同步和独立客户端解密。Go PostgreSQL 和普通 API28/35/36 系统输入通过。正式 SSO、可信存量首次发布和实体双机仍待验收。[证据与真机步骤](ANDROID_ACCOUNT_SYNC_IMPLEMENTATION.md)

## 当前接续 · 2026-11-19（America/Los_Angeles）

固定依赖与工具面板测试观察修复（PR #122 / #123）已整合至 main `c9207de739d6d1872502694826a69b8d29d4540e`。本轮完整 CI 验收固定 head `60beadee4af411541fc716fbb3bc0eb74b769591`、实际 checkout `95d93e4b6fc2dbd51cb4e2446d705c54a9166f33`，两者 tree 均为 `d4b891619c7a162e0d60db230bfadaed2b419c84`；八条工作流均在 attempt 1 最终 SUCCESS。[完整结果、原件与开发包核验](evidence/ci-recovery-20261119/README.md)。8/8 结论仅绑定上述 head / checkout / tree；集成和后续文档提交另作接续检查点，不称对新 SHA 重新跑完本轮 CI。

ORT 1.28.2 头文件、MIT 与 Linux 诊断归档均按原长度和 SHA 恢复；Linux 恢复运输须显式选择，保留官方默认、同一哈希及成员验证，无自动切源。真实 1.28.2 候选主机运行已通过；工具面板改动仅稳定独立测试观察，原产品边界与失败记录保留。

下一独立切片沿用 #110 的首次发布安全基础，把真实 HTTPS 身份核验后的完整终止拉取接入已有 `apply_page_for_first_publish`，沿用预检、显式确认、持久冻结请求与 ACK 完成实际服务闭环。Android 选择、确认及进度页面作为后续独立切片；已有 JNI、40 条只读状态页和本机初始队列不重做，Issue #77 仍未完成。

Issue #38 的其余历史间歇问题、#113 的离线 LLM 语义改写、三星 S25 真机与正式签名稳定包仍未完成。本轮开发 APK 不等于真机或正式发布验收；以下旧 404、工具面板及 ADB 失败正文原样保留。

## 上线准备检查点 · 2026-11-29（America/Los_Angeles）

- **源码与构建**：[Android 开发候选及签名核对](ANDROID_ACCOUNT_SYNC_IMPLEMENTATION.md#上线前安卓候选包)绑定实际构建提交 `6143b2a`。[原 CI](https://github.com/ForceMind/ZapIME/actions/runs/46096766184)的 API 28、35、36 系统输入和独立 VoiceKey 验收均成功。
- **实际真机与服务**：离线 S25、实体双机、上海环境真实回跳与正式签名均未验。服务器由部署者安装，之后使用实际目标的 OIDC 配置和稳定签名生成双机 APK。恢复来源可信存量的首次发布仍有 [#77](https://github.com/ForceMind/ZapIME/issues/77) 单独门禁。
- **接续入口**：[上线顺序](DEVELOPMENT_PLAN.md#上线执行顺序--2026-11-29)、[双机动作与通过条件](ANDROID_ACCOUNT_SYNC_IMPLEMENTATION.md#实体双机验收)、[S25 集中验收](S25_ACCEPTANCE_CHECKLIST.md)。

## 历史开发切片 · 2026-11-19（PR #123 完整 CI 回读前）

接续 main `e2877a85` 和仍开放的 PR #122 / `8865c969`，没有把旧主干失败改写为成功。#122 已实际构建双 ABI APK，候选 JNI 三API与独立API35配置实验通过；其最终八工作流5成功、3失败分别是 API36 工具面板观察、focused VoiceKey API35 的 `adb root/device offline`，以及独立 Linux ORT1.28.2 诊断归档404。[原运行](https://github.com/ForceMind/ZapIME/actions/runs/44503628454)。

本轮已取回与既有整包/库/MIT三个哈希完全一致的原 Linux 诊断归档，并增加唯一显式恢复运输选择；官方来源、版本和锁定字节不变，无自动切源或降低校验。新路径真实 HTTPS 下载、提取与 Linux 1.28.2 加载通过，本机资源/下载回归8+28+21项通过。[恢复证据](evidence/ort-host-recovery-20261119/README.md)。

API36 原报错之后的完整截图、节点层级与 `restart_keep_tools/view_keep_tools` 事件不支持直接认定产品关闭了工具面板；同时观察到系统 `RESET_NEW_CONFIGURATION`。本轮只修独立测试的稳定观察：固定8秒预算、采集前后宿主/动画一致、同窗口与节点几何至少500ms及10个有效样本；真实字母/宿主改变仍立即拒绝，缺证据重新证明或超时，不再次点击工具。[未修改的原失败与修复范围](evidence/tools-panel-observation-20261119/README.md)。

新增观察器9项及既有普通/重复重启5+10项本机 Java 回归通过；真实 Android 编译、三API系统输入/语音/清理及完整 CI 仍须按本轮远端提交回读。合成主机结果不代替系统输入或手机；S25、语义LLM、正式签名及 Issue #77 的剩余范围不变。

## 历史检查点 · 2026-11-19（PR #122 头文件恢复后、Linux 归档恢复前）

实时起点 main `e2877a85ff2eb3b9eeba8eded83cdd014d5a0ebf`。补齐上一轮 CI 最终结果：该 main 为5条成功/Android构建1条失败；#119为6成功/3个Android相关失败；#121为4成功/2失败，其中Apple job未执行并取消、具体原因未知，同树main随后development通过。六份Android首要日志均在固定ORT头文件下载遇HTTP404，未进入设备验收；不能将它们称为语音或候选运行时失败。

本切片将旧锁认可的三个ORT 1.28.2 C头文件及MIT许可证原字节纳入源码；从Intel fork同一完整commit恢复的四文件长度/SHA全部匹配原锁。构建先验证本地原件再原子发布，坏源即使有有效旧输出也失败，不联网回退。模型、原锁、Android运行库和ABI均不改。资源21项/下载28项及C/C++头文件语法检查通过；真实Android结果须按本切片固定提交的CI另行核验。[原失败、恢复来源和本机证据](evidence/ort-source-recovery-20261119/README.md)。

独立Linux ORT1.28.2诊断归档仍未从已核来源取得，候选主机质量对照可能继续被它阻塞；不替换为相邻版本或关闭门禁，Issue #120保留。自然语音/离线LLM、S25、正式签名稳定包与Issue #77首次上传仍按各自范围待验；原源码Alpha标签和附件不动。

## 历史检查点 · 2026-11-18（America/Los_Angeles）

**main 源码（本次核验）**：`df471fe80f99659e96ed4e5efe2c05cc00dd3b2d`。2026-11-18 已合入 [PR #116](https://github.com/ForceMind/ZapIME/pull/116)（在真实安装的 Android APK 中执行已存在的本机语音清理规则、离线设置开关和恢复偏好）与 [PR #118](https://github.com/ForceMind/ZapIME/pull/118)（不可变 SHA-256 固定的24条合成语音精简语料及离线 Java 防护评测）。后又合入 [PR #119](https://github.com/ForceMind/ZapIME/pull/119)：保护 USB-C、VoiceKey、iOS 等被汉字包围的技术标识，不允许未来改写把 USB-C 变成 USB-D。#119 merge `df471fe80f99659e96ed4e5efe2c05cc00dd3b2d`。这不是引入本机 LLM，原 #114 保守文字清理仍默认关闭。

**严格证据：** #116 固定源码的 [native Android API35/36](https://github.com/ForceMind/ZapIME/actions/runs/44034643337) 和 [VoiceKey focused API28/35/36](https://github.com/ForceMind/ZapIME/actions/runs/44034643336) 真实 Android 作业通过；独立 [API35配置/组字实验](https://github.com/ForceMind/ZapIME/actions/runs/44034643311) 仍有失败，Issue #38 不关闭。#118 的24条合成参考语料，完整语义事实标签保留24/24，而现有保守安全门禁仅接受21/24参考答案（3条保守拒绝，不是用户准确率或模型性能）。#119 我从其[源码工作流](https://github.com/ForceMind/ZapIME/actions/runs/44317336342)下载固定源码归档，实际执行产品 Java 安全门禁 2/2、冻结语料评测 5/5、已有语音清理 3/3，且 [独立离线语义评测CI](https://github.com/ForceMind/ZapIME/actions/runs/44317335066) 通过。当前其它系统/Android/Apple/Windows CI 仍分别检查，不能引用旧 head 的成功冒充新合并源全部通过。

**基础设施新阻塞**：VoiceKey focused 的 [run 44317335080](https://github.com/ForceMind/ZapIME/actions/runs/44317335080) 在准备**固定 ONNX Runtime v1.28.2 头文件**时遇到上游 HTTP 404，尚未进入 VoiceKey Android 产品测试；[Issue #120](https://github.com/ForceMind/ZapIME/issues/120) 追踪官方来源、锁定长度与 SHA 的恢复方法，绝不取消校验或换用未经审核的新 ABI。其它 Root/服务/模拟器间歇失败保留原件。

**真正未交付**：尚无运行的离线 LLM 语义改写模型（#113仍开放），没有自然语音/三星S25真机、长期耗电与内存的测试，没有正式签名稳定 APK。#77 只完成 Rust 恢复记录首次发布的安全基础，实际 HTTPS/Android 用户确认与跨设备冲突恢复未完成；没有自动上传。源码标签 `v0.1.0-alpha.1` 仍是旧固定源码预发布，不是当前功能的正式安装包。该检查点不是永久最新，接续必须读取实时 GitHub。

## 历史检查点 · 2026-11-16（America/Los_Angeles）

**当前 main（本检查点）：** `f9a4f64d450e83172a7841eaf2649dc1edcd84b9`，Public，原 `v0.1.0-alpha.1` 发布标签及附件未改动。此 SHA 是接管记录，未来先重新核验最新 GitHub。

已合并且实际包含主线：[#106](https://github.com/ForceMind/ZapIME/pull/106) ADB root失败证据/有界重试和真实文本备用键盘（`3b22e5c`）；[#111](https://github.com/ForceMind/ZapIME/pull/111) 单独上传 CI root 诊断；[#112](https://github.com/ForceMind/ZapIME/pull/112) 经 SHA 复核的两份 VoiceKey 合成语料与严格时序证据；[#110](https://github.com/ForceMind/ZapIME/pull/110) **仅供显式调用、没有 Android UI 的恢复记录首次发布安全基础**；[#109](https://github.com/ForceMind/ZapIME/pull/109) 同编辑器的当前候选栏恢复（merge `1572d999fc5bd5f07c211c91eef5cb9438b44249`）；[#114](https://github.com/ForceMind/ZapIME/pull/114) 新的**默认关闭** Android 本机语音精简预览、原文/精简切换及保留原有用户确认后一次写入（本主线 merge）。

**验收级别：** #109 当前源头 `821ec74e2b1b244db8f39a20aa01d191f58b8469` 的[八条工作流](https://github.com/ForceMind/ZapIME/actions/runs/43866395739)最终均 SUCCESS，包含真实 API28/35/36 系统候选字、API35配置重启、VoiceKey、Rust/Apple/Windows及密文服务；原 CI 间歇失败不因此被抹除。#114 的纯 Java 规则/来源抽取的 JVM 回归 2/2 通过，原功能源 Android 开发 APK 构建通过；**#114 当前合并源完整 Android/语音/候选/Apple CI 仍在运行或等待结果**，不能把前一个 head 的测试代填。官方 S25 真机、自然语言语料、语义改写质量、正式升级签名和通用发布均 **NOT RUN/NOT ACCEPTED**。源码 Alpha 不是已验收的量产 APK。

**语音精简具体限制：** 只在识别完成后离线移除明确独立语气词与完全相同的较长相邻短句。默认关闭、可切回原文；不云传、不过滤数字/否定/歧义、不在确认前自动上屏。后续真正基于小模型把口语转为简洁书面语、转写错误纠正、质量与 S25 实机验收仍按[Issue #113](https://github.com/ForceMind/ZapIME/issues/113)与[VOICE_CLEANUP](VOICE_CLEANUP.md)进行，不称已完成。

**同步未完成：** #110 只加 Rust 本机保护/幂等初始队列，尚未接入真实 HTTP head 来源、Android 用户授权/批量进度、多端数据冲突、旧墓碑与设备撤销恢复全链路。[Issue #77](https://github.com/ForceMind/ZapIME/issues/77) 继续开放。待发0项不意味着云备份完成。保持真实数据、冻结字节、密钥材料、cursor 不被自动替换。

## 历史检查点 · 2026-11-12（America/Los_Angeles）

**Android 只读同步证据预览已合入主线。** [PR #104](https://github.com/ForceMind/ZapIME/pull/104) 合并提交 `8d484bb79f481fb047e4fc18fd6b8cb7432ecd4c`，来源 head `16c7d89ff7faa6c3b4979074ed9301cf25be9544`。每页至多40条，只展示记录ID/类型/修订/墓碑和本机同步证据，不读取正文/标题到页面、不联网、不上传；退出取消排队、清理页面并拒绝迟到结果。

**同一固定来源的八条工作流最终全部 SUCCESS：** [候选 42579960257](https://github.com/ForceMind/ZapIME/actions/runs/42579960257) attempt2（API28/35/36真实系统键盘、API35配置）、[聚焦 VoiceKey/同步 42579960224](https://github.com/ForceMind/ZapIME/actions/runs/42579960224) attempt2（API28/35/36本地同步准备、VoiceKey和真实API28 HTTPS）、[全量 Android 42579960293](https://github.com/ForceMind/ZapIME/actions/runs/42579960293) attempt2（开发APK、API35/36原生输入、API28/35/36真实模型）、[共享/Apple 42579960239](https://github.com/ForceMind/ZapIME/actions/runs/42579960239) attempt2（Linux/macOS/Windows共享测试、真实iOS扩展编译和模拟器worker）、[Windows TSF 42579960295](https://github.com/ForceMind/ZapIME/actions/runs/42579960295) attempt2；另有密文服务42579960236、语音CPU42579960285、源码预发布准备42579960234通过。原始 HTTP504/SQLite夹具/API36首次触摸/ADB根准备失败日志保留在下方历史检查点和[证据索引](evidence/android-sync-inventory-ci-20261108/README.md)；同源码重跑通过不代表旧失败当时不存在或全部根因已修复。

**安全与剩余边界：** [PR #107](https://github.com/ForceMind/ZapIME/pull/107) 已合并为 `6009e4b24a42208564e6d66b77edb059fca02fa5`，Go模块最低版本与容器构建同时升级至1.27.4，密文同步服务原生 race/Go漏洞扫描/Docker/R2/恢复CI [43182857385](https://github.com/ForceMind/ZapIME/actions/runs/43182857385) 通过。[PR #106](https://github.com/ForceMind/ZapIME/pull/106) 的ADB root失败日志和有界启动重试仍独立验收，不能写成已合并。三星 S25 真机13项仍 **NOT RUN**；正式签名与可恢复升级、长时资源、自然语音、完整四端输入及 [Issue #77](https://github.com/ForceMind/ZapIME/issues/77) 的备份恢复存量记录显式首次上传仍未完成。上传0项不等于完整云备份。已有开发 APK 仅供审慎试用，不是稳定发行；原 `v0.1.0-alpha.1` 标签及资产未更改。

### 下一步

从最新 main 继续安全的独立切片：先维护现有模拟器门禁并完成S25物理验收，按Issue #77加入用户确认、先拉取远端、唯一性/旧墓碑保护、有界可恢复幂等首次发布与真实多端服务验收。原候选 API36 偶发触摸现象保留Issue #38继续取证；不能为了绿灯延长睡眠或伪造按键。每次接续先查询实时仓库，不把此检查点当永久最新。

## 历史检查点 · 2026-11-08（America/Los_Angeles）

**组字修复已在主线；Android 本地同步状态页已实现，保留草稿等待新源码验收。** 主线检查点为 `a199d5658f1e071059b4c4b9bd2db02c381c188f`（#102 产品整合与 #103 验收文档），后续仍须查询实时 GitHub。新代码位于 [PR #104](https://github.com/ForceMind/ZapIME/pull/104) / `feat/android-sync-inventory-preview`，远程 head `16c7d89ff7faa6c3b4979074ed9301cf25be9544`。不要从 main 重做已经在分支完成的 JNI、页面和夹具修复。

### 新实现与实际范围

- 主 App 手动同步页增加“查看本地同步状态”。独立页面每页最多40条，只保留当前页，显示 ID、类型、修订、删除标记及本机同步线索，不读取到 UI 的正文或标题，不产生 HTTP 或上传操作。
- 独立同步 worker 使用真实 SQLite 只读连接、完整材料绑定和有界查询；严格解析、连接/密钥复核、退出清空及迟到结果拒绝均已实现。`pending=0`、`untracked` 或本机已知服务修订不表示完整云备份。
- 本机初始实现 144 项 Rust workspace、fmt/严格 Clippy、51 项同步 Python、10 项打包检查与产品/测试 Java 编译通过；修复夹具后目标 Rust 4/4、报告 10/10、20 个 voice Java 源和 targeted strict Clippy 通过。新16c实际 CI 的源码准备及 Linux/macOS 各145项、Windows142项通过，三平台均执行 fmt/test/严格 Clippy；Windows少3项为明确 Unix 限定的 symlink 测试。测试范围有重叠，不相加当独立场景。
- 首轮 head `d6f98a8`（实际 checkout `e6bf431`，tree `88646a7`）的 API35/36 各62项同步门禁通过，包含真实 JNI 与 Activity 分页/取消；API28 前50项通过，页面在 fixture 准备发生 `SQLiteException`，未完成12项 UI 验收。两架构开发包已独立核签名、16KiB 对齐、固定资源/JNI/manifest；不作为新源码全面通过或手机证据。

### 已修复的测试夹具与当前阻塞

原夹具用 Android framework SQLite 写入带 JSON 表达式索引的 Rust 资料库；新固定修订通过生产 JNI 的编辑→导出→导入构造43条恢复记录，再编辑第44条，保留40+4分页、6条墓碑、唯一待发/冻结操作和所有原断言。只改测试、语义回归与文档，未修改生产输入路径、索引或报告校验器。独立本机 SQLite 有/无 JSON 对照复现了只读可行、INSERT 因缺函数失败的机制；原 API28 报告没有详细错误消息，不能把对照称为平台根因已直接捕获。

修复后本地 `72ddf646b8cc3dd9db1b819891aa5cda8cb0d536` 与远程 `16c7d89ff7faa6c3b4979074ed9301cf25be9544` 同 tree `a6f1e6160edb3763859d62583d63e9f5f22dbd88`。实际 PR checkout `4c182b24347d08c2008863a29f369a7089eaeca2` 合入 main 的19份文档，tree `a73b74ca12b199c282fc8afc55256e6d0578753b`；产品/测试源码一致。

新 [focused 42579960224](https://github.com/ForceMind/ZapIME/actions/runs/42579960224)、[完整 Android 42579960293](https://github.com/ForceMind/ZapIME/actions/runs/42579960293)、[候选 42579960257](https://github.com/ForceMind/ZapIME/actions/runs/42579960257) 等在固定模型/词库获取阶段连续三次 HTTP504。云端对空目录调用原生产获取函数也失败；没有改 URL、镜像、SHA、TLS 或重试门槛，没有循环重跑。修复后的三 API JNI/Activity 尚未执行，缺 APK 的下游失败或跳过不能当产品运行结果。PR #104 保持 draft，不合并为已验收。

### 其他首轮失败继续保留

1. Candidate API36 的实际系统输入在 `touch_pinyin_1` 未收到第6键，独立 Editable 仅保留合成“你好”；附近观察到配置 restart/视图重建。没有 DOWN/UP/click/dispatch 时间，具体因果未确认，不能归成 ADB/下载故障或因后续成功关闭 [Issue #38](https://github.com/ForceMind/ZapIME/issues/38)。method 与全部清理通过不覆盖输入失败。
2. 全量 API35 在 `adb root` 准备阶段返回1，尚未执行键盘/语音；捕获日志没有具体拒绝原因。与上述输入失败、API28 SQL fixture 失败分别保存。

[本轮原件、诊断、修复审查与下载阻塞](evidence/android-sync-inventory-ci-20261108/README.md)保留各自固定源码。原公开源码 Alpha、正式签名、用户手机/电脑/服务器与 DNS 均未改动。

### 下一次从这里继续

先核对当前 PR head 和原固定来源可获取性；恢复后针对当前源码执行构建与 API28/35/36 新 schema2 的62项门禁，并严格重验原报告。候选或全量输入再次失败时保留现场，补有界无正文触摸/派发/ready/epoch 事件后定位，不延长睡眠或重试按键制造通过。只有满足对应验收后再合并 #104、更新试用包；随后继续 Issue #77 的显式首次上传，当前未实现该能力。

## 已合并组字检查点 · 2026-11-08（America/Los_Angeles）

**配置重启组字修复已合并主线。** [PR #102](https://github.com/ForceMind/ZapIME/pull/102) 的合并提交为 `88112f48464ecec9c361ba03443cc7081feb6511`，产品 tree 为 `2c73b5abe92214ad97eb0104f11911fa6a9d3cb6`。已验 head `52f812bc269f35ba636997b9c4664c2b83a22154`、实际 CI checkout `8cf2cae1fcc62827a5c508d38609c131ee6f009e` 与合并树完全一致。仓库保持 Public；后续接续仍查询实时 GitHub，不把此快照当永远最新。

#87/#89/#91/#95/#96/#101 的完整提交均是该合并的祖先；重复 PR 已由 #102 收口。原 #12/macOS 和 #40/Windows 系统输入草稿仍未通过，继续保留。

### 本次实际完成

- 同编辑器配置重启通过独立、有界的新鲜状态证明保留拼音。重复 start 会失效旧证明，最多两次串行读且不延长原 800ms 预算；普通 restart 仍保留强选区/快照校验，setter 重入不能写回过期状态。
- API35 独立配置实验真实观察到两次 restart，`你好sh → 你好shi → 你好是` 的触摸、候选身份与独立 Editable 全部通过；连续输入连接、焦点、新鲜证明、设置恢复、系统键盘切换、服务退出及网络规则清理通过。
- 同树八条 workflow 全部 SUCCESS。全量 Android 首轮 VoiceKey API35 被系统 Launcher ANR 对话框遮挡，模型未开始解码；保留原 ZIP、SHA 与错误报告，仅定点重跑该作业，attempt2 最终六作业成功。后续成功不修改首轮失败。
- 重新执行根 Rust workspace 143 项、格式检查与严格 Clippy；独立审查及 ordinary 5 项/22 状态、pending 10 项/32 场景、3 组 JVM 回归通过。JVM、未附着 Editable helper、系统 IME 与手机范围分别记录。
- 扩充的 64 条冻结候选 v3 语料随开发栈合入。基础首选 38/64、上下文首选 50/64；候选缺失 5 条及全部排序退步保留。这是合成质量基线，不是用户准确率。

### 固定源码的验收入口

| 门禁 | 运行与结果 |
| --- | --- |
| Android 全量 | [42517974761](https://github.com/ForceMind/ZapIME/actions/runs/42517974761)，attempt2 最终 6/6 SUCCESS；首轮失败另存 |
| 候选模型与配置重启 | [42517974445](https://github.com/ForceMind/ZapIME/actions/runs/42517974445)，6/6 SUCCESS，三 API 模型/系统输入及 API35 配置实验 |
| VoiceKey / 恢复 / 同步专项 | [42517974542](https://github.com/ForceMind/ZapIME/actions/runs/42517974542)，SUCCESS；各专项依原报告区分 |
| 共享核心与 Apple 开发宿主 | [42517974513](https://github.com/ForceMind/ZapIME/actions/runs/42517974513)，SUCCESS |
| Windows 开发宿主 | [42517974456](https://github.com/ForceMind/ZapIME/actions/runs/42517974456)，SUCCESS；不是 #40 系统 profile 验收 |
| 语音 CPU | [42517974402](https://github.com/ForceMind/ZapIME/actions/runs/42517974402)，SUCCESS；不代替自然语音/手机 |
| 密文同步服务 | [42517974397](https://github.com/ForceMind/ZapIME/actions/runs/42517974397)，SUCCESS |
| 源码准备 | [42517974490](https://github.com/ForceMind/ZapIME/actions/runs/42517974490)，SUCCESS；publish 条件跳过，没有新发行 |

本轮原件、严格复验、源码身份及独立审查见[验收证据](evidence/android-stability-52f812b-20261108/README.md)。此快照之后的 main push CI 应以自己的 SHA 回读，不用上表代填。

### 接下来的产品工作

Issue [#77](https://github.com/ForceMind/ZapIME/issues/77) 的共享 Rust 只读同步证据分页已合并；恢复/导入记录不会自动生成待发操作，`pending=0` 或本轮上传 0 条不等于全部资料已备份。下一独立切片是 Android JNI 与显式分页状态页，随后仍要实现用户确认、先拉取远端、墓碑/冲突处理和可恢复首次发布。不得从 `untracked` 自动上传。

继续候选缺失/九键/重排伤害归因、无需手机的隐私与失败工程。ARM/S25、自然人声、长期资源/能耗、正式签名与可恢复升级、四端系统输入、配对与历史密钥灾备仍各自待验；手机操作集中在 [S25 总验收单](S25_ACCEPTANCE_CHECKLIST.md)。

公开 [v0.1.0-alpha.1](https://github.com/ForceMind/ZapIME/releases/tag/v0.1.0-alpha.1) 仍固定源码 `026bfb8bf467c0d45193a50016e298c3dbb0ac01` 与原三个附件，没有移动标签、覆盖资产或把开发 APK 宣称为稳定版本。VoiceKey 分发条款与候选训练来源声明仍按[许可审计](LICENSE_AUDIT.md)分别处理。

## 以下为合并前历史记录

下面的“待 CI”“下载阻断”“当前 main”等均描述当时固定源码和运行，不覆盖上面的最新检查点；原始失败和证据字节继续保留。

## 普通强保留的setter重入保护（独立后续切片）

已用实际Java方法/outer分支和合成生命周期复现普通路径guard gap：begin/set/end重入finish/newEditor后，旧方法仍可能尝试旧setter、覆盖Service选区/EditorInfo并返回retained。原件不证明RemoteInputConnection实际接受或旧reply上屏。新私有三态与inputLifecycle/epoch/starts/连接/info/原metadata和owned组字守卫阻止失效frame继续或fallback旧info；原强快照/选区准入保留，合法旧reply推进仍允许。

118项Android Python（含5个actual-method JVM驱动、22状态）及3组JVM通过，60/4/20 Java源编译和独立审查通过。新7项Android方法门禁含3个真实Editable restore helper探针，已编译未执行；不把它们称为完整Service/Binder/系统IME或手机通过。本切片不取消正在运行的9b固定源码CI，后续按新固定源码独立验收。[原失败和本机验证](evidence/ordinary-restart-reentry-20261108/README.md)。

## 实际重复 restart 的 pending 复用修复（本切片待新 CI）

新9b实际配置35在same-editor/完整trace/初始可见Insets成立时，两次start相隔13ms；第二次以fresh_superseded取消pending ticket导致未到i键。原report/ZIP保真保存，未当下载/中断或成功。本切片仅让完全同scope且原800ms内尚pending未consume的ticket复用barrier/held队列；每次观察到兼容重复start都失效旧proof generation，旧物理read真正返回后最多串行补读一次（总submission/read≤2）。最新generation证明才可ready/consume，补读期间再通知明确取消，不刷新800ms；restoring/consume/expiry/identity/privacy/owned/version变化仍拒绝。固定trace无正文，onConfigurationChanged策略不变。[原失败与本机回归](evidence/pending-restart-reuse-20261108/README.md)。

同源报告将明确实际触发、完整same-editor的fresh失败正确分类为same_editor_composition_failure；缺证据/未触发仍not_executed，明确中断仍interrupted，全部成功门槛保留。新leaf真实系统IME/配置实验/7项Editable方法仍待实际CI，不借旧9b API28/36成功代填。

## 本轮接续：固定来源可获取，配置实验分类修正后重新验收

重新读取main d38e6ce和#96固定94b后，原HTTPS模型、词库与X-ASR在云执行器完整GET成功，大小/SHA均匹配原锁；原生产下载函数的空目录调用也成功。未改URL/镜像/TLS/校验，载荷未入Git。[获取元数据](evidence/fixed-dependency-access-20261108/README.md)只证明当前云端可获取，不能代填CI恢复或原生通过。

本分支修正test-only配置实验的结果分类：先记录明确的隐藏、finish、焦点/连接中断；缺Insets/完整trace仍是not_executed；连续编辑器的fresh失败保持失败，不以成功证明作为中断分类前置条件。旧actual-method JVM错误分类已保留，新5方法18场景与原5严格报告通过，产品输入代码未改。[分类修复与原失败](evidence/configuration-probe-classification-20261108/README.md)。已合入最新main文档，下一固定head实际CI待执行，旧失败不覆盖。
## 恢复存量记录的本机同步证据预览（独立共享切片）

Issue #77 已补只读、有界的 Rust metadata 分页：同事务核完整材料绑定，最多100条并保留墓碑；分别返回 pending、当前完整快照是否有本机操作及已知服务修订，未跟踪不能当上传授权或“全部已同步”。不创建操作、改冻结请求、移动cursor或触发HTTP，未接JNI/UI；本机根workspace143项、fmt及严格Clippy通过；真实SQLite/AEAD回归只验证共享预览，完整首次发布仍未完成，Issue保持open。[契约与边界](SYNC_INVENTORY.md)。

## 构建固定依赖的受限重试（独立切片）

实际#94/#95/#96的固定模型/词库GET曾HTTP504，本切片不改原失败。三条构建链新增最多3次顶层下载尝试（含首次与2次重试），仅在open/read明确的暂时HTTP429/500/502/503/504及网络异常触发；TLS、磁盘、完整性、永久错误与离线缺失直接失败。每轮唯一暂存文件、从零读取、固定size/SHA与原子发布保持；Retry-After不提前截短，模型/语音180秒、词库360秒为协作检查预算，不承诺硬杀DNS/阻塞socket。产品运行时联网、同步、默认模型/语音不改。

新增28项真实文件/故障回归、既有候选/Android/语音/源码工具检查逐命令通过，三条持久CI已接入；#98已合并，实际SourceAlpha30项/根134项及fmt/严格Clippy通过；真实下载也按两次退避后保留最终504，网络未恢复，原生未执行。原504、冻结测试及本机证明见[下载重试实现证据](evidence/build-download-retry-20261108/README.md)，[实际CI原件](evidence/build-download-retry-ci-20261108/README.md)严格区分合成测试、顶层尝试与未执行的原生范围。

## 当前接续检查点（2026-11-08 UTC 审计）

本次回读的固定 main 为 `3241c811d9b97fcd85b63489bc0ca5065379c43b`，tree `f99bbff5cc9ca044e5e9fe190f0f58c243434930`（#85/#90/#94/#97/#98 已合并，#86祖先随#94整合）。这是一份固定源码快照，接续仍须查询实时 GitHub。仓库保持 Public，公开源码 `v0.1.0-alpha.1` 仍固定 `026bfb8bf467c0d45193a50016e298c3dbb0ac01` 与原三个附件；不移动标签或覆盖资产。

最近已复验的完整 main 回归固定于前一源码 `5a0dc562`：Android `42462698530` attempt1最终6/6 SUCCESS，全部原报告按其固定源码严格复验，见[完整原件](evidence/main-android-42462698530/README.md)。这不是后续组字修复或所有间歇问题已解决的证据；后续main的新运行另按实际回读。发布固定源码的旧运行 `42441322518` 已最终 FAILURE，VoiceKey API36 在准备阶段 adb root/device offline 与清理失败，未进入模型测试；[旧最终原件](evidence/main-android-final-20261107/README.md)保留，不能用另一源码的成功改写。后续候选、完整 Android、SAF、语音、主机模型和服务分别按精确源码与对应报告验收。

| 切片 | 当前交付及证据边界 |
| --- | --- |
| [#85](https://github.com/ForceMind/ZapIME/pull/85) 发布创建/回读 | 已合并。旧 None TypeError 已实际复现；保留 REST 创建 ID、有界只读确认及安全重试。30 项故障回归、134 项根 workspace、fmt/严格 Clippy、精确归档及对应 CI 通过；[原失败与验证](evidence/release-draft-recovery-20261107/README.md)保留。没有触发或覆盖新发布。 |
| [#90](https://github.com/ForceMind/ZapIME/pull/90) 缓存实际 fill 容量 | 已合并。32 个实际 fill/零新 key 队列/同 key 共享，物理后端返回才释放容量；第 33 个后台读取原反例保留。实际 workflow `42460687991` / job `128669118685`：Go1.27.3 race 30 个顶层组（29 测试组及 1 fuzz-seed 组）、0 SKIP，真实 PostgreSQL/HTTP 容量与同 cursor 重试、S3 兼容存储、容器/漏洞、共享客户端、撤销、安装及空库/对象桶灾备全部通过。[服务原件](evidence/cache-fill-ci-20261108/README.md)。 |
| [#86](https://github.com/ForceMind/ZapIME/pull/86) / [#94](https://github.com/ForceMind/ZapIME/pull/94) SAF 恢复 | #86 的 `42459710009` API35/36 各 57 项门禁通过；API28 实际失败于 navigation_close_wait：roots 可见、文件不可见、150 轮/一次 BACK、零文件触摸。导出/native 身份/确认和清理通过不代表恢复 UI 成功。#94 改用已识别 roots 子树内唯一 Downloads 根项导航，严格保留稳定几何、一次文件触摸及实际字节/身份/清理断言；本机检查及独立审查通过，固定 head7c2ab398/tree2fee68ef 的 focused42463933420 attempt1最终8/8 SUCCESS；API28/35/36各57项严格复验通过，已在#94合并。[三API原件](evidence/sync-recovery-navigation-20261107/accepted-42463933420/README.md)同时保留其独立全量构建HTTP504失败，不称所有Android通过。 |
| [#87](https://github.com/ForceMind/ZapIME/pull/87) 诊断及新配置重启修复 | 事件环定位 API36 真实失败为 INPUT_RESTART→INPUT_REBUILT→APPLY_FINISH_EMPTY；旧 EditorInfo/选区校验以 selection_not_owned 拒绝后，空初始化回复结束原组字。原连接仍同一、focused/served 为 true，framework 有 RESET_NEW_CONFIGURATION；具体配置触发者和全部历史间歇问题仍不能统一推定。独立新鲜状态验证修复已在 `fix/android-verified-configuration-restart` 实现并通过本机检查/审查，系统 IME、远程读取与新方法探针尚待同源码实际验收。 |
| [#89](https://github.com/ForceMind/ZapIME/pull/89) 扩充质量语料 | 在原 34 条之外先冻结 64 条新合成 v3 语料，再用真实词库/native 8M 模型及两版 ORT 推理。基础首选 38/64、上下文 50/64；候选缺失 5、上下文名次退步 1 及其他伤害全部保留，不能当真实用户准确率。host 作业 `128668210879` 成功，三份质量报告、15 组 native/36 项 JNI/独立 oracle 已严格复验；同 workflow API36 系统 IME 实际失败，不能用 host 成功代填整轮。 |
| [#91](https://github.com/ForceMind/ZapIME/pull/91) 配置重启实验 | 保持草稿。旧固定 head `6904faf` 及后续 `e1a94e5` 的 API35 实验均实际为 NOT_EXECUTED：config_setting_transition / configuration_insets_callbacks_not_observed，callback 为 0，设置已恢复。原日志虽有重启/重建，不能称完整连续编辑器实验已复现或通过。公开 requestApplyInsets 初始化观察者与新安全修复已整合到#96；保留真实触摸、连续连接、Editable、事件及设置恢复断言，待实际执行。 |
| [#95](https://github.com/ForceMind/ZapIME/pull/95) 工具物理入口夹具 | #87 全量 API36 tools_open 原失败与配置重启交叉，服务未记录 tools_open。新切片仅修 test-only 稳定节点身份/几何/served/公开 Insets 和实际 50ms 单次触摸，已经打开不 toggle；原重启、Editable、隐私、退出及 1800ms 取消断言不减。Java 编译、22 项相关 Python 与独立审查通过；其新两条workflow因固定资源HTTP504失败，未进入tools/API门禁。[完整下载失败原件](evidence/tools95-download-failure-20261108/README.md)。 |

#87/#89 的原失败及固定源树/SHA 已保存：[新事件环原件](evidence/api36-configuration-failure-42459746934/README.md)、[候选扩展原失败](evidence/candidate89-api36-failure-20261108/strict-failure-summary.json)；后续清理/服务退出成功不改变输入 FAILURE。已验证的主机/SAF35/36/发布原件另见[切片证据](evidence/current-slices-20261107/README.md)。

[#25](https://github.com/ForceMind/ZapIME/pull/25) 已关闭为被 #90 取代，未合并其旧研究草稿，也没有把旧未执行检查改成通过。[#12](https://github.com/ForceMind/ZapIME/pull/12) 的 macOS 系统选择失败及 [#40](https://github.com/ForceMind/ZapIME/pull/40) 的 Windows 独立 profile 失败仍分别保留草稿，不能视为平台验收完成。服务 CI 通过不等于用户公网 R2、生产部署或多副本预算通过。

缺少真机时继续所有可执行工程。ARM/S25、自然语音、资源/能耗、正式签名与可恢复升级、公开分发条款分别待验；一次集中的手机操作只使用 [S25 总验收单](S25_ACCEPTANCE_CHECKLIST.md)，不在个人设备运行临时 CI 的清资料/root/CA/网络规则脚本。

## 新组字修复：源码准备通过，原生被外部依赖下载阻断

[草稿#96](https://github.com/ForceMind/ZapIME/pull/96) 当前已核对固定head `94b66f3e3ac9c0af92952427d0f3f1bfc27bb6a8` / tree `78d00ce936aafd38b7073e1dc688f502128a0e46`，包含#87/#89/#91/#94/#95及已合并#98全部进展。API31+新鲜有界独立证明、进程物理单槽、旧回复屏障及取消/重入/隐私保护已实现并独立审查，普通restart强校验保留。真实触摸、候选身份、独立Editable、连续焦点/连接、原清理与服务退出门禁不减。

| 新固定源码门禁 | 实际结果 |
| --- | --- |
| SourceAlpha42466801643 / prepare128688077584 | SUCCESS：30项回归、134根workspace、fmt/严格Clippy及精确源码prepare；publish条件SKIP，不是新公开版本。[源码原件](evidence/pr96-source-validation-42466801643/README.md)；source artifact仅API元数据，没有宣称独立下载复验。 |
| candidate42466801775 / build128688078512、host128688078317 | FAILURE：28项新回归已过，固定HTTPS GET两次1s/2s退避后第三次顶层尝试仍504；不是wire抓包计数。无APK/构建artifact，三API、四项Editable方法、schema2配置实验全部未执行。[新失败原件](evidence/pr96-candidate-download-42466801775/README.md)。 |
| 完整Android42466801834 | FAILURE：common build128688078544同样在固定模型下载失败，下游五job仅缺构建附件，实际native/语音步骤未执行。[完整本轮原件](evidence/pr96-android-build-failure-42466801834/README.md)。不得把构建前合成单测PASS当系统输入成功。 |

首轮head42f4562/tree02b21f6的下载504和source未检查tar.gz拒绝均保留：[候选首轮](evidence/pr96-candidate-download-42464855505/README.md)、[其他首轮失败](evidence/pr96-android-build-failure-42464855387/README.md)。后续仅把24个安全成员逐字节转换成现有检查器支持的ZIP，旧tar/SHA/固定父提交指针仍保留，publisher政策未放宽；新SourceAlpha成功确认格式问题已收口。公开v0.1.0-alpha.1标签/源码/三个资产未变。

本机合后108项Android Python（含5项配置报告）及28项下载回归通过；另12质量runner、5统计、4运行库准备、3+2 JVM及60产品/4宿主/20语音测试源编译通过。测试组存在包含关系，不相加当独立样本；本机与旧main/SAF成功均不代填新系统IME/Binder/ARM。固定依赖恢复可获取后从#96最新head继续真实门禁，不从main丢掉未合并栈，也不修改语料或弱化断言制造通过。

v2历史26/34（ORT1.28.2）与#89复跑25/34（ORT1.24.4）是不同运行库；三份1.24.4完整候选页一致，q10跨库首选差1。新v2/1.28.2未执行；[四原报告只读归因](evidence/candidate-v2-runtime-attribution-20261108/README.md)保留全部排序差异，不重推理、不声称真实用户准确率。

## 历史固定快照

以下记录保留当时提交和运行身份；其中的 pending、失败或“实时 main”只描述当时快照，不覆盖上面的当前检查点，也不将历史失败改写为通过。原始证据文件保持原字节。

## 发布草稿回读健壮性修复（2026-11-07，独立切片）

已在87a0a0a中复现旧None TypeError并改为保留REST创建响应ID、按ID有界只读确认；丢响应不重复POST，畸形身份/权限/冲突明确拒绝，部分上传只核验并补缺失。原17项与新增13项真实Git/故障状态机回归全部通过，Python编译与差异检查通过，[证据](evidence/release-draft-recovery-20261107/README.md)保留旧脚本复现与新源码摘要。本切片CI尚待，未触发新发布；原源码Alpha标签/附件不动。

## 同步缓存后台读取容量修复（2026-11-07，独立切片）

已重新核对#25草稿研究及#22原P1，当前be5源码仍可在取消32个不同key的请求后启动第33个后台读取。d83f817的修复为每缓存实例32个实际fill、零新key等待队列，同key共享一个完成信号；独立Background预算保留其他等待者，超时不提前释放后端仍占用的槽位，迟到字节不缓存。保持DB授权之后使用、内容SHA、独立副本、Put真实持久确认及备份/恢复绕过缓存。

固定Go1.27.3的9组纯缓存race重复10轮、整个服务vet和cmd构建通过；独立审查无阻塞，原33rd-fill失败、可复现夹具及源码摘要已保存。新增真实PostgreSQL/HTTP取消/503/同cursor重试用例仅编译，本机无PG，实际事务验收等待强制数据库CI；SKIP不算通过。[并发契约](OBJECT_CACHE_CONCURRENCY.md)及[原失败/本地证据](evidence/cache-fill-bound-20261107/README.md)。没有直接合并旧#25或访问用户R2/生产服务器。

## 主分支 Android 全量最终结果（2026-11-07 客户端日期）

已实时核对 main 仍为58a3a546c758378d1887aeeaa99b4bd4d3a25c77、Public、源码Alpha标签和公开附件保持原身份；#82/#83已合并，#12/#25/#40仍为未合并草稿。发布源码026bfb8的全量Android42441322518最终 **FAILURE**：常规API28/35/36和VoiceKey API28/35成功，VoiceKey API36在准备阶段adb root/device offline失败，未进入模型instrumentation，随后本轮共享包清理也失败。不能用前五项成功代填整体。原artifact已下载核SHA，三份报告/完整job日志和元数据见[最终回读](evidence/main-android-final-20261107/README.md)。

该失败独立于原API28恢复SAF打开IOException和历史API35间歇组字；没有确认共同根因。下方“仍运行”是旧快照；后续切片继续按各自精确源码和CI验收。

## v0.1.0-alpha.1 已公开发布（2026-11-07 客户端日期）

[源码Alpha](https://github.com/ForceMind/ZapIME/releases/tag/v0.1.0-alpha.1)已实际公开，Release438003228，发布时间2026-11-08T03:17:38Z；固定source026bfb8bf467c0d45193a50016e298c3dbb0ac01/tree9aa8d7e0850ba110357dc65886f882f4370529ab。PR #82已合并开发栈，已整合的重复PR均关闭，未完成的#12/#25/#40继续保留。

已从公开URL实际下载源码包/metadata/SHA256SUMS并核验GitHub摘要、文件校验与精确提交的逐字节重建。源码包8,085,024字节，SHA d78a5f0b5845e1aa8b67dd7671cee4c0cde1a0f40b018e70e0044f990c7f5cc9；不含子模块内容、APK或模型权重。完整证据见[发布与下载复验](evidence/source-alpha-publication-20261107/README.md)。

发布首轮创建正确空草稿后即时查找返回None而失败；仅重跑同源发布job，第二轮实际公开及复验成功。原失败日志保留，不能称代码已修复该可见性问题；后续补稳健创建/回读与明确错误处理。主分支source/共享及Apple/Windows/sync/CPU均SUCCESS，全量Android在本快照仍运行，后续以实时GitHub为准。真机、正式签名、许可及原系统输入/SAF失败仍按各自证据待验。

## 源码 Alpha 整合与最终 CI 回读（2026-11-07）

功能/文档基线5d976f578a2b11d14b9050ff0ec01e5d18d9e538的七条workflow均为SUCCESS：候选42407415284、完整Android42407415282、VoiceKey42407415283、共享/Apple42407415237、Windows42407415301、同步42407415255、CPU42407415336。9aff370候选专项42407002808亦全部成功。早期pending/failed记录保留为当时快照，不再代表最终结果；原API35间歇组字失败未确证根因。

最新候选运行的原始ZIP、固定build checkout与严格复验结果另存于[源码Alpha证据](evidence/source-alpha-20261107/README.md)。

本轮本地134项workspace测试、fmt、严格Clippy、4项配对统计、7项质量runner以及17项源码发布真实Git/状态机测试通过；YAML与当前文档本地链接检查通过。发布整理没有修改产品输入、模型或同步实现。

发布流程实际第二轮发现Rust缓存恢复旧源码包，create-only准备正确拒绝，已将产物移至各job独立run/attempt临时目录；原失败及修复见[发布CI证据](evidence/source-release-ci-20261107/README.md)。草稿查询已改为已发布tag查找加认证分页/ID回读，17项测试覆盖中断重试。

整合首轮67da3cc5的VoiceKey API28/35/36专项成功，但同workflow42440405925的独立API28同步恢复UI在actual SAF open / IOException失败；前序导出/native身份/确认通过，清理通过不代表恢复成功。原安全日志与范围见[同步恢复失败](evidence/source-release-ci-20261107/voicekey-first/README.md)。该结果保留为独立未决问题；修正后的发布workflow已经通过官方actionlint1.7.11，等待实际发布门禁。

本轮以release/open-source-alpha承接整个已验开发栈，新增中英文首页、社区规范、问题/PR模板、文档索引、路线图、变更记录、可追溯源码发布流程和新接管入口；更新过时SECURITY联网/同步描述。发布状态以GitHub Release及对应workflow为准。源码Alpha只含根Git树，不附子模块内容、APK或模型权重；不将开发证书包装为稳定升级签名。

VoiceKey公开分发条款及候选训练来源声明差异仍未决。ARM/S25、自然语音、长期质量/能耗、Apple/Windows系统输入与四端同步/配对/完整灾备尚未完成。当前工作与后续任务见[接管入口](WORK_HANDOFF_PROMPT.md)、[路线图](ROADMAP.md)与[发布说明](releases/v0.1.0-alpha.1.md)。

## 固定ARM64候选与API35复验（2026-11-07）

已下载并独立重验8df固定产品的API35第二轮14项方法/schema2真实系统IME/清理证据，与原API28/36成功分别保留。三API现各有同源码正向结果，API35首轮组字异常的唯一根因仍未解决，不能称稳定。

两ABI产品包已下载校验同开发签名/v3/16KiB/固定模型/词库/JNI/许可；ARM64候选58,745,799字节，SHA a79adf68d87eda210fc3ec95569b0760255220dad35eb9070a5eeae2fbde1cf3。[安装与固定包](CANDIDATE_RANKING_TRYOUT.md)、[复验及签名原始记录](evidence/context-guard-20261107/README.md)已更新。后续9aff只改测试诊断和CI，最终workflow仍运行中；原host失败不改写。


## 空上下文回退首轮实际CI与复验（2026-11-07）

PR #80的固定7ff77a9六条workflow已全部SUCCESS；PR #81固定8df2793的完整Android、VoiceKey、共享核心、Windows、同步、离线语音六条成功。新候选专项API28/36的14项方法门禁/schema2真实系统IME均通过并实际下载独立重验，原ZIP/固定身份/清理证据见[本轮归档](evidence/context-guard-20261107/README.md)。

候选workflow仍FAIL：host在自动安装Clippy组件冲突后未运行质量评测；API35方法门禁adb root失败，另system gate在种子提交后的shi输入阶段意外结束组字。空上下文无请求/种子你好已通过，不能把后者归因于前者或忽略。已启动同源码复验，并修复host显式toolchain选择、补充失败时固定生命周期/长度诊断；不改产品输入或降低原断言，新CI待运行。


## Android空上下文保留基础候选（2026-11-07，独立修复切片）

依据PR #80的跨运行库合成基线，新增非空可信上下文的生产调度条件。默认增强仍开启；空链不提交新的LM请求，正常接受键盘提交或允许初始快照后恢复。沿用原隐私、焦点、代次、取消与模型契约，未改共享核心/词库/权重/语音。

已扩充纯JVM上下文/worker/资源检查和schema2系统IME驱动：先真实按键验证空上下文无请求，再真实候选提交种子，验证模型排序及完整prefix+所见候选进入Editable；第二次冷暖尝试必须重新形成上下文。3组JVM和14项相关Python检查通过，产品及独立测试宿主已按官方API36r02/Java8源码目标编译。新的API28/35/36系统门禁尚待本切片CI，不能借PR #80/旧schema1成功填充；父API35失败仍保留。


## 候选质量与资源基线（2026-11-07，PR #80）

已将配对统计接入真实生产词库、release core和native8M模型，完成34条冻结合成用例、空/有上下文及两版运行库对照。v2/ORT1.28.2基础首选17/34，带上下文26/34（挽回9、损害0）；空上下文14/34（损害3）。1.24.4带上下文25/34，表明运行库差异不能忽略。小型人为语料不代表用户准确率，主机IPC/P95/RSS也不代表手机体验；未据此改变产品默认或调度。

语料v1两处拼写错误已在v2独立冻结修正，原语料/报告/首次core open失败均保留。[原始证据、资源数据及范围](evidence/candidate-quality-20261107/README.md)、[工具与复现](CANDIDATE_EVALUATION.md)已更新。134项workspace、fmt/严格Clippy、真实native15组/JNI36项/独立oracle、新7项runner及原4项聚合测试通过。初版v1的CI host作业成功；最终v2源码CI待回读。

父PR #79的候选等6条workflow成功，完整Android API35仍FAIL（原Launcher ANR遮挡启动、独立SAF失败）；安全原始现场已下载保存，不将旧失败改写为通过。下一切片应验证空上下文保留基础排序及重跑原系统门禁，继续更广语料与S25/其他宿主任务。


## 候选配对统计入口（2026-11-07，接续 7c1a0779）

新增离线合成观测统计器及 CI 单测，统一首选/前三/MRR、缺失目标、排序改善与退步、P50/P95。报告仅含聚合和输入摘要，拒绝非配对候选集、重复 ID、非法计时及超量输入，create-only 保存结果。实现与调用边界见 [评测说明](CANDIDATE_EVALUATION.md)。

这是统计基础设施，未连接 Android 采样器、未执行新模型推理或手机评测。主机四项统计/CLI 回归通过（含多目标、缺失分母、11类无效数据、隐私错误输出、输入上限及覆盖保护）；新 CI 尚待运行。生产输入/模型/默认开关未修改。S25、质量语料、能耗与其他平台门禁继续待验。


## 工作对话交接同步（2026-11-07）

[当前交接提示](WORK_HANDOFF_PROMPT.md)和[开发计划](DEVELOPMENT_PLAN.md)已统一为 `feat/offline-candidate-ranking` / PR #78，并明确其手动同步基线、已验源码身份及候选质量/资源的后续任务。旧交接按原字节保存在[历史文件](history/WORK_HANDOFF_PROMPT_PRE_CANDIDATE_20261107.md)，不再将早期语音分支或已完成的 `startVoice()` 修复作为当前入口。本次仅更新文档；以下七条成功 workflow 仍属于固定测试修订 `5e1a87c`，不声称在文档提交上重复执行。

## 默认开启的本机候选增强（2026-11-07）

**Android 开发版已接入并默认开启本机候选增强，三端专项实测全部通过，固定双 ABI 安装包已下载复核。** [试用包与开启说明](CANDIDATE_RANKING_TRYOUT.md)、[实现契约](CANDIDATE_RANKING.md)、[完整原始验收](evidence/candidate-ranking-20261107/accepted-42361234304/README.md)均已保存。

[PR #78](https://github.com/ForceMind/ZapIME/pull/78) 的产品实现固定 `3a11177b7d0b2ef054183f5297a282dcb650a14f`，最终测试修订 `5e1a87ccc345cbdb41635059c35cb63ce988b197`。从手动同步基线 `f727d203` 接续，采用固定 MSIME + chinese-ime-lm rerank-v2 8M + APK 已有 ORT 1.28.2。实际 CI merge checkout `4985350e8a7e30257afb58f12cf938c056ab8618` 与测试修订树相同。分支保持开发审查状态，尚未合并 main 或发布稳定版。

Android 新偏好默认开启，用户明确关闭的值保留。基础候选先显示，独立有界 worker 只重排最终可见的精确读音候选；个人规则、补全、部分上屏与原候选 ID 保留，输入线程不等待模型。当前会话最多 64 个码点上下文，敏感/禁止学习/无建议/搜索字段排除，资源或推理失败沿用基础候选。模型随包固定校验，不上传输入。其他三个原生宿主尚未加载该模型。

[候选专项 42361234304](https://github.com/ForceMind/ZapIME/actions/runs/42361234304) 五作业全部 SUCCESS。API28/35/36 各 **14/14** 实际模型/JNI/MSIME/Editable 检查通过，生产分数与固定上游张量的同运行库独立参考误差均 **0**，门槛仍 0.001。另三条真实系统 IME 路径均通过：默认偏好、生产词库/模型、6 次 `shijie` 触屏输入、当前 revision 的排序发布、点击所见“世界”精确进入 Editable、无 composing span；原系统键盘/设置、服务退出、合成资料与 IPv4/IPv6 规则清理全部验证。不是用方法探针替代系统键盘，截图也不作为绘制帧或真人上屏证明。

主机完整 workspace **134 项**（其中候选 **16 项**）、fmt、严格 Clippy 通过；Android Python **95 项**、资源准备 **14 项**、三组 JVM worker/上下文/资源检查通过。最终 CI 实际执行 native **15 组**、生产 JNI/JVM **36 项**及独立 oracle；普通页误差 0，本轮分批差 0.017479419708251953，仅描述该主机环境。真实生产库 3 组合成排序提交及过度补全/可见页修复前后原报告保留，不将机械通过冒充输入准确率。

既有回归分别保留身份：相同产品载荷的 a73 完整 Android [42360463238](https://github.com/ForceMind/ZapIME/actions/runs/42360463238) 六作业全过，VoiceKey focused [42360463313](https://github.com/ForceMind/ZapIME/actions/runs/42360463313) 八作业全过。最终测试修订 5e 的[完整 Android 42361234345](https://github.com/ForceMind/ZapIME/actions/runs/42361234345)六作业和[VoiceKey focused 42361234391](https://github.com/ForceMind/ZapIME/actions/runs/42361234391)八作业均已完成成功；三端实际系统 IME/服务退出/共享文件/网络清理原件已核。该固定修订的七条 workflow 已全部 SUCCESS，包括候选、共享核心/Apple、完整 Android、VoiceKey、Windows、离线语音 CPU 和独立同步服务。最终元数据另存，较早的进行中快照保持原样；后续文档提交不改写已验源码身份。

两份产品 APK 已实际下载，复验 SHA256、v3 签名、16 KiB 对齐、固定模型、原生库和许可证。后两次修订只有测试与证据变化；APK 内容逐成员相对首轮实现仅开发签名证书不同。首轮跨 ORT 参考失败、第二轮 adb shell 分号设置恢复失败均保留原字节，修正未放宽数值/读回/清理门槛；完整过程见验收目录。

S25/ARM 手机、长时间输入、真实语料首选率/误排序率、RSS/P95/能耗、25M 对比、其他三端模型宿主、正式签名/稳定发行及训练来源声明差异的最终澄清仍分别验收。本次没有操作用户设备或服务器。

## 前序手动同步进度（保留原记录）

更新时间：2026-11-07 00:13 PST（America/Los_Angeles）。本轮已实际开发、测试、保存GitHub并下载核验APK。累计汇报次数无可靠连续记录。

## b86实测结果与新页驱动复验（2026-11-07 00:13 PST）

固定 `b86e4f27fcce2c5d0bd394b139463bb52ea5fbf9` 的新API28 HTTPS作业 [128347475674](https://github.com/ForceMind/ZapIME/actions/runs/42353573084/job/128347475674) **SUCCESS且已实际下载重验**。三阶段2+10+2项全部通过：未信CA拒绝、临时系统CA后生产Android同步访问真实Go/PG、wrong SAN拒绝、删除CA后的新进程再次拒绝。双profile上传2条、cursor均2/head2，badSAN HTTP0；137项原系统CA基线、临时证书/staging、产品UID10067双族精确规则、测试包、Go/TLS/私密目录清理全部通过。[原ZIP/原joblog/独立验证](evidence/manual-sync-20261106/b86-https-api28/)保留精确head/checkout/tree及scope，不能称原厂根库、两台手机、35/36 HTTPS、公网/R2/配对已验。

[共享42353573085](https://github.com/ForceMind/ZapIME/actions/runs/42353573085)四job全部SUCCESS：mac118、Ubuntu118、Windows115（3项Unix专用不参与Windows编译，非SKIP失败），AppleHost3个模拟器XCTest及macOS/iOS开发宿主编译通过。原mac夹具失败修复已在真正mac重验，未放宽NOFOLLOW。[完整原日志](evidence/manual-sync-20261106/b86-shared-ci/)保持原字节/CRLF；Apple ZIP只核元数据未下载，不虚构真机/公证。独立[服务42353573054](https://github.com/ForceMind/ZapIME/actions/runs/42353573054)的新client17命令、23个Go测试/0SKIP、PG/S3、安装及新DB/对象桶恢复也全部通过并下载核验。

b86 focused整体**仍失败**：三端原47项均通过，但新增页面10项均在 `key_queued_cancel_before_io` 第4项失败，前三项通过且清理完成。[三端原失败](evidence/manual-sync-20261106/b86-pages-first-failure/)不改写，原报告只有wrapped Exception，没有伪造inner cause。源码显示测试在同一主线程点击正按钮后立即读request，尚未给AlertDialog异步派发listener的机会；这是修复依据与待复验推断。当前仅把正常点击与新鲜排队观察拆开，并等待主线程实际派发；真实queue==1、latch/drain/barrier、cancel/selection/generation/迟到、DB/vault及清理断言全部保留。失败阶段只增加固定白名单诊断，不使FAIL通过；drain第二错误保留为原异常suppressed。主机全Java编译与6项严格validator通过，新三端页面**待本次提交CI**。准确范围为真实finish后失活/迟到拒绝，未单独计数onStop回调或证明活动HTTPS强制中断。

本次只修test-only驱动并归档证据，不改生产APK逻辑、平台信任或权限。累计汇报次数无可靠连续记录；当前手机/原厂PKI/实际R2、正式签名与四端完整产品仍未验收。

## 当前试用包与HTTPS验收接续（2026-11-06 23:58 PST）

最新已实际取得的Android候选仍固定 `e3c4da10b5f90917c2c8d17aeb8fc382f78ec4f9`，已提供[双ABI试用与固定版本一键部署](ANDROID_MANUAL_SYNC_TRYOUT.md)。原ZIP235395045字节/摘要、两APK、相同开发签名v3、18 core JNI、许可证、模型排除、16KiB与默认TLS/private页面均已实际检查；[包校验原件](evidence/manual-sync-20261106/apk-e3c4/README.md)。没有安装或操作用户手机/服务器。

固定e3的focused42351436372七作业及full Android42351436401六作业全SUCCESS，三端各47项严格重验和原键盘/语音/资料/备份/隐私/系统IME退出结果分别保留；新共享客户端服务42351436402全SUCCESS，实际17命令真服务/双库、PG/S3与安装灾备完整通过。完整证据已保存[本轮目录](evidence/manual-sync-20261106/)。

共享checks42351436378的macOS测试**实际失败**：SQLite NOFOLLOW拒绝 `/var` 祖先系统别名下的临时路径。原log与Linux精确反例保留；只把有效测试/自有示例父目录规范化，保留产品writer函数体、Android JNI、Cargo.lock和全部符号链接/schema/预算保护；新增父别名拒绝、规范路径通过回归。修复后主机workspace118/fmt/strictClippy及JNI host3通过；修复后的macOS必须等新CI，不用Ubuntu结果代填。

继续新增test-only验证：10项真实新页面确认/负取消/实际worker排队取消/恢复本机读取与清理，以及独立API28真实HTTPS作业。原产品平台TLS/hostname不改，仅在严格受保护的一次性API28系统副本加入本轮CA；必须before不信任、真实Go/PG双profile传输、wrong SAN拒绝、after再次不信任及根库/自有网络规则恢复。细节见[ADR-023](ADR_023_ANDROID_SYNC_HTTPS_CI.md)。主机Java编译、80项Android Python（含29个HTTPS guard/report检查）、真实host TLS/Go/PG已通过，Android新增页面10项及系统CA/HTTPS三阶段仍NOT RUN，待新源码CI。

e3旧候选没有手机HTTPS/公网PKI/实际R2证明；未来受控CA测试也不等于原厂信任库、两台手机、S25、配对或四端同步完成。仍不合并/发布稳定版，不触碰用户设备、DNS或生产服务。距23:28收口约30分钟；累计汇报次数无可靠连续记录。

## 新工作切片：显式手动加密同步（2026-11-06 23:20 PST）

[PR #73](https://github.com/ForceMind/ZapIME/pull/73) 固定 `931d30ec478288e910f9c0d884fa5e9024c88f61` focused [42349924323](https://github.com/ForceMind/ZapIME/actions/runs/42349924323) 的本机准备三端全部通过；原ZIP已实际下载，严格复验每端11项JNI/Keystore及10项真实系统文档UI、同根/缺材料恢复、单次触摸和完整清理。API35本轮确实观察抽屉覆盖并关闭一次；API28/36未观察到覆盖，未声称运行关闭分支。[固定源码三端原始证据](evidence/sync-preparation-20261106/accepted-saf-42349924323/README.md)保留旧失败及新成功的独立身份，不用于代填下面新传输代码的结果。

[PR #74](https://github.com/ForceMind/ZapIME/pull/74) 保存服务端密钥身份CAS：实现提交 `1858895a490dad18de9696ff772ef6db410ef9f8`，合入931后为 `e8e016cb6fe932d58cad2b04ed5ed6ab0f89ed9e`。GET/PUT `/v1/key-descriptor`、当前owner首次登记、同根幂等、不同根/legacy停止、Push异key拦截和schema3防降级已有实际Go/PostgreSQL/race/vet、旧二进制拒绝及真实根材料/pg_dump新库恢复证据；[原始日志与限制](evidence/sync-key-descriptor-20261106/README.md)。对应Docker/S3/安装器CI仍按实际结果更新，不当作本地已经运行。

最新开发分支 `feat/android-manual-sync` 基于上述服务merge，接入 [手动同步实现](ANDROID_MANUAL_SYNC.md)：共享typed Descriptor、实际持久冻结字节及AEAD快照核对、严格ACK与认证整页入口，4项独立JNI；Android独立密钥核对/登记和单轮传输页面。确认锁定所见server/account/device/key指纹，网络前后复核完整连接与实际材料的DB根指纹；默认不上传，无后台轮询或自动重试。冲突、旧历史/缺key与完整新设备灾备未解决事项仍明确保留。

主机原session TLS31、descriptor TLS26、transfer TLS43及有界队列检查通过；轮次策略41条断言通过，涵盖先身份/拉取后stage、原buffer传递、16次上限、未知ACK不自动重试与取消后保留已提交计数。源8/API36 Java编译通过。共享Rust、额外JNI/密钥解析/真实服务端到端与新源码Android三端检查继续完成，待固定提交和对应CI记录；不沿用931准备层或08语音包替代。手机HTTPS/多设备、S25/自然人声及正式签名仍NOT RUN。

23:28 PST收口更新（距23:20检查点8分钟）：新共享客户端/存储/原生桥工作区114项测试、严格fmt/Clippy、实际JNI源的Linux主机3项边界及strictClippy、Android Python47、source8/API36全部产品与voice-tests Java编译通过。真实回环TLS31+26+43、有界worker、轮次策略41条及文件IO9项通过。使用生产existing-v2写连接的新共享client已在真实Go/PostgreSQL上跑17条CLI命令，双库加密交换、原密文丢ACK重放、重复确认、无回声、错根前拒绝与坏后半页回滚/原密文保留均通过；[原始主机/本地服务/服务CI证据](evidence/manual-sync-20261106/)固定源SHA。新Android14项密钥和12项transfer专项已写入独立CI硬门禁，实际执行仍待对应提交。

PR74的固定e8e016服务[CI42350448294](https://github.com/ForceMind/ZapIME/actions/runs/42350448294)已SUCCESS：真实PG+S3的23个顶层Test（0 SKIP）、容器、vuln、原双设备灾备、一键/重复安装及全新DB/对象桶恢复均通过，原artifact ZIP已实际下载重验。不能把这份旧fixture服务CI当成新manual client Docker/S3通过。新落库词库/候选在新输入会话生效，保留组字的旧handle不即时热更；新UI和指南已说明。

累计汇报次数无可靠连续记录。所有切片尚未合并、未发布稳定版、未操作用户设备/生产服务器/DNS，仓库保持PUBLIC。

## 新工作切片：本机同步材料准备（2026-11-06 22:23 PST）

新分支 `feat/android-sync-preparation` 从本页固定Android候选源码接续，单独审查同步准备，不改变候选包的源码/摘要身份。实际新增typed密钥与专用恢复包、受保护create-only存储、SQLite账号/key ID/根指纹原子绑定、独立JNI、准备页与严格11项Android探针。用户显式操作，零HTTP/零自动上传。

主机工作区99测试/fmt/严格Clippy、Android Python38、文件IO9、全部产品和voice-tests API36 Java编译、133包核心许可收集通过。对应Android JNI/Keystore/页面与双ABI构建尚待新CI；正向SAF与手机未运行，不能使用旧包代填。详见[本机准备实现及限制](ANDROID_SYNC_PREPARATION.md)。原密文存在但包装密钥丢失时仍拒绝原地重置；没有完成远端密钥登记/配对、实际HTTP同步或完整恢复。

第一实现提交 `9e095fccd78dbb2240e147d60d9543143f8c7d43` 已保存于 [PR #73](https://github.com/ForceMind/ZapIME/pull/73)，base为PR #71开发分支。后续增加严格10项新页SAF UI作业、缺材料禁创建UX和同步worker8项队列上限；新主机Python40、实际TLS31/队列恢复、全部Java编译通过。Android构建/11项方法与10项提供程序UI仍等待真实结果，不把测试代码存在写作通过。

23:05 PST 实证更新（距本页22:23检查点42分钟）：`9e095fcc` focused [42347009455](https://github.com/ForceMind/ZapIME/actions/runs/42347009455) 七作业成功，API28/35/36各11项真实JNI/Keystore/Activity检查通过；ZIP、完整job日志及摘要已实际下载固化于[首轮证据](evidence/sync-preparation-20261106/first-native-42347009455/README.md)。

`5b2d9488` focused [42347662267](https://github.com/ForceMind/ZapIME/actions/runs/42347662267) 双ABI构建与三端VoiceKey专项成功，准备层三端原生11项通过；新页SAF UI仅API28的10项通过，API35/36均在实际打开文件失败。原报告、完整日志、失败截图及严格冻结校验器身份已保存于[SAF首轮证据](evidence/sync-preparation-20261106/saf-ui-42347662267/README.md)。现代系统截图显示导航抽屉覆盖测试文件名，而底层无障碍节点仍报visible。当前只修测试驱动：观察到特定DocumentsUI导航区域覆盖时执行一次公开返回动作，确认区域消失、重取稳定文件几何，再执行原来唯一FINGER触摸；增加相应报告硬门禁。不是通用遮挡检测或产品恢复逻辑修复，新提交三端CI待运行，不能把清理成功或原生通过写成SAF成功。

后面的双离线候选结论对应其原固定源码与产物。累计汇报次数无可靠连续记录。

## 当前交付结论

**Android 双离线引擎 Alpha 候选现已可供试用，也可以交本地 Codex 接续。** 产品源码固定 `08e84980562ecc8fab436ffcdab6e5aee8c567e7`；后续测试提交 `be79d084eef1f835e7504f134f46ba315b36df18` 未改变产品路径，在 focused [run42227414903](https://github.com/ForceMind/ZapIME/actions/runs/42227414903) 完成 API28/35/36 全部专项。固定 APK、SHA、签名、独立模型准备、离线使用和备份说明见 [Alpha 试用指南](DUAL_VOICE_ALPHA_TRYOUT.md)。

这是候选试用层级。三星 S25/ARM Android、自然人声、实际 OS 撤权、同机质量与能耗、正式签名仍 NOT RUN。四端完整产品、E2EE配对/资料同步/完整恢复、用户服务器实际部署及英语伴学实际翻译/UI未完成。X-ASR 继续默认，不预先推荐 VoiceKey。

PUBLIC 仓库 ForceMind/ZapIME；分支 `feat/voicekey-engine-import`，复用 PR #71 / Issue #72。main最新核验 `5621ab0e81780ca58c6cf74e97c93928a10f981a`。未强推、未合并、未改可见性、未发布稳定版，未操作用户电脑、手机、服务器或 DNS。当前文档和证据提交会晚于上面的固定产品及测试提交；不能把新触发且尚未结束的 CI 当作已通过。

## 实际实现

- 入口以 `VoiceEngineSession` 固定引擎，独立模型准备和 worker 校验；覆盖仅 X-ASR、仅 VoiceKey、两者都有、均无、所选模型损坏。使用 VoiceKey 不要求安装 X-ASR。
- Rust 单物理解码槽、真实模型内协作取消、有界 PCM/partial、无样本/全零空结果、没有新 partial 保留预览、尾块与真实 worker 回收。不是 abort 等待即强杀推理。
- 真实 JNI 背压定位后改为专用语音 worker 最多5秒取消感知等待；不增队列、不丢帧、不重复计数。停止/排空/final 共30秒，重复停止不延期；main Handler 独立 watchdog 协作取消并拒绝迟到结果。
- 模型缓存原子替换身份、导入缓存隔离、闲置释放；JNI参数/异常和新 `finish(long,int)` ABI 边界。确认前多处复查权限，原输入连接、ticket/epoch、选区、上下文与隐私事务最多插入一次。
- 官方固定原包及全部成员尺寸/SHA受信清单、有界导入、暂存验证/恢复与旧有效模型保留；17类存储故障夹具。真实 ENOSPC、断电/杀进程与手机提供程序仍需独立验收。
- 锁依赖与固定 vendor，独立32包依赖许可、8JNI、动态依赖、16KiB/签名/模型排除硬门禁；保留来源、不编译上游非公开云协议或凭据。

关键提交：`20f68dcc`来源审计、`5bbfe310`运行时/入口/可信导入、`c7b98ebb`权限确认复查、`767ead79`精确失败证据、`45d9057b`独立模型无权重测试链、`08e84980`背压/预算/独立producer、`c56b3cbc`真实手指测试事件、`be79d084`隔离模拟器软键盘准备/读回/恢复。

固定上游：VoiceKey `3ba017826eef7fac405198510b03859eb5b6c8c4`；MSIME `97d652a49cabb0887355b84186af2aa9032d3814`。vendor未修改。

## 当前真实证据

| 范围 | 实际结果与覆盖边界 |
| --- | --- |
| 仅 VoiceKey 的 Android 专项 | be79 focused42227414903，API28/35/36全部SUCCESS。实际下载ZIP、核GitHub digest，再用严格校验器重验；每端14主案例、23条真实Editable、5条JNI边界、30秒受控watchdog、模型版本/SHA、仅所选模型、预览/确认和无迟到上屏检查通过 |
| 音频生产与队列 | 每端独立单调时钟 producer 使用生产 VoicePcmQueue；125490原样本+371零尾块=125861全部生产并接受。没有以同步 accept 放慢 producer；不等于自然麦克风 |
| 系统 IME | 三端实际激活、静音 AudioRecord、停止/取消/重录/确认保护、切回已核系统IME并等待服务退出；IPv4/IPv6精确产品UID离线规则及移除、原测试文档清理均通过，无产品 fatal/ANR。静音不能证明自然语音质量 |
| 测试环境恢复 | API36实际读到原软键盘设置0，设1/读回1并恢复0；API28/35原1并恢复1。仅临时专用模拟器，未改产品显示策略、反射强建视图或降低断言 |
| 原有输入与 X-ASR | 固定产品08 full42221304627的API28/35/36原输入/X-ASR/主题/资料/隐私/备份/真实退出均PASS。该旧运行的VoiceKey现代驱动失败仍保留，由be79专项独立复验通过，不能把旧整个workflow称全绿 |
| Native ARM/x86 | 产品08 run42221304426，两架构各26测试、数值极值/尾维度参考对照、严格fmt/Clippy/locked及微内核诊断PASS；是Linux原生ARM，不是Android手机 |
| 真实固定模型CPU | 产品08 run42221304326，两架构实际生产Java导入、断网Rust推理、空/零/±1及取消回收通过；下载metadata尺寸/SHA核对，无权重/音频回传。CPU辅助喂入不同于JNI push_wait，结论分别记录 |
| 主机检查 | 根Rust87、独立适配器26、JVM路由/预览/预算14及模型存储17；Android Python35，产品/API36 Java编译通过。模拟权限ContextWrapper不等于OS撤权 |
| 固定产物 | full08 artifact13503554301实际ZIP234974569B/SHA256 `5e18aebd7a15b575acc8c01d0ea8bb77c44bce222b9e35d6084d6da23b2aec73`；ARM与x86产品、签名、源码/32许可/8JNI/5库16KiB/官方SDK dexdump均核验，详细APK SHA见试用页 |

专项三模拟器的首非空partial/producer EOF到final分别：API28 1400/1625ms、API35 1400/2173ms、API36 1900/1588ms。这是固定单句合成fixture的一次运行，不是 P50/P95、自然人声或 S25 端到端速度；30秒watchdog探针是实际模型已加载的空闲worker受控取消，不声称覆盖活动矩阵计算强制终止。

## 质量、失败与授权边界

同一125490样本PCM、4线程，原生ARM/x86六轮输出一致；固定speech-v1 CER=15/22≈68.18%，全部错误保留。重复不算新增语料，不用100%-CER称准确率，不据此推荐第二引擎。自然人声与两引擎公平对比尚未运行。

首次、第二轮、focused背压失败、08现代provider失败及c56的API36软键盘拒显原件完整保存在本轮证据下。没有删失败或放宽输入/时限/模型断言；最终的手指事件及CI软键盘准备均为测试环境修补，产品仍08。

官方模型身份审计run42209579465：`wechat-offline-20260710220526250`，原包102920639B/SHA256 `b3729fbe928b25740cc9cd781537175b1db4a445bd78bf464267c0c4633e0863`。已确认作者允许源码整合，保留署名；不由此推导第三方权重再分发权。VoiceKey权重不进入APK/公开测试产物/备份/R2，用户按固定官方来源显式取得。开发签名不同runner可变；升级前保留可恢复备份，不承诺覆盖安装。

## 本地 Codex 与下一轮

现在可克隆开发分支并初始化固定子模块，读取 AGENTS、本页、[接管指令](WORK_HANDOFF_PROMPT.md)、[整合契约](VOICEKEY_INTEGRATION.md)与[验收矩阵](VOICEKEY_ACCEPTANCE.md)。已有工作树先检查/保留未提交改动，不强推或重置他人工作。

当前候选交付后，先按[S25集中验收单](S25_DUAL_VOICE_CHECKLIST.md)一次完成真实手机录音、系统权限/外设/焦点、自然语料、冷/热加载、首字/定稿、CER及资源/能耗，记录模型SHA、配置、样本数及P50/P95；再决定默认推荐和修复范围。正式签名/升级、源码授权材料标准化及长期四端/E2EE同步另行完成。缺少手机/证书时不虚构结果或承诺无人执行的后台研发。

[开发计划](DEVELOPMENT_PLAN.md) · [原始本轮证据](evidence/voicekey-runtime-20261106/) · [此前状态原文](STATUS_HISTORY_20261106.md)。

最终专项下载原件、逐文件摘要和严格校验结果见[三API通过证据](evidence/voicekey-runtime-20261106/accepted-model-42227414903/README.md)。
