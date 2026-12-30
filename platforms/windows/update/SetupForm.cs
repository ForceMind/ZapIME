// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Drawing;
using System.Threading;
using System.Windows.Forms;

namespace ZapIME
{
    internal sealed class SetupForm : Form
    {
        static readonly Color Blue = Color.FromArgb(30, 93, 194), Red = Color.FromArgb(181, 56, 60),
            Ink = Color.FromArgb(26, 43, 69), Muted = Color.FromArgb(78, 99, 133), Pale = Color.FromArgb(237, 244, 255);
        readonly bool uninstall;
        readonly Label title, description, note, preview, candidates, selected;
        readonly CheckBox option;
        readonly Button primary, secondary;
        readonly ProgressBar bar;
        readonly float scale;
        bool active, second, done, asking;
        readonly ManualResetEventSlim decision = new ManualResetEventSlim(true);
        volatile bool cancelling;
        string step;
        int D(int value) { return (int)Math.Round(value * scale); }
        T Add<T>(T control, int x, int y, int w, int h, int size, bool bold) where T : Control
        {
            control.SetBounds(D(x), D(y), D(w), D(h));
            control.Font = new Font("Microsoft YaHei UI", D(size), bold ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Pixel);
            Controls.Add(control);
            return control;
        }
        Label Line(int x, int y, int w, int h, int size, bool bold)
        {
            return Add(new Label { TextAlign = ContentAlignment.MiddleCenter }, x, y, w, h, size, bold);
        }
        Button ActionButton(int x)
        {
            var b = Add(new Button { FlatStyle = FlatStyle.Flat, Cursor = Cursors.Hand }, x, 284, 150, 44, 15, true);
            b.FlatAppearance.BorderSize = 1;
            return b;
        }
        public SetupForm(bool remove)
        {
            uninstall = remove;
            using (var g = CreateGraphics()) scale = g.DpiX / 96f;
            Text = remove ? "卸载闪电输入法" : "闪电输入法安装程序";
            Icon = System.Drawing.Icon.ExtractAssociatedIcon(Application.ExecutablePath);
            AutoScaleMode = AutoScaleMode.None;
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            ClientSize = new Size(D(580), D(388));
            BackColor = Color.White;
            ForeColor = Ink;
            KeyPreview = true;
            title = Line(18, 23, 544, 48, 25, true);
            description = Line(20, 71, 540, 34, 15, false);
            description.ForeColor = Muted;
            preview = Line(38, 120, 504, 102, 19, false);
            preview.BackColor = Pale;
            preview.Text = "    nihao│";
            preview.TextAlign = ContentAlignment.TopLeft;
            preview.Padding = new Padding(0, D(10), 0, 0);
            candidates = Line(52, 166, 476, 42, 15, false);
            candidates.BackColor = Color.White;
            candidates.Text = "　　　　 2 你好吗　3 你好啊　4 拟好　5 你好呀　⌃  ⌄　ϟ";
            candidates.BringToFront();
            selected = Line(57, 170, 74, 34, 15, true);
            selected.Text = "1 你好";
            selected.BackColor = Blue;
            selected.ForeColor = Color.White;
            selected.BringToFront();
            option = Add(new CheckBox { AutoSize = false, Checked = !remove, TextAlign = ContentAlignment.MiddleLeft },
                remove ? 79 : 196, 233, remove ? 460 : 200, 36, 15, false);
            option.Text = remove ? "同时清除本机词库、剪贴板记录、收藏、输入历史、统计和设置" : "自动检查并下载更新";
            option.CheckedChanged += delegate { if (remove) primary.Text = option.Checked ? "下一步" : "确认卸载"; };
            bar = Add(new ProgressBar { Visible = false }, 55, 214, 470, 8, 14, false);
            note = Line(18, 339, 544, 34, 14, false);
            note.ForeColor = Muted;
            primary = ActionButton(302);
            secondary = ActionButton(128);
            secondary.BackColor = Color.White;
            secondary.FlatAppearance.BorderColor = Color.FromArgb(187, 202, 224);
            primary.Click += delegate
            {
                if (done) { Close(); return; }
                if (remove && option.Checked && !second) { ShowChoice(true); return; }
                BeginWork();
            };
            secondary.Click += delegate
            {
                if (done && !remove)
                {
                    try { Installation.OpenSettings(Program.Home); Close(); }
                    catch (Exception error) { MessageBox.Show(this, error.Message, Text); }
                }
                else if (active) CancelInstall();
                else if (second) ShowChoice(false);
                else Close();
            };
            KeyDown += delegate(object sender, KeyEventArgs e) { if (e.KeyCode == Keys.Escape) { e.SuppressKeyPress = true; Close(); } };
            FormClosing += delegate(object sender, FormClosingEventArgs e)
            {
                if (active) { e.Cancel = true; CancelInstall(); }
            };
            ShowChoice(false);
        }
        void Buttons(string main, string other, bool danger)
        {
            primary.Text = main;
            primary.Visible = main.Length != 0;
            primary.BackColor = danger ? Red : Blue;
            primary.FlatAppearance.BorderColor = primary.BackColor;
            primary.ForeColor = Color.White;
            secondary.Text = other;
            secondary.Visible = other.Length != 0;
            primary.SetBounds(D(secondary.Visible ? 302 : 162), D(284), D(secondary.Visible ? 150 : 256), D(44));
            secondary.Left = D(primary.Visible ? 128 : 215);
        }
        void ShowChoice(bool confirm)
        {
            second = confirm;
            option.Visible = !confirm;
            bar.Visible = false;
            title.Text = !uninstall ? "安装闪电输入法" : confirm ? "同时永久清除本机资料？" : "卸载闪电输入法？";
            description.Text = "Windows x64    ·    " + Build.Version;
            if (uninstall)
            {
                preview.TextAlign = ContentAlignment.MiddleCenter;
                preview.Padding = Padding.Empty;
                preview.BackColor = confirm ? Color.FromArgb(255, 244, 222) : Pale;
                preview.Text = confirm ? "清除后无法撤销\r\n将删除词库、剪贴板记录、收藏、输入历史、统计和设置。"
                    : "请先完成组字并切换到其他输入法。\r\n将移除当前用户的本版程序并停止自动更新。";
                selected.Visible = candidates.Visible = false;
            }
            note.Text = uninstall ? "不会清空 Windows 系统剪贴板。" : "仅为当前 Windows 用户安装";
            Buttons(!uninstall ? "立即安装" : confirm ? "卸载并清除" : option.Checked ? "下一步" : "确认卸载",
                !uninstall ? "" : confirm ? "返回修改" : "取消", uninstall);
            if (uninstall) ActiveControl = secondary;
        }
        void CancelInstall()
        {
            if (uninstall || !active || cancelling || asking || bar.Value >= 98) return;
            asking = true;
            decision.Reset();
            if (MessageBox.Show(this, "取消安装并撤回本次改动？", Text, MessageBoxButtons.YesNo,
                MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) == DialogResult.Yes && active)
            {
                cancelling = true;
                description.Text = "正在撤回本次改动…";
                secondary.Enabled = false;
            }
            asking = false;
            decision.Set();
        }
        void BeginWork()
        {
            if (active) return;
            bool automatic = option.Checked, erase = second && option.Checked;
            active = true;
            cancelling = false;
            secondary.Enabled = true;
            option.Visible = selected.Visible = candidates.Visible = preview.Visible = false;
            bar.Value = 0;
            bar.Visible = true;
            title.Text = uninstall ? "正在卸载闪电输入法" : "正在安装闪电输入法";
            description.Text = step = "正在准备…";
            Buttons("", uninstall ? "" : "取消安装", false);
            ThreadPool.QueueUserWorkItem(delegate
            {
                Exception failure = null;
                Action<int,string> progress = (n, message) => Invoke((Action)delegate {
                    bar.Value = n;
                    if (n >= 98) secondary.Enabled = false;
                    step = message;
                    if (!cancelling) description.Text = message;
                });
                try
                {
                    if (uninstall) Program.Remove(erase, progress);
                    else
                    {
                        Installation.Install(automatic, progress, delegate {
                            // A modal confirmation pumps messages. Pause only the installer worker.
                            decision.Wait();
                            return cancelling;
                        });
                        Program.StartWatcher();
                    }
                }
                catch (Exception error) { failure = error; }
                BeginInvoke((Action)delegate { Finish(failure); });
            });
        }
        void Finish(Exception failure)
        {
            active = false;
            secondary.Enabled = true;
            bar.Visible = false;
            if (failure is OperationCanceledException) { Close(); return; }
            done = failure == null;
            title.Text = done ? (uninstall ? "卸载完成" : "安装完成") : (uninstall ? "卸载尚未完成" : "安装未完成");
            description.Text = step;
            preview.Visible = true;
            preview.TextAlign = ContentAlignment.MiddleCenter;
            preview.Padding = Padding.Empty;
            preview.BackColor = done ? Color.FromArgb(227, 245, 239) : Color.FromArgb(255, 244, 222);
            preview.Text = !done ? failure.Message : uninstall ? "Windows 系统剪贴板未更改。"
                : "✓  已添加闪电输入法\r\n在输入框按 Win + 空格，选择「闪电输入法」。";
            if (done) Buttons("完成", uninstall ? "" : "打开设置", false);
            else
            {
                // Never reuse a destructive confirmation after an error.
                if (uninstall) { second = false; option.Checked = false; option.Visible = true; }
                Buttons(uninstall ? "确认卸载" : "重试安装", "取消", uninstall);
            }
        }
    }
}
