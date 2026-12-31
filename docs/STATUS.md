# ZapIME 项目执行状态

<a id="windows-assistant-chat"></a>
## Windows W13.2 对话浮窗 · 2026-12-31 UTC

**本机 W13.2 未签名开发版 `8645fa5`，Chrome 与 Edge 合成选文和追加通过。Codex 局部选文追加通过，Ctrl + A 全选后追加仍失败。** [操作说明](WINDOWS_NATIVE.md#assistant-chat) · [草稿 PR #158](https://github.com/ForceMind/ZapIME/pull/158) · [Windows 验收](https://github.com/ForceMind/ZapIME/actions/runs/52944093558/job/163917302425) · [x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/52944093558/artifacts/18322620003)。问答仅使用隔离的合成回环服务。没有用真实账号、密钥或文稿调用外部模型。

**三张高保真效果图已确认** · 沿用[蓝色快捷浮窗](design/windows-unified-blue/03-quick-light.png)和 [Lucide 图标](design/windows-unified-blue/LUCIDE-LICENSE.txt)。以下为已确认的设计目标。蓝色突出附件、发送和插入，绿色盾牌标识发送范围说明，灰色显示辅助信息。场景、应用、笔记、地址、模型和回复均为虚构示例。

1. [提问前核对选文](design/windows-assistant-chat/01-ask.png)。拟用 `Ctrl + Shift + J` 唤起，可直接提问。主动附加选文后可核对来源、预览内容、移除选文并查看接收地址。按下发送前不提交。
2. [深色模式下的生成过程](design/windows-assistant-chat/02-stream.png)。原稿保持可见，回答逐步出现，可停止生成。
3. [核对并插入结果](design/windows-assistant-chat/03-answer.png)。显示原目标，提供复制、继续提问或确认后插到选文后方。目标变化时不写入，不自动替换或发送。

**[25 页可点击交互线稿](design/windows-assistant-chat/interaction/Windows-W13.2-Interaction.pdf) · 交互已确认**。在 PDF 中点按钮、序号、分组或右栏说明查看对应场景。[目录](design/windows-assistant-chat/interaction/01.png)与下方 PNG 为静态预览。示例采用分支跳转，并非真实客户端或可填写的表单。

实施基线 `8debbe0`，沿用 [PR #158](https://github.com/ForceMind/ZapIME/pull/158)。先验收本轮发送范围、流式回复、停止和渠道隔离，再接入快捷键、浮窗、选文与结果操作，最后用合成服务和现有 Windows Actions 验收。分阶段记录见下文。

1. .NET 8 本机隔离测试已通过。合成回环服务核对发送内容、指定对话模型、流式回复、上下文、取消和迟到结果、断流保留、切换阻断、响应上限、跳转及错误不重试。原 Windows 加密存储测试通过。未使用真实密钥或个人输入。
2. 已接入独立 WinUI 浮窗、快捷键与冲突处理、主动发送、范围核对、追问、取消、复制和关闭保护。本机通过 .NET 8 WinUI 引用编译、MSVC 语法检查和 PowerShell 解析。已加入隔离 WinUI 实测脚本。未核验来源时仅提问和复制。选区及原位插入尚待接入，未安装新版。
3. [首轮实现 e48382e](https://github.com/ForceMind/ZapIME/commit/e48382e05836c0f1ac016c8cfb3c12f5f6a85f98) 后补充了全局组合键与冲突检查。原生合成验收发现，首次配置找回键和助手键冲突时事务回滚留空库，后续读取失败。将首次冲突检查提前到创建数据库之前，保留事务内校验。MSVC 隔离回归已通过，覆盖无库和既有库冲突、原键保留、重开、历史与统计功能。
4. [Windows 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52919830635/job/163837041966) 链接时报告 `LNK2005`。两个编译单元同时包含 WinUI 导出函数，已将助手窗口实现移到设置中心所在的编译单元，保留独立的运行进程。尚未走到实际窗口操作。
5. [7cce748 第二轮](https://github.com/ForceMind/ZapIME/actions/runs/52920955930/job/163840654097) 完成链接。原剪贴板改绑测试使用了已分配给助手的 Ctrl + Shift + J，保存后 `clip match=0`，未走到重置，后续旧版浮窗、浏览器检查也报错。录入时显示助手冲突，并验证 J 被占用、U 可改绑、再恢复原组合。保留原有加载旧配置 J 和切换回归。

6. `dc81cd5` [首次运行](https://github.com/ForceMind/ZapIME/actions/runs/52922557540/job/163845927941) 在既有个人词库 `lookup` 返回 `storage`，后续报 `own_service_window` 和 `browser_autofocus`。同一提交[重跑通过](https://github.com/ForceMind/ZapIME/actions/runs/52922557540/job/163849246796)，未放宽门禁，首轮故障原因未确定。2026-12-31 07:37 UTC 复核该提交全部五组 Actions 成功。Windows 实测覆盖原生全局组合键、未激活闪电时打开、返回原焦点、正文和剪贴板未变，另有 WinUI 复用窗口、合成回环对话、追问确认前零请求、流式显示及停止后仅保留复制入口。原有 Chrome、Edge、模型管理、输入历史、升级与回退均通过。开发包外层 SHA-256 为 `9eba43be9c115cecb5eacb5544787ea9d7018ef6af36cedf6f3bf7e5b13861f1`。
7. 本机临时独立浮窗编译时先缺失运行资源和 XAML 元数据，补齐后在随机隔离目录用合成模型验证了提问、追问前核对、流式片段、停止与正常退出。没有替换安装文件或写入剪贴板。未实测真实密钥、拼音组字中的回车、手动复制落地或全部模态对话框。
8. 已获准补齐 Windows 接入层。以 `fe23785` 为起点，唤起时只绑定可核验选区，点击附件后才读选中文字，插入前复核并只消费一次。旧应用仍然可提问和复制，不模拟按键、不借用剪贴板。验收包含普通光标、原选区、敏感输入、目标变化和重复插入保护。
9. 接入层、宿主与 WinUI 已接通，MSVC 对宿主、接入层和测试编辑器语法检查通过，WinUI 引用编译及 PowerShell、Python 解析通过。现有 Windows 验收增加独立 RichEdit 进程，以临时合成模型核对附件预览、移除、实际请求范围、移位拒绝、原文保留和光标。尚未在本机替换接入层。
10. 2026-12-31 08:03 UTC 核对 [1ac11f0](https://github.com/ForceMind/ZapIME/commit/1ac11f00bb37fef2e8de8356db87029169f9e379) 的 Windows 作业成功。实际 RichEdit 和 WinUI 验证了隐私标记拒绝、主动附加、移除后只发送问题、仅发送选中片段、移动选区后拒绝写入并保留复制、选文后追加及原光标插入。末尾文本保留，最终正文与光标精确匹配。独立验证了无接入层时的问答和插入禁用。Chrome 和 Edge 通过原有候选、上屏及退出回归，未在浏览器或 Codex 聊天框验证助手插入。开发包外层 SHA-256 为 `fb10178f9c5be048ebc8cf633e2f5bdbf4c2a866ccaa746a71af89deb3a8b11d`。本机若升级，先补齐当前安装版本的严格迁移校验。保持已打开应用，不自动重启。

首轮选文实现的五组 Actions 均已通过，包括 Windows、共享核心和 Apple 主机、Android、同步服务及离线语音探针。助手功能的运行验收范围限于 Windows。

11. 已获准补齐从 `b2beb3a` 的严格升级校验，Windows Actions 通过后更新本机，实测浏览器与 Codex 的助手。核对前次 Actions 原包、安装器、清单、TSF、原始版本指针和 14 组保留指针一致。安装前后核验登录、词库、设置和 15 个原入口。测试仅用合成文字及本机回环，不向聊天框发消息，不自动重启已有应用。
12. 已固定 `b2beb3a` 的安装器、清单和 14 个保留目录的版本对，沿用逐项验证、维护入口检查及失败回退。本机 .NET Framework 编译安装和测试程序集成功，四代隔离指针测试全部通过，包括未知目录、错误所属版本、调换顺序、修改内容及多余换行拒绝。等待 Actions 后再安装。
13. [6aa0211 首轮 Windows](https://github.com/ForceMind/ZapIME/actions/runs/52929565966/job/163868943665) 编译通过，临时 TSF 注册阶段 RichEdit 的选文后追加报 `Close or replay in after`（不能区分未按时退出、退出码异常和额外请求），另有 `quick_legacy_preview_new_host` 和 Chrome `browser_autofocus` 失败。原版同一套助手测试曾通过，三处均涉及窗口时序，未确认原因。按相同条件复验，未跳过断言或安装。
14. [复验](https://github.com/ForceMind/ZapIME/actions/runs/52929565966/job/163873854693) Chrome、Edge 和剪贴板通过，助手追加仍报同一合并错误。独立 Android API 35 作业未找到离线语音节点，未修改移动端。已增加焦点队列同步、核对助手进程后回交前台权限、预览后前台断言及数字阶段诊断，分开报告退出超时、异常退出和额外请求。未重试写入或降低选区要求。只读运行正式校验函数，实际 `b2beb3a` 及 14 个保留目录归档内容通过。
15. [c7c38dc 的首轮 Windows](https://github.com/ForceMind/ZapIME/actions/runs/52932480201/job/163878436784) 通过助手合成选文、移位拒绝、追加及原光标插入，Chrome 原有拼音用例首键前后均为 stage 14、generation 0，未通过 `browser_new_candidate_frame`。W12.1 曾有同样记录，清理通过。保持全部断言复验。
16. [第二轮](https://github.com/ForceMind/ZapIME/actions/runs/52932480201/job/163882909134) 通过助手、Chrome、Edge、四代版本指针和取消安装。随后空白环境安装进程未在 30 秒内结束，报 `W7 setup timed out`。此次版本匹配代码仅在已有旧版时执行，首次安装路径无更改，未确认超时原因。保留原时限与断言复验。此提交其余四组 Actions 已通过。
17. [第三轮](https://github.com/ForceMind/ZapIME/actions/runs/52932480201/job/163887972054) 空白安装、重复安装、全局助手和剪贴板通过，升级夹具在 `ManagerProbe.cpp` 的 `old session startup` 失败，未完成新旧交接。此前 `a04153a`、`00f4c06` 记录过相同现象。未改接入层的启动时限或回退规则，继续同提交复验。
18. [第四轮 Windows 作业](https://github.com/ForceMind/ZapIME/actions/runs/52932480201/job/163892196811) 完整通过，`c7c38dc` 五组 Actions 均成功。合成构建 `87fe635` 在同一次运行中通过真实 RichEdit 选文与光标、WinUI 和回环请求、Chrome 和 Edge 常规输入、四代版本指针、安装、回退和旧会话。[x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/52932480201/artifacts/18318980554) 有 895 项，外层 SHA-256 为 `6fa9c90673adbb8685f6c4bf19115bee683a295ca17d55238a8c2a89a3db2820`，内包为 `3e58fc2e48249be648d5ae1ba465a85e7fb84f2c3cf70f11284f6f11d17bb064`。
19. 2026-12-31 09:35 UTC 已从 `b2beb3a` 升级到未签名开发版 `87fe635`。两层归档、安装器、893 项载荷和安装后文件通过核对。原账户路由、加密登录文件、密钥材料、词库和试记词、输入与剪贴板设置摘要一致，SQLite 快检通过。确认当前用户注册、开始菜单、维护和登录启动命令、更新偏好、15 个原目录的版本对与回退。剪贴板、全局热键各一进程。真实 WinUI 账户页仍有已登录控件，模型页未配置渠道，测试窗口正常退出。
20. 已装版在本机独立 Chrome 离线测试页激活后，Ctrl + Shift + J 打开助手，空光标提问、回环回答和单次插入成功，剪贴板未变。非空选区时 Chrome 文本框、富文本框及 Edge 全选有附件入口，读取失败。Chrome 选文后不带附件直接提问时也拒绝追加。诊断阶段 42，未通过写入前范围核对，未写入。Codex 已开进程使用旧接入层，未通过空白检查，未输入。下一步在原验收中加入 Chromium 实际选区，核对固定位置及写入，不放宽隐私或目标变化拒绝。
21. 已在提供 ACP 的编辑器保留选区绝对起点和长度，原 TSF 上下文、窗口、编辑变更及隐私检查继续生效。Chrome 夹具增加选区、原文、提交内容、单次写入和光标断言。已补齐从 `87fe635` 升级的校验，MSVC 语法、测试脚本解析和五组安装指针本地验证通过，待 Actions。Codex 由用户保存草稿，验证通过并安装后再提示手动重开。
22. [6968698 的 Windows 作业](https://github.com/ForceMind/ZapIME/actions/runs/52941729052/job/163909354101) 通过 RichEdit，Chrome 预览阶段 54 拒绝了不同位置的选区。本机合成页关闭助手后，网页与 Windows 自动化接口仍确认原选择，TSF 在 2 至 451 毫秒内均报空选区。已验证仅在合成页将光标移到原选择末尾。修复在助手中保留原编辑器和无文本的选区引用，附加时交叉核对，追加时先核实目标，再核实已到末尾的光标，最后只写一次。仍需通过 Chrome 实际正文断言。
23. 2026-12-31 10:11 UTC [54e0fe4 的 Windows 作业](https://github.com/ForceMind/ZapIME/actions/runs/52944093558/job/163917302425) 通过。Chrome 实测选文、仅发送选中的片段和合成提问、单次追加、保留两侧正文和最终光标。RichEdit 隐私、移位拒绝、追加和原光标插入，WinUI 浮窗与热键、`87fe635` 的旧指针和升级回退均有 PASS。[开发包 8645fa5](https://github.com/ForceMind/ZapIME/actions/runs/52944093558/artifacts/18322620003) 外层 SHA-256 为 `b6224303dc81ac24ee8671867f2dbc3f14443a956d680b2e8fe3f23a19186149`，内层为 `9aad91f8ca474361efa7421bb9e92e8b632b0c44da802bdd367c080100ce7f52`，共 895 项。下一步核验安装包、本机资料及真实应用。
24. 2026-12-31 10:29 UTC `54e0fe4` 五组 Actions 全部通过。Android API 35 [首次在恢复组字时缺失 UI 节点](https://github.com/ForceMind/ZapIME/actions/runs/52944093511/job/163921391157)，本轮未改移动端，同提交[复验通过](https://github.com/ForceMind/ZapIME/actions/runs/52944093511/job/163924846125)，未确定首次原因。本机已由 `87fe635` 升为 `8645fa5`，核对两层归档、安装器、安装前后 893 项载荷、登录及账户材料、词库和试记词、原设置与 SQLite 快检。16 个旧入口保留原版回退，开始菜单、维护、登录启动和两个独立后台进程指向新版。实际设置页确认仍登录，模型渠道未配置。未关闭用户应用，下一步用合成文本实测。

25. 2026-12-31 10:32 UTC 本机 `8645fa5` 的 Chrome 离线输入框用 Ctrl + Shift + J 打开实际浮窗，附加、移除、退出及保留原选区通过。另以重新选中的合成片段核验回环问答和精确追加。富文本页首次附加阶段 30 未通过，未写入，已正常关闭本次空白测试浮窗。确认独立选区仍有效后，在键鼠空闲时复验成功，未确定首次失败原因。Edge 全选同样通过，成功的各轮剪贴板序号均未变化。当前 Codex 进程仍使用 `bf356f2`，未写入。待用户手动重开后核对接入层、焦点和空白，再测助手并清空合成数字，不发送聊天消息。

26. 2026-12-31 10:59 UTC 用户重开 Codex 后核对实际进程已加载 `8645fa5`（源码 `54e0fe4`）。在空白聊天框键入六位合成数字，选中中间四位后用 Ctrl + Shift + J 唤起助手，验证附加、移除、关闭与选区保留。重新选择后独立调用同版助手和隔离回环，核实请求只含测试问题及选中片段，回答仅追加一次，首尾保留，焦点返回、剪贴板序号未变化。Shift + Home 选中整行同样通过。未向 Codex 发消息。每轮结束清除匹配的合成文字，最终复查输入框为空，助手已退出，临时标记已移除。
27. Codex 仍有一项本机缺陷。初次 Ctrl + A 后快捷浮窗未显示附件入口，随后独立测试可附加全部数字，但追加失败。两轮带阶段码的复现均到达助手 32、接入层 62，键鼠无干扰，原选区核验通过，未确认光标收至末尾，未执行写入。最后一轮确认原选区保持且未折叠。与 Shift + Home 对照时，两者的 UI Automation 选区末尾都未报告为文档终点。具体原因未确定，未改产品代码。接续可对照 `AssistantWindow.h` 中 `BrowserSelection::collapse` 的选区折叠和回读。

28. 已获准修复 Codex 全选追加。先核对全选和末尾光标的表示，再修复浮窗并在 Chrome 按真实 Ctrl + A 验证。相关 Actions 通过后，使用现有开发宿主热更新，核对原接入层、登录、词库和设置，实测原进程选文和追加。仅用合成数据，保留一次写入与目标变化拒绝。

29. 2026-12-31 11:06 UTC 本机全选合成数字的 UI Automation 末尾与按字符定位的末尾不相等，两者之间无文字。仅调整宿主的末尾定位与回读，保留选区原样匹配、键鼠干扰检查和接入层的精确末尾校验。新增 Chrome 富文本真实 Ctrl + A，核对合成请求、仅一次正文编辑及末尾光标。没有改变 TSF、接口、安装器或工作流。MSVC 宿主和验收程序语法检查通过，待 Actions。

30. [3a5eedc 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52953494681/job/163948828392) 原生与普通 Chrome 输入框通过，富文本 Ctrl + A 的请求和助手退出通过，最终页面 `browser_rich_single_append_and_caret` 未通过。补充 DOM 定时回读及独立的合成状态标记，要求 200 毫秒后正文、单次编辑、终点与前台仍正确。未安装。

31. [61e4ceb 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52954847251/job/163953135955) 在符号候选及普通输入框附件检查失败。原样[重跑](https://github.com/ForceMind/ZapIME/actions/runs/52954847251/job/163957010003)两项均通过，富文本前台、原文及一次追加后的正文匹配，光标折叠，但收到两次 input 通知。回归改为在 beforeinput、input 及 DOM 变动回调核对正文，要求有输入事件、正文只变化一次、稳定停在精确末尾。产品代码仍为 3a5eedc。

32. [acb762e 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52957392490/job/163961615753) Chrome 窗口未就绪。[第二轮](https://github.com/ForceMind/ZapIME/actions/runs/52957392490/job/163966373586) 原生、Chrome 普通和富文本 Ctrl + A 全部通过，之后 W7 全局剪贴板首次预览失败（stage=0）。原测试等独立记录进程退出，未核对快捷键进程响应和前台光标稳定。增加快捷键接收窗口响应、冲突信号及合成编辑框准备检查，不补发按键，保留预览、移位拒绝、单次插入和隐私断言。失败根因尚未确定，未更新本机。

33. 2026-12-31 12:13 UTC，`b1fdae5` 的 W7 测试程序通过本地编译。[Windows Actions 52960437821](https://github.com/ForceMind/ZapIME/actions/runs/52960437821/job/163971716593) 构建 `e2bc5ad` 通过，包括 RichEdit 移位拒绝和原位插入、Chrome 普通及富文本全选保留原文仅追加一次和末尾光标、全局快捷键、独立剪贴板、升级回退及 895 项清单。开发包外层 SHA-256 为 `fd0514c74213b632c9b4004cec6e3b2c669c14c2bae3182b12c9e5dea4540ffc`，内包为 `147b7d567563444fbe3a8ccd8932e14b931801d5898619d04e86a55e6ed8fb8d`。下一步校验下载后仅热更新开发宿主。

34. 2026-12-31 12:33 UTC，`b1fdae5` 五组 Actions 通过（macOS 首轮无运行机，重排后通过）。本机核对两层下载摘要、895 项结构和宿主哈希后，用现有服务更新脚本仅切换到 `e2bc5ad` 的宿主 `de5f6be2c38f017427d82b93b5e22bbef94f410eae45dfcea690060a86264336`，保留 `8645fa5` 目录、TSF 与原宿主。登录文件密文变化触发本地检查失败，回退替换未完成。重新核对现用指针 SHA-256 `3accb32f43b7debc957bcb59354f736aed1f5726d3ff2581b4501fc3a84884d4`、原指针备份与宿主文件后恢复新版两项后台，快捷键单实例、剪贴板独立监听均正常。没有覆盖账号数据。账户页确认已登录，路由、密钥材料、词库（含试记）、设置等摘要一致，数据库检查正常。账号同步可重写密文，未确认这次变化的确切触发原因。待原进程全选复测。

35. 原 Codex 进程已切到新宿主，接入层未换。首次快捷键打开后附加未成功，另一次合成回环精确收到全部选文，但仍停在宿主 32、接入层 62，保持原文，结束清空。用同一 BrowserSelection 代码独立对照，保持焦点时可折叠，经过两次浮窗往返立即操作或延后 120 毫秒仍可保留原选区，延后 320 毫秒能折叠。增加写入前的选区稳定检查及 Chrome 延后恢复全选模拟。只有浮窗等待，输入线程不等待；焦点、选区或键鼠变化立即放弃，保留唯一一次光标定位与写入。

36. 2026-12-31 13:01 UTC，新稳定检查经相同的本机焦点往返及合成选区折叠验证，MSVC 宿主和探针语法检查通过。[df7c8df Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/52967020721/job/163993516375) 通过，构建 `13ca5d8`，覆盖延迟恢复全选、唯一追加与末尾光标、原生和普通输入框、隐私、快捷键、剪贴板及升级回退。外层 SHA-256 `b3c60ac09e192dcea4859e419f7f2e125891179622045b0897fd98c14f3615f3`，内包 `d70abcf7b88823afe8f23ff2e43975887f2974fac7113f9de3d3e34b25b08763`。同提交 Android API 36 启动时未找到「返回键盘」，Android 源码及脚本与上轮通过的 b1fdae5 相同，单独重跑。

37. 2026-12-31 13:15 UTC，`df7c8df` 五组 Actions 最终均通过。[Android API 36](https://github.com/ForceMind/ZapIME/actions/runs/52967020716/job/164003743918) 首轮未产出工具页截图，第二轮在已有工具页截图后仍找不到「返回键盘」，第三轮通过。保留间歇故障，未修改 Android，不能推断真机正常。

38. 两层下载摘要、895 项结构及镜像哈希核对通过。安装基线与 TSF 保持 `8645fa5`，开发宿主热更新到 `13ca5d8`（SHA-256 `eaaf341db91473760a0f43bc93eef38797f9948a5a026a3e344c31accb9bf188`），后备为 `e2bc5ad`，现用 current.txt SHA-256 为 `3a8ba5a2d201c726ff47b3cd888a45f37d75677cb165956675e79a71504b4604`。第二次更新前后路由、加密登录、密钥材料、词库及试记、设置和剪贴板偏好摘要一致，SQLite 检查、实际账户页已登录、快捷键与剪贴板独立监听正常。

39. 保持同一 Codex 进程，切出再切回闪电后确认新版宿主已连接，原接入层未换。真实空白聊天框键入合成数字，Ctrl + A 全选，使用同版助手及独立本机回环，确认收到精确选文，原文保留且仅追加一次，接入层到达 49，焦点返回。另测 Ctrl + Shift + J 唤起已安装助手，附加、移除、关闭、原选区恢复均通过。两轮均已清空测试文字，剪贴板序号未变，复查编辑框为空、助手关闭、测试标记移除。未向 Codex 发送消息，未调用外部模型；未验证所有第三方编辑器。

| 页码 | 设计场景 | 目标操作与边界 |
| --- | --- | --- |
| 02–07 | [空白提问](design/windows-assistant-chat/interaction/03.png)、[带选文提问](design/windows-assistant-chat/interaction/06.png) | 拟用 Ctrl + Shift + J。唤起不自动附加正文，可移除选文保留问题，拼音组字回车不误发 |
| 08–13 | [发送范围](design/windows-assistant-chat/interaction/08.png)、[流式生成](design/windows-assistant-chat/interaction/10.png)、[回答](design/windows-assistant-chat/interaction/12.png)、[追问](design/windows-assistant-chat/interaction/13.png) | 发送前看清接收服务与本轮上下文。生成中 Esc 只停止本轮，不完整的结果只能复制 |
| 14–19 | [保留原文并插入](design/windows-assistant-chat/interaction/15.png)、[目标变化](design/windows-assistant-chat/interaction/16.png)、关闭与快捷键冲突 | 插入只写一次，不代发。原位置无法确认时保留回答供复制 |
| 20–25 | 模型下架、渠道改变、敏感输入、[超时中断](design/windows-assistant-chat/interaction/24.png)、写入未确认 | 新渠道从空白对话开始。拒绝自动补发或重复写入 |

已用 Poppler 渲染并检查 25 页，校验 25 个书签、1,181 个文档内链接及主要路径。当前用户安装基线见 [W13.1 模型管理](#windows-model-management)。

<a id="windows-model-management"></a>
## Windows W13.1 模型管理 · 2026-12-31 UTC

**已通过 Windows 隔离验收并完成本机升级 `db7de90 → b2beb3a`** · [操作与导入格式](WINDOWS_NATIVE.md#model-management) · [模型管理源码](https://github.com/ForceMind/ZapIME/pull/157) · [升级校验](https://github.com/ForceMind/ZapIME/commit/fce7577088d11de7b19edbbcc991931ba7db65a2) · 交互稿基线 `fdd341f`。沿用蓝色设置中心和 [Lucide 线性图标](design/windows-unified-blue/LUCIDE-LICENSE.txt)，蓝色用于主要操作和选中项，绿色表示测试通过，灰色为说明。插图、用户、渠道、模型及测试结果均为示例。

1. [模型管理](design/windows-model-management/01-models.png) 将当前渠道、连接状态和默认模型放在上方。对话、纠错润色、长文、日记和记忆可分别选择模型或跟随默认值。仅配置模型不会开启这些功能或授权发送历史。
2. [添加渠道](design/windows-model-management/02-connect.png) 展示兼容的云端 API 与本机模型服务。可手动填写或显式导入，测试前提示可能产生费用，使用合成消息，成功后选择默认模型并保存。配置密钥只供绑定的目标使用。

**[22 页交互线稿](design/windows-model-management/interaction/Windows-W13.1-Interaction.pdf)** · [目录预览](design/windows-model-management/interaction/01.png)。在 PDF 内点击按钮、序号或右栏可跳转。PNG 仅供预览。

| 入口 | 可审阅的操作 | 需要确认的行为 |
| --- | --- | --- |
| 02–08 接入服务 | [云端表单](design/windows-model-management/interaction/03.png)、导入核对、本机服务、[测试与取消](design/windows-model-management/interaction/06.png)、验证回复、保存 | 导入先核对再填表。主动测试才查列表并发送合成消息。取消保留表单，丢弃迟到结果。新增第二条不自动切换 |
| 09–15 选择模型 | [五项任务](design/windows-model-management/interaction/09.png)、更改默认、单独指定、影响对照、[模型失效](design/windows-model-management/interaction/13.png)、[确认新地址](design/windows-model-management/interaction/15.png) | 新默认值只影响跟随项。失效项等待重新指定。选择另一渠道时核对目标，原密钥、消息不转移 |
| 16–22 维护渠道 | 本机渠道、[编辑地址](design/windows-model-management/interaction/17.png)、移除、放弃草稿、校验和故障恢复 | 换址清除原密钥引用并重新测试。删除当前渠道后不自动改用别处。配置保存失败时保留原配置 |

已用 Poppler 渲染并逐页检查，校验 22 个书签、949 个内部跳转的目标和边界，检查云端、本机、导入、测试、切换、修改与删除的主要路径。此前 W12.1 开发包不含此界面。

1. 本机 .NET 8 隔离验收通过。合成 HTTP 回环服务核对只取列表、实际示例请求和回复、取消、跳转拒绝、错误与空回复。随机目录和 Windows 当前用户 DPAPI 验证了保存重开、换址拒绝复用、任务分配、失效处理、切换与删除、过期快照和损坏拒写。未连接第三方服务。
2. 已接入 WinUI 3 的「AI 助手 → 模型管理」。首次配置、按用途分配、模型失效、切换、编辑、移除与离开时的草稿保护均已写入。本机使用现有 WinUI 引用和 .NET 8 通过 C# 编译检查。
3. [e206d35 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52824716979/job/163519052913) 编译通过。合成 WinUI 页面已布局 545 模型页和后续 304、306、305，最后 307 账户页 5 秒内没有就绪回报，退出码 12。未到窗口操作或打包。补充内容 Loaded 时检查当前页，保留已加载、有效尺寸、异步数据就绪和原时限要求，输出超时页码。尚未确认当时的具体事件顺序。
4. [04ce6a9 第二轮](https://github.com/ForceMind/ZapIME/actions/runs/52825522608/job/163521795867) 已通过所有合成页布局、独立进程的账户页、原生输入、受保护存储和模拟服务边界用例。隔离 WinUI 实际添加、测试、保存并重开模型页，刷新返回的列表移除了默认模型。脚本读取选择时使用了不存在的 UI Automation 方法，尚未验明下架后的显示。查询本机程序集后改用 `SelectionPattern.Current.GetSelection()`，并同时核对下架前有一个选项、下架后没有选项。
5. 2026-12-30 20:00 UTC 复核 [c689cde 的 Windows 验收](https://github.com/ForceMind/ZapIME/actions/runs/52827383684/job/163528103201)，PR 合并构建 `6b5809d` 全部步骤通过。隔离 WinUI 设置窗口从空配置开始，核对遮挡的密钥框、主动测试前不请求、获取列表和示例回复、加密保存、五个任务入口、切走再重开、刷新前后默认选择从 1 变为 0 且无额外推理请求。按用途分配、移除、切换、导入和错误处理另有 .NET 合成用例，未逐一操作所有弹窗。原有 RichEdit、Chrome、Edge、剪贴板独立监听和升级回退检查通过。
6. [通用 x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/52827383684/artifacts/18274105090) 已由 Actions 生成。未合并或正式发布，未将 `db7de90` 加入安装器的已知旧版，尚不支持从该开发版直接升级。未改个人安装、导入实际密钥或调用第三方模型。这里只配置模型及测试连接，对话、写作、日记和记忆另行确认与实现。
7. 已获准在 Windows Actions 通过后升级本机。核对 `db7de90` 安装器、清单、TSF 和原始指针与上次验收包一致，13 个保留目录使用同一 `db7de90 / c31047d` 指针对。升级前后核对登录保护文件、词库、设置、14 个原入口及当前注册，禁止放宽未知版本或篡改拒绝条件。
8. 本机 .NET Framework 编译安装器和测试程序集通过。针对 `bf356f2`、`c31047d`、`db7de90` 的三组隔离用例验证原始指针、保留入口集合和所属版本，拒绝错配、调换顺序、内容改变、额外换行。等待 Windows Actions 通过再安装。
9. 2026-12-31 UTC，[fce7577 第一次运行](https://github.com/ForceMind/ZapIME/actions/runs/52894508359/job/163754310794) 在 Chrome 的 `browser_active_zapime` 未通过。焦点和页面就绪，语言在 2052 和 1033 间切换，激活返回 0。已完成清理，未进入安装包验收。此前有过同类间歇性失败，触发同提交失败作业复验，不改变输入法、工作流或断言。
10. [同提交复验](https://github.com/ForceMind/ZapIME/actions/runs/52894508359/job/163757897359) 全部通过。合并构建 `b2beb3a`，Chrome 与 Edge 的组字、上屏和退出，三组指针正反例、旧入口、W7 升级回退、独立剪贴板、加密存储、合成服务和真实 WinUI 模型页均通过。未确定首轮 Chrome 未激活的根因。同期共享检查、Android、语音和同步服务通过。[x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/52894508359/artifacts/18301718199) 含 895 个文件，内层 ZIP 的 SHA-256 为 `b2e56ddb4694ef70727df94f648837168ad0141a4cb18db545d30523a1d53753`。
11. 2026-12-31 04:12 UTC，已按授权安装未签名开发版 `b2beb3a`。两层归档摘要、安装器、清单、893 项载荷及安装后文件一致。当前用户 TSF 注册、开始菜单、维护入口、登录启动和更新偏好核对通过。14 个原目录均已指向新版并保留原主程序作为回退。未重启电脑或用户应用，未逐一在打开的应用内试打。
12. 安装前后账户路由、加密登录文件、密钥材料、词条及试记词、输入与剪贴板设置摘要一致，SQLite 快检通过。打开设置后加密登录文件摘要变化，其他项目一致。账户工作进程刷新会话时会重写此文件，未解密对比。实际设置页复核已登录控件可见。升级前后各有一个剪贴板监听进程和一个快捷键进程，系统报告监听活动。首次检查未取得设置进程退出码，保留进程句柄复核为 0。实际 WinUI 已核对常规 → 账户与同步 → 模型管理，以及「添加渠道」「导入配置」可用，测试窗口正常退出。没有配置个人渠道或访问真实模型。

<a id="windows-typing-recall"></a>
## Windows W12.1 混拼、组词与历史版升级 · 2026-12-30 UTC

[执行顺序与停止条件](DEVELOPMENT_PLAN.md) · 基于 W11、W12 的 `d981b1f`，独立分支 `windows-typing-recall`。

1. 已复现。固定词典、空白资料下，`shizenmy` 和 `zenmy` 被删去 m 的纠错项抢先。原词典首项实际按 `shi'zen'm'y` 和 `zen'm'y` 匹配。`chongzhi` 前 40 项没有「重掷」，选择「重」后剩余 `zhi`，再选「掷」上屏。原分段学习未提供这两个单字的完整拼音组合。
2. 用户确认同一次全拼分段选出的新词本机试记，第一次起算 7 天，重复手选不延长，累计三次再参与首选。手动和置顶优先。详见[使用说明](WINDOWS_NATIVE.md)和[决策](DECISIONS.md)。
3. 本地新编译核心在空库下，`shizenmy` 首选「是怎么样」、次选「是怎样」，`zenmy` 首选「怎么样」，`shizeny` 首选「是怎样」，`nihso` 仍为「你好」。分段首字读音已返回 `chong`。Windows 候选模块 3 项单测通过。
4. 已对照原验收包核对 `c31047d` 安装器、清单、原指针及 12 个保留目录的相同指针。安装器两种构建和隔离指针正反例通过，新版校验函数只读核对本机 13 个已有程序目录及当前维护入口通过。
5. 本机工作区 Rust 测试、格式与 Clippy 通过。另用已验证的四份权重运行 `pinned_weights`，固定六例中键盘阶段命中 4 例，桌面阶段命中 6 例，不能据此推断真实输入准确率。隔离原生用例通过真实词典选字和临时 SQLite 库反复重开，核对首两次「重掷」第 2、第三次第 1、缺失上下文拒绝、禁学。Rust 另验到期、旧回执、清除、撤销和置顶。
6. [草稿 #156](https://github.com/ForceMind/ZapIME/pull/156) 的源码 `8af90b7` 已推送。[Windows Actions 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52773248397/job/163343123582) 通过 W12.1 原生用例和 RichEdit 历史找回，Chrome 首键停在 `browser_new_candidate_frame`。激活后一直为 stage 14，窗口有焦点、测试页 ready、代次为 0，未观察到按键处理阶段。清理通过，原因未定。
7. [同提交复验](https://github.com/ForceMind/ZapIME/actions/runs/52773248397/job/163349649900) 的 Chrome 和 Edge 通过。剪贴板监听首次保存期间，轮询列表返回 `storage`，没有底层错误码。合成库中并发独占 350 毫秒可复现同一错误，尚不能断定线上失败原因。仅对剪贴板列表读取使用独立的 SQLite 忙等待设置，退出时恢复。未放宽测试断言或更改候选查询、写入与工作流。实测同一用例读到 1 条，持续占用仍返回错误，工作区测试与静态检查通过。未安装，未开启历史或 AI 服务。
8. 源码 `eb7537c`，[Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/52777477335/job/163357588780) 的合并构建 `db7de90` 通过。包括两个 W12.1 原生用例、两组旧版指针正反例、隔离 RichEdit 选词和找回、剪贴板监听、Chrome 与 Edge 连续候选/上屏/退出、W7 管理升级和回退。试记的端到端证据覆盖真实解码器和临时词库，未据此声称在个人应用中实际选过「重掷」。
9. [Windows x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/52777477335/artifacts/18252937466) 含 895 项。内层 `ZapIME-S7-db7de90-windows-x64.zip` 的 SHA-256 为 `44ebc79fd5f29e3e66e63d26891e270fa2fe56ecad4697aa4da9f4f74d8b6f92`。本机已按 Actions 核对外层及内层包、清单内 893 项和两个服务文件。安装与历史、统计开关分别按用户选择处理。
10. 同提交的 [Android](https://github.com/ForceMind/ZapIME/actions/runs/52777477315)、[同步服务](https://github.com/ForceMind/ZapIME/actions/runs/52777477283)、[语音](https://github.com/ForceMind/ZapIME/actions/runs/52777477296) 通过。共享核心的 Windows、Linux 通过。GitHub 的 macOS arm64 运行机容量不足，前两轮 macOS 共享核心和 Apple 宿主排队后取消。第三轮 [macOS 共享核心](https://github.com/ForceMind/ZapIME/actions/runs/52777477524/job/163387641692) 通过，[Apple 宿主](https://github.com/ForceMind/ZapIME/actions/runs/52777477524/job/163387640952) 仍未分配运行机，#156 该工作流整体失败。
11. [草稿 #157](https://github.com/ForceMind/ZapIME/pull/157) 的 `ab9f3f3` 与 `eb7537c` 仅文档及效果图不同。[Apple 宿主](https://github.com/ForceMind/ZapIME/actions/runs/52783326259/job/163377581275) 通过 macOS 输入法编译、开发包构建、iOS 应用及键盘编译和模拟器测试。该分支的 [macOS 共享核心](https://github.com/ForceMind/ZapIME/actions/runs/52783326259/job/163394898687) 因运行机容量不足未执行，故两次工作流各缺一项，不能合称单次全过。
12. `ab9f3f3` 的 [Windows 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52783325912/job/163377580059) 两项 W12.1 用例均通过，旧快捷键预览和 Chrome 自动聚焦失败。[同提交复验](https://github.com/ForceMind/ZapIME/actions/runs/52783325912/job/163385096428) 通过，含旧快捷键唤起新宿主、单次插入、Chrome 和 Edge。两处首轮失败原因未确定，未修改程序或工作流。
13. 2026-12-30 UTC，经确认本机从 `c31047d` 升级到未签名开发版 `db7de90`。核对安装器、893 项文件、TSF 注册、维护与开始菜单入口、登录启动、13 个旧目录的新主指针和原版本回退指针。升级前后原账户路由、加密登录与密钥材料、原有词条及确认计数、输入与剪贴板设置摘要一致，更新选项不变，SQLite 快检通过。未新建输入历史数据库，未开启历史或统计，未重启用户应用。快捷键和剪贴板各有一个新版进程，升级前后监听活动检查均未通过，升级后 Windows 会话没有报告已解锁。未检查剪贴板正文，不能据进程在运行判定正在记录。

<a id="windows-history-statistics"></a>
## Windows W11、W12 输入历史与统计 · 2026-12-30 UTC

用户已确认 [四页效果图](design/windows-history-statistics/Windows-W11-W12.pdf) 的视觉方向，基线 `8d37071`。沿用[蓝色设置中心](design/windows-unified-blue/README.md)、[Lucide 图标许可](design/windows-unified-blue/LUCIDE-LICENSE.txt)和原有中文排版。[文件夹插画](design/windows-history-statistics/history-folder.png) 由 imagegen 生成。蓝色表示选中和主要操作，绿色表示正在记录，红色表示删除。图表另用青色和紫色区分简拼与混拼。

1. [输入历史](design/windows-history-statistics/01-history.png) 展示主动开启后的本机记录，可按应用和时间查看同一次输入的片段。
2. [找回输入](design/windows-history-statistics/02-recover.png) 模拟应用重开后第一段仍在，用户手选后两段共 56 字，确认目标后再插入或复制。范围限于已由闪电上屏并成功保存的片段，不能保证还原整份文档。
3. [输入统计](design/windows-history-statistics/03-stats.png) 以合成数据展示输入量、平均速度和首选命中率。七天合计 18,642 字，5,000 次选词中 4,369 次选中首选，显示 87.4%。
4. [隐私设置](design/windows-history-statistics/04-privacy.png) 展示首次使用。历史和统计默认关闭，独立开启。历史只存本机，图中保留 24 小时为建议值。统计只保留汇总。两者跳过排除的应用、密码及私密输入。

### 交互已确认 · Windows 隔离验收通过

源码 [49f913a](https://github.com/ForceMind/ZapIME/commit/49f913a4941c09ae871de8bd7f6a98177e539e56) 的 [Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/52742092147/job/163237593206) 已通过。PR 合成构建 `a67eb80`，基线 `cc99cf0`。[操作说明](WINDOWS_NATIVE.md#local-input) · [开发包归档](https://github.com/ForceMind/ZapIME/actions/runs/52742092147/artifacts/18237267340)。核对 895 个安装文件，内层 `ZapIME-S7-a67eb80-windows-x64.zip` SHA256 为 `D27570AE70C92EF5B23B7255D8986D6BFA589A315E362D6A8ACC41453CE4A97D`。

此处的 `a67eb80` 仅用于隔离开发验收，未安装到个人电脑。后续 [W12.1](#windows-typing-recall) 补齐 `c31047d` 的迁移校验后，已使用 `db7de90` 完成本机升级。旧进程只切换 Host 无法补出新 TSF 回执。

[23 页可点击线稿](design/windows-history-statistics/interaction/Windows-W11-W12-Interaction.pdf) · [目录](design/windows-history-statistics/interaction/01.png) · [四步找回](design/windows-history-statistics/interaction/10.png)。用户确认的交互基线为 `11dfc20`。

| 页码 | 关键操作与边界 |
| --- | --- |
| 02–09 | [输入历史](design/windows-history-statistics/interaction/05.png) 和统计分别开启。仅在本机异步保存闪电确认上屏的内容。密码、私密、禁学、排除的应用以及隐私状态不明的字段跳过。停顿满 60 秒或换行分段，切换输入框、停用或空闲满 15 分钟另起一组。默认按每组最后上屏时间保留 24 小时，可选 1 小时或 7 天。停用不清空。 |
| 10–17 | 防丢开启后按 `Ctrl + Shift + H` 唤起，保留剪贴板原组合键。默认不勾选，方向键移动、空格勾选、[确认所选片段](design/windows-history-statistics/interaction/13.png) 后按 Enter 只插入一次，Esc 取消。焦点改变或记录失效则停止，写入结果不明时先核对原文。热键冲突可改键或从设置中心复制。 |
| 18–23 | [输入统计](design/windows-history-statistics/interaction/19.png) 仅保留本机最近 30 个自然日的汇总，可单独停用、清空。按可见字素计字，含标点，跳过空白、粘贴和恢复。有效输入间隔最多计 10 秒，示例 18,642 字 ÷ 274 分钟约为 68 字/分钟。首选按原始排序第一项计算，翻页或换行不改变排名。无分母时显示「—」。 |

线稿已核对 23 个书签和 1,035 个内部跳转。实施顺序如下，验收使用合成输入，不改个人电脑的安装及记录状态。

1. 本机 MSVC 语法检查及隔离 `ZapIMEJournalTests` 通过。覆盖四种开关组合、字素、分组、检索、按序合并、目标不符、过期、清空、迟到写入、保存中断和重试。
2. Windows Actions 实际在独立 RichEdit 上屏，检查原始记录和当天字数。向当前输入法端点发出找回指令，初始无勾选，空格勾选、回车只插入一次，核对正文、系统剪贴板序号不变、历史和汇总不重复。另验热键注册冲突与释放。未做真实崩溃、断电或个人电脑系统热键实测。
3. Roslyn 检查 8 个 WinUI 源文件未报错。历史、统计、隐私范围和找回快捷键四个新页面均通过托管 Windows 上的合成布局检查。未逐项手动操作新页面。Chrome 和 Edge 通过常规组字、切换、上屏、取消和退出，未据此认定网页内找回通过。
4. 安装、升级、回退、默认保留资料、明确清除、临时用户环境清理及通用开发包校验通过。跟踪分支见 [PR #155](https://github.com/ForceMind/ZapIME/pull/155)。

同一提交的[共享核心](https://github.com/ForceMind/ZapIME/actions/runs/52742092206)、[同步服务](https://github.com/ForceMind/ZapIME/actions/runs/52742092130)、[离线语音](https://github.com/ForceMind/ZapIME/actions/runs/52742092133)通过。[Android API 35 作业](https://github.com/ForceMind/ZapIME/actions/runs/52742092287/job/163241847446) 在启动时未找到 `probe-normal`，不能将该提交记为所有平台通过。上个提交的 [Android 验收](https://github.com/ForceMind/ZapIME/actions/runs/52739383213) 通过，两次之间只改了 Windows 浏览器测试和本页记录。本轮未改 Android 产品或测试。

### 此前的验收记录

[首次 Windows 验收](https://github.com/ForceMind/ZapIME/actions/runs/52734377907) 在 `1c7bf11` 通过四个新增 WinUI 合成布局和独立历史测试。独立测试创建的空父目录触发 `refuse_existing_zapime_data`，未进入系统编辑器验收。将该测试移到空环境门禁及清理之后，要求原生编辑器输出独立的上屏与找回成功标记。没有放宽空目录检查，没有安装或开启个人记录。

`758f600` 的 [第一次](https://github.com/ForceMind/ZapIME/actions/runs/52735821011/job/163216585257) 和 [第二次](https://github.com/ForceMind/ZapIME/actions/runs/52735821011/job/163221923998) 均通过独立 RichEdit 确认上屏、初始不选、空格勾选、回车插入一次、系统剪贴板未变、历史和统计不重计。第一次 Edge 初始候选未出现，第二次 Chrome 与 Edge 均通过，首次原因未确定。第二次 W7 夹具在改写剪贴板开关时遇到文件占用。已用合成文件复现，并验证临时文件替换、短暂占用有界重试和读回。安装器和 W7 测试编译通过。卸载仅在勾选并确认清除本机资料后才移除历史、统计及配置，加入默认保留和显式清除断言。

`0a67cd6` 的[第一次](https://github.com/ForceMind/ZapIME/actions/runs/52739383252/job/163228474700) 停在 `you_point_right` 和 Chrome 激活。[第二次](https://github.com/ForceMind/ZapIME/actions/runs/52739383252/job/163232188259) 通过这两项、W11/W12 真实编辑器、Chrome 连续输入与 Shift，随后 Chrome 未在 4 秒内退出。首次两项间歇失败原因未定。浏览器夹具原先发送 Esc 后立即投递关闭消息，现先核实第二次组字已结束、原文不变、候选已收起，再按原 4 秒门禁检查进程退出。仅在隔离的 Windows Actions 实跑。

<a id="windows-typing-memory"></a>
## Windows 混拼与选词记忆 · 2026-12-30 UTC

范围和验收见 [W9–W14](DEVELOPMENT_PLAN.md#w9w14--2026-12-30)。W9、W10 仅用合成输入和隔离资料库测试，不改 Windows 接入层。

待修排序对照（本轮仅诊断）。在隔离空词库和默认混拼下，启用纠错后 `shizenmy` 首选「是怎样」，完整覆盖四音节的「是怎么样」反而排第二。`zenmy` 也会先出「怎样」。仅在合成测试关闭纠错后两组分别首选「是怎么样」「怎么样」。对照 `shizeny` 仍应首选「是怎样」。后续优先保留能逐音节解释全部字母的混拼，验证纠错仍可兜底。

**开发版升级与本机验收**（2026-12-30 UTC）

1. 已确认从 `bf356f2` 升级。核对 Actions 原包、内层归档、注册路径、安装器、清单、接入 DLL 和原指针，11 个保留目录的主备均为 `bf356f2` 与 `8f5ec8e`，对应服务文件摘要一致。
2. 已补充该版本的安装器和清单摘要、原始主备指针和 11 个保留目录的专属指针校验。已加开发版指针错序、替换、尾换行、越界目录和错误版本反例。正式校验路径和测试版本分别编译通过，本机只读预检通过全部 12 份清单、主备服务和维护入口。仅在 Windows Actions 通过后安装同一工作流的开发包。
3. [2ca66e9 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52702218413/job/163104119145) 的 W9/W10 上屏、记忆通过，随后旧入口交接夹具在选词后写 `history_add` 返回 `storage`，浏览器焦点未通过，未安装。合成本机库持有另一写事务时复现同一错误，释放后可以写入，未证明当时的锁状态。将这条合成记录的写入前移到测试编辑器激活前，增加非重复与 ID 断言，保留切换后预览、单次插入、焦点与清理要求。产品超时不变。
4. [90fc048 Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/52703563350/job/163108529913) 已通过，实际测试合并版本 `c31047d`。W9 混拼和 W10 跨拼法上屏、旧进程切换、浮窗单次插入、Chrome、Edge、原包与保留目录指针反例、升级取消与回滚、895 项打包核验均通过。[x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/52703563350/artifacts/18220553814) 未签名。
5. 新增 `hh` 选「哈哈」的验收。离线合成回放先按旧版请求写入五次无全拼确认的记录，分数仍为 0。相同资料库使用新版引擎和 Windows 候选映射，按可信读音 `ha ha` 逐次确认后，候选从第 4 位升到 3、2、1。此项未使用个人输入，未推算旧次数。
6. 本机已由 `bf356f2` 升至 `c31047d`。Actions 外层与内层归档、893 项载荷、清单与安装器均核对通过。注册、开始菜单、登录启动、维护入口、12 个旧目录的主备指针及新服务摘要符合预期。原账户路由、加密登录材料、原有词条、输入与更新偏好、剪贴板设置一致，SQLite 完整性检查正常。快捷键、剪贴板监听各一份且监听活动。未重启用户应用。
   - 安装器 SHA-256 `315bd99f8bd78f082e0e24b7c67fc30a71b9f14d083258672904c8665294c8d2`，清单 SHA-256 `2d316b4b6a7de1c7e3da9d9f3eaec28b0411420990cb1239921511e537d10af1`，主服务 SHA-256 `5e09d674e7edb4855245d3b1aad3c98faac9e21327e80331141faf4750441efa`。
7. 本机真实 RichEdit 使用已安装的接入 DLL 与 `c31047d` 主服务，向本进程 TSF 按键接口送入合成输入。空白上下文中 `hh` 数字 4、3、2 依次选「哈哈」，候选名次 4 → 3 → 2 → 1，按 Esc 取消不加分。退出后新进程中 `hh` 仍首选，按 1 及全拼 `haha` 再选，共用一条记录，确认数分别为 3 和 5。输入 `shoujiban` 首选「手机版」，补 b 变「手机版本」。混拼、全拼、混拼三次上屏后重开，用 `sjbb` 按 1 上屏，确认数从 3 到 4。`diannaobanb` 首选「电脑版本」。两次退出后独立只读查库无简拼副本，测试库已清理，原有资料及设置复核一致。
8. 检查时还有 16 个旧服务进程。未强退，已有编辑器切换输入法后再激活闪电即可读取新版指针。未验证每个第三方应用，未发起真实账户登录或云同步。该代码提交的共享核心、Apple 原生、同步服务、离线语音探针和 Android API 35 通过。[Android API 36](https://github.com/ForceMind/ZapIME/actions/runs/52703563359/job/163112165653) 未找到「返回键盘」，未计入 Windows 验收。

**引擎实现及前次测试**

1. 已复现。基线 `a4f6959` 与本机开发包 `bf356f2` 的公开词库一致。原始 `shoujibanb` 前 40 项无「手机版本」，选「手机」后剩余 `banb` 首选「版本」。连续五次确认，精确词得到 5 分，混拼、组句词为 0 分。人工复核了候选索引、上屏确认、学习开关与个人资料隔离边界。
2. W9 已在独立 Rust 核心验证。原测试组合有 11 个失败项，改用最多三个不同词边界、先按原拼写补全再纠错后归零。默认与 in/ing 模糊音配置下「手机版本」「电脑版本」「安卓版本」「软件版本」均在首位，手选「手机」后仍可接选「版本」。另通过 W3 混拼、纠错、剩余编码和过时代次断言。原生回归结果见第 4 项。
3. W10 本地离线工作区测试、格式和 Clippy 通过。默认跳过的 `pinned_weights` 已用四份固定模型独立补跑通过。单独编译并运行 Windows 候选投影回归，已验证初次和重复选择、手动优先、禁学、索引映射和同一组字内的组合确认。MSVC 检查通过。
4. [草稿 PR #154](https://github.com/ForceMind/ZapIME/pull/154) 的 `47b4a7e` 在 [Windows 首轮](https://github.com/ForceMind/ZapIME/actions/runs/52696345946/job/163084960723) 通过 W9，RichEdit 查库报 `storage`，后续编辑器报 `launch=103`。本机隔离回放按同一顺序读到 1、2、3、4 分。[同提交第二轮](https://github.com/ForceMind/ZapIME/actions/runs/52696345946/job/163090181071) 保留全部断言并通过。真实 RichEdit 交替确认混拼、全拼共三次，首字母 `sjbb` 取回「手机版本」并上屏，只有一条学习记录。私密输入排除、上下文、Chrome 与 Edge 常规输入和清理通过。首轮错误未复现，根因未定。
5. 旧版 [x64 通用开发包](https://github.com/ForceMind/ZapIME/actions/runs/52696345946/artifacts/18219725485) 来自 PR 测试合并提交 `6bb656a`，验证 895 项安装文件。该包没有 `bf356f2` 的开发版迁移条目，未用于本机安装。后续迁移见本节开头。W11–W14 仅列计划。
6. 此代码提交的三平台共享核心、同步服务、离线语音探针和 Android API 36 通过。[Apple 原生作业](https://github.com/ForceMind/ZapIME/actions/runs/52696345938) 未进入执行步骤即取消，[Android API 35](https://github.com/ForceMind/ZapIME/actions/runs/52696345975/job/163089627195) 语音预览未找到「离线语音」。两项不计入 Windows 通过证据。

## Windows 旧进程切换升级与快捷浮窗（2026-12-29 UTC）

1. 已修复全局注册抢占旧 TSF 快捷键的路径，保留协议 4 和现有接入层。安装器新增 8f5ec8e 精确包摘要与十个旧目录主备指针校验。主机与回归程序 MSVC 语法检查通过。
2. 已增加同一编辑器跨版本切换回归。在测试进程里仅移除自己的新转发标记，核对热键让出、新服务预览、单次插入、旧事件丢弃与重新注册。该用例未替代真实旧 DLL 实测。[Windows Actions 52551839401](https://github.com/ForceMind/ZapIME/actions/runs/52551839401) 对 `e24641d` 验收通过，确认同编辑器与同接入层切换、旧按键路径、新 Host 预览和单次插入、热键重新注册、独立快捷键及 895 项安装文件。
3. 已将本机 8f5ec8e 升至 [bf356f2](https://github.com/ForceMind/ZapIME/actions/runs/52551839401/artifacts/18159195335)，归档 SHA-256 为 `a35665bd4f48b8769bc3b9a07f182004ab7f4a9b59dca8a8d26e401773dab335`。注册、11 个旧目录和回退指针、设置、词条、加密账号文件均回读通过，后台快捷键与记录进程各一个。保留原应用进程。桌面锁定期间自动记录暂停，开关仍开启。
4. 本机无窗口验证使用已核验的 8fca44f DLL 和真实后台副本。直接调用系统管理器激活被拒，进程内配置切换也未产生前台信号窗。改用合成 COM 事件接收器，保持进程与 DLL 不变，首次加载 8f5ec8e，更新隔离副本的主备指针后旧服务继续工作，停用时退出。两次重新激活均加载 bf356f2，实际线程标记随启停创建、释放，剪贴板序号未变。该测试未输入文字。
5. 2026-12-30 01:18 UTC，原 Codex 聊天框实测通过。用户切走输入法再切回闪电，Codex 进程号、窗口句柄与升级前一致，仍加载 `8fca44f` 接入层。核对激活标记和实际子进程文件摘要后，按一次 `Ctrl+Shift+;`，由 `bf356f2` 新服务打开浮窗。列表非空、选中项与预览均已就绪，焦点留在聊天框，系统剪贴板序号未变。只检查状态，未读取记录正文，未执行粘贴或发送。
6. 2026-12-30 02:54 UTC，在同一 Codex 进程及原空白编辑框实测 `bf356f2` 通过。本地历史接口写入两条合成记录，按 `Ctrl+Shift+;` 打开浮窗，搜索唯一数字串只命中这两条，聊天框保持空白。按 `↓` 从首条移到第二条并等预览就绪，点击「粘贴」后浮窗关闭。UI Automation 的 ValuePattern 和 TextPattern 均核对到第二条全文恰好一份。全程未按回车、未发送消息。清除后复核原输入框为空，两条测试记录已删除，本地历史和同步资料均无匹配，系统剪贴板序号未变。
7. 2026-12-30 04:19 UTC，同一 Codex 进程与 `bf356f2` 服务的全键盘实测通过。按 `Ctrl+Shift+;` 搜索两条本地合成记录，`↓` 选中第二条。复核预览就绪、焦点未变且聊天框仍为空，按一次 `Enter`，浮窗关闭。ValuePattern 和 TextPattern 均确认第二条全文只粘贴一次，留在输入框中，未发送。用 `Ctrl+A` 核对只选中测试文字，再按 `Backspace` 清空。输入框恢复初始空白，两条临时记录已删除，本地和同步资料无匹配，系统剪贴板序号未变。

## Windows 本机升级与快捷浮窗实测（2026-12-29 UTC）

- 已核对 e408dd2 安装基线、自动记录开启状态与下方 8f5ec8e 对应的 CI 归档信息。仅升级本机开发包，不重启用户应用。
- 已安装 8f5ec8e，校验 893 项载荷、安装器和清单。注册表、快捷方式、登录启动、10 份旧目录的主程序指针和回退指针回读通过。原有词条按创建时间筛选后摘要一致，期间有新增学习词。安装前后登录文件、账号路径、设置和记录偏好一致，两个常驻进程均已启动。
- 通过开始菜单与 `--settings` 复用同窗，十个 WinUI 页面切换通过。账号首页返回已同步，剪贴板自动记录已开启，搜索一条本机合成记录并核对完整预览后正常关闭。未用系统剪贴板写入样本。
- 设置已关闭、未激活闪电 TSF 的原生编辑框中，`Ctrl+Shift+;` 唤起独立浮窗。搜索、预览、回车在原光标插入一次通过，系统剪贴板序号未变。
- Chrome 使用独立临时配置、无提交的离线文本框。实测加载 8f5ec8e 接入层，快捷键唤起、搜索、预览、点击粘贴后文本逐字一致且无重复，系统剪贴板序号未变。已正常关闭该测试窗口。
- Codex 已打开的进程仍加载 8fca44f，焦点线程未发现新版 `ZapIME.QuickEndpoint.1`。在已聚焦的聊天框按一次快捷键，8f5ec8e 进程给出提示，未显示列表或预览。未向聊天框写入文字。当前进程未通过粘贴验收，未重启应用。新加载 8f5ec8e 后的 Codex 行为仍待复核。
- 已按 ID 和修订号删除唯一的合成历史记录并核实无云副本，清理临时浏览器配置、测试页和摘要。最终复核原词条、账号路由、密钥材料、设置与记录开关，SQLite 完整性通过。使用过程中加密登录文件发生更新，登录状态按账户页实际返回判断。

## Windows 设置中心与剪贴板快捷浮窗 · 开发包通过隔离验收（2026-12-29 11:34 UTC）

[4a678a4 的 Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/52510353725) 全部通过。[Windows x64 通用开发包](https://github.com/ForceMind/ZapIME/actions/runs/52510353725/artifacts/18140596576) 已归档，PR #153 合并测试构建 8f5ec8e，895 项文件校验通过。外层 ZIP SHA-256 为 `7389c3a0a37b83dd10c9937c94e1aecd3f1d1780994cb4f21397275d97fab2ce`。[共享核心检查](https://github.com/ForceMind/ZapIME/actions/runs/52510353723) 的 Windows、Linux、macOS 三个任务通过。主分支未合并，未改本机安装或用户资料。

- 同一管理窗口完成十个实际 WinUI 页面布局。合成测试覆盖账户授权与冲突、切换服务器、个人词库和短语、剪贴板开关与后台记录、更新恢复、旧入口、保留资料升级和卸载。原生编辑、快捷键录制和确认弹窗沿用宿主。
- 闪电输入法下 RichEdit 验证私密拼音搜索、第二条预览、Tab、Enter、双击单次插入、记录变化和光标变化。关闭自动记录且未启用闪电时，独立热键在合成 WinForms 文本框中唤起，拒绝过时选区，在原插入点写入一次，系统剪贴板保持不变，密码框拒绝展示记录。Chrome 验证的是候选连续性和提交，不作为其他输入法下网页粘贴的证明。
- 覆盖范围与操作见 [Windows 使用说明](WINDOWS_NATIVE.md)。统一布局验证不等于逐像素核对。未实测用户日常应用和本机 e408dd2 升级，保留原安装。

### 42 页交互实施与验收记录

用户已确认 00af143 的 42 页交互。

1. 全局快捷键独立于自动记录。复用私密搜索和本机资料查询，核对预览、双击和原位置单次写入，拒绝失效目标。已完成首轮源码与 MSVC 语法检查。
2. 将十页纳入同一个 WinUI 3 窗口，保留原控制器事务、草稿、设置、账户与本机记录的隔离。已接入十页和个人词库来源筛选。原生编辑与确认对话框继续由控制器持有。
3. 使用现有 Windows Actions 验证合成编辑、快捷键、设置导航与安装生命周期。按实际通过范围交付，不改本机安装。首轮 36b4397 在 [52505016532](https://github.com/ForceMind/ZapIME/actions/runs/52505016532) 编译成功，合成历史读取报 storage，后续编辑器及浏览器门禁同轮失败。[第二轮 13d97a5](https://github.com/ForceMind/ZapIME/actions/runs/52506429735) 十页合成布局、独立历史、中文搜索、双击、陈旧记录与光标变化、Chrome 通过，安装验收在取消测试之后超时。安装夹具改为异步读取错误流，安装进程成功退出不再等待常驻进程释放管道。后续提交加入锁屏保护、录入冲突、置顶与确认收藏、e408dd2 归档校验和热键负例。

[c44bf34](https://github.com/ForceMind/ZapIME/actions/runs/52508486164) 安装管道超时已消失，快捷键在关闭记录时打开并预览，但原位置单次插入未通过。跨进程激活会异步恢复焦点，单看测试编辑框重新获得焦点不足以判定旧请求结束。改为在浮窗失焦前、原编辑框恢复后两次核对，隔离测试等到明确拒绝或写入结果后再改变选区。仅在受限夹具中输出阶段编号。

### 设计记录

用户已确认 e2d8a76 的 19 页蓝色视觉稿。已完成[42 页交互线稿与说明](design/windows-unified-blue/README.md)。第 2–14 页覆盖从其他输入法唤起、拼音搜索、预览、原位置插入、取消和异常处理。第 15–42 页覆盖同一窗口内的十个主页面、弹窗与反馈。

已逐页渲染核对，检查 42 条中文书签和文档内跳转，并按 14 处画面坐标核对关键路径。示例均为合成内容。设计阶段只改设计文档。交互已确认，原版本行为见 [Windows 使用说明](WINDOWS_NATIVE.md)。

## Windows 剪贴板 · 独立后台进程（2026-12-29）

已确认按 3d30114 的关窗漏记实测改造。顺序为独立监听和启动、安装升级与合成回归、Windows Actions、本机升级及关窗和输入法切换验证。沿用现有当前用户登录命令，独立于更新源设置，不新增另一个启动项。保留默认关闭、已授权开关、本机历史隔离和暂停规则。

源码已将实际监听移至独立的 --clipboard-history 进程，设置和输入工作进程不再内置监听器。沿用 --watch 及安装时启动逻辑，校验当前安装，禁用后退出，卸载时通知停止。加入 28e488b 和八个历史入口的固定摘要。已有受限 Windows 安装测试新增登录命令、重复启动、无编辑器和窗口时的合成复制、禁用退出检查。首次 [Windows Actions 52479690697](https://github.com/ForceMind/ZapIME/actions/runs/52479690697) 编译通过，系统验收脚本 150 秒后超时，等待管道结束时达到外层 3 分钟上限，未取得完整日志，未安装。改为文件保存进度，内层按新增登录测试预留至 165 秒，外层限制不变，新增独立进程 PASS 断言。第二轮 [52481163625](https://github.com/ForceMind/ZapIME/actions/runs/52481163625) 独立进程测试通过，在后续安装验收期间达到 165 秒超时，未完成升级和清理验收。按用户授权只调整 Windows 验收时限，外层 6 分钟、内层 330 秒；不改权限、清理和断言。

[Windows Actions 52482865557](https://github.com/ForceMind/ZapIME/actions/runs/52482865557) 通过全部步骤，分支 a4e1d19，PR #153 验收构建 e408dd2。真实登录启动命令在隔离用户内验证了无设置和输入宿主时复制入库、重复启动、不补录、关闭退出。旧入口、回退、卸载清理与三页 WinUI 通过，通用开发包 895 文件。该测试不含真实用户注销再登录。

本机 28e488b → e408dd2 安装成功。GitHub 归档与内包 SHA-256 均验证，安装后核验 893 项、快捷方式、登录命令与九个旧入口的当前路径和回退指针。升级期间资料库文件发生写入，整库摘要比对未通过；未覆盖资料。只读 SQLite quick_check 通过，升级前词条及历史仍在，账户材料、输入设置、开关均在，复核期间文件稳定。未查出写入具体原因，不能据此证明整库逐字节不变。

本机验收通过。保留原开启状态，在设置进程退出时确认独立进程已由升级拉起。通过正常停止信号及现有登录启动命令验证新 PID 与实际监听窗口归属，未注销系统。设置关闭期间首次复制及临时 RichEdit 进程内切换至微软拼音、切回闪电后的两次复制均入库，核对输入法身份、原配置恢复和独立进程 PID 未变。重开剪贴板页直接看到最新条目和匹配的全文，三条合成记录均逐条删除。账户首页已同步，实测前后词条和输入设置一致。最终开启且监听活动，专用进程 1 个，实测瞬时私有内存约 2.5 MiB、工作集约 14.4 MiB。关联[共享核心](https://github.com/ForceMind/ZapIME/actions/runs/52482865433)通过；未改动的独立 Android API 35 键盘和语音作业失败，未作为 Windows 验收证据。

## Windows 输入 · 数字小键盘与方向符号已安装（2026-12-24 UTC）

旧版将两种点键一并交给中文标点转换。新版区分 VK_DECIMAL，中文模式数字小键盘输出半角点，组字时先确认高亮候选。主键盘句号和小数规则保持不变。完整输入 `you` 保留前三个文字候选，默认第 4 项 👉、第 5 项 →，内置符号不进入个人学习。

本地 MSVC 四个翻译单元语法检查、安装器编译通过。6e0dc6f 对应 Windows Actions 51576868561，首轮原生及独立 RichEdit 小键盘、主键盘和两个符号的按键上屏通过，随后 Chrome 夹具未获焦点，整轮失败。[同提交第二轮](https://github.com/ForceMind/ZapIME/actions/runs/51576868561/job/159412652062) Windows 全部通过，包含原生候选映射、独立编辑器、Chrome 和 Edge 常规输入、旧入口、升级回退和打包。合成构建 8fca44f。

本机已从 83f7078 升级到开发版 8fca44f。387 项清单、TSF 注册、开始菜单、维护入口和七个旧目录的新版指针及回退位置通过核对。升级前后词库、输入设置、账户路由与加密登录材料一致，未重启用户应用，未操作真实同步或在本机注入按键。已加载旧 TSF 模块的应用须在重新加载接入层后才能区分两个点键。

升级基线（SHA256）为安装器 b740f8f59e38c59546b60c49c4daee10fa8b878dea6243ec8ac0fec3606e4d44，payload.txt f57e76d2bc9e1766531fb639abe6bb15aa326b2f939fce77d6c39be48bc45ac0。

## Windows 设置中心 · WinUI 3 三页与本机剪贴板通过 Windows Actions（2026-12-29 UTC）

依据 e04d74a 的 46 页线稿，构建和运行测试使用已有 Actions。本次依次落实本机历史与同步隔离、显式开启的会话监听、WinUI 3 单实例设置页（剪贴板、常规、账户与同步）以及打包和合成验收。现有 clip 记录受同步触发器管理，本机自动记录和仅本机手动保存使用独立表。随后按用户要求在 Windows 本机升级并验证。

本机历史表、独立监听器和 WinUI 3 宿主已接入。合成 Rust 词库测试初检通过 8 项。桌面界面复用现有作用域校验与设置控制器，在设置进程内加载自包含运行库。新增 8fca44f 升级校验，Actions 首轮 97b2820 报 Grid 附加属性类型错误，5585df0 缺 PRI 生成任务。改用 VS MSBuild 后，d677a5e 的 [Windows CI](https://github.com/ForceMind/ZapIME/actions/runs/52444038685) 通过编译、合成剪贴板 opt-in、不追溯、真实消息入库、避免回录及关闭检查，设置启动失败，未打包。后续排除了 SDK 组件激活、主题资源、合成器依赖 marshal.dll 和 MUI 语言文件缺失。[2023723 的 Windows 验收](https://github.com/ForceMind/ZapIME/actions/runs/52461065891) 中常规、剪贴板和账户实际布局均通过，但先执行页面测试导致 TSF 空目录检查拒绝。保留检查并将独立页面验收移至清理确认后。

[Windows Actions 52462593701](https://github.com/ForceMind/ZapIME/actions/runs/52462593701) 完整通过。源提交 7c07fc6，PR #153 合成构建 28e488b。覆盖三页 WinUI 实际加载与布局、单实例复用、旧入口唤醒、合成账户双站与范围选择、剪贴板新复制入库与关闭、不回录自身复制、手动保存与管理、Chrome / Edge 输入、安装升级、回退、卸载保留与显式清除。[共享核心检查](https://github.com/ForceMind/ZapIME/actions/runs/52462593743) 的 Windows、Linux、macOS 工作区格式、测试与 Clippy 均通过。

[下载 x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/52462593701/artifacts/18119639651)。895 个安装文件已逐项校验。解开外层 Actions 归档，内部安装 ZIP 的 SHA256 为 `ec0aee54883533f513155c0ef2839fcb39b2bbe518952eba4fae4f1d811ea992`。完整解压后运行 ZapIMESetup.exe，不能单独复制安装器。[三页操作](WINDOWS_NATIVE.md)。仅使用合成数据，未对 46 页逐项实机点按或截图比对，未验证个人设备登录与双端同步。未发布正式版。

本机升级（2026-12-28 本地时间）已从 8fca44f 更新到 28e488b。Actions 外层及内层 ZIP 校验通过。安装后回读 893 项清单、安装器、注册项、开始菜单、维护入口和 8 个旧版宿主指针与回退值通过。升级前后资料库、输入设置、账户路由及已有加密登录文件一致。

本机从开始菜单启动核对新版宿主路径和摘要，首次测试脚本将空标题传为字符串导致定位超时，修正窗口查询后复用已打开窗口。UI Automation 实测常规、账户与同步、剪贴板三页切换，WinUI 布局、导航选中与同一窗口一致，账户返回已登录首页且状态为 synced。搜索框与自动记录开关可见，点开后取消授权仍关闭，个人词条与输入设置复核一致。

本机剪贴板专项（2026-12-28 本地时间，28e488b，接 fb3f559）。获用户授权后，临时开启自动记录，监听启动且未补录旧内容。向系统剪贴板写入一条合成纯文本后，只读核对本机临时表仅新增该条。自动化等待关闭控件超时，由保护逻辑恢复关闭。随后确认窗口已最小化，恢复窗口并重新进入剪贴板页，点选列表项，预览全文逐字匹配。通过“更多操作 → 删除”单条确认，列表、预览与本机临时表均无测试记录。再次切换账户页和剪贴板页，账户为已同步，输入设置和词条复核一致，界面与持久开关均关闭，会话监听不活动。未证明最小化时列表即时刷新或通过本次界面点击关闭。

本机后台记录复测（28e488b）。按用户要求开启并保留自动记录。设置窗口最小化期间复制合成纯文本，恢复前确认监听活动且该条已为本机临时表最新记录。恢复后未点击或刷新，最新记录与全文预览直接匹配。正常关闭设置并确认进程退出后，开关仍为开启，当前会话监听不活动。第二条合成文本复制后超过 3.5 秒未入库。开始菜单重开默认进入常规页，进入剪贴板页后监听已恢复，但未补录关窗期间的内容。首次关窗前除设置外仅观察到旧版宿主。对照时打开临时空白编辑器，观察到另一个同路径新版宿主；未确认该编辑器焦点。正常退出设置后确认该宿主仍在、会话监听活动，第三条合成文本在无设置窗口时已入库且排序最新。重开进入剪贴板页，列表及全文预览直接匹配。两条实际写入的测试记录已在界面逐条删除，核对三条均不在本机历史。保留开关开启、监听活动、设置窗口打开。结束时未见额外新版宿主。该版依赖同一会话内至少一个支持监听的进程，不能承诺无宿主时继续记录。

### 设计确认记录（2026-12-24 UTC）

[常规](design/windows-fluent-general.png) · [账户与同步](design/windows-fluent-account.png) · [剪贴板](design/windows-fluent-clipboard.png)。三张概念图沿用闪电蓝，浅蓝表示选中，绿色表示连接成功，灰色表示未启用。拟采用 WinUI 3 / Fluent 和 MVVM，区分鼠标选中和键盘焦点。剪贴板示例展示用户主动开启本机历史后的分栏预览，云同步另行选择。现版只在手动保存时读取，未启用自动记录。图中资料均为合成示例，[46 页可点击交互线稿](design/windows-fluent-flow.pdf) 以 fe81712 为基线。第 2–16 页展示剪贴板，第 17–20 页展示常规，第 21–34 页展示账户与同步，第 35–46 页为操作分支和结果。目录、侧栏、示例按钮和右侧说明可跳转，属于分支演示，不读取真实资料。

拟定交互为首次同意后仅记录新复制的纯文本，输入法运行期间关闭设置仍可记录，查看旧条目不被新复制打断。停止不清空、不补录。临时记录保留 7 天，置顶不续期。收藏和云剪贴板分别确认，临时记录不自动上传。常规鼠标点击不显示虚线框，键盘焦点仍可见。账户保留首次选择、分类同步、设备重新验证与缺原密钥时恢复。

已渲染检查 46 页，核对 641 个链接的边界、目标、目录可达性与主要路径。未改产品代码、账户、安装或剪贴板。交互已确认，实施进度见上。

## Windows 账户与同步 · 蓝色账户页已安装验证

视觉方向已确认。[15 页交互线稿](design/windows-account-blue-flow.pdf) 覆盖连接与登录、注册、首次同步、范围和设备管理。页面使用合成数据，已渲染检查和核对跳页目标。首次选择仅在确认后提交，日常调整需核对影响，撤销其他设备需验证本人。交互已确认。计划依次实现账户页及回归、验证 Windows Actions、从 d8f40bd 保留登录升级和实测。不替用户开启同步或撤销设备。

已实现登录与注册表单、范围全选和计数、设备页返回、同步进度和设备撤销复核。本地 MSVC 语法、安装器编译和合成账户状态回归通过，另以离屏合成窗口验证 747×578 和 1010×705 两种尺寸的六个页面，以及全选、设备返回和清空。

7bf889f 对应 Windows Actions 51246880575，首轮在个人词库 manual_commit 失败，同提交第二轮完整通过（2026-12-23 UTC，合成构建 83f7078）。本机从 d8f40bd 更新至 83f7078，387 项清单、六个旧入口、词库及输入设置核对通过。144 DPI 下四项逐个选中与取消、按钮联动、全选、未开启同步时查看设备再返回保留选择、取消全选均通过。仅保留一个已登录窗口。未在真实账户上重新注册、提交同步或撤销设备。

升级基线（SHA256）：安装器 fffb56c41cf733d4d99b38e876fe288c04cf1f7fbe9ab39253650a1135df2f59，payload.txt c849f50d176f7baae5bd02f33693b990a93f123e7766f8aa25ab88ab5f74b7e2。

## Windows 首次同步勾选 · 基线 0d75ef6

合成 Win32 复现：父窗口刷新未重绘自绘按钮，显示滞后于待提交范围。修复四行并回归逐项开关、后台刷新及提交范围，Windows Actions 通过后保留登录升级本机，检查登录与勾选显示，不提交同步。已对点击行单独请求重绘，本机合成 8 次开关与状态刷新通过，安装器按 0d75ef6 已核验摘要升级。

a04153a 的 Windows Actions 51236352589 首轮旧会话启动失败，第二轮完整通过（2026-12-23 UTC，PR 合成构建 d8f40bd）。本机已从 0d75ef6 升级，387 项清单及五个旧入口核验通过，词库、输入设置未变。首次单像素采样未通过，改为检查完整勾选区域，144 DPI 下四行逐一勾选、取消，蓝色采样点均为 0→133→0，开启按钮同步启用、禁用。后台刷新后仍为单个已登录窗口，四项均未选，未提交同步。未测试实际上传。

后续升级基线（SHA256）：安装器 03e4f7f68d65d304f1d5883e894a0b1ea234c412830becf21a2f726993033777，payload.txt 6078c9911ef7ad4674025680f5d12fa070699ff8025991b30ea4fc3265961e11。

## Windows 设置中心单实例 · 基线 8e6ee92

已确认现有设置、词库和剪贴板每次新建窗口。已在当前版本路由后统一启动。按登录会话与映像选举唯一窗口，验证发起方并复用私有映射传递查询、来源只读句柄。忙时保留最后一次请求，弹窗和未完成的输入优先。已增加 8e6ee92 严格升级校验和复用回归。依次验证同窗切页、并发、最小化恢复、升级回退，Windows Actions 通过后更新本机实测。旧版进程没有接收协议，不强制关闭。

05fda46 的 Windows Actions 51126329987 在账户就绪检查超时，未安装。修正冷启动重复导航与后台状态读取期间重排后就绪标记缺失，补充无正文的入口诊断，重新验收。

00f4c06 的 Windows Actions 51128353771 前两次分别在临时编辑器接入和旧会话启动时失败，第三次完整通过（2026-12-22 UTC，PR 合成构建 0d75ef6），覆盖同窗切页、最小化、并发启动、账户响应及升级回退。本机从 8e6ee92 更新到开发版 0d75ef6，核对 387 项、个人库与输入设置未改变。开始菜单和 3d23ff0、0449a64、365f558、8e6ee92、0d75ef6 的词库与剪贴板入口复用同一 PID/HWND，最小化恢复通过。服务器检测到登录页，未提交凭据。已正常退出两个 8e6ee92 旧窗口。另有早于升级启动的 365f558 窗口，不属于本轮新版实例，未强制退出。

后续升级基线（SHA256）：安装器 d551ab8a49e1c894a0ac33df43d638aabd624618652e8487ed64ef8dd0bbc6b1，payload.txt 02b43f8a2e4e52b9098da53a86951f57a7235cefde62ad80cd567efbf6a397d0。

## 2026-12-22 Windows 设置中心 · 8e6ee92

冰蓝视觉方向已确认。已核对账户、设置、资料入口与已有规则。[交互线稿](design/windows-settings-flow.pdf) 25 页已渲染，394 个内部链接目标有效。02–11 账户与同步，12–18 设置，19–25 个人资料及快捷浮窗。交互已确认。实施顺序为统一导航与账户、设置与资料管理、原生回归与 Windows Actions、核对产物后升级 365f558 并实测。保留用户资料、旧入口和协议 4。已实现冰蓝侧栏与账户表单、分组设置、资料列表和浮窗改版。已加入 365f558 严格迁移和原生紧凑布局、导航回归，[Windows Actions 51097005465](https://github.com/ForceMind/ZapIME/actions/runs/51097005465) 已通过，源提交 b155c40，合并构建 8e6ee92，389 个文件。

本机从 365f558 升级到开发版 8e6ee92。安装器 SHA-256 为 6b6b3d1e63b9f769f1060f60c446268e876abfee9dcebddc2cb97855034e8379，payload.txt 为 9347deb6c6af92efd38aa3010e3c6b450a4d5b70f808d1472f69a59ac64ed5d2。安装目录回读 387 项、注册与维护项、开始菜单路径及图标、词库和设置文件前后摘要检查通过。3d23ff0、0449a64、365f558 入口指针均已交接并保留回退项。实测前两套旧目录重新激活的词库、剪贴板及开始菜单启动了当前管理窗口。逐页验证十个导航入口、收藏夹、版本管理、本机账户服务响应及两种窗口尺寸的服务器地址和检测按钮位置。未用个人凭据测试真实登录、同步或破坏性操作，已打开的旧窗口不会自动替换。

同提交 Windows 和 Linux 共享检查通过，[共享工作流](https://github.com/ForceMind/ZapIME/actions/runs/51097005452) 的两项 macOS 作业因 GitHub 托管运行器容量不足未获得执行，不能算作通过。

## 2026-12-21 Windows 管理入口（基线 22dc66e）

1. 已核实旧会话按激活时的服务路径打开窗口。已实现管理启动时核对当前注册版本和服务摘要，保持原入口、搜索内容和输入会话身份。首轮迁移已有旧会话需切换一次输入法，不强关窗口。
2. 已实现安装时交接自有快捷方式，为已验证的 S7 旧目录安装兼容服务，失败撤回。保持接入协议 4 和用户资料。
3. 本地已通过 MSVC 语法和安装器、验收程序编译，隔离副本实测服务复制、旧服务回退指针和取消还原通过。已核实两套旧安装目录和原始清单。本机 Git 写入审批超时，改由 GitHub 连接器将 8 个代码文件提交至 [草稿 PR #153](https://github.com/ForceMind/ZapIME/pull/153) 的 48b43d8。本工作树仍在基线，保留本地差异。首次 [Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/51002699229) 在 manager probe 的 upgrade handoff 失败。已单独复现 .NET 重定向输入的 UTF-8 BOM 导致 check 匹配失败，修正后本地通过。已回读 [996d195](https://github.com/ForceMind/ZapIME/commit/996d1958ffdd0b874b9b0f8b24dcf639de15554d) 测试文件与本地一致。[Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/51027297676)已通过（2026-12-22，PR 合并构建 365f558）。旧会话打开新版词库、剪贴板、设置和账户管道通过，安装包 389 文件，SHA-256 6bea3a8e55d1fdac0fa122ad191e1500ee4dc62768b7757dcd67fb5fcfc969fb。用户本机执行升级脚本通过，注册回读 365f558。安装清单 387 项、词库及设置保持、两套回退指针、3d23ff0 词库入口、0449a64 剪贴板入口、开始菜单设置窗口大小图标及本地账户服务响应均通过。未验证真实登录同步或迁移前已打开的窗口。账户页显示与导航高亮不一致，地址框边界不清，连接操作分散。蓝色侧栏、键帽插画及紧凑连接表单效果图待确认，未修改软件。

## 2026-12-21 Windows 注册体验与图标（基线 8a6ce6c，设计 d7e2e59）

沿用候选行与数字选择逻辑，加入原生注册登录界面、即时反馈、首次同步选择和统一图标。安装程序验证已知 S7 开发版及已验证的热更新组合，保留原版和本机资料。新增开始菜单设置入口，系统切换器图标仍受系统权限约束。已通过离屏合成窗口的密码长度、邮箱、显隐与离焦、登录及授权选项检查。

2026-12-21 验收：4640f1f 的安装测试未通过中文快捷方式回读，7817bf4 改用 IShellLinkW 后 [Windows Actions 50978235660](https://github.com/ForceMind/ZapIME/actions/runs/50978235660) 通过，包括候选行数字与翻页、浏览器 Shift、账号双站、安装回滚和图标。PR #152 的构建标识 0449a64 已安装，外层摘要和安装后 387 项清单通过。开始菜单、大小图标、维护入口、系统图标指向及新进程实际加载均已核对。原库和本机设置前后比对一致，保留旧目录。未重启已有应用，不保证它们已换入新 DLL。仅开发版，未使用真实账号。

**2026-12-21 · Windows 候选和 Shift** 基线 `076c4be`。已确认展开后只给高亮所在行编号，数字键选择该行，空格选高亮项。仅修改产品的候选服务，沿用协议 4 和原有 Shift 处理。首轮 `ff0d02a` 两款浏览器均通过，独立编辑器超过 45 秒。连续拼音中间键改为 30 ms，保留原超时、焦点与正文断言。[Windows Actions `cd16967`](https://github.com/ForceMind/ZapIME/actions/runs/50971213357) 变宽换行、RichEdit 行号与选词、Chrome/Edge 左右 Shift、按住 Shift 大写、服务切换与回退通过。本机隔离 RichEdit 在同一窗口、同一进程和同一 `3d23ff0` 接入 DLL 下，发布后继续使用旧服务，切到微软拼音再切回后从 `f628b0bc1eb9` 切换至 `7bf6bac71135`。已分别验证左右 Shift、三行编号移动、第三行按 2 后实际正文与所示词一致、原输入源恢复。全量下载中断，按归档目录只取正式测试路径实际运行的主服务，逐字节计算 SHA-256 并比对成功作业的 `service_sha256`，保留原服务。开发构建未签名。Codex 首次未观测到提示，切回后用户确认左 Shift 提示及英文直输恢复，未定位先前失效的原因。

**2026-12-18 · S7** 从 `1e19926` 接入动态原生账号。配套服务 `8c0b272`。通用安装包无预配域名，从设置进入账号与同步。C# 合成同 UUID 双站、MSVC 语法检查和账户视图、Rust 8 项 Windows 与恢复测试通过。额外用隔离测试进程固定临时证书，实际 AccountWorker 经 HTTPS 连接两套 Go 服务和独立 PostgreSQL schema，验证只登录不登记、按类同步、同名账号切换不串传和切回。首测临时路径过长时第二库报 storage，缩短测试目录后通过。未安装到个人电脑。动态登录使用内置账号，固定 OIDC 保留。`3e43a3a` 原生排序测试的模拟结果缺少资料区标记，已补齐并单独验证缺失标记时拒绝载入，`f321d2a` 原生排序和 Chrome、Edge 连续输入验收通过。跨进程地址编辑测试失败，改用与字号等输入框相同的 WM_SETTEXT 并用 WM_GETTEXT 跨进程核对完整合成地址，保留检测和禁用登录两项断言。`cd9f490` 地址读回及按钮状态通过，旧测试仍点击已隐藏的 411，改为离开并重新进入账号页核对状态。`6c3dff1` 账号页与资料写入通过，Chrome 连续两次未取得焦点，改为只激活本轮已就绪的测试窗口，记录无正文的窗口状态。[`d6189f7` Actions](https://github.com/ForceMind/ZapIME/actions/runs/50352079889) 原生设置、双站同 UUID、取消、错误登录、切回、Chrome 和 Edge 连续输入、RichEdit 和清理均通过。已授权单独打包通用开发版，按 payload.txt 重验并排除预配域名和测试程序。

**2026-12-18 · 内置账号 S3/S4** 从 `654368b` 接续，服务端配套分支 builtin-accounts。Windows 6 项 Rust 测试和 C# AccountTests 通过。本地两份隔离资料使用临时证书固定的 HTTPS Go 测试服务和 PostgreSQL 17.12。替换测试进程浏览器启动为合成登录请求，真实执行回环回跳、PKCE、仅登录不登记设备、自动登记、取回托管密钥、DPAPI 重启与按类传输。三项资料一致，排除学习词和临时剪贴板。`5e509a2` 原生 TSF 验收通过，旧服务 Go 1.27.3 漏洞检查失败。同步至 Go 1.27.5 并增加可选显示名和回跳 issuer 核对，C# 回归及 HTTPS 重启后显示名核对通过。未操作用户输入法。系统浏览器和部署环境另验。

<a id="w8-results"></a>

## 2026-12-18 · Windows W8

[`7ab61f2` Windows 集成复测](https://github.com/ForceMind/ZapIME/actions/runs/50271963812/job/155056331393) 通过。Chrome、Edge 各连续观察到第 6 至 10 代候选、零隐藏、一次提交和退出。RichEdit、四模型升级、篡改拒绝、回退、账户与短语、隔离资料、语言和注册恢复均通过。[三平台共享核心](https://github.com/ForceMind/ZapIME/actions/runs/50271963763) 通过。[Windows 开发包](https://github.com/ForceMind/ZapIME/actions/runs/50271963812/artifacts/17215562501) 未配置正式登录，未安装。本机仍为 `93e5702`。

此 Windows 分支[自带的旧服务](https://github.com/ForceMind/ZapIME/actions/runs/50271963758/job/155056331325) 仍未通过 Go 漏洞检查。独立服务 #140 检出 VoiceKey 失败，两条证据分开。下一步须获准调整服务工作流的子模块检出和 Go 补丁版本，保留安全、竞态、对象存储和安装检查。未部署。

[`b55d85c` 复测](https://github.com/ForceMind/ZapIME/actions/runs/50270583113/job/155051637594) 已确认注册和语言恢复。Chrome 文本框获得焦点但四次切换均未观察到激活，首键前失败。测试在切换之间核实浏览器 UI 线程响应，等待实际激活和前台焦点，输出语言 ID，保留最多四次切换及所有输入和清理断言。未确定该次未激活的根因。

[`4f53b26` Windows 首次集成验收](https://github.com/ForceMind/ZapIME/actions/runs/50269026630/job/155046324706) 失败。归档 profile-probe.log 显示 W8 账户页面、短语、Chrome 和 Edge 各五代候选（隐藏均为 0）、TSF 注销及 W7 升级、回退、卸载通过。120 秒总时限前没有语言恢复回读，不能判为通过。合并套件的外层等待改为 150 秒，保留 3 分钟作业步骤限制、所有单项时限、实际语言列表比对和失败退出。

`4f53b26` 的 Windows 数据程序与服务 `9fb0b04` 本地互通通过。临时 Go overlay 的 TestWindowsWorkerInterop 使用两个独立 SQLite 资料库、同一合成账户的两份设备凭据、服务实际 HTTP 处理器（httptest）、隔离 PostgreSQL 17.12 和内存对象替身。首端分别暂存个人词、短语、收藏并重放同一密文，核对相同回执、确认后回拉和无剩余上传。另一端先只取短语，验证词库与收藏未写入，再取收藏和个人词，解密内容一致，不含自动学习和临时剪贴板。首次探针将无上传的 wire 误判为空字符串，按协议改为核对字段存在且为 null 后通过。测试库进程已停止。未覆盖真实 HTTPS、OIDC、S3、C# 网络调度或实体双机。

在 `e30189f` 上集成浏览器修复 `3137032`。使用未定义 W7_TEST 的 C# 安装器执行只读预检，实际注册指向 `93e5702`，VerifyPreviousW7 对该版清单、安装器、DLL、current.txt、服务及维护入口校验通过。未运行本机安装、登录或同步。Actions 中升级和回退使用新构建的隔离替身，不能替代真实旧包的预检。

`f2f6f86` 的 [Windows 完整复测](https://github.com/ForceMind/ZapIME/actions/runs/50236966824/job/154940164233) 通过。RichEdit 上下文排序、候选与上屏、清空临时记录保留收藏、账户与短语、四模型升级和清理均通过。[三个平台共享核心](https://github.com/ForceMind/ZapIME/actions/runs/50236966849) 通过。[x64 开发包](https://github.com/ForceMind/ZapIME/actions/runs/50236966824/artifacts/17199783089) 未配置正式服务，登录按钮禁用。联网身份与服务器响应仍使用合成夹具，未部署、未改装本机。

仅改文档的 `f594bc3` [首次复测及重跑](https://github.com/ForceMind/ZapIME/actions/runs/50235012116) 分别在编辑器候选窗和清空临时记录后失败。后者数据库为临时 0、收藏 1，原管理窗口已失效。隔离桌面合成操作未复现。将确认动作排到按钮消息返回后，避免在点击栈里销毁控件，并在超时时读取原进程退出码。尚未确认两次失败的根因。

`5dd0f93` 的 [Windows 原生验收](https://github.com/ForceMind/ZapIME/actions/runs/50234048852/job/154930659789) 通过。覆盖临时用户的安装、切换、回退、四模型、整句上屏、剪贴板清空保留收藏、未配置账户页、短语保存查询及合成账户流程。上一次清空超时未复现，未确认根因。[Windows、Linux、macOS 共享核心](https://github.com/ForceMind/ZapIME/actions/runs/50234048919) 均通过。[开发包](https://github.com/ForceMind/ZapIME/actions/runs/50234048852/artifacts/17199640207) 不包含正式服务配置。

服务端独立分支的 [Actions](https://github.com/ForceMind/ZapIME/actions/runs/50229431519) 未能检出 VoiceKey 子模块。Windows 分支自带的旧服务在 [Go 漏洞检查](https://github.com/ForceMind/ZapIME/actions/runs/50234048868/job/154930660062) 失败，不能用于验收 #140。两处均保留门禁。服务端尚未完成竞态、真实 S3 兼容存储和安装升级联验。

从四模型分支 `4500874` 继续。[交互与进度](DEVELOPMENT_PLAN.md#windows-w8) · [配置和验收](WINDOWS_NATIVE.md#w8)。服务端草稿 [#140](https://github.com/ForceMind/ZapIME/pull/140) 的 `efac788` 已推送，尚未部署。未替换本机输入法。

已验证 Windows 程序的 C# 严格编译、CNG 签名、合成账户取消回跳、DPAPI、实际 SQLite 分类与离线重启、撤销回读和退出。Rust 全工作区测试通过，四模型资源专项在默认命令下为 ignored。五项 Windows 数据专项与二进制恢复包核对通过，覆盖冻结重试、冲突两份及补码、删除、学习与临时记录排除、整页认证回滚。已通过格式与严格 Clippy 检查。原生管理页与探针已通过 MSVC 语法检查和状态机合成验收。正式 OIDC、浏览器、双机未验。

[Windows 草稿 #141](https://github.com/ForceMind/ZapIME/pull/141) `e23b62f` 初版已回读。已合入输入分支 `d4aa62c` 的首屏和整句排序及 `c173234` 的单字学习与简拼。保留本机安装。

[34279f0 的 Windows 验收](https://github.com/ForceMind/ZapIME/actions/runs/50232851673) 已通过原生编译、许可证收集、UTF-8 管道及临时库账户测试，随后在旧剪贴板清空用例超时。独立临时桌面实测清空后 0 条临时、1 条收藏，原生短语新增和回读通过。保留原验收条件，补充失败时的非正文状态。

## Windows 浏览器候选窗 · 2026-12-18

本机已由 `2db710c` 升级至未签名开发版 `93e5702`，安装器返回 0。安装前后核对 321 项文件、注册路径、登录更新入口和卸载入口通过，保留旧版。[安装摘要与浏览器验证](WINDOWS_NATIVE.md#browser-93e5702)。

本机 Chrome 158 和 Edge 159 的独立测试进程均实际加载 `93e5702` 和主服务。逐键输入 `nihao`，Chrome 候选代次 6–10，Edge 3–7，每次均可见且是同一窗口，隐藏事件均为零。按 1 后网页分别只完成一次组字并实际写入“你好”，通过测试的两个进程已退出，测试程序已恢复输入源。Edge 首次启动时进程交接导致窗口探测失败，重新按独立目录和页面标识核实归属后通过。日常浏览器的旧进程保留，需正常退出重开才加载新版。

[`2032eab` 双浏览器原生验收](https://github.com/ForceMind/ZapIME/actions/runs/50256992871/job/155005960420) 和 [`747fb32` 复测](https://github.com/ForceMind/ZapIME/actions/runs/50257967369/job/155012479156) 通过。隔离 Chrome、Edge 分别在本地 textarea 输入 `nihao`，两次均观察到同一候选窗口从第 6 代更新到第 10 代，中间隐藏事件为零。按 1 后窗口收起，DOM 各报告一次组字开始、一次结束，实际值为“你好”。浏览器退出、资料隔离、粘贴预测、隐私、四模型及系统配置恢复通过。测试检查窗口连续性，未逐帧测量屏幕亮度。相较本地开发包 `93e5702` 只改测试和文档。

[`4dac479` Chrome 实测](https://github.com/ForceMind/ZapIME/actions/runs/50255861425/job/155002114994) 通过。先点击本地测试页，使用 DOM 事件监听器读组字，`nihao` 对应同一窗口的 6–10 代候选，隐藏 0 次，按 1 后组字仅结束一次，文本框实际为“你好”，浏览器退出及测试注册清理通过。此前 `f2981fb` 一次未获焦，另一次窗口连续但页面未报告组字。Edge 沿用相同断言。隔离结果不代表已替换用户已有浏览器进程。

1. 已核对安装基线 `2db710c` 和两份升级校验值。现有 Chrome 加载 `85ccd0e`，Edge 加载 `39db304`。后者会在每次编辑前主动隐藏候选窗。两个旧单体版本都需要宿主完全退出后重新加载。
2. 已实现组字起点回查和限时定位，保留四模型。原生合成测试通过，覆盖缺失布局、过期、失焦后清理、换框、窗口移动和裁剪，离线引擎、个人排序及 COM 生命周期通过。升级只增加已核验的 `2db710c`，保留旧版完整性检查。
3. [修复分支 #142](https://github.com/ForceMind/ZapIME/pull/142) 的 `2db9222` 三平台共享核心和原生合成定位通过，首次 Windows 系统输入夹具 120 秒超时，原日志拼接混用文本和字节。已修复超时日志保存，未放宽验收。原生 Actions 使用窗口事件跟踪首字母至整段拼音，要求连续同一窗口且隐藏次数为零。另需在真实浏览器核对新进程加载的接入层和按键表现。旧进程未操作，合成布局测试不代表已验证具体网页。
4. [`93e5702` Windows 复测](https://github.com/ForceMind/ZapIME/actions/runs/50251448493/job/154987545010) 通过。同一 RichEdit 实例从第一键到全拼共五次更新，未记录隐藏事件，实际选词和退出清理通过。一次性 Windows 环境中的 [Chrome 首测](https://github.com/ForceMind/ZapIME/actions/runs/50252988854/job/154992642897) 在首字母后未找到候选窗，进程已退出。接续核对输入框实际焦点、浏览器 UI 线程的 TSF 状态、每一键候选代次和网页提交。

## 2026-12-18 · Windows 粘贴后的单字快打

1. `a32b63c` 本机隔离 RichEdit 用内存合成数据对象调用原生 Paste。确认 TSF 报告正文变更且变更终点为光标。粘贴后等待 100 ms 仍误选，学习其他首项后 90、33、20 ms 也均误选。正常前词选词命中。未使用系统剪贴板，已恢复原输入源。
2. 已接入当前编辑器的 TSF 正文变更和快捷粘贴确认，复用前文校验和预测，无需读取系统剪贴板。已通过本地 Windows 编译与原生回归，系统隔离用例新增真实 Paste、资料版本不变和同批上屏断言。
3. 06:40 UTC 本机从 `a32b63c` 升级至 `2db710c` 并核实真实加载。RichEdit 原生粘贴、首字母及空格同批、换框、清空前文、私密输入、禁用学习、正常选词和 396 键连续输入通过。响应 P95 较上版高 0.39–0.60 ms，详见[本机记录](WINDOWS_NATIVE.md#local-ranking)。已恢复原输入源。
4. 同提交[独立 Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/50241514476/job/154954989302) 通过，含隔离系统输入、粘贴不增加资料版本及首字母同批空格上屏检查。未合并或发布。

## 2026-12-18 · Windows 单字快打

1. 已核对 `c173234`。单字在显示候选后才评分，同批空格先于模型完成。离线对照发现只用末词会丢失影响判断的前文。
2. 已沿用本机评分线程，确认上屏后计算下一字，前文、编辑器、设置版本和候选均匹配才用于首屏。工作区测试、格式、Clippy、固定模型专项和原生首屏、失效及索引映射测试通过。
3. 旧版首次隔离 RichEdit 失焦停测，恢复后重测。在默认顺序及另一单字升至首选时均复现同批空格误选。每秒 25、50 键各 198 键，响应 P95 为 10.75、7.80 ms。
4. 06:19 UTC 本机从 `c173234` 升级至 `a32b63c`，独立 RichEdit 核对加载版本及前词上屏后同批首字母与空格的正文。默认和已学习顺序下均通过，396 键无漏键，原输入源已恢复。直接预填前文未触发预判，见[记录与限制](WINDOWS_NATIVE.md#local-ranking)。
5. 同提交[独立 Windows Actions](https://github.com/ForceMind/ZapIME/actions/runs/50238494780/job/154945133780) 构建、原生测试和临时系统注册与激活通过。分支仍独立，未合并或发布。

## 2026-12-18 · Windows 单次全拼组句

1. `f01ee78` 的上一轮验证为先提交前文再组词。本次改用全程不分段的合成输入，已复现引擎只有一条完整组句、其余是部分候选。此前验收不能代表整句连打。
2. `d4aa62c` 已接入引擎的同读音整句备选，保留相同前缀和双字尾词的原始候选索引。首屏直接使用本次组句的前缀，后台模型仍受学习和隐私条件约束。Rust 工作区测试（默认忽略一项）、格式、Clippy 及 Windows 原生引擎测试通过。已核对安装包 323 个文件。
3. 本机 `f01ee78` 独立 RichEdit 已复现，末字母与空格同批、间隔约 33 ms 和等待 482 ms 三次均错，分段输入正常。原输入源已恢复。隔离 CI [首轮](https://github.com/ForceMind/ZapIME/actions/runs/50231318761/job/154921788730) 个人库编辑器服务启动失败，同提交[复测](https://github.com/ForceMind/ZapIME/actions/runs/50231318761/job/154924006639)通过，未确认首次失败的根因。
4. `c173234` 完成单字直接学习、全拼向首字母的较小加分和有前文时的本地模型重排。旧逻辑合成库模拟八次单字选择仍为零。工作区测试、格式、Clippy、四份固定模型专项通过。隔离 CI 编辑器服务首次启动失败，同提交复测通过，原因未定。
5. 05:49 UTC 已从 `f01ee78` 升级至 `c173234`。本机隔离 RichEdit 核实加载新版，整句三种空格时机、分段、单字调频、前文覆盖习惯及连续 396 键均通过，已恢复原输入源。见[安装与实测记录](WINDOWS_NATIVE.md#local-ranking)。

## 2026-12-18 · Windows 快打首选

1. 已复现 `173aa3a` 的首屏竞态。独立 RichEdit 中，约 8 ms 先显示词库原序，39 ms 才完成重排，33 ms 按空格会选中旧首项。原版 40 / 20 ms 间隔各 198 键，编辑框响应 P95 为 9.07 / 7.84 ms，无漏键。
2. `f01ee78` 已实现[首屏搭配索引](WINDOWS_NATIVE.md#local-ranking)，沿用原隐私、个人优先和后台模型门禁。本地 Release 原生选择映射、恢复原序和引擎测试通过。独立 [Windows CI](https://github.com/ForceMind/ZapIME/actions/runs/50227878290) 通过。
3. 05:01 UTC 已从 `173aa3a` 升级至 `f01ee78`，回读 321 项清单、安装器、清单文件、注册和维护入口通过，旧目录保留。本机独立 RichEdit 实际使用新版 DLL 和服务。末字母与空格同批发送、间隔约 33 ms 及等待稳定均上屏「限流」。每秒 25 / 50 键各 198 键均无遗漏，已恢复原输入源。高速档 P95 较对照高 0.67 ms，[实测口径和交接](WINDOWS_NATIVE.md#local-ranking)。

## 2026-12-18 · Windows 四模型体验包

1. 已与 W7 会话核对。已安装基线为 `b6f685c`，独立候选分支 `a1c814e` 的 [Windows CI](https://github.com/ForceMind/ZapIME/actions/runs/50219362568) 已验证真实 RichEdit 的同音首选、空格和数字选词、学习、安装及回退。
2. `173aa3a` 已通过 [Windows 独立构建和隔离验收](https://github.com/ForceMind/ZapIME/actions/runs/50221362285/job/154889463922)。隔离测试以本次有效包模拟旧目录，覆盖清单篡改拒绝、写完入口后取消回退、重试及保留合成资料。体验包使用同一提交本地构建，离线原生测试、安装器内嵌清单、双服务、四模型锁定摘要和许可文件核验通过。[包与安装证据](WINDOWS_NATIVE.md#四模型体验包升级)。
3. 2026-12-17 20:11 UTC−08:00 已按授权从 `b6f685c` 升级至 `173aa3a`。当前用户注册、维护入口及 321 项安装清单逐项回读通过，旧版 DLL 保留。已交接 W7 会话。未切换本机输入源、读取个人词库或关闭旧进程，未做本机真人输入验收，未签名或发布。

## 2026-12-18 · Windows 本地同音词排序

独立分支 `windows-context-ranking`，基线 `f4af737`。计划与进度如下。

1. 已核对固定上游、原候选及隐私路径，建立独立副本。仅使用合成输入，不安装或操作 W7。
2. 已校验二元、三元、键盘与桌面模型的来源、大小、SHA-256 及随包声明。保留原拼音解码路径的本地 Release 对照。
3. 已接入同框有限前文、后台排序和已确认选词调频。只改变候选显示顺序，选择映射保留原始索引。
4. 离线验证完成。Rust 1.97.1 工作区 88 项通过，另行运行真实权重专项通过，fmt 和 Clippy 通过。Windows Release DLL、两份服务、原生 COM 与合成引擎回归通过，包含过期结果、映射、学习及撤销检查。[完整对照及接手入口](WINDOWS_NATIVE.md#local-ranking)。后续集成需带齐接入 DLL、服务及四份资源，尚未安装、切换输入源或做系统编辑器验收。

[独立 PR #139 首轮](https://github.com/ForceMind/ZapIME/actions/runs/50218562898) 的 `ab86051` 已通过三平台共享核心、Windows 模型与合成输入部分。W7 安装夹具因旧配置判定失败。独立分支随后引入已提交的上游 `b6f685c`，并给隔离 RichEdit 补充同音词两种语境、首选、正文和确认学习检查。保留原失败，后续结果以 PR 当前检查为准。

## 原 Windows 开发记录


2026-12-17 19:47 UTC−08:00 · Windows #40 [W7 安装与自动更新](DEVELOPMENT_PLAN.md#windows-w7)未签名开发版 `b6f685c` 已通过 [Windows Actions 50218708894](https://github.com/ForceMind/ZapIME/actions/runs/50218708894/job/154880730134)。已核对同提交归档、两份服务及安装文件，在当前用户下迁移并保留原版 `b4d8aea`。独立 RichEdit 已验证新服务上屏、更新与版本管理以及原输入源恢复。首次设置回读失败在完整复测未复现。正式更新源及公钥按用户决定留空，未发布。若后续启用正式源，需用实际签名包和可信 HTTPS 另外验收。W8 账户同步只排期。[使用与证据](WINDOWS_NATIVE.md)。

2026-12-17 · Windows #40 `699a72c` 已将解码器和候选窗迁至独立本地服务。[Actions 50019304361](https://github.com/ForceMind/ZapIME/actions/runs/50019304361) 验证同一编辑器双版本切换和无效版本回退后，已更新本机。旧记事本首次迁移时正常退出一次，之后 144 DPI 记事本保持同一进程和输入框，安装新版服务、切换输入法并再次选词上屏通过。适用于协议和资源兼容的服务更新。[更新命令、实测与限制](WINDOWS_NATIVE.md)

2026-12-16 · Windows #40 `85ccd0e` 已实现[展开候选](design/windows-candidates-expanded.png)，下箭头展开最多三行，上箭头收起，PgUp / PgDn 翻页。Actions 49992348116 通过后已更新本机。144 DPI 记事本 11 次候选变化、98 次采样均未发现隐藏或首选蓝底消失，鼠标展开收起、键盘翻页与点击上屏通过。本机深色及跨屏未测。[开发包、验证与交接](WINDOWS_NATIVE.md)

2026-12-16 · Windows #40 在 GitHub 托管的 Windows Server 2025 x64 上通过系统输入验收。首次通过 `6067b42`，原工作流复验 `33887cb` 读回微软拼音切换至 ZapIME，独立 RichEdit 中 nihao → 1 → 你好，失焦仍保留。临时注册已清理，原用户语言列表已恢复。尚无个人电脑或正式安装包验收。[过程及证据](WINDOWS_NATIVE.md)

2026-12-16 · Windows #40 Actions 复验 `2e69aad` 已安装中文 Basic。父进程注册成功，独立进程语言切换、配置查询失败，清理通过，未测试上屏。[结果及证据](WINDOWS_NATIVE.md)

2026-12-16 · Windows #40 在 `90d28e3` 构建通过，临时简体中文 Basic 安装超时，注册步骤跳过，系统上屏待验。[结果及证据](WINDOWS_NATIVE.md)

更新时间：2026-10-24T00:21:39.814Z；第 45 次记录汇报；距第 44 次记录以 GitHub 提交时间为准。次数按仓库状态记录累计。

本轮最新验收：PR #39 的实际运行代码 2931198d81cdc60f7e3ee12956b6d576b78ba692 已完成五条工作流；Android API28/35/36 各两轮输入/真实退出及独立离线语音全部通过。最终补证据提交只改文档/日志；合并 SHA 以 GitHub PR 为准。此前主分支为 4f407fe5321bfbd312c4db65bfe021c81d84aced。Windows 系统注册 #40/#41 仍失败或待新诊断，不与 Windows DLL 基线通过混同。

## 仓库与提交

- 按用户 2026-10-22 明确指令保持 Public。签名凭据、设备令牌、恢复材料和真实输入不进入源码。
- 本次持续开发开始实时 main：fe650338497f38d30eeeb9b80abdf8a984a381ad（PR #26）。PR #28 已合并 cb889f96b1739658680fce5790f14eb2d5f990d5；PR #29 已合并 de14255eeeab1bbba3805544336afafe6646d62b。PR #30 最新实际验证代码 2a4616500ea92a3a59e6463283c6ade468bd7d38；末尾合入 main 只保留既有代码并补文档/证据，最终合并 SHA 以 GitHub 为准。
- PR #5 Apple 原生宿主已合并：d3ff4aed5235495c79241894bd45099403b8116f；验证 head 7a272ce0c8abd3ecb188edf33c2ac15402dbeee5。
- PR #6 Windows TSF 已合并：88710d57695c51044865e313068de29165d1666f；验证 head 1f884661622041f4c70c112781a28c20c8025f55。
- PR #7 独立密文服务已合并：55efec2610b5a38bf8638ccb1a7f85d44050e8bf；验证 head 47822be7bc0c6554b8ceff002fb71a42c7950c05。
- PR #11 持久上传准备层已合并：eb8d2ed6f941fe3a337d59ac8b2dc80339a5c3b1；验证 head ec1d39219c5980fd8965da7760bec7824c06fffc。
- PR #9 原生焦点/通知修复已合并：936dd889f47d0a3db41d358a77fd675a37711c3b；验证 head 8d43f6f398981324cb5fbb41fbec8852826519bb，全部相关检查通过，包括 3 项实际执行的 iOS 模拟器测试。
- PR #12 macOS 系统输入实验：head 616ef358b95edf2d1dc9e7a1eeba94fc3ae9bfbf，仍为草稿。三轮均编译通过，但输入源选择返回 -50；第三轮 39665778845 已确认父/子启用、IMK 启动及最新 enabled list，30 次仍失败，未进入输入断言，原因未解决。
- PR #13 部署目标修正已合并：c6aea091e15d752ae52b6505d0adeb489f95359a；head 8fb16a837e46a0cb7eef664df1d084b9182c7a5f 的 ARM IMK 构建步骤、三系统 Rust、Windows 和服务已通过，同脚本 Intel 构建也通过。仅按改动相关门禁合并；通用工作流的 Android 回归失败，Apple 作业随后完整完成并通过（含 3 项模拟器测试），仍不宣称整条工作流全绿。
- PR #14 Android 候选验收定位及独立门禁已合并：5fe02fd0ee772a00eede870293d42ef8793e1fb5；head 48ef95e43d045fa4a6288ce5e6c6fc272bf9e4ea。专用 CI 39669035178 两轮完整输入通过；39669035212 三系统 Rust、39669035039 Windows 和 39669035363 服务通过，额外 Apple 原生作业仍在运行，不宣称整条通用工作流全绿。未修改产品输入逻辑，不把测试定位修正当成物理触摸稳定性修复。
- PR #17 Android 原生视觉重设计已合并：aa35ea62301ce1a3fb1631df7e99eb39e60d1ed9；head abaf1167c8ad195dd8f8d0b5b88ad70f01105fd1。四排键位、数字/符号面板、候选/工具区、设置与个人资料卡片；39775439102 两轮输入断言通过，但人工日志复核发现服务退出崩溃，不将其记作无崩溃通过。
- PR #18 生命周期修复已合并：0e419120167f68c2e0acf3241d4180bbbe2dc7ea；head fa23f867870d556d3e9c20193bed0f6cb3d509a1。父类输入回调完成后才关闭 worker。39776837197 双架构 APK、API28 两轮输入及切回 AOSP 后真实服务退出均通过；两轮 runtime 日志无 app fatal。三系统 Rust、Windows 39776837151、服务 39776837048 通过；额外 Apple 原生作业仍在运行，不宣称完整通用工作流全绿。
- PR #20 自有服务器中转、R2/S3 密文对象和一条命令安装已合并：fb5333c0dc3caad7f4a14b357eab754668f30868；验证 head 3f8251f7ba0fc6ba0a75c09bf804dc4616c4c966。服务 CI 39793985624 已完整成功，包含真实 PostgreSQL/S3/race、Docker、安装重跑、全新数据库及另一空桶恢复、真实 Rust AEAD 解密、19 模块许可和 govulncheck。Windows 39793985557 通过；额外 Android/Apple 作业当时仍在运行，不把服务通过当作整条全平台工作流全绿。
- 跟踪：#1 原生基线、#3 本地个人数据、#8 独立服务及四端同步。所有后续 SHA/合并结果以 GitHub 为准。

## 实际验证

| 范围 | 已有真实证据 | 尚不能宣称 |
| --- | --- | --- |
| Android | arm64/x86_64 APK；API28 原生输入、隐私字段、管理页新增短语到其他 App 上屏；39665833406 曾 focus_return 失败；PR #14 两轮输入通过；最新 PR #17/#18 重做原生 UI，并以 39776837197 两轮输入/工具/数字/符号/大小写/资料及真实退出、无 app fatal 复验通过 | 候选物理触摸布局稳定性、ARM/三星真机与正式发布 |
| macOS | 独立 IMK App 的 ARM/Intel 编译与 ad-hoc 签名；三轮 TIS 实验均在选择阶段 -50，未上屏 | 已完成系统启用/真实 App 输入、通用包或公证 |
| iOS | 原生 App + 真正键盘扩展编译；基线模拟器桥接与专用 Thread 测试，39652099898；PR #9 的 UIKit 通知重入回归及其余 2 项模拟器测试，39661698551 通过，39665833406 的 Apple 作业再次通过 3 项测试 | 系统键盘激活、其他 App 输入、真机签名与发布 |
| Windows | TSF DLL 编译、实际装载、COM 生命周期/锁/参数/身份隔离、打包词库 nihao→你好；39653361783、39661698399 及最新 39669035039 通过 | 已注册并在记事本/浏览器输入、安装器或签名 |
| Rust | 30 项集成测试、fmt、严格 Clippy；Linux/macOS/Windows，39661235469；本地同样通过；最新 39669035212 三系统再次通过 | 四端产品全部完成 |
| 服务端 | 实际 PostgreSQL 16 事务/HTTP/race；Docker；两设备实际 Rust 密文与销毁原库后的空库恢复，39657713075；SQLite v2 回归 39661235583，最新 39669035363 同样通过 | 四端联网客户端、生产部署或完整安全审计 |

## 当前实现

- Android 已重设计真正的原生键盘、候选、工具、数字/符号面板以及设置/个人资料卡片；QQ 仅为布局参考，图标为自绘，无第三方皮肤。原始截图及边界见 [Android UI](design/ANDROID_UI.md)。Android 明暗键盘及读音侧栏已在本次两轮验收；其余三端 UI、主 App 暗色、大字号/横屏专项适配仍未完成。
- 固定 MSIME 97d652a49cabb0887355b84186af2aa9032d3814 引擎、来源锁与许可；未改子模块、未复制 msime-cloud。词库资源校验 SHA-256；不捆绑神经权重/语音服务。
- Rust SQLite 提供词库、候选规则、短语、收藏、剪贴板；事务修订/幂等、墓碑、开放归档和空资料库恢复；Android 已有管理、置顶与明文导出/恢复 UI。
- SQLite v2 新增显式持久待发序列、不可变操作快照、单账号绑定、首次密文请求原样重试及服务器修订映射。上传确认不覆盖后续编辑、不推进拉取 cursor；重启/VACUUM 后顺序稳定。尚未调用网络或应用远端记录。开放归档仍为 v1；旧版降级需导出后恢复到全新库，详见 SYNC_STATE.md。
- Apple/Windows 最小宿主采用独立身份和目录，默认不学习、不联网，不接入个人资料与云端；不是上游全部成熟功能的迁移结果。
- XChaCha20-Poly1305 认证密文及 Argon2id 恢复包/恢复码已实现；根密钥与归档同时封装，服务器不接收根密钥/恢复码。
- 独立 Go/PostgreSQL 提供管理员 CLI 账号/首设备/访问凭据恢复、owner 授权/撤销、摘要令牌到期、事务内授权复核、密文日志、单调游标、条件更新/冲突、幂等、永久墓碑和 256 MiB 保守账号配额。
- 新增可选 R2 Standard/S3 私有密文存储，PostgreSQL schema v2 保存对象引用，兼容旧内联记录、拒绝旧二进制降级。账号事务校验后条件写入对象再提交索引，读时校验 SHA-256，最多八路有序拉取；缺失/损坏不能变为空页。对象失败回滚、幂等/冲突、跨桶归档已有真实 PostgreSQL/S3 兼容服务验收。
- deploy/install.sh 为 Ubuntu/Debian amd64/arm64 提供一条命令入口，首次终端输入域名和桶级 R2 凭据，自动准备 Docker、版本化稀疏源码、私密配置/首设备凭据、Compose 与 Caddy HTTPS；重复安装先备份，实例标识拒绝接管其它项目/数据卷。支持既有反代模式，不自动停止用户其它站点。
- 数据库备份与 .objects.tar 必须成套保存，先元数据快照再导出追加对象超集。恢复拒绝非空库，对象导入可重试并验证所有引用后才启动。systemd 环境注册每日备份，保留旧归档不自动删除。部署/运维见 SERVER_DEPLOY.md。
- 没有用户 R2 凭据、真实域名或服务器 SSH，未在用户服务器部署，未验证真实 Cloudflare 或公网证书。安装器在实际运行时检查 R2 读写与 HTTPS；免费额度不是无限免费或自动账单上限。

## 测试与失败记录

- 服务 39657713075 全绿，明确启用 bash pipefail，避免 tee 隐藏测试退出码。实际验证幂等/重放拒绝、并发旧修订冲突、墓碑、分页、账号隔离、越权/撤销/凭据轮换后的旧 actor 拒绝、令牌摘要和配额原子拒绝。
- 合成灾备：两设备交换实际 Rust AEAD 密文；撤销设备；pg_dump；销毁原测试数据库卷；空库 pg_restore；新进程仅用私密恢复材料恢复根密钥/归档并解密。撤销状态仍有效，非空库重复恢复拒绝。保存证据 docs/evidence/sync-service-ci-39655823283.log；最新服务 CI 链接为 https://github.com/ForceMind/ZapIME/actions/runs/39669035363。
- govulncheck v1.9.0 初次检出 x/text v0.29.0 的 GO-2026-6629 / GO-2026-5970。升级到 x/text v0.41.0（x/sync v0.22.0），本地及升级后的 CI 均 No vulnerabilities found；不能替代完整审计。本地协议 fuzz 3 秒共 29440 执行，无失败。
- 上传状态 7 项新增测试覆盖首次密文保留/重启重试、确认幂等/错误拒绝、旧确认不覆盖新编辑、跨账号/乱序拒绝、独立快照、v1 迁移与未来版本拒绝。其形状占位密文不是 AEAD 成功证据，实际密码交换由独立灾备演练验证。
- PR #9 Android 首轮暴露同名编辑文本/按钮定位歧义，已限定 Android Button 控件并增加阶段诊断，最新实际输入回归通过。iOS 首轮新测试编译通过，但旧 xcresult 路径导致测试未执行；已按 run/attempt 唯一路径保存，最新 39661698551 实际执行 3 项测试并通过；证据 docs/evidence/ios-native-ci-39661698551.log。
- 原生初轮的 iOS 架构链接、Windows msctf.lib 错误均已修正并通过后续构建。固定词库下载曾遇 HTTP502，只重跑失败 Windows job 后通过，不作为代码失败或输入成功的替代证据。
- PR #12 在独立临时 runner 中使用 TIS 注册/选择 ZapIME，准备向自己的 Cocoa 文本框派发合成事件；若 GUI、注册或选择失败则明确非零退出。三轮均在选择阶段失败，证据 docs/evidence/macos-input-ci-39663612323.log、macos-input-ci-39664522870.log、macos-input-ci-39665778845.log；不计为系统输入验收，更不等于真实用户物理按键测试。

- 新回归 39665833406：Android focus_return 预期 你好qw你好（6），截图实际 你好qw你好啊（7）；密码框另有两次掩码输入。疑似候选列表刷新后旧坐标命中另一候选，尚未证明根因。PR #14 对指定 Button 走 ACTION_CLICK，读取独立测试 Activity 的真实 Editable/组字标记，允许过期节点重查但拒绝任何意外正文；键盘和焦点仍用触屏注入。两轮验收初轮 39667413535 第一轮通过、第二轮输入前键盘未显示（dumpsys: input started、show requested=false）；夹具显式切系统 IME 后清空，并由测试 Activity 请求 SHOW_IMPLICIT，专用 39669035178 两轮均通过；不直接调用核心或写入正文替代输入。失败证据 docs/evidence/android-input-ci-39665833406.log。
- 新增独立 Android 门禁 .github/workflows/android.yml，避免被旧 Apple 模拟器作业占据通用并发组。两轮各自保留证据；失败夹具日志 docs/evidence/android-repeat-ci-39667413535.log，成功日志 docs/evidence/android-two-round-ci-39669035178.log。候选使用指定 Button 的 ACTION_CLICK，键盘/焦点使用触屏；不会将此结果当成候选物理触摸布局、ARM 真机或全平台验收。Apple 最新已完成的 3 项模拟器证据 docs/evidence/apple-native-ci-39665833406.log。

## 本次 UI 与运行时复验

- 39774429539 首轮工具页已打开，随后无障碍节点定位失败；增加动态面板事件、节点刷新与失败层级诊断。失败日志 android-ui-ci-39774429539.log 保留。
- 39775439102 两轮输入断言 PASS，但第二轮 runtime-errors.log 含退出崩溃；根因为既有 onDestroy 先关 worker，父类再进入 onFinishInput 提交任务。保留 android-teardown-crash-39775439102.log，不把输入断言当作运行时无崩溃证明。
- 39776837197 实际切换系统输入法、等待 ZapIME 服务退出并检查当轮 fatal；两轮均通过。下载 artifact 并校验 SHA-256，两轮均有七张 320×640 原始截图；runtime 日志均只有日志头，服务退出记录不含 ZapInputMethodService。证据见 android-ui-ci-39776837197.log、同号分轮 runtime/teardown 日志与 ui-android-39776837197/。普通键位/焦点是触屏；候选仍用指定 Button 的 ACTION_CLICK，物理选词布局与 ARM 真机仍需验证。
- 本地仅运行 Python 语法检查与差异检查；没有本地 Android SDK，没有把 CI 构建写成本机构建。后续文档/截图归档不改变产品 APK；单次本机脚本未执行的服务退出检查明确输出 SKIP，CI 门禁行为保持一致。

## 本次 R2 与一键安装验收

- 首次 CI 39791958495 在公共测试镜像下载处失败（unauthorized），没有把后续未执行的测试标为通过。改用 MinIO 固定上游 9e49d5e7a648f00e26f2246f4dc28e6b07f8c84a 独立构建的隔离 S3 服务，保留许可，不随生产容器分发。
- 39793985624 实际 PostgreSQL + S3 兼容服务通过：外置正文不重复存入 PG、条件重试、故障不推进修订、墓碑冲突、缺失对象整页失败、标准 tar 导出/重复导入到另一桶、原始账号边界及旧内联协议回归。Docker 构建和 19 模块通知通过，govulncheck 未发现已知漏洞。
- 同轮真实安装器验收：预置仅测试用私密配置（跳过真实域名/R2 控制台交互），执行入口、检查凭据权限、通过 HTTP 写入实际 Rust 密文、重跑同一安装入口确认账号及资料保留；导出成套备份，销毁合成服务器数据库/配置，改用另一个空桶，执行 --restore 重建，原客户端凭据及 AEAD 解密恢复通过。没有把这一轮已有反代模式测试当作 ACME 或用户 Cloudflare 实连。
- 本地 Go race 纯协议、TLS S3 传输/哈希/条件创建及 tar 边界测试、vet、许可收集、Shell/Python 语法与差异检查通过。当前云环境的本地 PostgreSQL 安装受 setgroups 限制，独立 S3 进程受 netlink 限制未能启动；本地不计真实数据库/对象存储或容器验收，这些证据来自上述 CI。
- 成功摘要 docs/evidence/r2-server-ci-39793985624.log；镜像失败摘要 r2-fixture-ci-39791958495.log。原始完整日志、安装/恢复输出见对应 GitHub Actions；全部内容和账号均为合成测试资料。

## 阶段与限制

M0 来源与许可基线已建立，正式发行仍需复核。M1 四端都有源码和原生构建证据，只有 Android 已有原生输入闭环；Apple/Windows 系统激活和真实 App 验收未完成。M2 主要完成共享数据及 Android 管理，其余三端仍缺管理/个人规则接入。M3 独立服务、R2 兼容后端、一键安装及合成空服务器/另一空桶恢复已验证，客户端持久上传准备层已实现；四端联网客户端、图形账号、核对码配对、OS 密钥托管及密钥轮换未完成。M4–M6 未完成。

本地只有 Linux，没有 Apple 签名身份、三星/ARM 真机或交互式 Windows 桌面。Docker/真实 PostgreSQL/S3 兼容服务与安装器通过 CI 验证，本地基础测试显式跳过缺失服务，额外本地服务启动尝试因运行环境权限限制失败。SQLite 中 records/operations 的业务正文与开放 JSON 仍为明文，sync_uploads 仅保存密文上传请求；逻辑删除不等于安全擦除。加密恢复 UI 尚未接入，没有域名购买、生产部署或正式签名发布。

## 本次同步用量优化（第 17 次）

- 新增在线服务专用 16 MiB / 10 分钟有界密文 LRU，成功写入后预热，同键并发读取合并。返回独立副本、校验 SHA、失败不缓存；断开的首个请求不影响其它设备等待，合并读取有 5 秒期限。设备/账号鉴权仍在数据库内先执行，写入必须实际后端成功。
- 管理备份/恢复/verify 不启用缓存；不以缓存掩盖持久存储校验。没有变化的增量 cursor 查询本就不访问 R2，健康检查不访问 R2。缓存过期/淘汰/重启后再回源。
- SYNC_EFFICIENCY.md 列明哪些功能用云、每 Change 一个对象、HTTP 批量不等于 R2 批量、完整每日备份的历史读取成本；本地净变化合并/防抖/退避/场景刷新仍为客户端待接入目标。
- 本地 Go 1.27.3：go test -race -count=1 -v ./...、go vet ./... 与格式检查通过；新增缓存隔离/持久写失败/过期淘汰/损坏重试/32 并发合并及取消/成功上传预热回归通过。真实数据库/S3 测试在本地显式 SKIP，不计为通过。
- 新增真实 PostgreSQL 的缓存下授权撤销/空 cursor 零对象读取测试；独立服务 CI 将启用强制 DB/S3，并继续执行容器、安装重跑及新库/另一空桶恢复验收。结果另行附入 PR/证据，未完成前不宣称通过。
- PR #22 初轮服务 CI 39885487045：缓存与数据库授权测试通过，但后续完整对象导出失败。新增合成内存对象测试未清理自己账号的外部索引，干扰共享 DB 的真实 S3 归档测试；已加按该合成账号清理的夹具隔离，该轮不计为服务 CI 成功，后续结果如下。
- 修正后服务 CI 39885955906 已整体 success：强制真实 PostgreSQL/S3、race/vet/格式、Docker、govulncheck 无已知漏洞、真实 Rust 密文/新库恢复、一键安装重跑/全新 DB 与另一空桶恢复/AEAD 解密均通过。验证代码 head a52288056439b5322c62423509d68fa2865ae175，摘要证据 docs/evidence/r2-cache-ci-39885955906.log。Android 39885955904、Windows 39885955921 也通过；通用 Apple 作业当时仍在运行，不宣称全平台全部通过。
- 尚未实现四端网络调度、对象打包、增量对象备份或账单硬停。未访问用户服务器、真实 Cloudflare 账号或部署证书。跟踪 #8。

## 本次九键与本地语音（第 18 次）

- 开始实时 main 为 fb3297d5052c47d325230c270bd9c6fa730135dd；固定上游未更新，verify_upstream 通过。共享核心增加九键 layout/读音操作，复用 MSIME 原解码器；Android 原生九宫格、读音选择、持久布局切换、英文/密码全键与本地词/短语匹配。未增加 APK 网络/录音权限。
- 本地 Rust 1.97.1：完整工作区 34 项集成测试通过（新增 4 项九键回归），fmt 和严格 Clippy 通过。覆盖 64426→你好、读音锁定、stale generation、布局切换拒绝丢组字、退格、九键个人短语及 mi/ni 个人词消歧。Android 的构建/两轮输入/退出由下述 CI 验证；本地没有 Android SDK，不计作本地 APK 或真机通过。
- 新增 voice_probe.py、固定模型/逐文件 SHA 锁及隔离网络 CPU CI。sherpa-onnx 1.13.8 + X-ASR-zh-en 流式 INT8；只在 prepare 联网，识别只读本地文件；测试语音由固定句子本机合成，不采集用户录音。模型不进 Git/APK。
- 实际 Linux x86_64 CPU 2 线程：9.970 秒合成音，加载 1.458 秒，三轮计算中位数 0.808 秒，RTF 0.081。合成音被误识别为英文串，不能计普通话准确率通过、手机延迟或豆包同等体验；真实原型报告不隐去错误。后续需更自然的合成音与自愿本机录音质量集。后续定位到 cmn 合成器把词典拼音读成英文，改 cmn-latn-pinyin 后同句输出「你好， 这是一段离线语音输入测试今天下午三点开会」；7.843 秒音频计算中位数 0.708 秒、RTF 0.090，增加三个已知中文片段的 CI 断言。仍不是自然语音/真机准确率验收。断网 namespace 实测待 CI，不把本地脚本无 HTTP 调用当作已验证原生断网。
- 语音尚未接入 APK/四端录音、OS 权限、端点/热词、可编辑/确认和焦点隔离。iOS 键盘不能直接访问麦克风，须主 App 合规辅助流程。VOICE_INPUT.md 区分已做/待做、模型许可证及平台边界。
- 本地 apt 下载工具受 setgroups 限制不能运行；开发用合成器改为按签名 apt 索引内 SHA 校验下载并解包至临时工具目录，不安装到用户系统；首次遗漏 libsonic 依赖，补齐后实际合成通过。原型初始模型成员检查失败后，从已验证归档重新计算完整成员 SHA，正式 prepare 全部校验通过；未把失败当成功。
- PR #23 的 b29a2b45787f81db832e80a212f5cba87ff26408：Android 39897296872 已完成双架构构建、API28 两轮九键/全键/数字/隐私/焦点及真实服务退出验收；断网语音 39897296868 三轮预期中文片段通过，非自然语音质量验收。三系统 Rust 同轮通过，Apple 原生额外作业当时仍在运行。后续新增九键置顶改存完整拼音，避免误盖另一个锁定读音，并在全键共享置顶；本地新增回归与完整 34 测试通过，更新代码后继续复验。
- 最新 b50fbbd6585f041abce3751fd27df93e9fd00ebb 已复验：Android 39898390355 双架构、API28 两轮九键/全键、读音、短语、数字、隐私、重启选中文本保留及真实服务退出通过，无 runtime fatal；修复混合单行/双行按钮基线对齐导致的键帽下缘裁切，人工查看最新原始截图确认显示完整。三系统 Rust 34 测试/fmt/Clippy 39898390292、Windows 39898390270、完整服务/安装恢复 39898390266、断网语音 39898390340 成功；额外 Apple 原生作业当时仍在运行，不宣称全平台整条 workflow 全绿。
- 原始九键图 docs/evidence/ui-nine-key-39898390355/nine-key.png；两轮 runtime/输入摘要和原始 ASR JSON 同存 evidence。语音 CI CPU 2 线程，7.843 秒合成音计算中位数 0.698 秒、RTF 0.089；三条预期片段通过，但仍有「一段/一转」误识别，不计自然语音或手机质量通过。本地故意错误片段断言和损坏模型拒绝测试也通过，失败保留报告。
- 语音接入跟踪 #24；其余跟踪 #1、#8；云同步仍未接入，不因新增输入模式标记 M4 完成。

## 本次 QQ 截图布局与触感（第 19 次）

- PR #26，验证 head 0544a557d3f99f5c1fc4e10c0fdca5736a64a66a；源码已持续提交至 GitHub。原生九键新增左侧标点/纵向读音、上标数字、中央三行大字母键、右侧退格/重输/表情、底部符号/中英/宽空格/数字/回车。删除空闲读音空白条，主键位不因读音变化移动。没有复制 QQ 或其它项目素材/代码。
- 新增 KeyboardTheme、KeyCap、KeyboardTouch 和 KeyboardSettingsActivity；系统/浅色/深色、本机持久触感/声音设置。KEYBOARD_TAP 尊重系统，应用关闭也禁用默认长按反馈，不申请 VIBRATE；重复退格延迟 380ms、间隔 65ms，取消/移出/多指/失焦/隐藏/销毁时停止。声音默认关闭，设置不走云端。
- 表情可实际上屏；光标面板提供上下左右、全选和显式复制/剪切/粘贴，隐私会话禁止复制/剪切。修正选区删除，单个 Unicode 码点删除不拆代理对。复杂 emoji/重音簇仍需专项验收。不把显式粘贴冒充本机历史或云剪贴板列表。
- 早期 CI 39962963608 双架构编译通过，输入回归通过至设置跳转，测试误将已有任务顶部资料页当首页且没有滚动；通过明确 CLEAR_TOP 和真实滚动修正。39964096487 实际重输已清空，但无障碍 getText 返回 hint 导致空正文误判；全量正文断言改从独立 App 的 Editable 读取。39965378171 捕获产品错误：侧栏全角问号/叹号误送只接受 ASCII 的核心；已改为直接插入。这三轮均不计完整成功，原始失败摘录保留。
- Android 39966378186 整体 success：arm64/x86_64 APK；API28 两轮全键/九键、读音、短语、隐私、重启选区、标点、重输、表情、显式复制粘贴、浅/深实际像素、震动关闭持久设置、退格重复/取消/移出/跨焦点、Unicode/选区删除；每轮实际切回 AOSP、等待 IME 服务退出、拒绝当轮应用 fatal。候选选择仍为指定 Button ACTION_CLICK，普通键/读音/焦点为触屏。
- 下载并验证 artifact SHA256：8f2b7202105f997303d94452eb298377641c076c7d1db13956a9831beae33a82。四张原始 PNG 与归档 round-2 字节一致，人工查看浅/深、候选侧栏和设置，未重绘/裁剪。分轮输入、runtime、teardown 原文和摘要在 docs/evidence/ui-qq-39966378186/、android-qq-ci-39966378186.log。
- 同 head 三系统 Rust 34 集成测试/fmt/严格 Clippy 39966378168 已通过；Windows 原生 39966378173 和独立断网语音 39966378176 成功。额外 Apple 原生及服务 CI 在本次记录时仍在运行，不宣称全平台 workflow 全绿。服务实现未改动，已有完整数据库/对象/安装/恢复门禁证据保留。
- 本地只运行上游校验、Python 语法和差异检查；没有本地 Android SDK/JDK，不计本机构建。三星/ARM 真机马达手感、主 App 暗色、单手/键高、横屏/大字号、复杂字符与候选物理触摸仍未验收。语音仍未接键盘录音，四端网络客户端仍未接入。
- 参考核查：语燕（中文九键/单手/深色）、同文、小企鹅、HeliBoard；只研究功能/许可。小企鹅官方 Play 页抓取为 4.2 分且明确不支持九键，不把 GitHub stars 当评分，不确定用户记忆中的具体 App。细节见 design/KEYBOARD_REFERENCES.md。后续完整交互 #27，语音 #24，同步 #8。

- 合并前自动审阅指出新提供的心形 `❤️` 只删变体符的问题；a77a97c495ba098f8f0a7766135518a84f3ef910 已改为有界 ICU 字素边界，新增实际点击心形键与心形/肤色/旗帜/ZWJ 家庭/组合重音的真实编辑器断言。Android 39968475503 双架构、两轮完整输入/新字素回归/真实退出均 success，无当轮 fatal；三系统 Rust 34/fmt/Clippy 39968475482、Windows 39968475678、断网语音 39968475641 通过，额外 Apple 原生/服务在记录时仍运行。摘要 android-grapheme-ci-39968475503.log；新归档 digest 来自 GitHub API，未另行下载，不称本地验证。布局原图仍为前述已校验轮，修复不改变外观。1024 单元边界和其它 App/Unicode 版本仍须专项兼容，不宣称所有组合字符已全平台验收。

## 本次本机资料面板与低频同步准备（第 20 次）

- PR #28：7133acd1302e3ab384c4133add7394b29ba17e91 先提交通过 39 项集成测试的查询/修订插入/置顶/收藏/删除核心；随后提交真实 Android 面板、独立不学习搜索会话、显式纯文字剪贴板保存及原生测试。当前验证 c8f99e06af6079d610b2a6c67600b342ec14cd48。列表不发网络请求，新增剪贴板保存仅用户点击触发，系统敏感标记拒绝，默认 7 天过期；置顶不延期，永久收藏为独立副本。
- 查询词留在独立缓冲区，中文候选和英文搜索均不调用目标正文的 commitText；完成/取消在组字时也可用。清空与排队按键保持 FIFO；资料结果校验输入 epoch、面板和查询序号。条目插入重新按 ID/revision/删除/期限读取完整正文，不用 96 字预览拼回；查询不变更输入 generation 或候选映射。
- 自动审阅 P1 指出原查询会加载所有正文并堵住输入队列，P2 指出立即清空可能被排队的英文字符回填。c8f99e0 已修复：独立只读 reader、SQLite 过滤/表达式索引排序/分页、最新查询替换陈旧排队项、SQL 进度中断预算；清空进入原 worker→main FIFO。两条审阅意见已修复并复验后解决。仍未把既有候选缓存/管理页/过期清理的大库问题宣称全部解决。
- 本地 Rust 1.97.1：42 项集成测试 + 1 项索引查询计划单测、fmt、严格 Clippy、上游固定 SHA 校验通过。新增外部连接编辑/删除、Unicode/标签/编码/字面量搜索、40+5 分页、完整长正文、过期置顶/永久收藏、6000 条长正文摘要页、只读不可写/不建库/不迁移、最大 u64 期限及索引无临时排序回归。本地没有 Android SDK/JDK，不计作本地 APK 构建。
- Android 39984560789 整体 success：arm64/x86_64 APK，API28 两轮原有输入/主题/反馈/字素删除，加上资料插入、英文/中文搜索隔离、20 次快速按键后清空、组字取消、显式合成剪贴板/敏感拒绝、置顶/取消置顶/转收藏/确认删除、失焦/重启/NO_PERSONALIZED_LEARNING。每轮切回 AOSP，确认真实服务退出并检查 fatal；原生测试从独立 Editable 读取正文。候选及资料控制有使用指定 Button ACTION_CLICK，不冒充全面物理触摸验收。
- 下载并校验 artifact SHA256：ba09a728fbd6f6a1b8357f049b6ab3af1ea8eb8ce2da271d51e7c4bbf17b139e；四张原始 320×640 PNG 与 round-2 字节一致，人工检查列表/搜索/剪贴板/收藏，不重绘/裁剪，保留系统 Toast。证据 ui-local-data-39984560789/ 与 android-local-data-ci-39984560789.log。
- 同 head 39984560785 整体 success：三系统 42 集成 + 1 单测/fmt/Clippy、真实 IMK/iOS 构建、实际 3 项 iOS 模拟器测试；Windows 39984560770、断网语音 39984560807、独立服务/真实 PG+S3/安装重跑/新库+另一桶/AEAD 恢复 39984560835 均 success。没有把这些 CI 当作用户服务器或四端真实 App 验收。
- 持续进入同步用量准备：PR #29，14f47161feee1ff6bee7905a62119f7dc3439089 / 合并资料修复后 0605292d9c57c776c431c88243375a71b974c7c3；默认禁用的共享调度策略、2 秒防抖/30 秒最长等待、60→120→240→300 秒空检查、面板 5 秒冷却、同一在途拉取共享、后台/离线暂停、有界抖动退避、Retry-After 和授权阻断。8 项确定性时序测试和本地合并后 50 集成 + 1 单测/fmt/Clippy 通过；该 PR 的 CI/合并另行记录。
- PR #30，2a4616500ea92a3a59e6463283c6ade468bd7d38：上传前未暂存操作的有界合并，保留最后编辑/最终墓碑，不改历史快照或冻结密文。6 新回归覆盖 100 次离线编辑准备成 1 次待发、原 nonce/密钥不变、重启/幂等重放、资料/服务器修订分离、跨账号/窗口和两连接旧暂存拒绝。本地全部 56 集成 + 1 单测/fmt/Clippy 通过；CI 尚待完成。不将队列测试当作真实 Cloudflare 用量测量。
- 两项同步模块尚未接平台或 HTTP，不处理远端应用/冲突/配对/OS 密钥，也不自动运行上传。资料面板不是云剪贴板；不会因这一轮标记 M4/M5/M6 完成。下一步先完成这两个独立 PR 的验证，再接认证解密后的远端应用和 cursor 原子落库，继而接平台安全凭据与后台网络。

## 本次同步准备验证与合并（第 21 次）

- PR #28 真实面板与原始证据已合并；#27 只勾选已验证的 Android 键盘资料面板条目，其余真机/交互仍保留。PR #29 已在全部检查通过后合并 de14255eeeab1bbba3805544336afafe6646d62b，源码验证 head 0605292d9c57c776c431c88243375a71b974c7c3。
- #29 的 39984884284 三系统 50 集成 + 1 单测/fmt/严格 Clippy、真实 Apple 构建及原生测试，Windows 39984884219、服务 39984884132、断网语音 39984884093 全部 success。Android 39984884112 第一次双架构编译成功，但 API28 平台 ZIP 下载损坏，模拟器未启动，不计输入通过；只重跑失败作业后 attempt 2 双架构和 API28 两轮完整输入/真实退出/fatal 拒绝 success。失败原文摘录 sync-schedule-sdk-failure-39984884112.log，没有把重试掩盖为首轮成功。
- PR #30 源码 2a4616500ea92a3a59e6463283c6ade468bd7d38 的本地与三系统 CI 均通过 56 项集成测试 + 1 项索引计划单测、fmt、严格 Clippy；新增未暂存合并 6 项回归，sync_state 共 13 项。100 次合成离线编辑变为 1 次待发，当前记录仍为本地 revision 100，确认的服务器 revision 可为 1，而 pull cursor 仍为 0。冻结密文请求、历史快照、最终墓碑和已有确认不重写。
- #30 完整 CI 均 success：39985944014（三系统 Rust、真实 IMK/iOS 构建、实际 3 项 iOS 模拟器测试）、39985943914（双架构/API28 两轮原有+资料输入/真实服务退出，无本轮 fatal）、39985943863（Windows）、39985943714（真实 PG/S3、容器、一键安装重跑、新库+另一桶、AEAD 恢复）、39985943786（断网 CPU 语音）。测试摘要 sync-preparation-ci-39985943914.log。
- 39985943914 的 artifact 12515373819 / SHA256 fddaf3700a61032f0b9114606da09ceffdc1ddb919c0f59b85a33d67ff5f5b06 来自 GitHub 元数据，未另行下载校验；可见原生 UI 仍明确展示已下载并逐字节校验的 c8f99e0 / 39984560789 原图。不冒充新原图或最新归档本地哈希。
- #30 最后以双亲提交保留已合并 main 的文档及这份证据；相对 2a46165 仅补文档/AGENTS/README，没有额外运行时代码；合并前通过 GitHub compare 复核。合并以预期 head 校验，不强推。源码、8 项调度与 6 项合并回归、原失败及重试均可通过 PR/提交追溯。
- 调度和合并接口目前未被任何平台自动调用，没有 HTTP/TLS 客户端或实际 Cloudflare 用量测量；也没有净变化与服务器正文相同的去重、多记录对象打包、历史清理或增量对象备份。部署/恢复只在隔离 CI，不是用户生产服务器。剪贴板仍显式本地保存，APK 不新增联网/录音权限。
- 下一实际切片：认证解密后的远端应用、冲突副本和 cursor 同事务推进，随后接平台密钥库、显式账号/服务器配置与后台传输；同时保留 #27 的键高/单手/无障碍和 #24 的录音接入。签名、真实设备与四端互通仍未完成，M4–M6 不标完成。

## 本次认证拉取与原子应用（第 22 次，CI 待验证）

- 三项前序已合并：#28 cb889f96b1739658680fce5790f14eb2d5f990d5，#29 de14255eeeab1bbba3805544336afafe6646d62b，#30 4b03b7bb82ee974c68db9d4290b5ffd30858619d。本地补全浅克隆历史后已核对 main 和远端一致、工作区干净，再开 feat/authenticated-pull-apply；没有强推或改公开状态。
- 持续进入实际下载边界，源码 ff8ef3a7c6a384b2a5a16217e370d7270f56d1d7 已提交：新增 zapime-sync 完整密文页认证、zapime-data::pull 事务应用、兼容 v2 的 sync_received 收据表与待发记录索引。复用现有 crypto，不改服务器/密码协议，不加 APK 权限，也未复制上游代码。Cargo.lock 只增加本工作区包，没有新增第三方依赖。
- 100 条/10 MiB 有界严格 JSON，先按账号/实体/操作/密钥版本/kind 认证全部密文，再核对正文 ID/类型/删除；之后在 IMMEDIATE 事务内重查账号与预期 cursor，记录/服务器映射/冻结回声确认/收据/cursor 同时提交。下载不生成回声待发项。本机 revision、服务器 revision 和发送方本地 revision 分离。
- 收据阻止旧认证操作改外层修订重放墓碑；提前确认和拉取旧历史不倒退映射，也不覆盖后续离线编辑。已恢复但未映射的不同本机内容、待发修改及候选/词库语义冲突使整页回滚，包括事务内更早处理的确认。此阶段没有永久冲突副本/失败页隔离/解决 UI，远端冲突内容不保证已离线保存在本机。
- 本地 Rust 1.97.1 已实际通过完整 69 项集成测试 + 1 项索引单测、fmt、严格 Clippy、固定上游 SHA 校验。13 项新增测试使用真实 AEAD 和两库模拟操作流，覆盖加密双向交换/无回声、修订分离、篡改/缺密钥零部分应用、外层删除伪造、原冻结快照/后续编辑、整页回滚更早确认、候选语义、恢复保护、页边界、持久反重放、显式墓碑恢复及双连接迟到页。不是 Go HTTP、Cloudflare 或四端真机输入同步。
- 新源跨平台 CI 尚未运行完成，不将本机测试计作 Android/Apple/Windows 构建。明文 SQLite/开放归档的边界不变；辅助收据/映射/cursor 不在开放归档 v1 内，恢复后需显式重建同步，不单独复制旧 cursor。
- 外层服务器 device_id 与 head/修订没有被现有 AEAD 独立签名；加密 Record.device_id 是本地来源 UUID，不能强行等同服务器设备 UUID。模块不证明远端 head 新鲜性。旧密钥版本缺失时停止整页；不跳过条目。详细边界 AUTHENTICATED_PULL.md。
- 下一步先完成本源 PR/跨平台检查，再做永久冲突副本、隔离页和完整归档恢复、加密恢复 UI；随后接 OS 密钥库、访问凭据和后台 HTTP/TLS。新模块尚未接四端宿主，仍不是已联网同步产品，录音/签名/真机和 M4–M6 仍未完成。

## 认证拉取跨平台复验（第 23 次）

- PR #31 验证 head ec3deabd5276d6f9f37febfdb7194340a92583c1（运行时代码 ff8ef3a7c6a384b2a5a16217e370d7270f56d1d7）的全部 CI 已完成 success。39992189127 三系统 69 集成 + 1 单测/fmt/严格 Clippy、真实 IMK/iOS 构建和实际 3 项 iOS 模拟器测试；39992189226 双架构 APK/API28 两轮完整输入/资料面板/真实服务退出及 fatal 拒绝；39992189015 Windows；39992189155 真实 PG/S3、容器、一键安装重跑、新库+另一桶及 AEAD 恢复；39992189408 断网语音原型均通过。
- 摘录 authenticated-pull-ci-39992189127.log，完整日志保留在 GitHub。新增两库 AEAD 测试仍是模拟操作流，不因其它服务 CI 通过就声称新同步模块已实际联网。最终只补此文档/证据，对比不得含运行时代码变化；合并前核查远端 head 与规则，不强推。
- 冲突仍整页回滚，没有永久副本/隔离页/解决 UI。新 crate 不被 APK 或另外三端宿主自动调用；平台安全凭据、HTTP/TLS 编排、配对/轮换仍待接。M4–M6 继续未完成。
- 等待期间核查固定上游的 shared/voice/LocalAsr 与 Android AudioRecord 封装；已下载并校验 sherpa-onnx 1.13.8 AAR（50,129,134 字节、SHA256 633c24321e06b1fe79feafa03ea16cbc0f8a286641e2da3559bac91bdb13bd96），只在 target 暂存，未加入 APK/Git。AAR 内无 LICENSE/NOTICE，集成前须随包保留固定 Sherpa Apache、ONNX MIT/ThirdPartyNotices 和相关 C++ 依赖声明。当前 APK 仍无录音/网络权限，不把原生库检查当作手机录音已实现。
- 接续：完成本 PR 合并并更新 #8；继续 Android 原生语音桥接、模型离线导入/校验、可见录音/停止/取消、焦点保护及确认插入，同时保留永久冲突副本和归档恢复的下一同步切片。没有用户签名/真机/真实服务器凭据，生产部署与四端验收仍需后续真实环境。

## Android 原生离线语音接入（第 24 次，验收中）

- 已核对 #31 合并 main 为 f1c687c7e5aa7be1428f6d7660f732bf6b65b7d1。工作中临时目录意外消失；所有已合并代码均已在 GitHub 保存，从该 main 重建浅克隆和固定 vendor，无已提交成果丢失。新的本地环境没有 Rust/JDK/SDK，不把恢复前工具链当作仍可用；此轮真实 Android 构建来自 CI。
- PR #32 分步保存：d82e02af8a666aa1bf5ac3debbc6d18fea451439 固定双 ABI/模型打包工具；fffcc4d173cb4df4812fc9d5150657e16473559c 原生 JNI/构建/许可；f950453728a662ed189cf18e155dd5b1666a8bd8 模型导入、AudioRecord 和确认插入；90368842253ed8ad0ca5d9e7173ff594a11ac934 真实 Android 语音验收夹具。不是仅文档阶段完成。
- 39998561798 在 fffcc4d 上已整体 success：双 ABI C++/Java/APK、逐库 hash/ELF/16KiB 对齐/依赖允许列表、既有 API28 双轮输入/资料/隐私、切回 AOSP 的真实服务退出及 fatal 拒绝。该 head 没有录音 UI，不能把这个成功当作后续 AudioRecord/JNI 识别已通过。f950453 的编译步骤通过，未以被后续提交取代的整轮 CI 作为完整成功。
- 导入仅接受 APK 固定六成员白名单，逐项长度/SHA；不信任外来模型清单，流式暂存后生成可信 msime-model.json，再同文件系统发布。失败不覆盖已有有效模型；两次目录移动之间的突然终止仍可能需要重导入，未声称断电恢复验收。模型不进个人备份或 R2。
- 独立 capture/voice worker，不阻塞 Rust 输入/查询线程；PCM16 单声道16kHz、100ms块、有界内存队列、60秒墙钟/960000样本、两CPU线程。只显式录音，不落盘/上传/云端回退；先预览/停止/取消，确认前绑定 InputConnection、epoch/ticket、选区代次和有界前后文。隐藏/失焦/移动/配置变化取消，旧回调不能跨输入位置写入。新增 RECORD_AUDIO 由设置页显式申请，APK 仍无 INTERNET。
- 恢复后本地实际通过四项 Python 工具边界测试（依赖校验、链接拒绝、ELF、模型包失败保留/可复现）、语法/差异和固定 vendor 检查；两个 ABI 实际原生库重新 hash/ELF 校验。真实模型 ZIP 已生成 129097503 字节，SHA256 1e1ddde9def3868adac23842cdc5db42ad7d84e39452653a829d977f77a44fd1，四个推理文件169227953字节；不在Git保存权重。
- 新增第二个同签名 targetPackage=IME 的 instrumentation，测试真实 JNI 合成PCM识别、导入篡改/取消、错误所有者、句柄/时长上限和模拟器 AudioRecord 权限/停止；随后补独立 App 的语音键盘预览/移动/切焦点/隐藏和真实 Editable 检查。40000128172 已完成失败：两轮原有输入/退出和模型导入/篡改/取消/句柄边界通过，真实 JNI 模型加载失败，尚未进入合成识别/AudioRecord。保留原始失败摘录；当前按 App 私有目录规范化路径修正并增加固定失败分类，尚待新轮验证，不预先断言根因已解决。
- 第二轮 40001723267 在原有测试从资料管理回到新建 ProbeActivity 时缺少键盘窗口，未进入语音断言，不能证明路径修正通过或失败。已下载实际 artifact 并核验 SHA256 ddc456290cafa99a60698a25875bdb5527528e2654996f2ad680aa4d65db08c4；失败时层级只有空的独立测试 App，没有 IME 窗口，runtime 日志没有 app fatal。夹具增加有界等待 served editor 后的标准 showSoftInput 请求及更明确阶段，保留失败，不视作产品修复。后续无论原有输入 gate 是否失败都执行独立语音 gate，两者任一失败仍使整轮失败。
- 长按空格接语音、轻点仍空格/选词；停止后可直接重新录音，禁用确认有明确视觉状态。内存清理只在真正低内存/后台压力时取消，不把 UI_HIDDEN 通知误作压力。新增回归尚待下一轮，不预记成功。
- 仍缺自然语音质量、真实 SAF 导入交互、现代系统 AppOps/蓝牙、峰值内存/耗电、ARM/三星真机，以及另外三端语音；不承诺豆包同等识别，不改变 M4–M6 未完成。四端同步/安全凭据/永久冲突副本/恢复 UI 仍需接续；服务真实 R2/生产部署权限仍未提供。

## 原生语音真实识别与 UI 修正（第 25 次，整体验收未通过）

- 9724520 将已校验 App 私有模型目录规范化为 canonical path，再进入固定上游的真实目录检查；8374822/1242cfb 分步保存生命周期、慢编辑器保护前的界面及独立门禁。所有提交保留前序失败，未强推，PR #32 仍为草稿。
- 1242cfbfdcd6c8db301d6bd86e8e9ee56ea015a1 / 40003124204：双 ABI APK、四项 Python 边界、两轮原有输入/隐私/资料及真实服务退出全部通过。真正 Android JNI 合成中文流式识别三个片段、实际600块/60秒样本上限、取消、错误线程、拒绝权限、真实 AudioRecord 静音录音/停止均通过。程序化模型导入/篡改/取消不等于 SAF 选择器实机操作。
- 该轮整体失败：独立 App 的预览/停止不自动上屏、重新录音、长按空格、光标/跨字段取消走到最后 Back/隐藏阶段后失败。原始层级仍显示「正在聆听」，说明测试没有证明真正隐藏。保留 android-voice-native-ui-failure-40003124204.log；实际下载并验证233368427字节 artifact SHA256 147b6b91ad38e0e890fa8be22757491c981d422463e70bb25477b6cfff6fb048，人工查看原始录音/停止截图，不重绘，不称整轮已通过。
- 本次源码明确 Back 先取消语音返回键盘，语音工具栏增加显式收起按钮并先取消再请求系统隐藏。测试以标准键盘来源注入 Back，另按收起后核验 INPUT_METHOD 窗口确实消失，再由独立宿主的标准显示按钮重开并复录；不把发送一个 Back 事件当作隐藏证明。
- 开始/确认的128字符前后文读取移至语音 worker，避免慢宿主跨进程查询卡住键盘主线程；返回时再核对 ticket/epoch/选区。增加合成宿主暂停 InputConnection 的取消响应回归，尚待新 CI，不把源码检查当作通过。无障碍状态只在改变时通知，预览跟随底部、保留用户主动上翻位置；设置显示模型版本及长按说明。
- 进一步核对最终 APK 内精确四库集合、Sherpa/ORT逐库实际大小/SHA及可信模型清单；本地已对上轮实际 ARM64/x86_64 APK 内容验证通过，未假称本机重新编译或本机清单解析。新 Java/C++仍由CI真实构建；本机四项工具测试/语法/差异检查通过。
- Android 合成工具不安装不需要的 Python ASR runtime，只安装固定NumPy二进制轮子，明确Python3.12；工具安装、模型构建与合成拆成单独有限时步骤。CPU断网探针仍保留原真实推理依赖。新增 native-report 只测模拟器合成PCM模型加载/含JNI的计算，未有新报告结果，不称真机延迟。
- 同一1242cfb的服务40003124289、Windows40003124498、断网CPU40003124415已success；通用Apple作业仍在进行，未宣称整条全平台工作流通过。自然语音、ARM/三星/现代AppOps、真实SAF、蓝牙、耗电及其余三端语音仍未验收。M4–M6和客户端联网未完成。
- 后续9eacdb3 / 40006215074 双ABI/最终包逐库哈希与可信清单、两个测试APK已编译通过，但Ubuntu Azure镜像的espeak-ng-data下载重试耗尽5分钟步骤限时，在工具刚安装时被终止；未运行模拟器，不计新UI成功或失败。保留 android-voice-tool-timeout-40006215074.log；仅把该依赖安装限时调整为10分钟、对安装本身设置30秒网络超时/2次重试，不减少模型/输入/录音断言，继续验证相同产品源码。

## 原生复验与暂停编辑器夹具（第 26 次，Android 整轮仍失败）

- 77de9ea621c7b50cb46a489157ab0efaf81608fa 只调整依赖安装限时/重试并保留失败，产品代码仍为9eacdb3。40007816332 已通过工具准备、双ABI及最终包校验、两个测试APK；API28两轮完整输入/资料/隐私/真实服务退出再次通过，真实JNI合成中文、60秒样本上限、错误所有者/取消、AudioRecord拒绝权限及静音录制/停止也再次通过。
- 新暂停编辑器场景无法定位「取消」，后面的Back/真实隐藏/复录没有执行，整轮失败。疑似测试全局触屏/窗口同步也在等待被刻意暂停的宿主，但尚无充分现场证据证明根因；不把它宣称为产品修复成功。新的夹具改为只查询IME窗口、通过该真实Button的无障碍动作启动/取消，保留宿主确实暂停的latch及1800ms响应断言；其它普通录音操作继续真实触屏，不把这个响应断言当作物理命中证明。
- 同时修正失败诊断：早期失败尚未生成voice-recording.png时，不应因拉取该缺失图片而提前终止；现在finally无条件收集可用的hierarchy/smoke图/native报告/crash，成功时仍要求两张原始语音截图。失败摘录 android-voice-paused-fixture-failure-40007816332.log 已保存；新夹具尚待CI验证，PR #32继续草稿。
- 同77de源其余四条workflow均已success：40007816356（三系统69集成+1索引单测、fmt/严格Clippy、Apple原生构建及实际执行3项iOS模拟器测试）、40007816297（Windows）、40007816638（真实PG/S3/容器/安装恢复）、40007816345（独立断网CPU语音）。没有将这些成功代替Android整轮通过或真机语音质量。
- 本机仍无Rust/JDK/Android SDK。实际已下载的9724520两个APK中四个native ELF逐项架构/16KiB LOAD检查通过；不是新的本机编译、16KiB设备运行或ARM真机验收。后续先完成当前UI门禁，再继续现代Android/真机与同步接入，不因为提交/汇报而标M4–M6完成。

## Android 离线语音完整门禁通过（第 27 次）

- PR #32 源码308085b76b6c3de8c34120f5ebfef833f764285a的全部workflow已success：Android40009811125，三系统共享核/真实Apple构建/实际执行3项iOS模拟器测试40009810845，Windows40009810864，独立服务/真实PG和S3/容器/安装重跑与新库另一桶AEAD恢复40009810903，断网CPU40009810833。旧失败没有删除或改记成功。
- Android双ABI、最终APK精确native集合/逐库哈希/可信模型清单、API28原有两轮输入/资料/隐私/真实退出通过；真实JNI合成普通话片段、实际600块/60秒样本限制、错误线程/取消、AudioRecord拒绝权限及实际静音录音/停止通过。这里的model导入仍是程序化，不冒充真实SAF交互。
- 独立App真实Editable验证预览/停止不自动写入、直接重录、长按空格、光标/焦点、Back取消及显式收起后IME窗口真正消失/重开和再次录音通过，最终切回AOSP真实服务退出、crash buffer无app fatal。暂停编辑器时的1800ms取消响应用IME窗口内真实Button无障碍动作，保留latch和时限，未放宽断言；不等于该场景的物理触屏命中验收。其它普通语音操作保留触屏。
- 实际下载233486804字节artifact12526721566并核验SHA256 1f6170557d0967d5de741d3eabfb4f1420012330739effee3a809aa129b6e3cf。两张原始320×640 PNG已人工查看、未重绘/裁剪，与ZIP成员字节一致；图片来自模拟器静音，不伪造识别正文。原始native/UI日志、空crash日志、服务退出与combined两0结果及逐文件provenance保存于 evidence/voice-android-40009811125/，摘要android-offline-voice-ci-40009811125.log。
- JNI合成音125490样本/7.843125秒，CPU配置2线程，recognizer加载1431ms、含JNI的计算1215ms、RTF0.155；不含SHA逐项复核/动态库初始化，不按实时采音，不是手机冷启动、首字或端到端延迟，不证明自然语音或豆包同等质量。真实正向麦克风语音到确认上屏、编辑纠错、蓝牙、口音、耗电与ARM/三星仍待验收。
- 65f0744a806006029d0e4d605268a1924cf634d9仅补README/状态/原始证据，相对308085b无运行时代码变化。随后自动审阅发现poll超时与producer最后入队/完成之间的真实竞态，可能漏掉尾块；合并前先修正并重新验证。主干仍须复核f1c687c7e5aa7be1428f6d7660f732bf6b65b7d1和规则，最终合并SHA以PR记录为准。
- 继续PR #33，31a4119/4e559d7：API35/36独立模拟器复用同一构建的APK/测试包/模型/WAV，各自新建证据，清除下载来的API28诊断副本以免串设备结果。已保存配置与本机YAML/嵌入Python检查，尚未有现代系统完整结果，不提前宣称支持通过。#24和#27保留未完成的自然语音/真机/交互条目。
- 基础路径已有完整API28证据，但审阅尾块修正仍须复验后才合并；仍不完成四端云同步、配对、受保护密钥托管/恢复UI、永久冲突副本与M4–M6。没有访问真实用户服务器/R2/签名证书。下一步继续现代系统限制与同步宿主接入，按阶段保留真实源码/CI证据。

## 审阅尾块修正（第27次补充，CI待验证）

- 自动审阅PRRT_kwDOVQdT8c6vvzD4指出：poll返回null后，producer可能刚放入最后PCM并publish完成；只看完成标记会丢弃那一块。新增VoicePcmQueue，消费者在观察到完成之后再检查队列确实空，最后offer先于finish，取消/有界容量和清零策略保留。
- 增加确定性真实队列回归：锁住一次已超时poll的返回，在该空档用生产API入队尾块并finish，再释放consumer，必须先读出同一尾块再EOF。不是伪造麦克风或识别正文；实际native/AudioRecord/完整UI仍继续整套运行。新源码尚待CI，未将308085b旧成功当作修正版成功，审阅线程待验证后处理。

## 尾块修正版全部检查通过（第28次）

- 最终运行时代码bec1701aa6715d056bba89698a08f053f01febe3通过全部workflow：Android40013177652、三系统共享核/真实Apple构建/实际执行3项iOS模拟器测试40013177723、Windows40013177679、真实PG/S3/容器/一键安装与灾备40013177602、断网CPU40013177646。确定性poll超时→最后PCM入队→finish时序回归实际通过，随后真实JNI/AudioRecord及完整UI仍通过；不是只修文档。
- 审阅P2尾块竞态已用上述实际结果回复并解决线程PRRT_kwDOVQdT8c6vvzD4，未删除原问题/失败历史。摘要android-voice-tail-ci-40013177652.log。新artifact12527976119大小233476231字节，GitHub元数据SHA256 683b81da72c5c02de95378ba85c617bdc4947764ad4daf3a5d9c1279c254ed70；这份新包未再次下载本机校验。手工查看/逐字节校验的图像和性能报告仍明确属于308085b/40009811125，队列修正没有改GUI代码，不用旧图冒充新包。
- 末尾仅更新README/VOICE_INPUT/STATUS和此成功日志，合并前比较必须无运行时代码变化，复核main/PR head/规则后按预期SHA合并，不强推。PR #32可完成Android基础离线语音切片，真实正向麦克风文字确认上屏/编辑纠错、自然语音质量/ARM/三星/蓝牙/耗电及另外三端语音仍未验收。
- PR #33继续推进：已保存9ecdadf（基于bec队列修正的合并候选），testOnly验收APK assets素材、经系统标记核实的预装键盘退出证明及独立API35/36；本机8项Python/语法通过。现代首轮实际失败原文已保留在该PR，不提前宣称新版已通过。产品仍无INTERNET/额外存储权限，权重不进Git/产品APK，测试大包与产品分开归档。
- 四端联网同步、OS密钥托管/配对、永久冲突副本和可恢复UI仍是后续工程；M4–M6保持未完成。没有实际用户服务器/R2部署、苹果签名或购买域名。合并后继续现代验收和这些未阻塞的源码工作，不以本次提交作为整体完成。

## PR #33 现代Android首轮与夹具适配（补充，尚未验收）

- 4e559d7185448b1a39885f40539be8d3e8f7a810 / 40010653869：API28基础作业success，但API35/36两现代作业失败。两ABI下载产物的实际包内哈希/可信目录校验和安装通过；旧reset选择器没有找到com.android命名空间键盘，尚未运行现代输入；模型夹具从ADB创建的Android/data目录读EACCES，未进入现代JNI识别。逐API原始失败摘录保留，没有把这些失败计作产品输入/语音已兼容。
- 后续候选合入bec1701尾块队列修正，保持确定性尾块回归。素材改从单独testOnly验收APK assets流式读取，结果目录由App自己创建；产品不加存储权限、root或debuggable。测试包保留GPL/模型通知，产品APK依然无权重/INTERNET；测试APK和WAV另归档test-harness。
- API28保留AOSP；API35/36在AOSP缺席时只选择pm list packages -s核实的其它预装系统IME，记录精确组件/API/系统证明并真实等待ZapIME服务退出及检查fatal，不跳过退出或任意第三方兜底。本地新增4项选择回归，与4项资源/模型边界共8项通过；Shell/Python/YAML语法及顺序通过，实际新APK/现代运行仍待CI。
- 这是测试夹具与现代平台适配的候选源码，不代表真实SAF、自然语音、蓝牙/耗电、三星/ARM或手势导航验收；M4–M6仍未完成。阶段汇报计数沿用主干顺序，避免两个分支重复累计。

## 现代 Android 完整门禁通过（第29次）

- PR #32已合并main：1e111efd96836e022164cf66d09b00690dfd9e31。PR #33验证运行时代码9ecdadf2567becd3264320d844140539a9afe1a2，Android工作流40015688960整体success：API28作业120627041334、API35作业120633640261、API36作业120633640323。各自两轮实际输入/本机资料/隐私、真实切换并等待服务退出、无app fatal；尾块竞态、可信模型导入、JNI合成中文、60秒样本限制、AudioRecord静音录制/停止、独立Editable的UI及慢宿主取消门禁全部通过。
- API35/36实际选中com.google.android.tts/com.google.android.apps.speech.tts.googletts.settings.asr.voiceime.VoiceInputMethodService，均由pm list packages -s核实是预装系统包；没有跳过退出。原始证明、JNI报告、两门禁exit0、空crash、服务退出和native/UI输出分别保留evidence/android-api35-40015688960/与android-api36-40015688960/；筛选日志保留android-api35-ci-40015688960.log和android-api36-ci-40015688960.log。
- 两个现代artifact已实际下载并逐字节核验：API35 artifact12528789257，2346593字节，SHA256 c902164fbc3f7603088e3fc0cab4ea736ea2795612e0d055eff5b7b9df50b015；API36 artifact12529088847，2346779字节，SHA256 8ea16dc22e5a983684110a2d9e9509f915c5939ed18f423033d621b80660dd62。选存文本证据逐文件SHA见provenance。产品大包12529705129/测试大包12528144734本轮只读元数据，没有再次本机下载校验。
- JNI同一7.843125秒合成PCM：API35模型加载1814ms、含JNI计算1537ms、RTF0.196；API36加载1782ms、计算1422ms、RTF0.181。均配置CPU2线程，不含模型逐项SHA/库初始化、不按实时采音，不是手机首字/端到端延迟或自然语音质量证明。Probe宿主仍targetSDK28；现代OS运行成功不等于现代目标SDK宿主、手势导航、后台/AppOps、蓝牙、ARM/三星已验收。
- 同运行时其它workflow均success：断网CPU40015688969、Windows40015689039、服务40015689009、通用三系统/Apple40015689117。合并主干最终PR #32的文档与补充本轮结果不改变运行时代码；合并前compare确认仅文档/证据。继续录音异常、同步宿主/密钥与永久冲突工程，M4–M6保持未完成。

## 录音策略中断处理（第30次，候选待验收）

- PR #33已经合并main为48996a1b42735e95cb8e93deb7bb8d0963432d5c。后续独立切片在API29+给AudioRecord注册自身录音配置回调并在采音线程复核初始/有界间隔状态，按实际session识别isClientSilenced；API28不调用新API。系统静音时标记终止、跨线程只cancel JNI、停止采音、清理队列，不继续显示聆听或产生可确认结果，不尝试修改权限/AppOps或自动切云。
- 只接受自己的session，首次静音保持终态，close排空正在执行的回调并拒绝迟到回调；采音错误更快终止解码，不把已有排队片段继续算完。UI增加明确系统暂停提示，允许用户显式重录；并抑制错误后迟到的聆听/成功消息。
- 增加确定性session/重复静音/close竞态回归；API29+另检查真实AudioRecord自身active configuration、实际静音PCM及生产monitor的正向流程。前者不冒充系统AppOps负向实测，后者也不是自然语音或真实权限限制中断测试。当前本机8项Python工具/差异检查通过；本机无Java/Android工具链，新增Java/JNI整套CI尚待执行，未预记成功。
- 官方依据为Android Sharing audio input及AudioRecordingConfiguration.isClientSilenced，详细链接与边界见VOICE_INPUT。后续仍需真正竞争录音/后台/AppOps/蓝牙与ARM真机，不完成M4–M6或四端联网。

## 系统录音静音处理通过（第31次）

- PR #34运行时9f5ea2b28adb573a2e1c70888ce74e989e102846全部workflow success：Android40019787217（API28/35/36），共享核/Apple40019787127、Windows40019787068、服务40019787194、断网CPU40019787160。原有双轮输入/本机资料/隐私、JNI合成中文与尾块竞态、录音/独立Editable UI及真实服务退出/无app fatal仍通过。
- 确定性自身session/一次终态/迟到回调/close排空回归在真实测试APK运行通过；API35/36还实际通过生产monitor注册/读取自身AudioRecord active configuration、核对session且isClientSilenced=false、读取静音PCM及关闭，不修改系统策略。原始摘录evidence/android-api35-recording-policy-40019787217.log与API36同号文件。
- 这证明API兼容、真实正向配置观察及状态竞态，不证明真实AppOps/竞争录音/后台限制负向触发和UI提示端到端；自然语音、ARM/三星、蓝牙/耗电仍未验收。末尾只补文档/成功日志，合并前比较必须无产品源码变化。
- PR #35共享失败页日志aa29136已保存并待跨系统CI，本地76集成+1索引单测、fmt/严格Clippy通过；非完整冲突解决或四端联网。接续另一个独立模型发布恢复切片和设置旧文案，不以本次合并作为整体完成。

## 失败密文页持久日志（独立候选，等待验证）

- 在main48996a1上新切片，不改语音PR #34候选。兼容v2辅助表保存严格形状/账号/连续性通过后的失败原wire；整页回滚后明确返回Saved/NotEligible/Failed，磁盘/配额/游标竞争失败不冒充已保存。保留原apply入口与canonical事务行为。
- 增加有界摘要分页、按ID原文校验/读取、原始字节去重（重复失败无写入）、8页/32MiB满额拒绝不淘汰、独立版本1JSON导出/导入、重新AEAD认证重试及显式按ID丢弃。没有解密正文/密钥/凭据进入失败表，没有裸cursor跳转。原有records归档/恢复包仍不含日志，需要另导出并独立保留所需旧密钥；非零cursor页不能直接给空库跳游标。
- 新增真实AEAD的重启/VACUUM/新库恢复、冻结请求与远端冲突同时保存/确认回滚、篡改/账号/迟到页、重复零写入、分页/条数和字节配额/损坏/旧v2保留回归。已经按官方1.97.1清单SHA安装本地隔离Rust工具链，fmt/差异检查通过；本地完整工作区76项集成+1项索引单测、fmt、严格Clippy均通过。首次测试夹具的u64 FromSql编译错误已改为i64；严格Clippy的大错误类型和冗余问号也已修正后完整重跑通过，不把初次失败记成成功。CI三系统/原生/服务尚待新PR。
- 此模块未接四端网络/UI，失败后保存也有进程中断窗口，不是完整持久收件箱或逐记录冲突解决。阶段编号待合入最新主干顺序补记；M4–M6保持未完成。

## PR #35首轮现代API36失败（候选继续修正）

- aa29136 / 40021371732：API28、API35原生门禁通过，三系统Rust76+1/fmt/严格Clippy、Apple原生、Windows、服务和断网CPU全部success；API36在saved_shortcut_ui找不到个人资料按钮，整体失败。该API36的JNI/AudioRecord/完整语音UI随后独立通过，不抵消基础输入门禁失败。
- 实际下载599015字节artifact12530749096并核验SHA256 0f355c0f4fa13fc92b0fb7522dd2c4b523613fba9c60cd34397cd00dda41086c；原始层级只有状态栏，截图全黑，根因尚未确定。失败原文/层级保留evidence/android-api36-journal-failure-40021371732.log和同号hierarchy.txt，不能断言只是按钮滚动问题或已修复产品。
- 新候选合入已验证main f7ab2c2的录音监测，测试入口明确CLEAR_TOP并滚动寻找资料页；失败时在切换输入法前收集有界Activity/window/lastANR/系统日志（严格临时CI保护），另拒绝ZapIME或测试宿主ANR。没有跳过或减少实际Editable、双轮、隐私、语音/真实退出断言；本机11项Python资源/设备/隐私边界、语法及新版独立editor测试Java编译通过（JDK17.0.21/API36r02，不是APK或设备验收），仍待新CI。

## API36重复失败与宿主诊断修正（候选待复验）

- e638abc / 40024147085：API28、API35通过；API36基础输入找不到你好候选，原始层级显示独立编辑器正文nihao而IME组字ao；语音独立完整通过。系统lastANR报告本次启动以来无ANR，不能由此推定没有生命周期重置或产品已修复。下载697721字节artifact12533225477并验证SHA256 e87cba2546b163d0f5934846820008993fd0c35b0110d525eee60667bb5defac，选存原文与逐文件provenance于evidence/android-api36-40024147085/。
- 复核发现外部dumpsys发生在Instrumentation.finish已经退出测试宿主之后；仍保留这些证据并标注时序限制。新夹具在finish前采集有界Activity/window/IME服务/系统日志，并记录只含事件/长度/组字范围的测试宿主生命周期；全局采集仍须受保护脚本传入数字run-attempt标记，不向普通本机设备传递。
- 测试宿主仅在自己的编辑器已served且IME尚不可见时请求显示，避免旧重试在键盘已显示后重复请求；资料页由独立宿主真实Button在前台Activity内正常启动，不用后台Context直接拉起，也不通过shell强制前台或改系统策略。原有按键时序、真实Editable/候选/双轮/隐私/语音/服务退出及ANR拒绝保持；不是已证明的产品组字修复。新版editor测试Java、11项Python/语法/差异检查通过，实际三API尚待新CI。
- 下游PR #37运行时83c5c0a在40025714052的API28/35/36及其它四workflow全部success，含真实Keystore新回归；这仍是该下游源的独立成功，不回改#35的失败历史。后续按依赖保留测试和文档再合并，M4–M6保持未完成。

## 模型发布恢复与设置说明（独立候选，等待验证）

- PR #34已合并main f7ab2c27f85e12f933446fd7f57280b7a89cab29。新切片保留系统录音监测，改为已知固定模型暂存/备份路径：录音worker完整重验APK白名单/SHA/清单后，目标无效时恢复完整暂存，否则尝试有效备份；正常有效目标优先，损坏/取消不得发布。移动中断留下已校验暂存供下次再次验证；不修改权限、vendor或模型固定版本。
- 设置页纠正语音“尚未接入”旧说明，缺目标但有恢复候选时给出未完成导入提示；语音入口允许worker尝试可信恢复，UI不做重哈希。空结果提示可直接重录。新增四类文件系统中断状态回归，没有生产测试后门或伪造识别正文。
- 本机8项Python资源边界/差异检查通过；新增Java/三API整套CI尚待执行。本机Rust1.97.1已经用于另一PR #35的完整76+1/fmt/严格Clippy，不能把这记作Java或APK通过。真实断电、杀进程/SAF、目录fsync和旧UUID残留清理仍未验收/实现。
- 阶段汇报计数按最终主干顺序补记，不在两个候选分支重复累计。四端联网/密钥/配对、逐记录冲突处理、自然语音/ARM/三星和M4–M6仍未完成。

## 较早文档复跑的API35启动失败（补充保留）

- PR #33末尾纯文档e44b985的额外40019068994：API28与API36通过，API35作业120642637284在launch找不到probe-normal；基础输入未执行，独立JNI/静音AudioRecord通过，UI仍停launch，整体失败。原始hierarchy明确显示“Pixel Launcher isn't responding”及系统Wait/Close app弹窗；没有把这轮算成功，也不修改输入断言绕过失败。
- 已下载556228字节artifact12529738875并验证SHA256 6bacb246542d26e47e2b411f77374c1c2bdefedfa6cebd066d9e501b0cf5717f。原始层级与筛选日志保留于evidence/android-api35-repeat-40019068994-hierarchy.txt及android-api35-repeat-failure-40019068994.log。之后9f5ea2b/40019787217的API35完整success是另一个运行，不回改旧失败；尚未声称修复模拟器启动ANR。

## PR #36首轮文案匹配失败与修正（候选待复验）

- 4ca61cf / 40022433152的API28双轮完整输入/资料/真实退出、模型发布状态恢复、真实JNI/录音及确定性回归均通过，但voice_preview_not_committed的停止等待超时，整轮失败。开发者将产品空结果文案改为“没有识别到文字，可重新录音”，遗漏了测试里的旧文案匹配；此次修正同步匹配，保留空结果/成功状态及原独立Editable不自动上屏断言，不缩短验收或把旧失败改记成功。
- 原文保留evidence/android-model-recovery-failure-40022433152.log。新候选同时合入PR #35 e638abc的失败页持久模块、显式资料页测试目标和严格CI的窗口/ANR失败诊断；仍分别跟踪#35/#36，不把尚未通过的候选并入main。
- 已按官方GitHub release SHA256安装本机JDK17.0.21，按Google SDK清单校验API36r02；原4ca三组Java（产品19文件、语音测试1、独立编辑器2）编译通过。合并/文字修正后三组Java再次编译通过，本机11项Python资源/CI隐私门禁及差异检查通过；只记Java编译，不冒充完整APK、模拟器或真机。运行时模型/权重/vendor许可不变。

## 模型恢复组合候选的API36复验（补充保留）

- 0cba4fc / 40024642427的API28/35通过，API36基础资料页切换仍无法显示目标控件，整体失败；API36的模型发布恢复、JNI/AudioRecord/完整语音UI独立通过。旧文案超时已修正，但不能据此将基础输入失败回改成功。
- 已下载845856字节artifact12532243325并校验SHA256 e1e4c24bfa0bde81b1569912b540b2528d63fd644ab007bba3d919cbf942e71f；原文为evidence/android-model-combined-api36-failure-40024642427.log。其现场层级仍是Probe编辑器/键盘，而非期望的设置页；进程结束后外部快照中的MainActivity处于stopped，不能将其当成失败当时的完整状态。新组合带入49d2c7b的前台按钮、实际Insets显示判断和finish前诊断，不更改产品输入/模型代码，待新CI。

## Android同步材料保护（最初候选记录，结果见下节）

- 新增SyncSecrets本机保护原语：AndroidKeyStore AES256/GCM系统随机IV、账号/版本AAD、64KiB有界opaque材料、私有noBackup目录和AtomicFile更新，提交后重新解密核对。损坏/缺密钥明确拒绝，无明文回退或默默生成新key覆盖既有密文；只提供未来显式forget入口，没有生产UI/网络调用方。
- 主线程检查在互斥锁之前，避免误调用等待后台密钥/文件操作；输入worker也不得调用。新增signed-target的真实Keystore往返/nonce/不可导出/篡改/账号隔离/模拟未完成写/持锁主线程拒绝/丢key不重建回归，只用随机测试账号与合成字节并清理自己的别名。
- 本机产品20个Java、语音测试1个、独立编辑器2个源文件编译通过（JDK17.0.21/API36r02），11项Python资源与临时CI隐私边界通过；当时真实三API Keystore尚未运行；后续通过结果见下节，详细边界见ANDROID_SECRET_STORAGE.md；此候选后续按依赖接#36，不擅自把未验证源码合入main。
- 没有接账号/HTTP、Rust密钥导入导出、配对/轮换、加密恢复UI或其它平台密钥库；设备保护密钥不可代替用户恢复材料，SQLite仍含明文业务记录。M4–M6保持未完成，阶段计数待主干顺序补记。

## 同步材料原语的真实三API验收（候选基础）

- 83c5c0a348b9c0291a40ebd0008ff02a1f97792b的五workflow全部success：Android40025714052（API28/35/36）、共享核/Apple40025714138、Windows40025714186、服务40025714146、断网CPU40025714122。三API实际AndroidKeyStore新回归通过：合成材料往返、不同随机nonce、保护key不可编码导出、篡改/账号交换拒绝、未完成AtomicFile写入恢复旧值、持锁时主线程快速拒绝、缺key读写不默默重建，最后清理自己随机测试账号的key/文件。原始摘录evidence/android-api28/35/36-sync-secrets-40025714052.log。
- 模型状态恢复/原JNI/录音/完整UI、基础两轮及真实服务退出在该下游源也通过；不据此回改#35/#36较早API36失败。当前仅合入24e3d9b的测试宿主/诊断更新和其证据，生产SyncSecrets/输入/模型源码没有变化；组合CI另验，间歇失败继续由#38跟踪，仍未接真实账号/HTTP或恢复UI，不能称用户现在已经完成云端同步。

## 接续任务

1. 认证拉取 #31 已验证合并；继续永久冲突副本、失败密文页隔离和归档恢复；不得把未接入宿主的共享模块当作已联网。依照 #27 继续键高/单手、横屏/大字号、常用手势/长按和真机反馈；资料面板已接通，M5 仍未完成。
2. 继续接入客户端：Android 的服务器地址/访问凭据配置、OS 密钥托管、后台 HTTP/TLS 同步与远端认证应用、冲突副本、cursor 原子推进；现有持久上传准备层仍未联网。
3. 用户在服务器执行部署入口后，再验证真实 R2 桶、域名 HTTPS 与服务器环境；不在聊天收取 R2 密钥或把兼容测试冒充真实部署。
4. macOS TIS -50 仍未解决，在可正常激活输入源的登录会话继续定位；Windows/iOS 系统激活、第三方 App 和候选物理触摸仍需实际验收，不猜测签名或授权原因。
5. 接 Android Keystore、Apple Keychain、Windows 受保护存储和加密恢复 UI；核对码配对、根密钥传输/轮换需单独验收。
6. 延续 Android 新视觉到另外三端的真实宿主；补充暗色、大字号、横屏、候选物理触摸与三星真机验收，不能只替换截图。
7. 完成四端个人管理与同步、Apple/Windows 真实应用输入和安全字段、全设备丢失与空服务器重建演练，再做生产部署与签名发布。

未完成项不会因文档、一次构建或一次合成测试而标作整体完成。不创建定时任务替代研发。

## 第32次：失败日志与诊断字节边界

- #35 当前已验证源码 49d2c7b64a874105db8d90180c80d84235c9e781：40028157353 三系统Rust/Apple、40028157457服务、40028157497 Windows、40028157456 CPU均success；Android40028157362的API28/35成功，API36在launch缺少返回键盘失败。不能称全绿。已下载901892字节原始ZIP12533968153并校验SHA256 c9359484a97e054a1e507ecb1b71ab79967547e85e8c8ba5e67092bce5074d39，pre-finish原始层级/服务/宿主生命周期保存在evidence/android-api36-40028157362/。
- 新发现诊断按字符截断会使中文/表情超过256KiB，activity-errors也未采用同一保存边界；现按UTF-8字节有界保存并保持合法编码，仍对完整返回检查应用/测试宿主ANR。只改CI诊断，不改产品输入，不把它称为历史API36失败修复。12项Python资源/设备/隐私/UTF8/早期ANR回归本地通过。新组合门禁待CI。
- 下游#36 24e3d9b与#37 f7c4d96的五工作流全部success，分别包含Android40028368471和40028689427的API28/35/36；不借此把#35旧失败改为成功。#38保持打开。
- #39 基线2c4948c已增加真实编辑器restartInput中途ni→hao回归；修复检查点f8e96e6（后续f0b48b9仅诊断字节修正）已保存远端，不取消基线运行。迁移固定GPL选区跟踪并采用API30初始快照，修复产品的同编辑器组字重开缺口；真实修复CI尚未运行。
- 下一步完成#39实际失败/修复闭环及相关门禁，依次审查/合并#35/#36/#37；继续专用同步worker/账号/恢复UI，不宣称自然语音、ARM、四端联网或用户R2/服务器已完成。

## PR #36 最新完整门禁与诊断合入

- 24e3d9b90787b1c0ad248e020c577b8183bc75f2 的五工作流全部成功：Android40028368471(API28/35/36)、development40028368520、service40028368415、Windows40028368424、offlineCPU40028368390。前述原生模型状态、JNI/录音、语音UI、双轮真实Editable及真实服务退出均保留；旧失败不重标。
- 当前仅合入#35 ca791dc的UTF-8诊断字节修正、已验证原始失败现场和状态。实际git diff确认三组Android产品/voice测试/editor测试完全等同24e3d9b；新增12项Python边界源码等同已通过ca791dc。新组合工作流由CI确认，尚不称本新head全部通过。
- #35仍待门禁，未合并/未改main；自然语音/ARM、真实断电/SAF、四端联网/恢复UI和生产部署仍未完成。

## PR #37 最新完整门禁与基线合入

- f7c4d963a53d810c701123d6778446cb949e8d26的全部五工作流success：Android40028689427(API28/35/36，实际Keystore/模型/语音/两轮原生/真实退出)、development40028689250、service40028689316、Windows40028689324、offlineCPU40028689395。83c5c0a的较早全绿与原始Keystore日志继续保留；不改写#35/#36旧失败。
- 当前合入#36 ac54e15，仅带入#35的UTF-8诊断限制、12项脚本回归、原始失败现场和文档；实际比较Android产品/voice测试/editor测试完全等同已通过f7c4d96，没有对未修改Java重复制造本地验证结果。新组合门禁待CI。
- 保护原语仍无生产账号/HTTP/UI调用，不等于已完成云同步或可恢复密钥体验；自然语音、ARM和真实用户R2/服务器仍未完成。接续#39确定性组字重启修复/真实红灯，再按依赖门禁合并。
## 第34次：有界失败密文页日志完成相关门禁

- #35运行时ca791dcde2c14916c5884babded94de00648630c全部五工作流success：Android40031824174(API28作业120681663246、API35 120684926751、API36 120684926781)、development40031824204、service40031824230、Windows40031824166、offlineCPU40031824186。含真实双轮Editable/隐私/本机资料/系统IME退出、JNI合成中文/录音/语音UI、三系统Rust76集成+1索引单测/fmt/严格Clippy及Apple原生、真实PG/S3/race/容器/安装重跑/全新DB另一空桶和AEAD恢复。精确现代API日志摘录另存evidence/android-api35/36-journal-40031824174.log；摘录不冒充下载了完整artifact。
- 本次末尾仅补成功原文/状态，不改变已通过运行时代码。已核实main规则与PR审查线程，按预期head合并；实际merge SHA以GitHub为准。该切片实现密文失败页的有界持久保存/导出/重新认证重试，不是完整冲突解决/持久下载前收件箱或四端HTTP/UI接入。
- 旧API36的saved_shortcut/nihao→ao/工具页失败全部保留，单次当前成功不证明这些已全部修复，#38继续打开。#39修复前API35/36的中途重启ni丢失已实际复现，修复候选5937311仍待现代API结果；#36/#37后续组合继续各自门禁，#40另行Windows注册/进程激活实验，不借用本次通过冒充真实App输入。
- 下一步依序合并通过的依赖切片，完成#39修复正反例与实际输入闭环；继续四端宿主同步/恢复/配对和真实平台输入。未部署用户服务器/R2，未验收自然语音/ARM或正式签名，M4–M6未完成。

## 模型发布恢复完成组合验收（第34次补充）

- #35已合并c51a4c6dc7af9114f6c25dbe43a8cb037ab14dd3。#36运行时ac54e155ef5aefd1fc4d40aea8fa77e8df39c604的五工作流全部success：Android40032091147(API28/35/36)、development40032091163、service40032091185、Windows40032091157、offlineCPU40032091179。模型发布中断状态的恢复/拒绝、原JNI/录音/语音UI及两轮实际Editable/真实退出均通过，现代API原始摘录另存同号model-recovery日志。
- 最后仅合入main的文档/证据与本结果，产品/测试/CI源码必须与ac54e15逐文件一致；不把新末尾文档提交当作另一次已经跑完的CI。按已通过运行时和无源码差异审查合并，实际SHA以GitHub为准。
- 旧失败日志不删除；没有真实断电/杀进程/SAF、自然语音或ARM承诺。后续继续#37本机保护材料与#39组字重启闭环。

## 本机同步材料保护完成组合验收（第34次补充）

- #35已合并c51a4c6，#36已合并be0211003b065b06f24656f9327dcd7889fd42c9。#37运行时4a7542aaf8062858116567d42dcaf9522e623c98全部五工作流success：Android40032429113(API28/35/36)、development40032428857、service40032428912、Windows40032428910、offlineCPU40032429070。三API真实Keystore和原模型/语音/两轮实际输入/隐私/系统退出均通过，原始摘录保留于同号sync-secrets日志。
- 最后只合入已合并main的文档/证据与本结果；产品/测试/scripts/.github/crates均与4a7542a逐文件相同，不将末尾文档提交冒充新完整运行。按验证代码和无源码差异审查合并，merge SHA以GitHub为准。
- 这是专用worker的保护原语，尚无生产账号/HTTP/UI调用；不生成E2EE根密钥，不代替用户恢复包，不是全库加密，也不证明硬件Keystore或真实断电。继续#39标记交接/组字恢复与#40系统profile实际定位，不把前者首轮失败改为成功。

## 第35次：组字交接分API结果与真实命令观察

- main已合并#35 c51a4c6、#36 be02110、#37 4f407fe5321bfbd312c4db65bfe021c81d84aced。#39运行时73a6722在Android40035244582的API28/36完整成功，API35续输缺少你好而失败，整体failure；其它四workflow success不抵消它。API36实际执行同一源码中的重启你好、同长xx反例、只移除标记后ni好、移动光标后好ni，以及两轮旧功能/隐私/本机资料/语音/真实退出。旧候选记录完整归档于history/STATUS-restart-73a6722.md，原历史失败和来源不删除。
- 已实际下载并校验API35 artifact12537151892，845286字节，SHA256 f0048fe50d08a56da52dd497b360f2965a58922594d401c3efbaacf3706e57eb；API36 artifact12537925198，2438972字节，SHA256 730b505b9b8fccefbc344b6bb8062894fb0ea5568ba2af267c9065c8a0ed4aca。API35现场host=nihao、IME=o，最后starts4/rests2/decision=selection_not_owned。完整原文件已在本次环境取证，但随后环境断连；本提交先保存精确原始作业摘录与ZIP元数据，不能声称仓库已附这两份ZIP的全部现场文件，恢复环境后补齐。
- App新IC创建和全局idle不能证明IME已处理重启；旧ni UI也可能让检查提前返回。独立wrapper现在只在真实组字/结束/提交操作后记录连接序号与操作类别，等待最新IC实际收到IME命令，再验证ni和续输。没有改产品或假造结果，正文/双轮/隐私等断言保留。这是正常完成交接后的功能验收；交接期间快速输入风险仍单列#38，不把等待完成当作它已修复。
- 两项独立editor Java已在断连前以JDK17/API36编译通过（原source8/deprecation警告）；远端保存同样的观察修改并由CI重新编译，尚未预记设备成功。此次对73a6722的产品/core/scripts/workflow零改动，main的额外差异只有已审阅文档/证据。
- Windows#40目前注册/GetProfile/身份/语言/enabled成功，但category字段为零且专用成员枚举也尚未证实注册；先保持草稿，继续区分缓存与实际持久化。四端HTTP/账号恢复UI、自然语音/ARM、用户R2/服务器及正式签名均未完成。

## 真实命令观察首轮与批编辑边界（候选）

- 4bc3a86 / Android40037719008的API28作业120701178041在launch等待“最新创建的连接有命令”失败；原生模型/Keystore/JNI/录音/语音UI随后独立通过，不抵消基础输入失败。原始作业摘录另存android-served-observer-failure-40037719008.log。此观察假定每个创建的wrapper都会成为served连接、且空初始化的finish一定跨进程，不足以作为可靠前提，不能放宽正文断言或把它改为成功。
- 现在将解码器结果中的commit/compose/finish及重启恢复region置于真实InputConnection.beginBatchEdit/endBatchEdit之间，使应用按批接收，避免中间编辑状态过早回报；这是标准编辑协议，不插入测试文本。独立wrapper观察真实endBatchEdit，连空初始化也有明确批边界。观察只要求编号晚于重启前的一条实际served新连接完成操作，不要求所有可能被弃用的创建连接都被使用。
- 保留全部ni重启续输/xx/标记移除/光标移动/两轮/隐私/语音/真实退出断言。新失败消息仅附无正文的创建/命令序号以便继续诊断。当前计算环境仍不可用，新批编辑产品代码尚未本地编译；必须等真实CI编译和设备结果，不借用73a6722 API36成功冒充本候选通过。

## Android 组字重启：最终实际验收（PR #39）

- 实际测试代码 2931198d81cdc60f7e3ee12956b6d576b78ba692，树 e342edacc456f5728317c868c281d2fd0039c653；没有用重跑同一失败来挑选一次绿。旧基线、首轮修复、73a6722 的 API35 失败和 4bc3a86 的观察条件失败均保留。
- Android 40038914738 完整成功：job120705130839 双架构产品 APK/测试 APK 编译、JVM、API28 两轮；job120708073247 API35、job120708073316 API36 均完整两轮真实独立 Editable 输入及切回系统 IME 后无 app fatal 的服务退出。三个 API 的独立 JNI 合成语音/静音 AudioRecord、预览/取消/隐私 UI、模型恢复及实际 Keystore 验收同样通过。原始精确任务选段见本次三个 composition-restart 日志；完整产物在 Actions。
- API35/36 实际覆盖正常 ni 重启续输你好、同长外部改文拒绝旧会话、无重启丢失标记和外部移光标保留正文反例；API28 保留既有重建路径，源码条件跳过 API30+ 专项。测试公共 PASS 文案包含 API30+ 描述，不能据此误报 API28 执行了该专项，证据头已明确注释。
- 其余四条工作流全部成功：通用 40038914755（三系统 Rust/fmt/严格 Clippy、Apple 构建与原生 iOS 模拟器测试）、独立服务 40038914806、Windows DLL/COM/引擎基线 40038914779、离线语音 CPU 40038914838。
- 产品编辑按标准 begin/endBatchEdit 封装，测试观察真实新 served connection 收到操作，不再将仅创建的 speculative wrapper 算成必须使用的连接。最终文档/证据提交将用 compare 验证与已测源码/工作流完全一致，不冒充新源码已运行。
- 边界：交接完成后的组字保留已验证，不代表交接期间快速输入和 #38 所有间歇失序都已解决；尚无 ARM/三星真机、自然语音准确率、苹果系统键盘激活、Windows 实际上屏、签名或用户云部署。M4–M6 未完成。

## Windows 系统注册仍受阻（#40/#41）

- ee32f52 /40038009396 新建 COM 管理器看不到刚注册的 profile；90cbbdc /40039850997 的独立只读子进程证实 HKCU COM 及 HKLM TIP 存在、键盘类别成员存在，但 GetProfile E_FAIL。session2、可见窗口站；不能无证据认定 headless、签名或权限为根因。两轮均注销清理通过，整体失败，实际激活/应用上屏尚未进入。
- dc457ed845f33a7ef1cdf5400d2f588478f4895d 新增只读完整语言 profile、合并 COM 与旧接口元数据诊断，Windows 40040289549 正在执行；不提前记为通过。不修改生产注册或以取消类别门禁凑成功。
- 本地执行环境不可用，新的代码经 GitHub 保存并由真实 CI 编译测试；没有本地新编译或设备测试结论。所有未合并候选仍可追溯，后续先看 #41 诊断结果再修复；另继续 #38 快速输入及客户端真实账号/同步/恢复流程。

## Windows 语言配置差异：待验证夹具

- 主分支已合并 Android #39：57ead31610f32230808d12aa52fee3727125927d；五条工作流通过的实际代码仍为2931198，末尾只补证据。API28/35/36完整结果保持，不回退源码。
- dc457ed / Windows40040289549，job120709510735 实际编译/守卫通过但系统探针FAIL。独立子进程确认完整HKLM语言profile存在、合并COM存在；旧接口描述S_OK且非空、启用S_OK且true、键盘类别存在；当前语言0409，GetLanguageList只有1项且不含0804。新接口GetProfile仍E_FAIL，注销清理通过。精确选段已保存。
- 这证明既有注册数据已落盘，但尚不能证明缺中文是全部根因。新增Windows PowerShell夹具只在受保护临时CI中复制原用户语言列表、末尾追加zh-CN，运行原探针，并在finally恢复/比对原语言/输入法/拼写/手写元数据。脚本和Python同样验证守卫，新增真实self-hosted拒绝反例，120秒超时明确不宣称恢复完成。不安装语言包、不改生产注册或放宽GetProfile/category/激活断言。
- 此提交以main57ead31为第二父合入，保留新的Android源码与证据；Windows候选仍草稿。当前本地环境不可用，新增PowerShell/Python尚无本地运行结果，以真实CI为准。#41继续跟踪，不把测试环境前置设置当生产修复或真实App上屏。

## Windows 实际布局与焦点前置验证（候选）

- 7099a24 /40040986359 的自托管守卫和语言还原通过，标签检查失败，未进入C++；f38d6ce /40041268992 已通过规范标签检查并运行C++，但TSF语言列表仍缺0804、GetProfile E_FAIL。整体失败，清理及语言恢复通过，精确日志已保存。
- 新代码按Windows8+官方前置条件创建自有空编辑窗口并验证真实键盘焦点，把已有布局/thread manager准备移到注册/查询之前；系统拒绝焦点即失败，不强制、注入输入或改生产注册。只有本次真正新增的HKL才卸载，防止API回退到原英文布局时误删原布局。窗口/旧布局/profile/原语言均须恢复，否则失败。
- 此候选尚无实际构建/运行结果；当前本地环境不可用，以真实Windows CI为准。未进入实际应用上屏测试，#41仍未解决；Android #39 主分支57ead31的完整通过保持。

## Windows 独立进程运行时初始化：待验收

- 5b073ff /40041883760 job120714625380 实际编译及两层守卫、中文用户列表、自有窗口焦点/线程/0804布局准备通过，父进程注册后GetProfile S_OK；原子进程仍为英文且GetProfile E_FAIL，整体FAIL。所有注册/线程/原profile/窗口/用户语言恢复通过，精确选段保存。本轮证据不支持“完全没写入profile”或“不能取得窗口焦点”的笼统结论。
- 新子进程模式在独立TSF线程中选已有中文布局、调用ChangeCurrentLanguage并复查，再执行同一profile/enabled/category门禁；保留原--query-only基线。它不注册/加载新HKL/改用户语言/显式激活ZapIME，可能由系统加载默认文本服务；还原语言/HKL和Deactivate须成功。父进程提前在确认目录不存在后承担本轮临时产品资料清理责任，覆盖隐式加载路径。
- 产品注册仍未修改；候选尚无新CI结果，#40草稿/#41开放。未实际Activate本产品或应用上屏，没有本地环境/桌面验收；Android已合并完整结果仍为main57ead31。

## Windows 系统COM与权限诊断（尚未解决）

- 1546673 /40042421336 job120716323545 实际编译及已有夹具通过；新子进程线程管理器激活S_OK，但ChangeCurrentLanguage(0804) E_FAIL，当前语言0409，GetProfile E_FAIL。父进程当前语言准备后可查询，整体仍FAIL。子/父线程、语言/HKL、注册/profile/窗口和用户语言列表恢复全部通过。原始精确选段本次保存。
- 新候选将实际系统COM解析的HRESULT提前记录并保留后续严格断言，补充只读TokenElevation与固定EnableLUA策略元数据。没有修改UAC、权限或HKLM COM，也没有把HKCR存在视为已可加载。微软的管理员/UAC条件只作待核对假设，不伪造根因。
- Windows候选仍草稿/#41开放；产品源码未修改，尚未进入真实App上屏。当前本地执行环境再次确认不可用，改动经GitHub保存，等待真实Windows CI；Android主分支57ead31已通过的源码/证据保持。

## Windows 独立前台窗口上下文候选

- 3597ecf /40042896277 job120717835154 实际系统COM解析S_OK，elevated=1但EnableLUA=1；不支持管理员/UAC关闭忽略HKCU的候选解释，不扩大注册范围。父GetProfile成功，子ChangeCurrentLanguage E_FAIL，整体FAIL，清理均通过。精确日志已保存。
- 新候选提取并复用自有焦点窗口，让独立子进程同样具备实际前台EDIT和TSF上下文；父进程等待时处理有界自身窗口消息，保持原15秒截止。拒绝焦点、WM_QUIT、超时或还原失败仍失败，没有强制前台/注入按键/修改生产DLL。
- 尚无新构建或成功运行结论，#40草稿/#41开放；当前本地环境仍不可用，后续看真实Windows CI。Android主分支57ead31的完整通过结果保持。

## Windows COM作用域反事实诊断（仍保留原失败门禁）

- 9d54d2a /40043429539 job120719532486 编译/守卫/父子实际焦点通过，子语言切换及还原API E_FAIL，child_runtime_cleanup=FAIL；父注册/profile/窗口及原用户语言清理通过。整体FAIL，原始精确选段已保存，不能谎报所有清理成功。
- 新候选仅在正常独立进程门禁先失败时，且HKLM自身CLSID根不存在，创建同DLL/Apartment的临时机器COM对照；仅取得新建根才可删除，结束/失败后必须验证已清。原childVisible及require不改，对照成功也不能让原产品路径变绿。生产注册源码、UAC与默认输入法均不改。
- 这是隔离CI的受控作用域实验，不是产品安装器，尚无新结果；#40仍草稿、#41未解决。当前本地执行环境不可用；Android主分支57ead31仍为已验证交付，不声称四端完成或用户云已部署。

## Windows COM对照未解决，补充环境清单

- c230978 /40043998136 job120721373214 机器COM作用域对照创建成功，但原产品和对照独立子进程查询均失败；试验HKLM根清理并核查PASS。没有证据支持单独扩大COM范围即可解决，生产注册仍不改。子语言恢复API失败、child_cleanup FAIL，父注册/窗口和用户语言清理PASS，整体FAIL；精确选段已保存。
- 最新源码移除自动HKLM COM对照（原c230978及日志保留），仅补中文Basic组件状态/同会话ctfmon数量只读清单，不安装或启停系统组件。子语言清理先读取原状态，已精确一致则不重复请求切换；否则必须成功切回并精确读回。原产品所有成功门禁保持。
- 当前本地环境不可用，没有本地新构建或Windows完整中文桌面/实际App上屏证据。#40仍草稿、#41未解决，等本轮实际CI后保存检查点；Android已合并main57ead31完整结果不回退。
