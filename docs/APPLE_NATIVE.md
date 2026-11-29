# Apple 原生开发宿主

本目录对应真实 InputMethodKit 宿主和 iOS 自定义键盘扩展。当前阶段为离线、不学习的开发预览，不包含个人数据管理、同步、云剪贴板、签名发行或公证。编译及桥接测试和“系统启用后在其他 App 实际输入”是不同验收项，最新结果见 STATUS.md。

## macOS

需要 macOS 13+、Xcode 命令行工具、Rust 1.97.1、Python 3。运行：

```sh
bash scripts/build_macos.sh
```

输出 `target/macos/ZapIME.app`，只包含构建机器架构，使用 ad-hoc 开发签名，不能视作公证发行包。将该 App 复制到当前用户 `~/Library/Input Methods/`，退出并重新登录后，在系统设置的键盘输入源中添加闪电输入法。不要覆盖同名已安装版本前未经备份就删除资料。删除 App 可卸载宿主，资料目录 `~/Library/Application Support/org.zapime.inputmethod/` 单独保留。

全拼字母组字、空格选择首候选、数字 1–9 选词、回车提交原编码、Esc 取消、退格修改组字，Shift+Space 切换英文直通。候选浮窗暂为文字列表，未实现鼠标选词和翻页。默认关闭学习与个人数据，安全输入由系统边界处理。本版本不调用网络、剪贴板、辅助功能或语音权限。

Bundle ID `org.zapime.inputmethod.ZapIME`，输入源 `org.zapime.inputmethod.ZapIME.Hans`。连接名遵守上游记录的 `<BundleID>_Connection` 约束；不会注册水杉的输入源或复用其资料目录。

