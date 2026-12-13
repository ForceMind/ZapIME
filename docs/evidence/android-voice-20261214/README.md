# Android 开发包与语音模型评测 · 2026-12-14

## 可安装候选

[开发包](https://github.com/ForceMind/ZapIME/actions/runs/49147832566/artifacts/16690962515)来自 [#135 的构建任务](https://github.com/ForceMind/ZapIME/actions/runs/49147832566/job/151187556711)。PR head `edaa0dfe09d0b2ab72a75221be02b6044f499613`，实际检出 `5cfae6669ea1f8ef9df3b0e09ad1b8e6fcfdf957`。整包 ZIP SHA-256 `fc2ffa618a5e4484deb5d72b49efbbfb0b2a7c939b0c2a73380a4f6650f5218a`。

| ABI | 字节 | SHA-256 |
| --- | ---: | --- |
| arm64-v8a | 58848199 | `af19c89495356aeb05b52b06ddaf7a6fc978e40170b815f2cd2bda3826c9867c` |
| x86_64 | 60163290 | `43e3fb584d9fa8efac14ae11ceb2bca76d2f552f3b5dfa0bb4fcd19fa2ae4562` |

[下载后核对](apk-check.log)包括 v3 签名、内容摘要、压缩包 CRC、解压后 ELF 对齐、JNI 导出和模型资源。两包开发证书 SHA-256 `265c1a76e40b98cd90f95bcd92f469e2f11a237c38a58dde6ab97ab5c330eb61`。与 11 月候选包证书不同。若旧版有数据，请勿直接卸载。新安装建议只使用独立测试设备或环境，另存个人资料和恢复材料。

本次 API28 x86_64 模拟器两轮系统输入及退出通过，语音测试通过。[X-ASR 原报告](api28-xasr.json) 是合成 PCM 解码。安装包包含手动首次发布入口。后续提交 `6708047` 增加的第 16 项同步 JNI 场景须另验。首次发布全链路、API35/36、真实手机、长期升级签名和稳定发布不由此证明。

## 独立模型试验

[首轮](https://github.com/ForceMind/ZapIME/actions/runs/49148133815/job/151188525420) 和 [复测](https://github.com/ForceMind/ZapIME/actions/runs/49148780687/job/151190592147) 在网络隔离的 CPU 进程运行相同的 Qwen3-0.6B Q8_0 模型与 24 条固定合成输入。权重及二进制摘要见 [首轮报告](qwen-first.json) 与 [复测报告](qwen-recheck.json)。首轮 source 字段为空，任务日志记录检出 `2e67696477942b6ab4b4995d5363bea565af79d6`，复测检出 `73f834ec5f9238e6e505a7aacdb3200f90a07db8`。

两次均有 19 条保留全部指定片段。新增范围检查将 repeat-001、neg-001 从放行改为拒绝，放行总数从 20 降到 18。复测放行的 18 条均保留标注片段，另有 1 条保留片段但触发数字检查。字面保留不保证意思相同。以上不构成真实用户准确率或 Android 性能证据。本页 APK 没有启用 LLM 改写。
