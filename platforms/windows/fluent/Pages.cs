// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text.Json;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.System;
using Windows.UI;
using XamlBrush = Microsoft.UI.Xaml.Media.Brush;

namespace ZapIME.Fluent;

internal sealed partial class Surface
{
    private const int PgRestore = 310, PgRetry = 311, PgSettingsNotice = 312;
    private const int PgPrimary = 410, PgSecondary = 411, PgUserCenter = 415, PgLogout = 416;
    private const int PgDevices = 417, PgBack = 418, PgStatus = 419, PgMessage = 420;
    private const int PgProgress = 422, PgLocalChoice = 423, PgRemoteChoice = 424, PgBoth = 425;
    private const int PgLocalText = 426, PgRemoteText = 427, PgFile = 428, PgFileName = 429;
    private const int PgRecoveryCode = 430, PgRevealCode = 431, PgCopies = 432;
    private const int PgCopyText = 433, PgCopyCode = 434, PgPrevious = 435, PgNext = 436;
    private const int PgDisclosure = 437, PgDeviceName = 440, PgDeviceDetail = 444, PgRevoke = 448;
    private const int PgAddress = 452, PgUsername = 453, PgPassword = 454, PgEmail = 455;
    private const int PgDetect = 456, PgRegister = 457, PgForgot = 458, PgSwitchServer = 459;
    private const int PgRevealPassword = 460, PgPreserve = 462, PgExternal = 463;
    private const int PgMail = 464, PgAll = 465, PgRefresh = 466;
    private static readonly int[] PgScopeIds = { 412, 413, 414, 461 };
    private static readonly string[] PgScopeNames = { "个人词库", "常用短语", "收藏", "云剪贴板" };
    private static readonly string[] PgScopeNotes =
    {
        "手动添加的词语和读音", "常用短语及快捷码", "主动另存的收藏副本", "仅同步手动保存的云端副本"
    };
    private static readonly string[] PgScopeIcons = { "\uE736", "\uE8BD", "\uE734", "\uE77F" };
    private readonly List<Action> pgBindings = new();
    private readonly List<PasswordBox> pgSecrets = new();
    private readonly Dictionary<int, Control> pgInputs = new();
    private int pgRenderedAccountPage;
    private bool pgApplying;

    private static JsonElement PgValue(JsonElement source, string key) =>
        source.ValueKind == JsonValueKind.Object && source.TryGetProperty(key, out var value)
            ? value : default;
    private static string PgString(JsonElement source, string key, string fallback = "") =>
        PgValue(source, key) is { ValueKind: JsonValueKind.String } value ? value.GetString() ?? fallback : fallback;
    private static bool PgFlag(JsonElement source, string key, bool fallback = false) =>
        PgValue(source, key).ValueKind switch
        {
            JsonValueKind.True => true,
            JsonValueKind.False => false,
            _ => fallback
        };
    private static int PgInt(JsonElement source, string key, int fallback = 0)
    {
        var value = PgValue(source, key);
        return value.ValueKind == JsonValueKind.Number && value.TryGetInt32(out var result) ? result : fallback;
    }

    private JsonElement PgAccount => PgValue(view, "account");
    private JsonElement PgSettings => PgValue(view, "settings");
    private bool PgDark => PgFlag(view, "dark");
    private string PgState => PgString(PgAccount, "state");
    private JsonElement PgControl(int id) =>
        PgValue(PgValue(view, "controls"), id.ToString(CultureInfo.InvariantCulture));
    private bool PgPresent(int id) => PgControl(id).ValueKind == JsonValueKind.Object;
    private bool PgEnabled(int id) => PgPresent(id) && PgFlag(PgControl(id), "enabled");
    private bool PgChecked(int id) => PgFlag(PgControl(id), "checked");
    private string PgText(int id, string fallback = "") => PgString(PgControl(id), "text", fallback);
    private string PgSecretEpoch
    {
        get
        {
            var epoch = PgValue(PgAccount, "secretEpoch");
            return epoch.ValueKind is JsonValueKind.Number or JsonValueKind.String ? epoch.ToString() : "";
        }
    }