系统输入实验见 [PR #12](https://github.com/ForceMind/ZapIME/pull/12)。它只在临时 GitHub runner 中注册测试输入源，对独立 Cocoa 编辑器派发合成按键；拒绝在本地用户会话运行或覆盖现有安装。首轮 macOS 15 Intel CI 编译、注册/启用成功，但 TIS 选择返回 -50，未到达输入断言。该失败不计为系统输入通过，后续轮次结果以 STATUS.md 为准。固定上游也记录了新输入源登记和当前登录会话缓存的限制；不能把注册返回 noErr 当成可以选择或已经完成输入。

第二、三轮显式启用父输入法、再次启用子模式、启动 IMK 并从最新已启用列表重新取源，第三轮 30 次选择仍为 -50，原因未解决，没有验证重新登录能修复。相关失败保留在 docs/evidence。独立 PR #13 已将 MACOSX_DEPLOYMENT_TARGET=13.0 传给 Cargo 的原生依赖构建，解决 runner 版本与宿主声明不一致的编译警告；ARM 和 Intel 构建通过不等于 macOS 13 真机运行验证。

### 系统输入接续验收

同一独立 Cocoa 编辑器先实际切换到另一款内置 Apple 布局，读回 TIS 和编辑器各自的状态。优先选已启用的布局。只有在 GitHub 托管的一次性 runner 上才允许临时启用一款固定内置布局，随后核对原输入源和启用状态已恢复。没有可用布局时记录该对照缺失。

使用同一窗口核对 ZapIME 在 TIS 的启用及可选状态、Cocoa 是否列出该输入源。TIS 选择只发一次，分别读回 TIS 和编辑器。两处都选中后才验收真实组字、空格选词上屏、英文直通和退格。原输入源和本轮启用项的恢复单独记录。[系统探针草稿 PR #12](https://github.com/ForceMind/ZapIME/pull/12)

当 TIS 返回 `-50`、原输入源未变且目标仍可用时，在同一个聚焦编辑器中用 AppKit 的 `selectedKeyboardInputSource` 做一次独立选择对照。TIS 和编辑器均实际切换后才继续输入断言。该对照保留原 TIS 失败状态。[AppKit 输入源属性](https://developer.apple.com/documentation/appkit/nstextinputcontext/selectedkeyboardinputsource)

首轮跨进程复验让注册进程登记并退出，编辑器进程随后读取系统登记、启用并选择。后续隔离复验由准备进程登记和启用父项及拼音模式，新的编辑器进程先核对两项启用状态，再执行原选择和试打验收。退出后第三个进程核对原输入源和两项原状态。进程都属于同一系统登录会话。将启用与选择放进不同进程，是根据公开项目报告的 TIS 状态缓存现象设计的诊断。[青简输入源实现说明](https://github.com/qingjian-team/qingjian/blob/main/docs/design/architecture.md)

启动诊断记录系统打开的实际 bundle 和选择前后的进程存活。只有隔离托管 runner 在编辑器失败时才收集短时系统日志，限定到 ZapIME 标识及相关进程，保留最接近失败的最近记录。找不到可见日志时仍保留编辑器原结果。[Apple 系统日志接口](https://developer.apple.com/documentation/os/viewing-log-messages)

**2026-11-29 · macOS 15 Intel 托管 CI。** 固定 PR head `edb4267a248caacb41e4240057d4d34a72b67d95`，实际检出 `1acfa1c3a5c61ab55746a7172bbcc376833c117d`。原生开发包已构建。独立 Cocoa 编辑器成功从 `ABC` 切换到 `U.S.`，TIS 和编辑器同时确认，再切回 `ABC`，并读回 `U.S.` 已禁用。ZapIME 出现在启用列表中并显示可选，Cocoa 也列出该输入源。一次选择返回 `-50`，TIS 和编辑器继续报告 `ABC`，退出码 `78`。原输入源及本轮启用项恢复通过，组字和选词未执行。[CI 作业](https://github.com/ForceMind/ZapIME/actions/runs/46287044724/job/141421946699) · [日志原件](evidence/macos-input-ci-46287044724.log)

**同日 · AppKit 选择复验。** 固定 PR head `eafd7970dec9288bb055356e918836f5cef8a0e2`，实际检出 `4d8e63004b893d5e2490026407c41ff7e6ecfcec`。原生构建、内置布局实际切换及恢复仍通过。ZapIME 在 TIS 和编辑器里仍可选，TIS 选择仍返回 `-50`。复验激活了实际输入框的 AppKit 上下文，设置目标后窗口保持聚焦，系统和编辑器都继续报告 `ABC`。恢复检查通过，本轮仍止于选择。下一次用独立的新登录会话和系统输入菜单复验。[CI 作业](https://github.com/ForceMind/ZapIME/actions/runs/46288232288/job/141425652775) · [日志原件](evidence/macos-input-ci-46288232288.log)

**同日 · 跨进程登记复验。** 固定 PR head `d05a5b18ec8b8224d10417df9ef52d6c228968dd`，实际检出 `6e1edcc13cbdfb6909798e74d9657aa6da37906b`。登记进程 `7092` 返回 `0` 并读到 ZapIME。它退出后，独立 Cocoa 编辑器 `7109` 在调用任何登记 API 前就能读到目标源。内置布局切换和恢复通过。ZapIME 仍只到启用及可选状态，TIS 返回 `-50`，AppKit 复验继续报告 `ABC`，两次恢复读回均通过。组字及上屏仍需新的图形登录会话验收。[CI 作业](https://github.com/ForceMind/ZapIME/actions/runs/46289078462/job/141428296036) · [日志原件](evidence/macos-input-ci-46289078462.log)

**同日 · 启动状态复验。** 固定 PR head `d0a013b630f55255819b9e50f91c440635019179`，实际检出 `8e452f331d21669ec3d6625d26224f6ac4772e7b`。系统启动的是目标 bundle，进程 `18669` 在选择前后都存活。TIS 仍返回 `-50`，聚焦窗口的 AppKit 复验仍是 `ABC`，设置恢复成功。系统日志查询成功，命中 102 行并保留按上限截取的前 40 行。已保留的片段记录登记、打开和进程跟踪，选择失败原因和 InputMethodKit 客户端连接状态仍未确认。组字、选词及退格未执行。[CI 作业](https://github.com/ForceMind/ZapIME/actions/runs/46290723375/job/141433488994) · [日志原件](evidence/macos-input-ci-46290723375.log)

**同日 · 父输入源状态。** 固定 PR head `4372a1e17667c2f7aa122a30bad00aa5fd977b11`，实际检出 `0a36a2f9fd29b7ad06d1dcfa06d3bfbca383bb50`。父输入源和拼音模式的启用调用均返回 `0`。新编辑器读到父输入源仍禁用、拼音模式已启用，因此本轮在发起选择前停止。第三个进程确认原输入源及两项初始启用状态均恢复。补验仅对这个具体状态等待 5 秒，以新的进程补启用一次，再由新编辑器严格读回两项状态。继续选择时仍要求真实组字及候选上屏。[CI 作业](https://github.com/ForceMind/ZapIME/actions/runs/46291630491/job/141436311470) · [日志原件](evidence/macos-input-ci-46291630491.log)

**同日 · 单次补启用。** 固定 PR head `7e413f84e25c9958100a49bbc3753318e03c9735`，实际检出 `e3529319b7cc68ee434db45fa9fa923eb2e377dc`。等待 5 秒后，独立进程补启用两项，调用仍都返回 `0`。新编辑器第二次读到父项禁用、拼音模式启用，退出码 `79`，选择及组字验收均未执行。第三进程确认原输入源和启用状态均恢复。限定范围的系统日志查询没有匹配项。下一轮需要新登录的 macOS 图形桌面，按下方系统设置和 TextEdit 路径验收。[CI 作业](https://github.com/ForceMind/ZapIME/actions/runs/46292298583/job/141438383502) · [日志原件](evidence/macos-input-ci-46292298583.log)

同一会话能实际切换内置布局，下一次在干净的 macOS 测试账号先放入开发包，再退出账号并重新登录。通过「系统设置 → 键盘 → 文本输入 → 编辑」添加闪电输入法，从系统输入菜单切换后在 TextEdit 的空文档输入 `nihao`，检查标记组字、空格选出「你好」、英文输入和退格。最后切回原布局并只移除本轮测试输入源，记录系统版本、架构、实际结果及恢复。该步骤用于区分首次启动会话与输入源配置问题，根因尚待确认。

Apple Silicon 上优先使用实际检出 `6e1edcc13cbdfb6909798e74d9657aa6da37906b` 的开发归档，与上面的 Intel 跨进程验收使用同一源提交。macOS 26 ARM64 上 InputMethodKit 构建、ad-hoc 签名包打包和上传成功。解压外层归档后使用 `ZapIME-macOS-development.zip`，现场记录源提交和架构。外层 ZIP 的 GitHub SHA-256 为 `4d92e099c8ae32cfc8845c314fe4b6e0dd2965dcf2b3d994547baef3418c8c27`，预计保留至 2027-02-27 17:20 UTC。新登录会话、实际输入及正式签名仍待验。[Apple Silicon 开发归档](https://github.com/ForceMind/ZapIME/actions/runs/46289078461/artifacts/15322185487) · [构建作业](https://github.com/ForceMind/ZapIME/actions/runs/46289078461/job/141428585174)

## iOS

需要 Xcode、XcodeGen、Rust 与 Python。运行：

```sh
bash scripts/build_ios.sh simulator
```

输出 `target/ios-xcode/Build/Products/Debug-iphonesimulator/ZapIME.app`，包含真正 `com.apple.keyboard-service` 扩展。生成的 Xcode 工程不提交仓库。CI 自动选择已有 iPhone 模拟器，实际运行打包词库的 Swift/Rust 桥接、专用线程和真实键盘控制器的文本代理通知重入测试（3 项）；这些测试不代表已在系统设置中启用键盘或完成其他 App 的输入验收。模拟器脚本先执行 build-for-testing，CI 再 test-without-building，结果按 run/attempt 唯一路径保存。

```sh
xcrun simctl install booted target/ios-xcode/Build/Products/Debug-iphonesimulator/ZapIME.app
xcrun simctl launch booted org.zapime.ios
```

在模拟器/设备系统设置 → 通用 → 键盘 → 键盘 → 添加新键盘中启用闪电输入法。无需允许完全访问；离线资源随扩展打包。系统安全字段和部分不允许第三方键盘的 App 会使用系统键盘，不能绕过。

`bash scripts/build_ios.sh device` 只检查设备架构的未分发签名构建。真机安装需在生成工程中配置自己的开发团队和签名身份，通过 Xcode 的正规签名流程运行；脚本不自动注册 Apple 账号、申请证书或发布到 TestFlight。

App ID `org.zapime.ios`，扩展 ID `org.zapime.ios.keyboard`。当前扩展资料位于自己的沙盒，不启用 App Group，主 App 和扩展暂不共享个人资料；后续 M2 将加入受控共享容器和密钥管理。

## 共享 ABI 和许可

`platforms/common/zapime.h` 版本 1 采用有长度的 UTF-8 JSON。句柄只在创建线程有效，缓冲区必须原样交还一次；不能跨线程使用会话，也不能把 serial DispatchQueue 等同于固定操作系统线程。iOS 用专用 Thread 驱动；焦点代次不匹配的迟到结果不会上屏。macOS 使用 IMK 本地同步调用，不等待网络。

引擎、词库来源与 GPL/第三方声明保留。构建产物包含 LICENSE、third_party 和当前目标非开发依赖许可清单；不包含上游账号、社区、语音服务或品牌素材。新宿主参考了固定 MSIME 的 IMK 生命周期和 iOS 扩展配置约束，未改写 vendor 子模块。
