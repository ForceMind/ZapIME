# Windows TSF 开发宿主

<a id="w8"></a>

### W8 账户与同步

进入「管理 → 账户与同步」。可选仅登录，或勾选手动个人词、常用短语、收藏后登录并开启。用户中心打开同源托管页面。临时剪贴板和自动学习不传输。关闭设置后账户进程继续检查，正常每 30 秒一轮，首次启用及手动同步立即检查。当前设备退出后停止自动任务，DPAPI 保留原绑定、安装身份和原密钥，已撤销或过期不会在后台自动申请新设备。账户服务未配置时显示本机状态，不发请求。

构建入口为 `scripts/build_windows.ps1 -AccountConfig <本地公开配置文件>`。缺省构建不含账户服务配置。配置只含七个公开字段，构建清单同时校验配置和数据程序。示意值不可用于真实登录。

```json
{
  "server": "https://sync.example",
  "issuer": "https://id.example/issuer",
  "audience": "https://sync.example",
  "client_id": "desktop-client",
  "authorization_endpoint": "https://id.example/authorize",
  "token_endpoint": "https://id.example/token",
  "user_center": "https://sync.example/console/"
}
```

服务须包含 [W8 接口](https://github.com/ForceMind/ZapIME/pull/140)，启用自动设备授权、Console 及托管密钥。使用公开 OIDC 客户端、授权码 + PKCE S256、动态临时端口 `http://127.0.0.1:{port}/callback` 和 `openid zapime.device_enrollment`。撤销其他设备用新鲜访问令牌的 auth_time 和 jti。服务未提供资料修改时间，冲突双方显示设备和各自修订。仅在服务明确要求原密钥时进入恢复；本机核对旧包账户及恢复码，再由服务核验原登记密钥。

隔离验收入口为 `cargo test --locked -p zapime-sync --test windows` 以及构建期间的 `ZapIMEAccountTests.exe`。后者使用临时目录、合成身份和网络响应，实际执行 Windows CNG、DPAPI、Rust 数据程序和 SQLite。真实浏览器、正式身份提供方、双机联网、安装及部署均需另行验收。

### 四模型体验包升级

2026-12-18 UTC · `windows-context-ranking` 的 `173aa3a` 已通过 [隔离 Windows 验收](https://github.com/ForceMind/ZapIME/actions/runs/50221362285/job/154889463922)，含真实 RichEdit 同音词上屏、确认学习与隐私排除。升级夹具使用同版文件模拟已安装包，验证清单拒绝、切换维护入口后取消与恢复。断电中断未测。

本机使用该提交本地构建的未签名 x64 体验包 `ZapIME-W7-173aa3a-x64.zip`，SHA-256 为 `02bcc58df87bb8f6d5ad96ce696101b223768c4f75af7741ba0a62b32a6c4890`。安装器 SHA-256 为 `7c1dabd9d2fda8a79f3d07fb4f5166238bf47d175eb5ff08b3f54b3a1e644879`，清单为 `c9c74e4f5a5d84be4c429652224c8c87b21364b124f13b4386b9979007bb9180`。从原版 `b6f685c` 升级退出码 0，注册 DLL、登录和卸载入口均指向 `173aa3a`。回读安装器、清单及全部 321 项文件通过，含双服务及四模型。仍观察到旧服务，应用实际使用的版本可在「管理 → 更新」查看。本机只核对安装状态及离线合成排序，未在用户应用内试打。

将体验包完整解压到独立目录，再运行其中的 `ZapIMESetup.exe`。除原有 W6 迁移外，支持从已核对的 W7 开发版 `b6f685c` 及本机体验包 `173aa3a` 原始双服务安装升级。仅切换当前用户的注册和维护入口，保留旧目录及个人资料，未知安装或被改写的入口会被拒绝。新版本沿用安装页面的更新选项，开发包没有配置正式更新源。新打开的应用使用新版，已加载旧 DLL 的应用需要保存工作后完整退出再重开。

升级前请核对安装目录含四个 `EngineResources/Ranking` 文件。旧版管理程序及服务更新不负责交付这些文件。发生取消或错误时，安装程序尝试分别还原原版注册和维护入口，遇到外部变更会保留现场并报告错误。

<a id="local-ranking"></a>
## 2026-12-18 · 本地同音词排序（独立开发分支）

### 单字调频与前文

单字全拼和首字母按各自编码记录。只计算引擎能确认完整上屏、读音匹配的字典单字，简写限单个首字母。每次直接选择增加一份确认，确认数上限 8，每 7 天衰减一份。对已有候选的正确全拼，每两份确认给首字母贡献一份，最多三份，直接选择优先于同分的转入偏好。达到三份可进入首选，较低分只有限前移。转入在同一次资料查询中按编码和字索引计算，不复制记录。旧版只有最近使用时间的记录不猜历史次数，整词、整句、纠错和分段不拆开加分。

普通输入有可信汉字前文时，后台模型可按前文改变单字首选。置顶和手动条目保留优先权。空格使用按下时的可见顺序，不等待模型。没有前文时沿用词库和个人偏好。关闭学习或私密输入不新增计数，也不启动单字模型评分。

### 整句连打与分段提交

一次全拼组句时，原解码器默认只返回一条整句。Windows 开启引擎已有的整句备选，保留同读音、同前缀、末词为双字的至多两条额外路径，保留原索引和分段行。首屏查表仅用本次已解码的共同前缀和尾词，不读取编辑框前文。后台评分仍要求非私密、学习开启且资料查询成功。手动词和置顶优先，整句提交不增加尾词的个人精确计数。词典未召回、不同分词或纠错读音不在此次保证范围内。

### 快打首选实测 · 05:01 UTC

已从 `173aa3a` 升级到 `f01ee78`。[Windows 隔离检查通过](https://github.com/ForceMind/ZapIME/actions/runs/50227878290/job/154910656536)。本机未签名包 `ZapIME-W7-f01ee78-x64.zip` 的 SHA-256 为 `5d584593ad22ddfe2a1e28399fc57a983fc323a956abaeaa4b3b7104c619e9fa`，安装器为 `4399f4c2e009f766a7d2ee7b5d5672b24b16c8def5d15d9cc0eaf670ce9a2dce`，清单为 `111fec82c2dea7d20d9b07d35782ea248605e28f407027549a681a7c83562310`。实际加载的主服务为 `677cb8797478ad4f7d12d47f5817419c7f6465f35d1094425996f633fb468e12`。未配置正式源。后续升级需核对这组安装标识。

同一独立 RichEdit 探针在两次运行中各用全新隔离库，实际键入合成前文，再用一次 SendInput 发送末字母和空格。旧版选「仙六」，新版选「限流」。重置前文后，旧版等 33.34 ms 仍选「仙六」，新版 32.82 ms 选「限流」。另一次等待稳定的观测中，「限流」首次成为首选分别耗时 33.74 和 6.77 ms。两版均校验编辑框实际加载路径、候选服务和最终正文，并恢复输入源。

| 每秒按键 | 旧版 P50 / P95 / 最大值（ms） | 新版 P50 / P95 / 最大值（ms） |
|---|---|---|
| 25 | 6.56 / 9.08 / 12.60 | 6.66 / 8.62 / 15.10 |
| 50 | 6.25 / 7.96 / 10.21 | 6.70 / 8.63 / 9.96 |

每版每档 198 键，测发送到编辑框正文或组字变化，不含屏幕刷新。两版最终文字和中间状态均完整。单独计时新增前文转换、查表及候选和标记移位与还原，Release 下每批 1000 次、各 200 批，3 / 8 项的批均耗时中位数为每次 0.064 / 0.158 微秒。整条链路存在波动，单轮结果无法证明完全没有耗时差异。用户历史偏好、其他应用或已加载旧服务的窗口可能有不同结果。

普通编辑框内，全拼完整、光标位于拼音末尾、学习开启且有多个同读音系统词时，先显示引擎结果。只有满足个人资料访问条件才读取本次组字前最多 32 个 UTF-16 单元，截取末尾连续汉字，在已验证服务的匿名本机通道中随当前显示请求传递。数字、网址、换行和标点截断前文。前文不入库、不记日志、不发网络。私密输入、关闭学习、资料查询失败或没有可信前文读取路径时不启动本轮评分。隐私检测仍依赖应用正确声明输入范围。无拼音时不弹出下一词。

构建时 `scripts/windows_first_frame.py` 从校验过的拼音库和键盘模型词表生成只读索引，随服务编译。首屏只对符合条件的双字同音词查表，优先查前文末两字与候选组成的完整词条。缺少明确搭配时，对没有长词佐证的词库首选，综合其他同音词的权重、长词用例和字符常见程度作保守调整。前文已出现首选首字时保留原序。空格按可见顺序提交，无需等待推理。首屏可能与后续模型判断不同。

独立低优先级线程首次按需校验并加载四份权重，只保留一个待处理请求。二元、三元表按相邻词提供证据，键盘和桌面模型结合上下文比较至多八个同音完整词。桌面模型缺失时退回键盘评分，基础评分资源不可用时保留首屏结果。精排可恢复原序或改选其他候选，补全、简拼、纠错、分段和不同读音不参加比较。鼠标选词、翻页、导航及新一轮输入会阻止迟到结果改变选择，候选菜单与提交仍映射至同一原始索引。

置顶和手动词优先。精确完整的系统词经实际选词和上屏确认后才累计调频，默认三次后优先，上限八次，每七天衰减一次。原 v1 本地库按需在事务中增加两个有默认值的计数字段，旧记录从零开始。取消、分段、纠错和旧客户端的无标记学习不会增加精确计数。关闭学习阻止新增学习和上下文评分，已保存词仍可按原有管理方式删除、清除和撤销。

### 构建与复查

Windows 的 `scripts/build_windows.ps1` 使用 `python scripts/fetch_resources.py --windows`，缓存为 `target/windows-resources`，发布目录必须包括 `EngineResources/Ranking` 下两个 MSNG 文件和两个 safetensors 文件（合计 53,966,496 字节）。沿用固定上游，未改 vendor。需要配套接入 DLL、服务、资源和声明，单独更新服务无法交付此次能力。

从仓库根执行以下离线对照。第一条测试需提前准备好校验过的 Windows 资源，最后一条另需原版和当前版各自编译的 Release DLL。原生测试从独立构建的 Release 目录运行 `ZapIMEWindowsTests.exe`，不注册系统输入源。

```powershell
$env:ZAPIME_WINDOWS_RANK_RESOURCES = (Resolve-Path target/windows-resources/Ranking).Path
cargo test --release --locked -p zapime-core --lib pinned_weights -- --ignored --nocapture
python scripts/windows_ranking_probe.py target/f4af737.dll target/release/zapime_core.dll target/windows-resources
```

| 合成样本，实际词库候选 | 原版首选 | 重排后首选 | 两版前五 |
| --- | ---: | ---: | ---: |
| 开发对照 18 例 | 7 | 16 | 17 |
| 另留 12 例 | 6 | 10 | 11 |

首选指后台结果完成后的顺序。开发集仍错选「谈公事」「刷新世界纪录」，另留样本的「代买」未召回、「收集」仍排第二。专项给定候选的六例初版两档均为 3/6，校准词频偏差及多字语境后键盘档 4/6，四模型 6/6。六例中二元命中 2 次、三元 0 次，独立句首探针有 1 次真实三元命中。样本少，仅用于回归。

本机 x64 Release 与 `f4af737` 交错运行，每版 558 次合成按键。引擎调用、JSON 与空合成库查询合计 P50/P95/P99 分别为原版 0.351/1.429/1.922 ms、新版 0.310/1.234/1.605 ms。新版模拟单槽并发，三轮完成 2、3、3 次评分，快打时旧任务被替换。独立同步计时的后台打分在开发集、另留集中位数为 44.529 和 38.592 ms。未覆盖 TSF 编辑锁、前文获取、跨进程通信、候选绘制或真实用户输入，无法据此保证端到端零延迟差异。

## 2026-12-17 · W7 安装与自动更新

1. 将 Windows x64 开发归档完整解压到新目录，运行 `ZapIMESetup.exe`。安装器依赖 Windows .NET Framework 4.8，安装到当前用户的 `%LOCALAPPDATA%\Programs\ZapIME\<提交短号>`，保留原输入源。首次注册需要 Windows 允许写入对应的 TSF 语言配置。迁移识别已核对的 W6 开发版 `b4d8aea`，保留旧目录。未知安装和其他版本不会被强行覆盖。
2. 在普通输入框用 **Win + 空格** 选闪电。结束组字，按 **Ctrl + Shift + 分号键**，从「管理」进入「更新」。改过快捷键时使用新绑定。更新页分列本机安装的服务和当前应用实际运行的服务。安装完成页直接打开设置时没有来源应用，不推断当前运行版本。
3. 这批开发包没有正式更新源和公钥。设置可保存，登录时助手会直接退出，不发请求。配置完整的构建在登录和安装后启动检查助手，每 12 小时尝试一次。关闭自动检查会同时关闭自动下载，仍可手动检查。只开启检查时可在发现新版后点「立即下载」，也可以稍后再处理。已开始的下载独立运行。
4. 兼容服务显示「新版已就绪」后，完成组字，切到其他输入法再切回闪电。原文档保留。重新从原应用打开「更新」核对。首次迁移 W7 涉及接入 DLL，已持有旧 DLL 的进程需要保存工作并完整退出一次。仅关一个标签可能无效，无需重启电脑。
5. 打开「版本管理」查看历史。下载或验证失败不会改动现有输入服务。新版无法启动时优先恢复上一可用服务。无法确认运行状态时请重新切入并核对。若无法输入，先用其他输入法，可以从安装程序打开设置后重试恢复。
6. 先切到其他输入法，再从「版本管理」或 Windows「已安装的应用」卸载。若提示占用，保存工作并关闭仍占用的应用后重试。默认保留本机资料。清除需要再次确认，仅处理该用户的 Windows 词库与剪贴板数据库、收藏及设置文件，不清空系统剪贴板，不涉及云端。旧开发版本目录单独保留。

### 更新包与证据边界

开发包未做 Authenticode 签名。下载前核对 Actions 对应提交和归档摘要，安装时再用编入安装程序的清单摘要核对各项文件。兼容更新只分发服务程序，不能通过此入口更新接入 DLL、资源或安装器。构建入口 `scripts/build_windows_update.ps1` 的 `-ManifestUrl` 与 `-PublicKeyXml` 须配对提供，默认均为空。公钥只允许 RSA-3072 标准公开参数。清单格式见 `platforms/windows/update/Feed.cs`。服务文件按摘要命名。首个版本序号下限为构建提交的 Unix 秒时间，发布新内容需要更高序号。不要向仓库、安装包或用户配置写入私钥。

隔离验收使用一次性密钥、合成传输流和真实服务文件。签名、哈希、版本检查和文件写入均执行真实代码，不代表公网证书握手、正式签名发布或长期定时更新已经验证。

### W7 验收

- [Windows Actions 50218708894](https://github.com/ForceMind/ZapIME/actions/runs/50218708894/job/154880730134) 对应 `b6f685c1974ab133397b08289bdc89297c39239d`，归档 `17192631642` 的 SHA-256 为 `965d6f4e9e980dc6088fe0fcd37a0bbc38aaa4095b8aafe8633d04ba99ad8f7c`。已核对两份服务与全部安装清单文件。安装程序 SHA-256 为 `1b17b6ee008939e4cd67f18a3a534109faacadbf9c7a2a6c5d07b0a025312e82`。
- 隔离 Windows 编辑器 PID 4988 保持同一窗口和接入 DLL，按键期间服务不变。切回后服务从 `e408834dc061…` 切到 `aa3e756d2a3c…`，故意发布不可用服务后重新握手并回退到后者，核对真实上屏与持久记录。W1–W6、安装前取消、实际安装入口、重复安装、签名下载、回退后拒绝降级、占用保护、保留与清除合成资料以及语言环境恢复均通过。安装与卸载走程序入口或调用相同业务方法，未逐按钮自动化整个安装向导。
- 本机安装与回读通过。独立 RichEdit 第一轮 PID 11260 实际上屏、更新与版本管理通过，随后 `settings_readback` 失败。仅给外部探针增加诊断，完整复测 PID 24352，服务 PID 7196，实际服务摘要 `aa3e756d2a3c19827f971465e7c8635a802af6c40068b2418345c23264473884`。选择第二候选上屏“你好吗”，设置修订号 1、2、14 回读一致，更新页状态 2（未配置），进入版本管理并返回通过。两次均恢复原输入源闪电，复核 `enabled_identity_ok=1`、`loaded_expected_dll=1`。首次回读失败未定因，保留观察。资料操作均在隔离命名空间，本机未读取系统剪贴板、执行卸载、删除用户资料或注入失败服务。

## 2026-12-17 · W6 设置与外观

在普通输入框切到闪电输入法，结束组字并取消选区，按 **Ctrl + Shift + 分号键**，点浮窗右上角「管理」。左侧可在五页设置、个人词库和剪贴板之间切换。改过快捷键请用新组合。[已确认的线稿与操作流程](DEVELOPMENT_PLAN.md#windows-w6)。

| 页面 | 用法 |
| --- | --- |
| 常规 | 默认中文，下次切入采用所选语言。中文模式的标点单独设置。全拼支持简混拼、纠错和六组可分别启用的模糊音，模糊音初始关闭 |
| 外观 | 跟随系统、浅色或深色。字号 14–32，拖动预览后松手保存，手填用回车。候选数 3–9，默认横排 5 项。横排可展开至三行，数字选首行，鼠标点所有行。竖排用上下键移动、数字选词，空间不足时翻页 |
| 快捷键 | 可选左、右或任一侧单按 Shift，按住加字母仍输入大写。标点默认 Ctrl + 句号，剪贴板默认 Ctrl + Shift + 分号。两者支持重新录入，冲突需重选。无法预知其他程序的全部热键。翻页保留 -、=、+、小键盘加减与 PgUp / PgDn |
| 隐私 | 关闭学习后，待上屏的选词也不再新增学习记录或更新使用时间。已存词条保留。点「去管理」维护词条或临时剪贴板，清除临时记录不影响收藏。密码和私密范围保护依赖编辑器的标记 |
| 关于 | 「重新读取」核对本机注册的接入组件、来源应用加载的 DLL、输入服务指纹和协议。只报告打开管理窗的会话。签名栏只判断有无嵌入签名数据，未验证证书信任。会话结束后请从输入框重新打开管理页 |

设置保存在 `%LOCALAPPDATA%\ZapIME\windows\settings\input.json`。普通改动从下一次组字生效。写入回读成功后显示「已保存」。遇到其他窗口抢先保存，请重新加载再改。常规、外观和快捷键可分别恢复本页默认值，不会清除资料。

本次接入协议从 3 升到 4。已加载旧 DLL 的应用请保存工作后完整退出一次，再打开。仅关闭一个标签可能保留后台进程。无需重启电脑。后续同协议的服务更新仍可通过切换输入法生效。

### W6 验收

[Windows Actions 50110697034](https://github.com/ForceMind/ZapIME/actions/runs/50110697034/job/154506560250) 对应 `b4d8aea18fc9b4237c6ea204620e1c513e67258f`，工作流完整通过。独立 RichEdit 验证了组字期间关闭学习、旧布局保持、新组字切到深色竖排、字号缩放、每页三项、上下选词、翻页及重绑两组快捷键。管理窗验证常规开关与模糊音、非法字号拒绝、录入冲突、保存回读、分页面恢复、隐私页跳转、来源版本一致与跨窗冲突后重新读取。另一个编辑器验证了原有中英文输入、标点、改音、横排展开翻页往返、鼠标选词、候选连续更新、切换服务及回退。已核实退出清理。仅托管测试机使用合成文本验证系统剪贴板显式保存。144 DPI、负坐标、窄屏和边缘由布局测试覆盖，未实测跨物理显示器拖动。

本机当前用户安装未签名 x64 开发版 `b4d8aea`，保留 `c040c3f`。注册路径和独立 COM 加载核对通过。下表为完整 SHA-256。

| 项目 | SHA-256 |
| --- | --- |
| Actions 归档 | `a19f930a846eb781a82501db128bef152a8659d2d71d5e8a44b7dd203421e1dd` |
| ZapIMETsf.dll | `2ffa36ddd288c9b057eeab8b2df2471ea24bdedd380358f88b338eeb0744475e` |
| 主服务 | `2c61fde1afd6ef8d31e2d7f26626c383e44c20515f377cba496075853dd5f570` |
| 备用服务 | `16d5e895ed9042b726b03c004d1425ad41ffdd24e83a0c527b6a6620eec7290d` |

本机独立 RichEdit 在锁屏时未获前台焦点，未发送按键。解锁后实测通过。已核对实际加载的接入 DLL 与主服务，输入 `nihao` 按 2 得到「你好吗」。使用独立的合成资料验证个人词、右键菜单、私密范围、快捷浮窗、五页设置、深色竖排与实际 DPI 字号、学习关闭、快捷键冲突与恢复、关于页版本一致和其他窗口修改后的重新加载。恢复微软拼音并回读确认。本机未读写系统剪贴板，未在 Codex、记事本、浏览器中试打。[试验记录](DEVELOPMENT_PLAN.md#windows-w6)。

## 2026-12-17 · W4 个人词库和 W5 本地剪贴板

切到闪电输入法，在没有组字、没有选中文本的普通输入框按 **Ctrl + Shift + 分号键**。点浮窗右上角「管理」进入剪贴板，左侧切换到「个人词库」。[交互线稿和操作约定](DEVELOPMENT_PLAN.md#windows-w45)。

| 场景 | 使用方式 |
| --- | --- |
| 添加常用词 | 填写汉字与字母拼音，可用空格分音。搜索支持词条与拼音，最近使用按确认选词时间排列。重复时可定位已有词条 |
| 候选管理 | 右键点完整候选，选择置顶或取消置顶。下一次输入同一编码生效。只允许删除个人学习记录，系统词仍可能出现。Esc 可单独关闭操作菜单 |
| 学习清理 | 清除学习记录覆盖所有分类，包括已置顶的学习词，手动词保留。词库置顶、删除与清除可在结果提示中撤销。每个管理进程或服务只保留最近一次撤销快照，最多 60 秒，资料有后续写入则拒绝覆盖 |
| 保存剪贴板 | 复制文本后在剪贴板管理页点「保存当前文本」。仅按此操作读取系统纯文字，拒绝敏感标记、疑似验证码、空文本和超过 8192 个 UTF-16 单元的内容。无法识别所有秘密，请勿保存口令 |
| 收藏和到期 | 临时记录保存七天。置顶和编辑不续期。星标另存一份独立收藏，金星定位该副本。两份分别编辑和删除。清空临时记录需确认，不改收藏和系统剪贴板 |
| 快捷粘贴 | 在浮窗直接打拼音，空格确认搜索候选，单按 Shift 切换搜索中英文。Tab 换分类，上下键或单击选记录，回车或点「粘贴」。Esc 先取消搜索组字，再关闭。变更、删除或过期的记录须重选，原焦点或选区变化时取消，不自动重发 |

资料保存在当前用户的 `%LOCALAPPDATA%\ZapIME\windows\library.sqlite3`，是独立的本地 SQLite 库，未做额外内容加密。临时记录到期即从查询和粘贴中排除，后续资料维护写入才清理过期行。没有监听剪贴板、上传或同步。个人候选按完整编码匹配，置顶、手动词优先，系统候选保留原有分段选择。基础引擎和浮窗搜索使用私密会话。只对普通输入框内明确选择且完整上屏的汉字记录学习。依赖应用正确报告输入范围与隐私状态，无法推断未向系统声明的无痕窗口。

接入协议升级至 3。已加载协议 2 DLL 的应用需完整退出再打开一次，包括留在后台的进程。无需重启电脑。后续协议兼容的服务仍可通过切换输入法更新。

### W4、W5 验收

[Windows Actions 50063104274](https://github.com/ForceMind/ZapIME/actions/runs/50063104274/job/154338776077) 对应 `c040c3f`。一次性 Windows 测试环境跑通 W1–W3 原有检查、真实 RichEdit 上屏、IS_PRIVATE 排除、右键置顶撤销、独立中文搜索与粘贴、记录在确认前被修改及光标移位的拦截。仅此隔离环境向系统剪贴板写入合成纯文字并从管理页显式保存。通过管理窗控件验证新增个人词条、置顶临时记录、收藏副本、清空临时记录后保留收藏。最后验证输入法、语言环境和注册项恢复。七天过期由 Rust 测试控制时间验证。

W4、W5 验收时安装了未签名开发版 `c040c3f`，保留旧目录 `077d848`。对照 Actions 归档和运行进程核实以下 SHA-256。

| 文件 | SHA-256 |
| --- | --- |
| 完整 ZIP | `095eed737269e9a3738ca1c20f82a3bbf2501405f0010106aa1e2e0f4ef6ad59` |
| ZapIMETsf.dll | `5aea0345147a0fba2e3685d6ab51b8e9e0d12a1cdf2c6f53b0a16dffc1256936` |
| 当前服务 | `20c17cb75d3447201289fcb7b8284724d343a9d7596aa6748529f5a06e46d1d9` |

本机用独立 RichEdit 确认加载该 DLL 与服务，并对照编辑框实际正文与隔离测试库验证个人词上屏、确认学习、系统私密输入排除、右键菜单、Esc、置顶撤销、中文搜索和单次粘贴、旧修订重选及移动光标关闭。实际打开管理窗，验证新增词条、临时记录置顶、收藏和清空后保留副本。按钮和鼠标操作使用窗口消息。恢复微软拼音后再次验证 COM 路径。测试只用合成资料，未读写本机系统剪贴板。未在 Codex、记事本或浏览器内试打，未逐像素对照效果图。

## 2026-12-17 · W1–W3 日常输入

[完整排期和验收记录](DEVELOPMENT_PLAN.md)覆盖 W1–W8。下表取代旧开发包的同名操作。候选窗沿用已确认的日夜布局。

| 场景 | 按键及结果 |
| --- | --- |
| 有候选 | `-` 上一页，`=` 或 `+` 下一页，支持数字键盘加减及 PgUp/PgDn。到边界停住。空闲时运算符交给应用 |
| 方向键 | ↓ 展开，有更多行时再次 ↓ 依次移动蓝色高亮，↑ 返回，回到第一项再 ↑ 收起。空格确认高亮词。鼠标悬停不改变键盘选词，数字 1–5 只选当前页首行 |
| 中英文 | 单按 Shift 切换，按住 Shift 输入大写。中文模式默认中文标点，Ctrl+. 单独切换标点。英文模式标点按系统键盘布局输入 |
| 标点 | 支持逗号、句号、问号、叹号、分号、冒号、单双引号、括号、书名号、顿号、省略号和破折号。拼音中的单引号仍为音节分隔符。对小数、IP、HTTP(S)、www 和可识别的邮箱保留相应半角符号。按需临时查看光标前至多 128 个 UTF-16 单元，不把这段正文传给服务，不留日志。无法识别任意代码或所有网址 |
| 拼音编辑 | ←、→、Home、End 移动，退格删前一个字母，Delete 删后一个。RichEdit 内单击拼音定位，光标移动保留纠错首选。点击组字外由应用处理。回车保留原始拼音 |
| 分段选词 | 选择部分候选后，已选文字作为正文，尾拼留在原输入框。空格继续选词，Esc 仅取消余下的拼音。不回改已提交正文 |
| 混拼与纠错 | Windows 离线私密会话按需补全 2–24 键的小写拼音，复用现有首词，最多另查 12 键尾拼。保留完整全拼词义和原始输入，歧义简拼只作备选。整句、缩写和错拼均按同一代次和候选索引提交。基础解码不自动学习、不发云请求。协议 3 在服务侧另行处理本地个人词 |

**升级范围**　输入接入层、服务的光标与导航消息一起更新，协议为 2。从 `699a72c` 升级须安装整包。旧进程如仍持有旧 DLL，需完整退出该应用一次。后续协议与资源相同的版本沿用下文服务升级及回退方法。

### 真实编辑器与候选对照

[Windows x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/50047695333/artifacts/17111808219) 未签名，源码 `077d848f2d1fb3c0bab0140234361be3f8921f43`，归档 SHA-256 为 `bb5b4df0066d731a033b2070d8acd68427014e3a7f2816ce5182eae63fcf2038`。服务镜像 SHA-256 为 `aa48ea7e3844cebc3e1167d372ab854eef1643d4dea0e63f733526871b1f696b`。

[Actions 50047695333](https://github.com/ForceMind/ZapIME/actions/runs/50047695333/job/154285900835) 的独立 RichEdit 验证了中英文标点、标点开关、小数、主键盘及数字键盘翻页、方向键、光标改音、整句选择、选前缀后继续或取消。鼠标消息点补充行和键盘翻页选词最终都得到“UI你好”。键盘分段后有一次即时采样已显示尾拼，候选标签尚未切换到“好”，随后空格正确上屏。连续输入时没有观察到候选隐藏事件。进程 3744 的同一输入框和 DLL 通过服务更换与无效版本回退。保留前七轮的结果及修正经过，见[进度与交接](DEVELOPMENT_PLAN.md)。

| 原生词库测试 | 目标词和实际排名 |
| --- | --- |
| `nijinthenkaix`、`nijinthenkaixin`、`nijintianhenkaix`、`nijintianhenkaixin` | “你今天很开心”均为第 1 项。第一组的“你今天”第 2 项 |
| `nihao`、`nh`、`nihso` | “你好”分别为第 1、5、1 项 |
| `beijign`、`zhongguoo`、`zhongguorenm` | “北京”第 1 项，“中国”第 2 项，“中国人民”第 1 项 |
| `wjtxy`、`mingtianqubj` | “我今天想要”第 2 项，“明天去北京”第 1 项 |

在 RichEdit 5 测试编辑器中，通过鼠标消息点 `UI` 后面 `nihso` 的 s 左侧，读回选区偏移 5、原文和首选“你好”。Delete、A、End、空格后正文为“UI你好”。随后输入 `nihso` 并点回前面的 UI，原文保持，候选关闭。其他应用是否能保持组字取决于其 TSF 支持，未做通用兼容性声明。

各组返回 40 项，当前页首行最多展示 5 项。以上只代表合成样例，不能推算日常准确率。

### 本机更新与实测

本机首次安装 `e63a1ee` 后，独立 RichEdit 的键盘输入通过，但用鼠标消息定位拼音后不能正确上屏。补入该用例和范围外点击检查，通过上述 Actions 后，核对完整 ZIP、服务双镜像及原 COM 指向，当前用户按版本并存更新到 `077d848`，保留 `699a72c` 和 `e63a1ee`。接入 DLL SHA-256 为 `2e64d6d93abe6150ef0dbf4df46048926b901b44f63f068d19c867a7ea9e3a21`。

独立 RichEdit 进程 8172、窗口 0x402FA 已核实接入 DLL 路径及实际服务进程 45864 的镜像。用系统按键事件和发往自有编辑框的鼠标消息验证，逐项读回正文及候选状态。

- W1 按 2 上屏“你好吗”，用等号、加号、减号、PgUp 翻页，方向键展开与收起。中文得到“你好，世界！”，小数为 `3.14`，Shift 切换英文后得到 `,!`。
- W2 键盘或点击拼音中间都能把 `nihso` 改成 `nihao` 并得到“你好”。点击组字外读回原文，候选关闭。分段选择“你今天”后，`henkaix` 仍可继续上屏“很开心”。
- W3 输入 `nijinthenkaix` 时首选“你今天很开心”，空格一次上屏。输入 `nihso` 有“你好”候选，回车保留原拼音。

测试结束后已恢复微软拼音，复核输入法启用状态及 COM 加载路径。没有关闭其他应用或重启电脑。本轮未在 Codex、记事本或其他日常应用里打字，未做实物鼠标或逐帧闪烁测试。

## 2026-12-17 · 保持编辑器打开更新输入服务

首次从单体版迁移时，已加载旧 DLL 的应用可能需要完整退出一次。加载本版接入层后，安装兼容的输入服务更新，切到微软拼音再切回闪电输入法即可。无需重启电脑或应用。单按 Shift 仅切换中英文。升级不会中途替换正在组字的引擎。

[Windows x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/50019304361/artifacts/17098419007) 对应 `699a72ccd357016f4f89dc10bde24e2f7244dfce`，未签名。完整 ZIP 的 SHA-256 为 `f8a9b3465e379e67de7e42205756070d7c85e777dbfa753b811ffa6722a7adfb`。

已安装新版接入层后，在项目根目录用 PowerShell 7 更新。取对应 Actions 归档的路径及可信 SHA-256 十六进制值。回退时只执行第二条。

```powershell
./scripts/update_windows_service.ps1 -Archive $Archive -Sha256 $Sha256
./scripts/update_windows_service.ps1 -Rollback
```

脚本核对归档、服务文件和原版本，按摘要并存可执行文件，原子替换 `current.txt`。第一行为当前版本，第二行为回退版本。接入层启动前重新核验服务摘要，启动失败时尝试上一版。服务退出或请求超时后丢弃会话，不重发已提交的按键。此更新途径要求服务协议与已安装资源兼容，不替换接入 DLL、词库或注册项。更新包来源仍需单独确认。

[首轮](https://github.com/ForceMind/ZapIME/actions/runs/50017631501)真实组字长度异常且候选消失。[第二轮](https://github.com/ForceMind/ZapIME/actions/runs/50018468272)分离编辑确认与候选绘制后长度恢复，候选仍中断。服务启动时预建窗口、准备字体并禁用服务自身的输入法后，[第三轮](https://github.com/ForceMind/ZapIME/actions/runs/50019304361/job/154188408264)通过。RichEdit 进程 4884、窗口 0x4022C 和接入 DLL 地址保持不变，服务由 8268（`b5638988`）切至 7684（`5a8c3317`），指定无效版本后回退至 6824（`5a8c3317`）。三次均核对选词上屏。两个服务来自同一提交的不同构建，分别返回完整引擎结果和编辑所需字段。连续输入、展开、翻页、鼠标点选、过期点击、中英切换及清理通过。

本机已核对归档并将当前用户接入层从 `85ccd0e` 更新至 `699a72c`，原版保留。首次迁移时正常退出旧记事本一次，未出现保存提示。独立编辑器尝试因焦点检查中止。记事本首轮检查将空窗口句柄误判为候选可见，改用显式空句柄比较。后续一轮焦点检查中断，专用页留下合成前缀 `n`，最终验证保留此前缀。

144 DPI 记事本在服务升级前后保持同一进程（1716）、窗口（4918792）、RichEditD2DPT 输入框（35654344）和接入 DLL 地址。先用基线服务（6176，`b5638988`）输入 NIHAO 并按 2，精确读回“n你好吗”。运行更新脚本，Win + 空格切到微软拼音再切回，新服务（32760，`5a8c3317`）再次输入并按 2，精确读回“n你好吗你好吗”。两次候选均收起，运行镜像摘要均符合预期。最终版本指向新版，输入源恢复为微软拼音。此次未重启电脑，服务切换期间未关闭应用。尚未覆盖其他应用、强制崩溃或跨协议升级。

## 2026-12-16 · 连续输入与展开选词

已确认[日夜效果图](design/windows-candidates-polish.png)的细圆角描边、柔和投影和独立翻页按钮。沿用 144 DPI 首页 810 × 69 像素主体比例、字号和五个候选位。以下两张为交互示意，词序以引擎为准。已按确认后的展开方式实现，最初线稿的箭头翻页方式已被替代。

![连续输入、退格和上屏](design/windows-candidates-continuity.png)

1. 首次有候选时显示。连续输入和退格期间保持原窗口，按组字起点定位，宽度随内容变化，靠近屏幕边缘仍避让。新结果就绪后一起替换，期间旧词不可点。
2. 完整选词后收起，部分选词保留剩余音节。空格选本页第一项，回车提交原拼音，Esc 取消。退格删空、没有候选、失焦或更新失败时收起，后续有效结果再显示。

![展开候选的日夜设计](design/windows-candidates-expanded.png)

3. 点下箭头展开，上箭头收起，当前页保留在首行。按实际候选数、词长和屏幕空间最多显示三行。没有剩余候选或不足以显示补充行时不可展开。数字 1–5 只对应首行，所有行均可点击。PgUp、PgDn 保留拼音并切换首行所在页，不循环。
4. 悬停候选单独高亮，首选色不变。点击同一项或按对应数字选词。按下后移出、刷新、翻页或失焦均取消原点击。日夜模式操作相同。

[Windows x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/49992348116/artifacts/17087003850) 对应 `85ccd0ed5c77ef64873751a5dffb6322b316d5ff`，未签名。归档 SHA-256 为 `83053ec67e0d35a2320b8d128b87cc873f4143a3394f2cf0c53c5ae4f357cd50`。透明圆角、双层阴影和候选内容合成后一次提交。[Windows Actions 49992348116](https://github.com/ForceMind/ZapIME/actions/runs/49992348116/job/154098805947) 通过连续输入、退格、展开和收起、补充行点选、首行数字、键盘翻页、过期点击、中英切换和环境清理。隔离鼠标测试使用窗口消息。

本机已核对完整归档并按当前用户更新到 `85ccd0e`，保留 `39db304`。旧记事本的多个窗口共用已加载旧 DLL 的进程，正常退出后重新启动，确认新窗口加载新版。144 DPI 记事本专用空白页从 ni 继续输入 hao、退格、补 o、退格三次再补 hao，11 次候选文本变化，98 次采样中窗口隐藏和首选蓝底缺失均为 0。采样不能排除间隔内的瞬时闪烁。鼠标展开及收起通过，主体为 810 × 69 和 810 × 195 像素。PgDn 翻页后 PgUp 返回，点击第 2 项正文为“你好吗”，候选收起，输入法恢复为微软拼音。补充行点选由 Actions 覆盖。本机未验证深色模式及跨屏。

### 版本与闪烁排查

本机记事本使用的 `39db304` 在 144 DPI 下通过了专用空白页系统指针测试。首页 810 × 69，下一页 594 × 69，返回后顺序相同，点击第二项后正文为“你好吗”，候选收起。用户观察到逐键闪烁。该版 [apply](https://github.com/ForceMind/ZapIME/blob/39db3046c9896e1cd2488592b465ede903341657/platforms/windows/ZapIMETsf.cpp#L333-L361) 在请求引擎前隐藏候选窗，更新组字后才再次显示。

`7acee25` 单独修正现有窗口的消隐路径。保留上一帧并取消旧按压，几何不变时跳过定位和圆角区域重建，使用双缓冲同步重绘。异常和提前返回仍收起。此版仅做隔离验证。

[Windows Actions 49990327734](https://github.com/ForceMind/ZapIME/actions/runs/49990327734/job/154092173867) 通过。独立 RichEdit 中输入 ni 后继续输入 h、a、o，退格再输入 o，同一候选窗保持可见且没有隐藏事件。按 Esc 后观察到隐藏，正文恢复。按下后退格再补回原词，松开没有误选。键鼠翻页、选词、中英文切换及环境清理也通过。该测试记录窗口事件，未验证本机显示器逐帧画面。

## 2026-12-16 · Windows 候选窗与切换提示

[Windows x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/49976445920/artifacts/17081411121) 对应 `39db3046c9896e1cd2488592b465ede903341657`，归档 SHA-256 为 `6c59fa64c15d3eba41bb0e44204fca4a699c8b1f9abea7aaedc9683d354b8b75`。本版未签名。更新后重新打开编辑器，避免沿用进程中已加载的旧 DLL。

![144 DPI 日夜配色离屏绘制](evidence/windows-candidates-144dpi.png)

上图由候选窗绘制函数在 144 DPI 下用合成词条离屏输出，不含桌面合成器阴影。[首次验证](evidence/windows-candidate-49975787548.log) 在英文直通输入后未及时隐藏提示。补充按键到达时的收起处理后，[Windows Server 2025 x64 作业](https://github.com/ForceMind/ZapIME/actions/runs/49976445920/job/154046929628) 通过。[通过日志](evidence/windows-candidate-49976445920.log)

独立 RichEdit 验证了切换、真实键盘事件、同一候选的数字键与鼠标消息选词、键鼠翻页、拖出和过期点击取消、未显示数字保留原文、失焦收起、模式提示超时和输入收起。鼠标使用发往浮窗的窗口消息。几何测试覆盖 144 DPI、窄屏、右下角和负坐标屏幕。跨物理显示器拖动未验证。记事本实测见上。

## 2026-12-16 · 中英文切换和混输

[Windows x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/49966365130/artifacts/17077265345) 使用 `e4e3e03e8c647e1433116a528f159b692056d782`，归档 SHA-256 为 `19e91c9744895a960b0abc44b7ffeb42a7508452710c56b067e7f3dd7f33edb3`。仍是未签名开发版。[验收作业](https://github.com/ForceMind/ZapIME/actions/runs/49966365130/job/154013654977) · [通过日志](evidence/windows-shift-49966365130.log)

| 操作 | 行为 |
|---|---|
| 单按左或右 Shift | 松开时切换当前输入服务的中英文模式。有拼音时先按原文提交。保留 Shift + 空格。 |
| 按住 Shift 输入 UI | 直输大写，松开后模式不变。正在输入 ni 时接着输入大写 UI，正文为 niUI。 |
| Caps Lock、Shift + 数字符号 | 遵循系统布局。Ctrl、Alt 和 Win 组合键交回应用。 |
| 组字时按回车、Esc、退格 | 分别提交原文、取消、删除。无组字时交给应用。 |

当前输入线程内观察 Shift 的按下和释放，其他按键使本次单按失效。失焦、退出和上下文移除清除待处理状态。应用消息始终向下传递，不安装系统全局钩子，不记录按键。候选窗仍沿用旧版。

原先 [9a74321](evidence/windows-shift-49963609037.log) 和 [b9f57d0](evidence/windows-shift-49964168516.log) 单靠 TSF 回调未通过左 Shift 测试。[27e4717](evidence/windows-shift-49965663286.log) 混输通过，但全选边界与注销读回未通过。最终 RichEdit 测试确认全选终点可包含段落标记，读取的选中文字与全文相等，且大写 UI 能完整替换。释放管理器后在新进程检查配置、类别和 COM 已移除。验证范围为 Windows Server 2025 x64 的独立编辑器，未覆盖所有应用。

## 2026-12-16 · 已确认的候选窗视觉与交互

![浅色与深色候选窗效果图](design/windows-candidates-preview.png)

采用 QQ 日夜键盘配色和布丁桌面候选栏的横排思路。输入位置上方保留编辑器原有组字，下方的候选窗显示五项，小序号配较大的中文。浅色用蓝底白字标出首选，深色用浅蓝底深字。其余候选共用背景，末端保留展开、收起和闪电标记。图中词条用于展示排版，实际顺序由引擎决定。

候选字 18 个逻辑像素，序号 14，行高连内边距 46。144 DPI 对应约 27、21、69 个物理像素。上图为设计稿。此前 e4e3e03 版本使用 650 × 36 像素的旧窗口。

### 选词与翻页

![鼠标悬停、键盘选词和翻页](design/windows-candidate-selection.png)

| 操作 | 反馈 |
|---|---|
| 开始组字 | 拼音留在编辑器里。候选就绪后在组字下方显示，每页最多五项，蓝底标出当前页首项。加载期间不阻塞输入，清除上一组过期候选。 |
| 空格 / 数字 | 空格选当前页首项，1–5 对应可见序号。旧版可直接按 6–9 选词，新方案需翻页再选。没有对应候选的数字不选隐藏词，保留原拼音并输入数字。 |
| 鼠标选词 | 悬停时只改变底色，空格仍选蓝底项。按下和松开在同一词项才提交，移出或换页取消本次点击。候选窗不抢编辑器焦点。 |
| PgUp、PgDn | 保留原拼音，按上一页、下一页切换，不循环。上下箭头只收起或展开补充行。每页从 1 编号，修改拼音回到首页。闪电仅作品牌标记。 |
| 确认与取消 | 全词提交后候选收起，若仍有未完成的拼音，刷新剩余部分。回车提交原拼音，Esc 取消，退格删空时收起。 |
| 无候选、查询失败或焦点变化 | 无候选时隐藏浮窗，保留可修改的拼音，回车仍可提交原文。焦点丢失时收起。点击提交前复核编辑器、组字版本和候选身份，失效时不写入新位置。 |

### 中英提示与窗口位置

![单按切换、临时大写和屏幕边缘避让](design/windows-candidate-modes.png)

单按 Shift 或 Shift + 空格成功切换后，在光标旁短暂显示“中”或“英”。约 0.8 秒收起，继续输入、切换焦点或开始组字时立即隐藏。按住 Shift 输入 UI、使用快捷键或切换失败时不显示模式变化。已有拼音时沿用先提交原拼音的行为。

按当前显示器的工作区与缩放计算尺寸，默认左边缘对齐组字起点。下方不足则上移，右侧不足则左移，避开任务栏。宽度按词条测量，空间不足时优先减少本页项目并保留可达的下一页。跨屏、缩放和明暗主题变化时重算，不改动正在输入的内容。取不到可靠光标位置时隐藏浮窗，保留键盘操作。

后续回归保留按键与点击得到相同正文、翻页后索引、失焦及过期点击、提示消失、日夜配色和 150% 缩放下的边缘位置检查。

## 2026-12-16 · Windows Actions 独立编辑器已上屏

[最终复验](https://github.com/ForceMind/ZapIME/actions/runs/49847223879/job/153596419784) 检出 `33887cbf06689537be94399e9fe816b2bd409d01`，恢复原工作流后完整通过。编辑器切换前读到微软拼音 `FA550B04-5AD7-411F-A5AC-CA038EC515D7`，切换后读回 ZapIME `042DCDBD-B1DC-4A0D-931C-567221A172E8`。预编辑长度 5、首候选、正文、失焦保留、恢复及注销检查通过。[最终日志选段](evidence/windows-tsf-49847223879.log)

[首次通过的作业](https://github.com/ForceMind/ZapIME/actions/runs/49846256603/job/153592973748) 检出 `6067b429dcdcbee2ccc40b6ba25439fab2113048`，Windows Server 2025 x64，中文 Basic 为 NotPresent。[日志选段](evidence/windows-tsf-49846256603.log)

临时用户原本没有中文配置。脚本保存语言列表，显式启用微软拼音，读回活动输入源，再注册并启用 ZapIME。安装进程以外的进程分别核对身份、键盘类别、启用标志、COM 路径及进程级激活。RichEdit 进程使用系统加载的输入法，每次按键前后都核对前台、焦点和活动配置。SendInput 只发送合成键 NIHAO 和数字 1。候选窗首项须为“你好”，编辑器出现非空预编辑，选词后候选消失，正文和失焦后正文均须精确等于“你好”。测试没有直接设置预期正文。

结束时恢复编辑器输入源，移除两项临时启用，注销测试 DLL。新进程检查配置、类别与 COM 撤销，PowerShell 比对原用户语言列表及输入方式。只运行在 GitHub 托管的临时 Windows 作业中。工作流沿用原入口，不下载语言包。产品 DLL、用户安装流程及系统默认输入法均未改动。

### 对照依据

| 实际检出 | 观察 |
|---|---|
| [3f3e152](evidence/windows-tsf-49836252308.log) | 已安装 Basic。新进程能查到微软拼音，但无活动配置，语言列表仅有英语。 |
| [30167e8](evidence/windows-tsf-49839991729.log) | 对齐进程启动和初始化顺序后可读活动英语布局。请求切换拼音返回成功，实际仍是英语。 |
| [0aeffa4](evidence/windows-tsf-49841330271.log) | 对两个输入源调用 InstallLayoutOrTip 后，独立进程可见 0804 和已启用的 ZapIME。安装进程内的类别与注销读回仍失败。 |
| [6067b42](evidence/windows-tsf-49846256603.log) | 在独立进程做激活与卸载后核对，完整通过。没有单独证明进程内差异的底层原因。 |

微软参考资料包括[默认输入配置](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/default-input-locales-for-windows-language-packs?view=windows-11)、[启用输入源](https://learn.microsoft.com/en-us/windows/win32/tsf/installlayoutortip)和 [RichEdit TSF 支持](https://learn.microsoft.com/en-us/windows/win32/controls/about-rich-edit-controls)。本轮仅覆盖独立 RichEdit 的系统级合成按键，未验证 Windows 10/11 个人电脑、记事本、浏览器、安装器或签名发布。

## 2026-12-16 · Actions 已安装中文 Basic，独立进程仍未通过

[Windows Server 2025 作业](https://github.com/ForceMind/ZapIME/actions/runs/49802290003/job/153437351259) 检出 `2e69aadca54021470694e45a37f4e40a01be92a9`。[原始日志选段](evidence/windows-basic-49802290003.log) 保留本轮证据。临时手动安装入口已移除。

- DLL、COM 及引擎桥通过。13:03:16 UTC 读到 Basic 为 NotPresent，13:17:18 读回 Installed，RestartNeeded=False。语言夹具再次确认 Installed，同会话 ctfmon 为 1，用户语言列表包含中文。
- 父进程注册与查询均为 S_OK。独立进程取得焦点，读取到非空描述、启用标记和键盘类别成员。当前语言 ID 为 0，语言列表只有一项且不含 0804。ChangeCurrentLanguage 和 GetProfile 均返回 0x80004005。未进入 ZapIME 进程激活、组字或选词。
- 子进程、父进程、临时用户语言恢复通过，作业整体失败。安装 Basic 不足以解决此会话中的问题。下一项 Actions 对照建议在注册前后用新进程分别记录 TSF 语言 ID 列表、当前键盘布局和系统自带输入配置的查询结果，区分会话语言状态与 ZapIME 注册的影响。保留全部原断言。

## 2026-12-16 · 临时中文组件安装超时

[一次性 Windows Server 2025 作业](https://github.com/ForceMind/ZapIME/actions/runs/49796439175/job/153417032409) 实际检出 `90d28e3c1dffb96336d2c100cdbf921310b2386c`。x64 DLL、COM 生命周期及原生引擎桥通过。系统初始报告 `Language.Basic~~~zh-CN~0.0.1.0` 为 `NotPresent`。调用 Add-WindowsCapability 后，步骤达到 12 分钟上限。没有取得 RestartNeeded、安装后状态或具体安装错误码。[原始日志选段](evidence/windows-basic-49796439175.log)

作业失败，注册和激活步骤跳过。本轮没有新的 0804、GetProfile、语言恢复或编辑器上屏证据，不能由此认定此前 E_FAIL 的原因。临时安装入口已移除。现有 CI 探针不得直接在个人设备运行。

## 2026-11-29 · 简体中文会话只读对照

本机用 MSVC 编译并启动独立只读进程。`CoCreateInstance(CLSID_TF_InputProcessorProfiles)` 返回 `S_OK`，`GetCurrentLanguage` 返回 `S_OK` 和 `0804`，`GetLanguageList` 返回 `S_OK`，唯一语言为 `0804`。用户语言设置列出 `zh-Hans-CN`。此轮没有注册 ZapIME、切换输入源或安装组件。`Get-WindowsCapability` 需要提权，尚未确认本机 Basic 组件状态。

原 CI 的独立进程没有读到 `0804`，当时简体中文 Basic 为 `NotPresent`。不同会话的系统 API 结果已有可观察差异。待在隔离、可交互的中文 Windows 会话中重跑本 PR，先确认新进程能读到 `0804`，再确认 ZapIME profile、实际切换、独立编辑器选词上屏及退出后的恢复。简体中文 Basic 是复验基线，原失败原因仍需实测确认。[原始 Windows 试验](https://github.com/ForceMind/ZapIME/actions/runs/40044595394)

已归档开发宿主 x64 文件和随附资源，使用实际检出 `6e1edcc13cbdfb6909798e74d9657aa6da37906b`。Windows 2025 CI 完成原生 DLL 构建、COM/引擎边界测试及上传。ZIP 的 GitHub SHA-256 为 `31325dca5cae6b11128a126d3dde44464d28ddeca93bcfdc1842fd0d601944f7`，预计保留至 2027-02-27 17:20 UTC。在获准的隔离测试桌面保留完整解压目录，再按下方开发安装和回退步骤验收。PR #40 的专用 profile 探针继续从本 PR 构建。正式安装包和独立编辑器上屏仍待验。[Windows x64 开发归档](https://github.com/ForceMind/ZapIME/actions/runs/46289078454/artifacts/15321516979) · [构建作业](https://github.com/ForceMind/ZapIME/actions/runs/46289078454/job/141428296004)

当前为 Windows 10+ x64 的最小原生 TSF 开发宿主，使用现有 Rust 输入核心；不是上游完整 Windows 功能的迁移结果。注册、焦点和编辑锁接口参考固定 MSIME，未载入其官方账号、社区、语音或云端进程。只注册独立 ZapIME 标识，不复用上游 CLSID、命名管道和资料目录。

## 构建与自动验证

需要 Windows x64、Visual Studio 2022+ C++ 桌面工具及 SDK、CMake 3.25+、Python 3、Rust 1.97.1 MSVC。在 PowerShell 执行：

```powershell
./scripts/build_windows.ps1
```

输出 `target/windows-native/Release/ZapIMETsf.dll`、`ZapIMEHost-<SHA256>.exe`、`current.txt` 和完整相邻资源及许可。CMake 下载固定 nlohmann/json v3.12.0 归档并核验 SHA-256，MIT 文本随包保留。Rust 和词库沿用来源锁。首次安装须保留完整运行文件。

自动测试实际装载 TSF DLL、验证 COM 工厂、接口查询、无效入参、引用计数、服务器锁与未知 CLSID 隔离；随后调用 C ABI 验证打包词库 nihao→你好 和私密模式边界。测试不注册输入源、不操作真实用户注册表；**通过不表示已在记事本/浏览器中完成系统输入验收**。

## 手动开发安装

只有在 Windows CI 成功且准备进行本机验收时使用。把完整产物目录放到长期保留的本机目录；从当前用户的终端调用系统 64 位工具：

```powershell
regsvr32.exe "C:\完整路径\ZapIMETsf.dll"
```

按系统设置的语言和键盘列表添加闪电输入法。必要时退出登录再进入。该注册流程仅写本产品当前用户 COM 项及 TSF profile/category，不自动激活、不替换其他输入法；若系统拒绝 profile 注册，将报错并回滚，不得把注册工具退出当成已经可输入。

开发包未签名，未提供安装器，不是 ARM64/x86 支持承诺。使用相同 DLL 执行 `regsvr32.exe /u "C:\完整路径\ZapIMETsf.dll"` 注销；系统仍加载 DLL 时需要先切换其他键盘并退出登录才能移走文件。用户资料在 `%LOCALAPPDATA%\ZapIME`，卸载不删除资料。

## 当前行为与未验收边界

全拼字母、空格选当前页首项、数字 1–5 或鼠标选词、PgUp/PgDn 翻页、箭头按钮收起和展开、回车原编码、退格、Esc 取消、单按 Shift 或 Shift+Space 中英切换。该早期版本仍无设置和剪贴板 UI。默认不学习，不联网，不宣称支持安全桌面、游戏 UILess、触摸键盘集成或所有 TSF 客户端。

编辑操作只在 TSF 同步读写 edit session 内执行；未取得编辑锁时不吞键。焦点变化重置原生会话并清理候选，迟到编辑不能向新 context 提交；系统拒绝旧 context 清理时需要后续真实应用验收进一步校准。尚未完成真机输入、失焦组合、应用重启与安装回滚验收，不能据此将 M1 标为完成。

独立 CLSID `{D72EF286-C9D0-4AAE-B13A-18E84F59B765}`，Profile `{042DCDBD-B1DC-4A0D-931C-567221A172E8}`。注册只声明 keyboard category，不提前宣称尚未验证的 secure/comless/immersive/UIElement 能力。

## 临时 CI 系统配置探针的早期记录

新增独立 `ZapIMEWindowsProfileProbe.exe` 与 `scripts/windows_profile_smoke.py`，常规本机build/ctest不执行它。只有临时GitHub-hosted Windows runner且run/attempt为数字时，Python及EXE才允许执行；CI先用self-hosted环境验证EXE拒绝，再做实际探针。已有ZapIME当前用户COM/profile或LocalAppData目录时拒绝接管，不在个人Windows或自托管runner测试。

探针调用真实DLL的注册导出，核对TSF profile身份/category/enabled及HKCU的精确DLL路径，并由系统COM注册解析创建processor。调用自身TSF thread manager，在当前线程匹配0804语言后，仅以FORPROCESS激活，要求S_OK以及GetActiveProfile精确返回本产品active状态；不使用FORSESSION、修改默认输入法或DONTCARECURRENTINPUTLANGUAGE的延迟激活来冒充成功。系统没有对应布局/语言或激活失败时报告原始HRESULT并明确失败，不自动下载语言包。

正常及异常路径尝试恢复先前线程布局/profile、停thread manager、注销本产品并复查profile/COM消失，卸载本次新加载的布局并只删除本次创建的资料目录。清理失败或90秒超时同样失败；超时不宣称清理已完成。原始结果保存到产物profile-probe.log，守卫反例为profile-probe-guard.log。

当前本地只有Linux：Python编译与实际拒绝执行通过；没有Windows SDK/MSVC，没有本地编译或注册/激活成功结果。真实Windows CI待跑，即使成功仍不是记事本/浏览器、真实TSF编辑锁与系统上屏验收。后续在独立原生编辑器完成输入闭环。

接口依据：
- https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfinputprocessorprofilemgr-activateprofile
- https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfinputprocessorprofilemgr-getprofile
- https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfinputprocessorprofilemgr-getactiveprofile
- https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfinputprocessorprofilemgr-deactivateprofile

首轮40033265710和字段诊断40035305480均实际编译/注册成功但整体失败。后者返回type1/lang0804/正确CLSID及profile/flags0x2，catid却为GUID_NULL；启用或身份错误不是该轮已证实根因。现在保留字段原文，通过ITfCategoryMgr.EnumItemsInCategory对键盘类别直接检查本产品GUID的成员资格：注册前不存在、注册后必须存在、注销后必须消失；不能仅凭未填catid判定不存在，也不会跳过真实类别断言。新方式的执行仍待CI，不能预记注册/激活全通过。接口依据：https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfcategorymgr-enumitemsincategory 。

后续a78ba70的专用EnumItemsInCategory也未找到本产品，不能据此前一轮catid为零就认定只是未填字段。新增候选在注册/注销后释放并重新创建profile/category COM管理器再执行相同检查，以区分对象寿命或缓存与实际持久化；这仍是待验收假设，不改生产注册或忽略成员断言。

## 历史阻塞与独立进程诊断（#41）

ee32f52 的 Windows CI 40038009396 实际编译成功，但重新创建的 COM 管理器在注册后返回 GetProfile E_FAIL；注销清理通过，整个系统探针失败。不能把注册 S_OK 算成持久化或激活成功。

新增同一 EXE 的 --query-only 子进程，在任何测试修改前仍执行 GitHub-hosted/run/attempt 守卫；该模式只创建系统查询接口，读取本产品固定 GUID 的 HKCU/HKLM COM/TIP 项存在性和 profile/category，不载入产品 DLL、不激活、不更改布局或文件。父进程用自己的绝对 EXE 路径创建子进程，继承日志句柄，等待最多15秒；超时终止只读子进程，父进程仍必须注销并验证清理。子进程缺少正确身份、enabled 或键盘类别时同样失败，不替代既有父进程门禁。常规本机 build/ctest 仍不运行系统探针。

仅记录 HRESULT、产品 GUID、存在性与数值会话/窗口站状态，不枚举用户/注册表、输出账户或路径值。开始前也拒绝已有本产品 HKLM COM 及 HKCU/HKLM TIP，避免接管已有全局注册。此候选未在本地 Windows 编译，结果以新 CI 为准。上游同样使用 RegisterProfile；COM作用域和调用顺序只是待验证假设，不擅自写 HKLM 或改默认输入法。

90cbbdc 的 Windows 40039850997 已实际编译及执行：session=2、visible_station=1、remote_session=0；子进程看到 HKCU COM、HKLM TIP 存在及键盘类别成员，但 GetProfile E_FAIL；新建父管理器同样失败，注销清理通过。整体仍失败，不能认定 headless 或无管理员权限是原因。这里也证实“COM 只写 HKCU”并不代表 TSF API 不写 HKLM：既有真实注册调用后本产品 HKLM TIP 项存在；新增诊断本身没有写入。

下一候选继续只读本产品完整 language/profile 子项、合并的 HKCR COM 存在性，以及旧接口的描述存在性、启用状态和可用语言中是否包含0804；不输出描述、注册路径值或其它用户文本。接口结果不代替原 GetProfile/category/激活门禁，生产注册仍未改，结果待新 CI。

## 中文用户语言的隔离CI夹具

dc457ed /40040289549 实际发现：本产品完整HKLM语言profile已存在，旧接口能读到描述与enabled，类别存在；但系统 GetLanguageList 只有0409，不含0804，新接口 GetProfile E_FAIL。这是实际环境差异，不提前认定全部根因。

新增 scripts/windows_profile_language_fixture.ps1 只在临时GitHub-hosted Windows且数字run/attempt通过时执行，守卫前不读取用户语言。复制原列表并在末尾追加zh-CN，保持原语言顺序；运行原EXE后finally恢复并逐项比对原语言/输入法/拼写/手写元数据。Python另用self-hosted环境实际验证PS脚本拒绝；总等待120秒，恢复不一致/超时/EXE失败均失败。只是当前用户语言列表，不安装语言包，不主动写HKLM COM或其它产品键、不修改生产注册或省略原身份/类别/激活门禁。原C++层仍只FORPROCESS激活并恢复原布局/profile，已有资料保护不变。

微软接口依据：
- https://learn.microsoft.com/en-us/powershell/module/international/set-winuserlanguagelist
- https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfinputprocessorprofiles-getlanguagelist

本次脚本尚无本地Windows执行证据；即使CI成功，仍不是正式安装器、语言包配置或记事本/浏览器上屏验收。

夹具接受请求的zh-CN、完整zh-Hans-CN及New-WinUserLanguageList返回的规范标签，避免在实际语言已存在时因别名字符串差异误报；仍要求恰好一个匹配项，原列表恢复逐项精确比较不放宽。此调整是代码复核发现的潜在别名边界，新CI验证，不虚构7099a24的运行结论。

## 实际运行布局的窗口前置条件

7099a24 /40040986359 两层守卫和语言恢复通过，但在标签检查失败，未进入C++；f38d6ce /40041268992 规范标签检查通过、C++已执行，用户列表有中文而TSF GetLanguageList仍只有英文，GetProfile继续E_FAIL，注册注销及语言恢复通过。两轮整体仍FAIL，精确选段均保留。

微软 LoadKeyboardLayout 文档明确Windows8+要求调用进程拥有键盘焦点窗口，且加载影响系统运行时布局，不能把它笼统称为只改当前线程。新增只属于本进程的测试窗口/空EDIT，普通SetForegroundWindow/SetFocus后严格核对实际焦点，最多2秒消息泵；系统拒绝焦点即失败，不AttachThreadInput、不强制前台或注入按键。把已有thread manager/原profile保存/中文布局加载与当前线程0804校验移到注册和新进程查询之前。

清理仍恢复原布局/profile并关闭自有窗口、恢复先前仍存在的前台窗口；只卸载本轮真正新加载的HKL。修正LoadKeyboardLayout回退为已有默认布局时不能标成新加载并卸载原布局的边界。不新增语言包下载或更改生产DLL，门禁仍须真实新进程查询/COM解析/FORPROCESS激活；结果待CI。

接口依据：https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-loadkeyboardlayoutw 。

## 独立进程的TSF运行时初始化（候选）

5b073ff /40041883760 实际已通过自有窗口焦点、thread manager启动、线程中文布局；注册后父进程GetProfile已S_OK。但原只读子进程没有初始化TSF线程，仍在英文且GetProfile E_FAIL，整体失败；旧profile/线程/注册/窗口和原用户语言清理均通过。不能删独立进程门禁或据此宣称激活/上屏。

保留--query-only原始纯查询基线，父进程的新子进程模式为--query-runtime：创建并Activate系统thread manager，记录原语言与HKL，只选择已经加载的0804 HKL，调用ChangeCurrentLanguage并精确确认当前语言后执行原身份/enabled/category查询。结束须还原原语言/HKL、Deactivate并释放所有接口；不注册、不加载新HKL、不改用户语言列表、不显式Activate本产品profile。Windows可能自动装载默认文本服务，因此不再把该新模式称为绝不加载产品DLL的纯只读进程。

父进程在起始已证明ZapIME数据目录不存在后即接管本轮临时目录的清理责任，覆盖系统隐式默认服务激活或后续失败；不会接管起始已有用户目录。仍仅受GitHub-hosted保护的临时runner使用，不影响常规build/ctest。新进程查询必须成功且清理通过才继续父进程原COM与FORPROCESS门禁。此候选尚待实际CI，不先判根因已解决。

接口依据：https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfinputprocessorprofiles-changecurrentlanguage （该接口要求调用线程已创建thread manager）。

## 系统COM解析与权限元数据（候选）

1546673 /40042421336 实际编译/守卫/窗口/中文HKL通过；独立子进程系统thread manager激活S_OK，但ChangeCurrentLanguage(0804)返回E_FAIL，profile查询仍失败；子进程及父进程旧语言/HKL/profile/注册/窗口、PowerShell语言列表恢复全部通过。整体仍失败，未实际显式激活产品或输入。

新增在注册后立即记录系统CoCreateInstance解析本产品的HRESULT，随后仍在原COM门禁要求S_OK，避免前面的子进程失败遮住关键解析证据。只多读当前进程TokenElevation布尔值以及固定系统策略EnableLUA的DWORD；不输出Token、SID、用户或凭据，不修改权限、UAC或HKLM COM。两种子进程模式和主流程仍先通过临时GitHub-hosted守卫才读取这些元数据。

微软HKCR文档明确管理员且UAC关闭时COM运行时忽略HKCU配置；这只是待核对条件，不提前认定当前故障根因，尤其HKCR合并项存在不等于系统COM可实际解析。依据：https://learn.microsoft.com/en-us/windows/win32/sysinfo/hkey-classes-root-key 。新候选仍待CI。

## 前台窗口与独立进程消息循环（候选）

3597ecf /40042896277 已实际验证系统CoCreateInstance解析本产品S_OK，TokenElevation=true且EnableLUA=1；微软“管理员且UAC关闭会忽略HKCU”的前提不成立，不能据此扩写HKLM COM。父进程profile查询S_OK，后台子进程ChangeCurrentLanguage仍E_FAIL，整体失败，旧状态清理全部通过。

本候选复用同一个OwnedFocusWindow实现，让独立子进程同样创建自己的空EDIT并核对真实前台/键盘焦点；普通焦点请求失败即拒绝，不强制前台、AttachThreadInput或发送输入。父进程等待子进程时以有界消息循环处理自身窗口消息，防止跨窗口焦点通知被阻塞；15秒期限不延长，超时/WM_QUIT仍失败。子进程关闭自己的窗口、还原父进程前台及原语言/HKL，父进程之后保留全部独立查询/COM/FORPROCESS/清理门禁。

这验证真实前台TSF上下文，不再把--query-runtime称作无窗口纯只读进程；--query-only仍保留原纯查询基线。产品注册源码未改，不安装语言组件或修改安全策略；结果待真实CI。

## 独立COM作用域对照（仅诊断，不能让原失败变绿）

9d54d2a /40043429539 已实际确认子进程自有窗口焦点和线程管理器启动，ChangeCurrentLanguage及恢复语言调用均E_FAIL，child_runtime_cleanup=FAIL；父进程窗口/注册/profile及PowerShell用户语言恢复通过。整体失败，不能把父清理PASS当成子清理也成功。

新增受原三层临时CI守卫保护的反事实对照：只有正常独立进程查询先失败，才在已确认本产品HKLM COM根不存在时创建自己的同CLSID项，写入同一已加载测试DLL路径/Apartment，再运行同一独立进程查询。RegCreateKeyEx必须返回新建根，才取得清理所有权；遇到原项或并发已有项拒绝接管。异常/结束删除本轮创建的HKLM根并严格确认不存在；清理失败仍失败。

原childVisible布尔值不被对照结果覆盖，原require继续执行；即使机器级对照成功，本产品当前HKCU注册失败的工作流也必须FAIL。不修改生产注册、不改UAC/默认输入法、不当成安装器或发布成功，只用于判断TSF完整安装识别是否与COM作用域有关。对照S_OK也不能直接证明生产安装安全或支持真实应用输入，后续若要改安装范围必须有受保护目录、升级回滚与真实系统验收。新结果待CI。

## 作用域对照结论与非破坏性环境清单

c230978 /40043998136 的临时HKLM COM创建S_OK，但独立子进程依然ChangeCurrentLanguage/GetProfile E_FAIL，原产品和对照child_visible都为0；试验HKLM根删除并确认不存在。单独机器COM范围没有解决现象，不能据此修改生产安装。子语言恢复API仍失败、child_cleanup FAIL，父注册/窗口/用户语言清理PASS，整体FAIL，精确选段已保存。

最新版移除自动机器COM对照，保留c230978提交与日志作为可重现证据，默认流程恢复为只写本产品HKCU COM及既有TSF API。新增只读中文Basic组件State和当前会话ctfmon进程数，不安装组件、不启动/终止服务；清单不可读明确known=0，不推测已安装或不存在。用户语言偏好设置成功不代表语言组件安装成功。

子进程清理改为先GetCurrentLanguage核对原LANGID；已经精确相同就记录实际无变化并省去多余切换请求，否则仍必须切回成功且再次读回精确原值。原GetProfile/身份/enabled/category/FORPROCESS门禁不放宽；这不能让失败产品路径变绿，也不回写旧失败为成功。新结果待CI。