    private SolidColorBrush PgBrush(uint light, uint dark)
    {
        uint value = PgDark ? dark : light;
        return new SolidColorBrush(new Color
        {
            A = 255, R = (byte)(value >> 16), G = (byte)(value >> 8), B = (byte)value
        });
    }
    private SolidColorBrush PgInk => PgBrush(0x152A47, 0xEAF2FF);
    private SolidColorBrush PgMuted => PgBrush(0x556983, 0xA9BED8);
    private SolidColorBrush PgAccent => PgBrush(0x1766ED, 0x83B5FF);
    private SolidColorBrush PgLine => PgBrush(0xD8E3F2, 0x36465B);
    private SolidColorBrush PgPaper => PgBrush(0xFFFFFF, 0x202735);
    private SolidColorBrush PgPale => PgBrush(0xE6F0FF, 0x253F68);
    private SolidColorBrush PgBlueFill => PgBrush(0x1766ED, 0x185BB6);
    private SolidColorBrush PgOnBlue => PgBrush(0xFFFFFF, 0xFFFFFF);
    private SolidColorBrush PgSuccess => PgBrush(0x057859, 0x82D7B8);
    private SolidColorBrush PgFailure => PgBrush(0xB33744, 0xFFAAAF);
    private SolidColorBrush PgWarning => PgBrush(0x925512, 0xF4BC70);

    private void PgBegin(int accountPage)
    {
        pgApplying = true;
        try
        {
            foreach (var password in pgSecrets)
                password.Password = "";
            pgSecrets.Clear();
            pgInputs.Clear();
            pgBindings.Clear();
            pgRenderedAccountPage = accountPage;
        }
        finally { pgApplying = false; }
    }

    private void PgApply()
    {
        pgApplying = true;
        try
        {
            foreach (var binding in pgBindings)
                binding();
        }
        finally { pgApplying = false; }
    }

    private bool RefreshFields()
    {
        var page = PgInt(PgAccount, "page");
        if (pgRenderedAccountPage != page)
            return false;
        PgApply();
        return true;
    }

    private static StackPanel PgStack(double space = 12) => new() { Spacing = space };
    private static void PgId(DependencyObject control, int id) =>
        AutomationProperties.SetAutomationId(control, "zap" + id.ToString(CultureInfo.InvariantCulture));

    private TextBlock PgLabel(string text, double size = 16, bool strong = false, XamlBrush? color = null) =>
        new()
        {
            Text = text,
            FontSize = size,
            FontWeight = strong ? FontWeights.SemiBold : FontWeights.Normal,
            Foreground = color ?? PgInk,
            TextWrapping = TextWrapping.Wrap
        };

    private TextBlock PgLive(int id, double size = 15, bool strong = false, XamlBrush? brush = null)
    {
        var label = PgLabel("", size, strong, brush);
        PgId(label, id);
        pgBindings.Add(() =>
        {
            string text = PgText(id);
            label.Text = text;
            label.Visibility = text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        });
        return label;
    }

    private TextBlock PgDerived(Func<string> read, double size = 16, bool strong = false, XamlBrush? brush = null)
    {
        var label = PgLabel("", size, strong, brush);
        pgBindings.Add(() =>
        {
            label.Text = read();
            label.Visibility = label.Text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        });
        return label;
    }

    private FontIcon PgIcon(string glyph, double size = 22) => new()
    {
        Glyph = glyph,
        FontFamily = new FontFamily("Segoe MDL2 Assets"),
        FontSize = size,
        Foreground = PgAccent
    };

    private Border PgCard(UIElement content, double padding = 16, bool tinted = false) =>
        new()
        {
            Child = content,
            Padding = new Thickness(padding),
            Background = tinted ? PgPale : PgPaper,
            BorderBrush = PgLine,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(12)
        };

    private Border PgRule() => new() { Height = 1, Background = PgLine };

    private static Grid PgRow(UIElement left, UIElement right, double gap = 12)
    {
        var row = new Grid { ColumnSpacing = gap };
        row.ColumnDefinitions.Add(new ColumnDefinition());
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.Children.Add(left);
        Grid.SetColumn((FrameworkElement)right, 1);
        row.Children.Add(right);
        return row;
    }

