# 闪电输入法 · Windows 设置中心与剪贴板快捷浮窗

2026-12-29 · 待确认视觉方向

[打开 19 页效果图](Windows-Blue.pdf) · [查看总览](overview.png) · [查看视觉规范](19-standards.png)

这份静态稿覆盖设置中心的十个主页面和剪贴板快捷浮窗。图中账户、设备、词库、剪贴板记录和同步状态均为示例。版本号借用现有开发版，页面布局和跨输入法快捷键尚未实现。当前版本操作见 [Windows 使用说明](../../WINDOWS_NATIVE.md)。

## 看图顺序

| PDF 页码 | 画面 | 重点 |
| --- | --- | --- |
| 01 | [常规](01-general.png) | 左侧按用途分组。输入预览用组字和候选展示当前效果。 |
| 02 | [剪贴板管理](02-clipboard.png) | 自动记录、搜索、最近、已置顶、收藏、全文与到期提示。 |
| 03–04 | [浅色浮窗](03-quick-light.png) · [深色搜索](04-quick-dark.png) | 保留列表与预览的方位，突出粘贴。右上角可找到管理入口。 |
| 05–08 | 外观、[深色外观](06-appearance-dark.png)、[快捷键](07-shortcuts.png)、隐私 | 主题预览、候选字号、组合键和隐私状态。 |
| 09–11 | 个人词库、常用短语、编辑短语 | 对齐搜索、行操作和编辑框。 |
| 12–16 | [账户与同步](12-account.png)、登录、注册、首次同步、设备管理 | 服务器、密码长度提示、资料勾选、撤销前验证。 |
| 17–18 | 更新、关于 | 分列已安装与正在使用的版本。显示开发版未配置更新源。 |
| 19 | [视觉规范](19-standards.png) | 颜色、字号、控件、间距和圆角。 |

## 视觉规范

- 设置中心以 1144 × 796 逻辑像素示意，固定 226 宽侧栏。账户入口放在底部。快捷浮窗以 760 × 444 示意，图中单独放大。两者的选中行共用浅蓝底、左侧标记与加深的文字。
- 主操作用蓝色 `#1766ED`，选中底色用 `#E6F0FF`，正文用 `#17233B`，辅助文字用 `#5A6982`。绿色 `#087B58` 配合文字说明连接或同步成功，红色 `#C03645` 标识错误和删除。深色面板用 `#202735`，选中背景用 `#253F68`，文字强调用 `#83B7FF`。
- 中文使用微软雅黑，英文和数字使用 Segoe UI。标题 26，分组标题 16，设置项 15–16，辅助说明 13。以 8 为基础间距，窗口、面板和按钮的圆角分别为 16、12 和 8。统一使用线性图标。鼠标选中用底色表示，键盘焦点保留清晰的蓝色轮廓。
- 管理页以维护资料为主，浮窗以插入为主。保留 `Ctrl + Shift + ;` 的键帽提示，跨输入法唤起、方向键选择、回车或双击粘贴在本稿中用于说明预期体验。此次未注册系统热键。
- 图中展示已开启记录和已选择部分同步资料的状态。现有默认关闭记录、首次同步默认不勾选、本机历史不上传的约定保持不变。

## 制作与素材

效果图由统一的矢量组件和中文文字排版生成，PDF 按 2 倍分辨率嵌入页面图像，提供中文书签。使用 [Lucide 图标及所附许可](LUCIDE-LICENSE.txt)。[键帽插画原图](keycaps.png) 由内置 imagegen 生成，原始提示词如下。

```text
Use case: ui-mockup. Asset type: Original wide editorial product illustration FOR THE INSIDE of the Windows desktop settings app of a Chinese keyboard input method. Render only the artwork, edge to edge. Create a sophisticated ultrawide 3:1 panoramic image. This is the background artwork for an interactive keyboard preview banner, a calm modern premium native productivity app.
Composition: the left 57 percent is visually empty near-white powder sky blue softly lit negative space. On the right at 78% of the canvas width, centered vertically, a beautifully crafted floating GROUP OF THREE individual separated squircle mechanical keyboard keycaps, arranged in a dynamic compact triangle, around a brilliant cobalt blue keycap in the foreground. The central royal azure keycap is the hero and features a bold pure white engraved lightning bolt symbol in its top face; behind it slightly higher to the right is a smaller pure porcelain white keycap with the single perfectly formed navy Chinese glyph 中. Behind it lower to the left is a second small white keycap with a crisp navy Latin capital A. Calm axonometric 3/4 top view, a slight playful tilt. Shallow beveled edges, realistic PBT and translucent satin material with polished blue sides, glints of rim light. Very soft ambient occlusion and diffused blue contact shadows. The group takes about 32% of total width and up to 63% of total height, fully inside the frame with breathing room. A single smooth sheer ribbon of pale azure translucent glass light sweeps diagonally from the lower center to the upper right behind them, subtle tone-on-tone against the pale sky blue. Like a meticulous studio render in a designer software product, crisp and sublime, tactile and useful. No dark scene, no decorative stars, bubbles or confetti. Absolutely no text except the specified two keycap legends, no banners, no UI chrome, no words, no other keys, no keyboard chassis, no device outlines, no borders. No watermark.
```