    private static StackPanel PgActions(params UIElement[] controls)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        foreach (var control in controls)
            row.Children.Add(control);
        return row;
    }

    private Button PgButton(int id, string label = "", bool primary = false, Func<bool>? selected = null)
    {
        var button = new Button
        {
            Content = label,
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(13, 8, 13, 8),
            MinHeight = 38,
            VerticalAlignment = VerticalAlignment.Center,
            UseSystemFocusVisuals = true
        };
        PgId(button, id);
        pgBindings.Add(() =>
        {
            bool emphasized = primary || selected?.Invoke() == true;
            button.Background = emphasized ? PgBlueFill : PgPaper;
            button.Foreground = emphasized ? PgOnBlue : PgAccent;
            button.BorderBrush = emphasized ? PgBlueFill : PgLine;
            button.BorderThickness = new Thickness(1);
            var text = label.Length == 0 ? PgText(id) : label;
            button.Content = text;
            AutomationProperties.SetName(button, text);
            if (selected is not null)
                AutomationProperties.SetHelpText(button, emphasized ? "已选择" : "未选择");
            button.Visibility = PgPresent(id) ? Visibility.Visible : Visibility.Collapsed;
            button.IsEnabled = PgEnabled(id);
        });
        button.Click += (_, _) => Send(id);
        return button;
    }

    private StackPanel PgHeading(string title, params UIElement[] actions)
    {
        var page = PgStack(14);
        var heading = PgLabel(title, 26, true);
        heading.VerticalAlignment = VerticalAlignment.Center;
        page.Children.Add(actions.Length == 0 ? heading : PgRow(heading, PgActions(actions)));
        return page;
    }

    private StackPanel PgField(string label, Control control, TextBlock? helper = null)
    {
        var title = PgLabel(label, 15, true);
        AutomationProperties.SetLabeledBy(control, title);
        var block = PgStack(5);
        block.Children.Add(title);
        block.Children.Add(control);
        if (helper is not null)
            block.Children.Add(helper);
        return block;
    }

    private void PgFieldVisibility(FrameworkElement block, int id) =>
        pgBindings.Add(() => block.Visibility = PgPresent(id) ? Visibility.Visible : Visibility.Collapsed);

    private bool PgSubmit(KeyRoutedEventArgs e, int id)
    {
        if (e.Key != VirtualKey.Enter)
            return false;
        e.Handled = true;
        if (PgEnabled(id))
            Send(id);
        return true;
    }

    private FrameworkElement PgTextInput(int id, string title, string place, int max,
                                         Func<string>? helper = null, Func<int>? submit = null)
    {
        var input = new TextBox
        {
            MaxLength = max,
            PlaceholderText = place,
            IsSpellCheckEnabled = false,
            IsTextPredictionEnabled = false,
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        PgId(input, id);
        pgInputs[id] = input;
        var block = PgField(title, input, helper is null ? null : PgDerived(helper, 13, false, PgMuted));
        PgFieldVisibility(block, id);
        string? native = null;
        pgBindings.Add(() =>
        {
            if (!PgPresent(id))
            {
                native = null;
                input.Text = "";
                return;
            }
            input.IsEnabled = PgEnabled(id);
            var next = PgText(id);
            if (!string.Equals(native, next, StringComparison.Ordinal))
            {
                native = next;
                if (input.Text != next)
                    input.Text = next;
            }
        });
        input.TextChanged += (_, _) =>
        {
            if (!pgApplying && PgEnabled(id))
                Send(id, input.Text);
        };
        if (submit is not null)
            input.KeyDown += (_, e) => PgSubmit(e, submit());
        return block;
    }

    private FrameworkElement PgSecret(int id, int revealId, string title, string placeholder, int max,
                                      Func<string>? helper = null, Func<string>? issue = null)
    {
        var input = new PasswordBox
        {
            MaxLength = max,
            PlaceholderText = placeholder,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            PasswordRevealMode = PasswordRevealMode.Hidden
        };
        pgSecrets.Add(input);
        pgInputs[id] = input;
        PgId(input, id);
        var text = PgLabel(title, 15, true);
        AutomationProperties.SetLabeledBy(input, text);
        var block = PgStack(5);
        block.Children.Add(text);
        block.Children.Add(PgRow(input, PgButton(revealId)));
        if (helper is not null)
            block.Children.Add(PgDerived(helper, 13, false, PgMuted));
        if (issue is not null)
            block.Children.Add(PgDerived(issue, 13, false, PgFailure));
        PgFieldVisibility(block, id);
        string nativeEpoch = PgSecretEpoch;
        pgBindings.Add(() =>
        {
            var next = PgSecretEpoch;
            if (nativeEpoch != next || !PgPresent(id))
            {
                nativeEpoch = next;
                input.Password = "";
            }
            input.IsEnabled = PgEnabled(id);
            input.PasswordRevealMode = PgChecked(revealId) && PgEnabled(revealId)
                ? PasswordRevealMode.Visible : PasswordRevealMode.Hidden;
        });
        input.PasswordChanged += (_, _) =>
        {
            if (!pgApplying && PgEnabled(id))
                Send(id, input.Password);
        };
        input.KeyDown += (_, e) => PgSubmit(e, PgPrimary);
        return block;
    }

    private FrameworkElement PgReadOnly(int id, string accessibleName)
    {
        var input = new TextBox
        {
            IsReadOnly = true,
            AcceptsReturn = true,
            TextWrapping = TextWrapping.Wrap,
            MinHeight = 94,
            MaxHeight = 180
        };
        ScrollViewer.SetVerticalScrollBarVisibility(input, ScrollBarVisibility.Auto);
        PgId(input, id);
        AutomationProperties.SetName(input, accessibleName);
        pgBindings.Add(() =>
        {
            var value = PgText(id);
            if (input.Text != value)
                input.Text = value;
            input.Visibility = PgPresent(id) ? Visibility.Visible : Visibility.Collapsed;
        });
        return input;
    }

    private ToggleSwitch PgToggle(int id, string name, Func<bool> state)
    {
        var control = new ToggleSwitch
        {
            OnContent = "", OffContent = "", MinWidth = 0,
            VerticalAlignment = VerticalAlignment.Center, HorizontalAlignment = HorizontalAlignment.Right
        };
        PgId(control, id);
        AutomationProperties.SetName(control, name);
        pgBindings.Add(() =>
        {
            control.IsOn = state();
            control.IsEnabled = PgEnabled(id);
        });
        control.Toggled += (_, _) =>
        {
            if (pgApplying || !PgEnabled(id) || control.IsOn == state())
                return;
            pgApplying = true;
            try { control.IsOn = state(); }
            finally { pgApplying = false; }
            Send(id);
        };
        return control;
    }

    private FrameworkElement PgSettingRow(string title, UIElement action, string note = "")
    {
        var labels = PgStack(3);
        labels.Children.Add(PgLabel(title, 15, true));
        if (note.Length != 0)
            labels.Children.Add(PgLabel(note, 14, false, PgMuted));
        var row = PgRow(labels, action);
        row.MinHeight = 45;
        return row;
    }

    private FrameworkElement General()
    {
        PgBegin(0);
        var page = PgHeading("常规", PgButton(PgRestore));
        var candidate = PgStack(9);
        candidate.Margin = new Thickness(18, 14, 8, 14);
        candidate.Children.Add(PgLabel("输入预览", 14, true, PgAccent));
        var bar = PgStack(7);
        bar.Children.Add(PgDerived(() => PgFlag(PgSettings, "english")
            ? "Windows, hello!" : PgFlag(PgSettings, "chineseMarks", true) ? "你好，shi'jie" : "你好, shi'jie", 20, true));
        var words = PgActions();
        var first = new Border
        {
            Child = PgLabel("1 世界", 16, true, PgOnBlue),
            Background = PgBlueFill,
            Padding = new Thickness(9, 6, 9, 6),
            CornerRadius = new CornerRadius(6)
        };
        words.Children.Add(first);
        foreach (string word in new[] { "2 师姐", "3 时节", "4 视界", "5 使节" })
        {
            var label = PgLabel(word, 15, false, PgMuted);
            label.VerticalAlignment = VerticalAlignment.Center;
            words.Children.Add(label);
        }
        pgBindings.Add(() =>
            words.Visibility = PgFlag(PgSettings, "english") ? Visibility.Collapsed : Visibility.Visible);
        bar.Children.Add(words);
        candidate.Children.Add(PgCard(bar, 12));
        var preview = PgRow(candidate, PgIcon("\uE945", 44), 14);
        preview.Padding = new Thickness(0, 0, 28, 0);
        page.Children.Add(PgCard(preview, 0));

        var input = PgStack(7);
        input.Children.Add(PgSettingRow("默认输入模式", PgActions(
            PgButton(320, "中文", selected: () => !PgFlag(PgSettings, "english")),
            PgButton(321, "英文", selected: () => PgFlag(PgSettings, "english")))));
        input.Children.Add(PgRule());
        input.Children.Add(PgSettingRow("中文模式下的标点", PgActions(
            PgButton(322, "中文标点", selected: () => PgFlag(PgSettings, "chineseMarks", true)),
            PgButton(323, "英文标点", selected: () => !PgFlag(PgSettings, "chineseMarks", true)))));
        input.Children.Add(PgRule());
        var scheme = PgLabel("全拼", 16, false, PgMuted);
        scheme.VerticalAlignment = VerticalAlignment.Center;
        input.Children.Add(PgSettingRow("拼音方案", scheme));

        page.Children.Add(PgLabel("输入习惯", 17, true));
        page.Children.Add(PgCard(input));
        page.Children.Add(PgLabel("拼音输入", 17, true));

        var pinyin = PgStack(7);
        pinyin.Children.Add(PgSettingRow("简拼与混拼",
            PgToggle(324, "简拼与混拼", () => PgFlag(PgSettings, "mixed", true)), "输入 nh 也能找到「你好」"));
        pinyin.Children.Add(PgRule());
        pinyin.Children.Add(PgSettingRow("拼音纠错",
            PgToggle(325, "拼音纠错", () => PgFlag(PgSettings, "correction", true)), "自动纠正常见的拼音错误"));
        pinyin.Children.Add(PgRule());
        pinyin.Children.Add(PgSettingRow("模糊音", PgButton(326),
            "只合并你选择的读音"));
        page.Children.Add(PgCard(pinyin));
        page.Children.Add(PgRow(PgLive(PgSettingsNotice, 15, false, PgMuted), PgButton(PgRetry)));
        PgApply();
        return page;
    }


    private string PgHost(bool candidate)
    {
        string raw = PgString(PgAccount, candidate ? "candidate" : "server");
        return Uri.TryCreate(raw, UriKind.Absolute, out var uri) ? uri.Authority : raw;
    }

    private TextBlock PgServer(bool candidate = false) => PgDerived(
        () => PgHost(candidate), 15, true, PgAccent);

    private XamlBrush PgAccountTone => PgState switch
    {
        "synced" => PgSuccess,
        "offline" or "expired" or "recovery" or "paused" or "conflict" => PgWarning,
        "error" or "revoked" => PgFailure,
        _ => PgAccent
    };

    private FrameworkElement PgAccountBanner(bool consent = false)
    {
        var icon = PgIcon("\uE753", 40);
        var copy = PgStack(6);
        var label = PgDerived(() => consent ? "选择同步资料"
            : PgText(PgStatus, PgString(PgAccount, "status")), 23, true, PgAccent);
        var note = PgDerived(() => consent ? PgString(PgAccount, "name")
            : PgText(PgMessage, PgString(PgAccount, "note")), 15, false, PgMuted);
        PgId(label, PgStatus);
        PgId(note, PgMessage);
        pgBindings.Add(() => label.Foreground = consent ? PgAccent : PgAccountTone);
        var progress = new ProgressBar { Minimum = 0, Maximum = 1, Height = 5 };
        pgBindings.Add(() =>
        {
            bool busy = PgState == "syncing";
            progress.Visibility = !consent && busy ? Visibility.Visible : Visibility.Collapsed;
            int total = PgInt(PgAccount, "total");
            progress.IsIndeterminate = total <= 0;
            progress.Value = total > 0 ? Math.Clamp((double)PgInt(PgAccount, "done") / total, 0, 1) : 0;
        });
        copy.Children.Add(label);
        copy.Children.Add(note);
        copy.Children.Add(PgServer());
        copy.Children.Add(progress);
        copy.Children.Add(PgLive(PgProgress, 14, false, PgMuted));
        var row = new Grid { ColumnSpacing = 19 };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(58) });
        row.ColumnDefinitions.Add(new ColumnDefinition());
        row.Children.Add(icon);
        Grid.SetColumn(copy, 1);
        row.Children.Add(copy);
        return PgCard(row, 20, true);
    }

    private static bool PgInside(object source, DependencyObject control)
    {
        var element = source as DependencyObject;
        for (; element is UIElement; element = VisualTreeHelper.GetParent(element))
        {
            if (ReferenceEquals(element, control))
                return true;
        }
        return false;
    }

    private FrameworkElement PgScopeRow(int i, bool choice)
    {
        int id = PgScopeIds[i];
        var name = PgScopeNames[i];
        Control input;
        if (choice)
        {
            var check = new CheckBox
            {
                MinWidth = 0, Padding = new Thickness(0),
                VerticalAlignment = VerticalAlignment.Center
            };
            PgId(check, id);
            AutomationProperties.SetName(check, name);
            pgBindings.Add(() =>
            {
                check.IsChecked = PgChecked(id);
                check.IsEnabled = PgEnabled(id);
            });
            check.Click += (_, _) =>
            {
                if (!pgApplying && PgEnabled(id))
                    Send(id);
            };
            input = check;
        }
        else
        {
            input = PgToggle(id, name, () => PgChecked(id));
        }

        var labels = PgStack(5);
        labels.Children.Add(PgLabel(name, 17, true));
        labels.Children.Add(PgLabel(PgScopeNotes[i], 14, false, PgMuted));
        var info = PgDerived(() => PgString(PgControl(id), "detail"), 13, false, PgAccent);
        if (!choice)
            labels.Children.Add(info);
        var glyph = new Border
        {
            Child = PgIcon(PgScopeIcons[i], 23),
            Background = PgPale,
            CornerRadius = new CornerRadius(8),
            Width = 42,
            Height = 42
        };
        var row = new Grid { ColumnSpacing = 12, MinHeight = 56, Padding = new Thickness(0, 4, 0, 4) };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.ColumnDefinitions.Add(new ColumnDefinition());
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.Children.Add(glyph);
        Grid.SetColumn(labels, 1);
        row.Children.Add(labels);
        Grid.SetColumn(input, 2);
        row.Children.Add(input);
        row.Background = PgPaper;
        PgFieldVisibility(row, id);
        row.Tapped += (_, e) =>
        {
            if (!e.Handled && PgEnabled(id) && !PgInside(e.OriginalSource, input))
            {
                e.Handled = true;
                Send(id);
            }
        };
        return row;
    }

    private FrameworkElement PgScopes(bool choice)
    {
        var body = PgStack(6);
        for (int i = 0; i < PgScopeNames.Length; i++)
        {
            if (i != 0)
            {
                var rule = PgRule();
                PgFieldVisibility(rule, PgScopeIds[i]);
                body.Children.Add(rule);
            }
            body.Children.Add(PgScopeRow(i, choice));
        }
        return PgCard(body);
    }

    private FrameworkElement PgForm(Func<int, StackPanel> content, int page)
    {
        var inner = content(page);
        inner.HorizontalAlignment = HorizontalAlignment.Stretch;
        inner.MaxWidth = 570;
        inner.Margin = new Thickness(6, 8, 6, 8);
        return PgCard(inner, 22);
    }

    private StackPanel PgLoginContent(int page)
    {
        bool registration = page == 10;
        var main = PgStack(12);
        main.Children.Add(PgRow(PgServer(true), PgButton(PgSwitchServer)));
        main.Children.Add(PgLabel(registration ? "注册账户" : "登录闪电输入法", 23, true));

        var serverNotice = PgLabel("", 15, false, PgWarning);
        pgBindings.Add(() =>
        {
            string state = PgString(PgAccount, "formIssue");
            bool formVisible = PgPresent(PgUsername);
            serverNotice.Text = formVisible ? "" : state == "unknown" || PgPresent(PgSecondary)
                ? "暂时无法确认注册结果。请先尝试登录，避免重复注册。"
                : "当前服务器未开放注册。已有账户可以继续登录。";
            serverNotice.Visibility = formVisible ? Visibility.Collapsed : Visibility.Visible;
        });
        if (registration)
            main.Children.Add(serverNotice);
        var notice = PgDerived(() =>
        {
            string issue = PgString(PgAccount, "formIssue");
            if (issue is "credentials" or "username" or "email" or "unknown")
                return "";
            string value = PgString(PgAccount, "formNotice");
            return value.Length != 0 ? value : PgText(PgMessage);
        }, 15, false, PgMuted);
        pgBindings.Add(() => notice.Foreground = PgString(PgAccount, "formIssue") == "success" ? PgSuccess : PgWarning);
        main.Children.Add(notice);

        Func<string> userHelp = registration
            ? () => "3–64 位，以英文字母或数字开头，可含点、下划线和连字符。"
            : () => "";
        main.Children.Add(PgTextInput(PgUsername, registration ? "用户名" : "用户名或已验证的邮箱",
            registration ? "例如 lin_2026" : "输入账户名", 254, userHelp, () => PgPrimary));
        main.Children.Add(PgDerived(() => PgPresent(PgUsername) ? PgString(PgAccount, "userError") : "",
            14, false, PgFailure));

        main.Children.Add(PgSecret(PgPassword, PgRevealPassword,
            registration ? "密码 · 12–128 个字符" : "密码", "输入密码", 1024,
            registration ? () => "可粘贴密码管理器生成的密码。" : null,
            () => PgString(PgAccount, "passwordError")));
        if (registration)
        {
            main.Children.Add(PgButton(PgMail));
            main.Children.Add(PgTextInput(PgEmail, "邮箱（选填）", "例如 name@example.com", 254,
                submit: () => PgPrimary));
            main.Children.Add(PgDerived(() => PgPresent(PgEmail) ? PgString(PgAccount, "emailError") : "",
                14, false, PgFailure));
        }

        main.Children.Add(PgActions(PgButton(PgPrimary, primary: true), PgButton(PgSecondary)));
        if (!registration)
            main.Children.Add(PgActions(PgButton(PgRegister), PgButton(PgForgot), PgButton(PgExternal)));
        return main;
    }

    private FrameworkElement Account()
    {
        var page = PgInt(PgAccount, "page");
        PgBegin(page);
        var root = page switch
        {
            2 => PgHeading("账户与同步", PgButton(PgDevices)),
            4 => PgHeading("设备管理", PgButton(PgBack)),
            5 => PgHeading("解决同步冲突", PgButton(PgBack)),
            7 => PgHeading("冲突副本补码", PgButton(PgBack)),
            _ => PgHeading("账户与同步")
        };

        switch (page)
        {
            case 1:
                root.Children.Add(PgAccountBanner(true));
                root.Children.Add(PgLabel("选择同步内容", 20, true));
                root.Children.Add(PgScopes(true));
                root.Children.Add(PgLive(PgDisclosure, 15, false, PgMuted));
                root.Children.Add(PgLive(PgMessage, 15, false, PgWarning));
                root.Children.Add(PgActions(PgButton(PgPrimary, primary: true), PgButton(PgSecondary), PgButton(PgSwitchServer)));
                break;
            case 2:
                root.Children.Add(PgAccountBanner());
                root.Children.Add(PgRow(PgLabel("同步范围", 20, true), PgButton(PgPrimary)));
                root.Children.Add(PgScopes(false));
                root.Children.Add(PgLabel("同步所选类别的已有与新增资料。授权管理员可以查看同步内容。", 14, false, PgMuted));
                root.Children.Add(PgRule());
                root.Children.Add(PgRow(PgActions(PgButton(PgSwitchServer), PgButton(PgUserCenter)),
                    PgActions(PgButton(PgCopies), PgButton(PgLogout))));
                break;
            case 3:
                root.Children.Add(PgAccountBanner());
                root.Children.Add(PgActions(PgButton(PgPrimary, primary: true), PgButton(PgSecondary)));
                break;
            case 4:
                PgDevicePage(root);
                break;
            case 5:
                PgConflictPage(root);
                break;
            case 6:
                PgRecoveryPage(root);
                break;
            case 7:
                root.Children.Add(PgLive(PgStatus, 19, true));
                root.Children.Add(PgReadOnly(PgCopyText, "冲突副本全文"));
                root.Children.Add(PgTextInput(PgCopyCode, "快捷码", "输入快捷码", 128, submit: () => PgPrimary));
                root.Children.Add(PgLive(PgMessage, 14, false, PgMuted));
                root.Children.Add(PgRow(PgActions(PgButton(PgPrevious), PgButton(PgNext)),
                    PgButton(PgPrimary, primary: true)));
                break;
            case 8:
                root.Children.Add(PgForm(_ =>
                {
                    var form = PgStack(13);
                    form.Children.Add(PgIcon("\uE753", 42));
                    form.Children.Add(PgLabel("连接你的服务器", 23, true));
                    form.Children.Add(PgLive(PgStatus, 15, false, PgAccent));
                    form.Children.Add(PgTextInput(PgAddress, "服务器地址", "https://sync.example.com", 512,
                        () => "仅支持 HTTPS，检测通过后再登录。", () => PgEnabled(PgPrimary) ? PgPrimary : PgDetect));
                    form.Children.Add(PgLive(PgMessage, 15, false, PgMuted));
                    form.Children.Add(PgLive(PgDisclosure, 14, false, PgMuted));
                    form.Children.Add(PgRow(PgButton(PgSecondary),
                        PgActions(PgButton(PgDetect), PgButton(PgPrimary, primary: true))));
                    return form;
                }, page));
                break;
            case 9:
            case 10:
                root.Children.Add(PgForm(PgLoginContent, page));
                break;
            case 11:
                root.Children.Add(PgForm(_ =>
                {
                    var form = PgStack(13);
                    form.Children.Add(PgLabel("找回登录密码", 23, true));
                    form.Children.Add(PgServer(true));
                    form.Children.Add(PgTextInput(PgUsername, "用户名或已验证的邮箱", "输入账号", 254,
                        submit: () => PgPrimary));
                    form.Children.Add(PgLive(PgDisclosure, 15, false, PgMuted));
                    form.Children.Add(PgLive(PgMessage, 15, false, PgMuted));
                    form.Children.Add(PgRow(PgButton(PgSecondary), PgButton(PgPrimary, primary: true)));
                    return form;
                }, page));
                break;
            case 12:
                root.Children.Add(PgAccountBanner(true));
                var count = PgDerived(() =>
                {
                    int selected = Array.FindAll(PgScopeIds, PgChecked).Length;
                    return $"已选 {selected} / 4";
                }, 15, true, PgAccent);
                root.Children.Add(PgRow(PgLabel("同步范围", 20, true), PgActions(count, PgButton(PgAll))));
                root.Children.Add(PgScopes(true));
                root.Children.Add(PgLive(PgDisclosure, 15, false, PgMuted));
                root.Children.Add(PgRow(PgButton(PgDevices),
                    PgActions(PgButton(PgSecondary), PgButton(PgPrimary, primary: true))));
                break;
            case 13:
                root.Children.Add(PgForm(_ =>
                {
                    var form = PgStack(13);
                    form.Children.Add(PgLabel("核对原服务器的待同步资料", 23, true));
                    form.Children.Add(PgServer());
                    form.Children.Add(PgLive(PgMessage, 17, true, PgWarning));
                    form.Children.Add(PgLive(PgDisclosure, 15, false, PgMuted));
                    form.Children.Add(PgButton(PgPreserve));
                    form.Children.Add(PgRow(PgButton(PgSecondary), PgButton(PgPrimary, primary: true)));
                    return form;
                }, page));
                break;
            case 14:
                root.Children.Add(PgForm(_ =>
                {
                    var form = PgStack(13);
                    form.Children.Add(PgLabel("验证本人", 23, true));
                    form.Children.Add(PgServer());
                    form.Children.Add(PgLive(PgMessage, 15, false, PgMuted));
                    form.Children.Add(PgSecret(PgPassword, PgRevealPassword, "当前账户密码", "输入密码", 1024));
                    form.Children.Add(PgRow(PgButton(PgSecondary), PgButton(PgPrimary, primary: true)));
                    return form;
                }, page));
                root.KeyDown += (_, e) =>
                {
                    if (e.Key == VirtualKey.Escape && PgEnabled(PgSecondary))
                    {
                        e.Handled = true;
                        Send(PgSecondary);
                    }
                };
                break;
            default:
                root.Children.Add(PgLabel("正在读取账户状态…", 17, false, PgMuted));
                break;
        }

        PgApply();
        root.Loaded += (_, _) =>
        {
            int target = page switch
            {
                8 => PgAddress,
                9 when PgText(PgUsername).Length != 0 => PgPassword,
                9 or 10 or 11 => PgUsername,
                14 => PgPassword,
                _ => 0
            };
            if (pgRenderedAccountPage == page && PgEnabled(target) && pgInputs.TryGetValue(target, out var input))
                input.Focus(FocusState.Programmatic);
        };
        return root;
    }

    private void PgDevicePage(StackPanel root)
    {
        var devices = PgStack(7);
        devices.Children.Add(PgRow(PgLabel("已授权设备", 20, true), PgButton(PgRefresh)));
        var empty = PgDerived(() => PgPresent(PgDeviceName) ? ""
            : PgPresent(PgSecondary) ? "开启同步后可以管理设备。" : "暂无可用设备信息，可以稍后刷新。",
            16, false, PgMuted);
        devices.Children.Add(empty);
        for (int i = 0; i < 4; i++)
        {
            int name = PgDeviceName + i;
            int detail = PgDeviceDetail + i;
            int revoke = PgRevoke + i;
            var texts = PgStack(4);
            texts.Children.Add(PgLive(name, 17, true));
            texts.Children.Add(PgLive(detail, 14, false, PgMuted));
            var identity = PgActions(PgIcon("\uE772"), texts);
            var card = PgCard(PgRow(identity, PgButton(revoke)));
            PgFieldVisibility(card, name);
            devices.Children.Add(card);
        }
        devices.Children.Add(PgLabel("撤销后设备将停止同步，已下载的资料会保留。", 14, false, PgMuted));
        devices.Children.Add(PgLive(PgMessage, 15, false, PgWarning));
        devices.Children.Add(PgRow(PgActions(PgButton(PgPrevious), PgButton(PgNext)), PgButton(PgSecondary)));
        root.Children.Add(devices);
    }

    private void PgConflictPage(StackPanel root)
    {
        root.Children.Add(PgLive(PgStatus, 21, true, PgWarning));
        root.Children.Add(PgLive(PgMessage, 15, false, PgMuted));
        var sideBySide = new Grid { ColumnSpacing = 12 };
        sideBySide.ColumnDefinitions.Add(new ColumnDefinition());
        sideBySide.ColumnDefinitions.Add(new ColumnDefinition());
        foreach (var (column, choice, value, name) in new[]
        {
            (0, PgLocalChoice, PgLocalText, "本机版本"), (1, PgRemoteChoice, PgRemoteText, "服务器版本")
        })
        {
            var part = PgStack(8);
            part.Children.Add(PgButton(choice, selected: () => PgChecked(choice)));
            part.Children.Add(PgReadOnly(value, name));
            var card = PgCard(part, 12);
            Grid.SetColumn(card, column);
            sideBySide.Children.Add(card);
        }
        root.Children.Add(sideBySide);
        root.Children.Add(PgButton(PgBoth, selected: () => PgChecked(PgBoth)));
        root.Children.Add(PgRow(PgButton(PgSecondary), PgButton(PgPrimary, primary: true)));
    }

    private void PgRecoveryPage(StackPanel root)
    {
        var form = PgStack(13);
        form.Children.Add(PgLive(PgStatus, 22, true, PgWarning));
        form.Children.Add(PgServer());
        form.Children.Add(PgLive(PgMessage, 15, false, PgMuted));
        form.Children.Add(PgRow(PgLive(PgFileName, 15, false, PgMuted), PgButton(PgFile)));
        form.Children.Add(PgSecret(PgRecoveryCode, PgRevealCode, "恢复码", "输入对应的恢复码", 256));
        form.Children.Add(PgLabel("恢复前仅使用本机资料。", 14, false, PgMuted));
        form.Children.Add(PgRow(PgButton(PgSecondary),
            PgActions(PgButton(PgLogout), PgButton(PgPrimary, primary: true))));
        root.Children.Add(PgCard(form, 22));
    }
}
