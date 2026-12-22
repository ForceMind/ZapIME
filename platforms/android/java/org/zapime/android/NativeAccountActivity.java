// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.os.Bundle;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.IOException;
import java.util.Arrays;
import java.util.UUID;
import java.util.concurrent.RejectedExecutionException;

/** Generic account setup and server switch. Password and proof stay in this short-lived activity. */
public final class NativeAccountActivity extends Activity {
    static final String REAUTH_SCOPES = "reauth_scopes";
    static final String REAUTH_ACCOUNT = "reauth_account";
    static final String CURRENT_SERVER = "current_server";
    private static final int GREEN = 0xff16804d, AMBER = 0xffa66609;
    private static final int[] KINDS = {1, 3, 4, 5};
    private static final String[] LABELS = {"个人词库", "常用短语", "收藏", "云剪贴板"};
    private String oldOrigin, address = "", username = "";
    private int reauthScopes;
    private UUID reauthAccount;
    private TextView feedback;
    private NativeAccount.Capability detected;
    private NativeAccount.Proof proof;
    private SyncConsentStore.State activated;
    private SyncHttp.Cancellation inFlight;
    private boolean switchingPaused, committed;
    private boolean currentOnly;
    private interface Operation<T> { T run(SyncHttp.Cancellation cancel) throws IOException; }
    private interface Completed<T> { void accept(T value); }
    private interface Failed { void accept(Exception error); }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        oldOrigin = AccountWorkspace.activeOrigin(this);
        if (state != null) {
            if (state.getBoolean("committed") ||
                    !java.util.Objects.equals(oldOrigin, state.getString("original_origin"))) {
                openStatus();
                return;
            }
            address = state.getString("address", "");
            username = state.getString("username", "");
        }
        reauthScopes = getIntent().getIntExtra(REAUTH_SCOPES, 0) & SyncConsentStore.SELECTED_SCOPES;
        String account = getIntent().getStringExtra(REAUTH_ACCOUNT);
        if (account != null) {
            try { reauthAccount = UUID.fromString(account); }
            catch (IllegalArgumentException bad) { finish(); return; }
        }
        currentOnly = getIntent().getBooleanExtra(CURRENT_SERVER, false) || reauthAccount != null;
        if (currentOnly && oldOrigin != null) address = oldOrigin;
        showServer();
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putString("address", address);
        state.putString("username", username);
        state.putBoolean("committed", committed);
        state.putString("original_origin", oldOrigin);
    }

    private LinearLayout screen(String heading) {
        LinearLayout page = Ui.page(this);
        Button back = Ui.button(this, "‹  账号与同步", Ui.BG, false);
        back.setOnClickListener(v -> onBackPressed());
        Ui.addButton(page, back);
        TextView title = Ui.text(this, heading, 28, Ui.INK);
        title.setTypeface(null, android.graphics.Typeface.BOLD);
        page.addView(title);
        return page;
    }

    private EditText input(LinearLayout card, String label, String id, String value, int type) {
        card.addView(Ui.text(this, label, 14, Ui.INK));
        EditText input = new EditText(this);
        input.setSingleLine(true);
        input.setContentDescription(id);
        input.setInputType(type);
        input.setImeOptions(android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
                | android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
        input.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        input.setSaveEnabled(false);
        input.setText(value);
        Ui.field(input);
        card.addView(input);
        return input;
    }

    private Button action(LinearLayout page, String label, String id, boolean primary, Runnable run) {
        Button button = Ui.button(this, label, primary ? Ui.BLUE : Ui.BG, primary);
        button.setContentDescription(id);
        button.setOnClickListener(v -> { if (inFlight == null) run.run(); });
        Ui.addButton(page, button);
        return button;
    }

    private void status(LinearLayout page, String message) {
        feedback = Ui.text(this, message, 15, Ui.MUTED);
        feedback.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        page.addView(feedback);
    }

    private void feedback(String text, int color) {
        if (feedback != null) {
            feedback.setText(text);
            feedback.setTextColor(color);
        }
    }

    private void showServer() {
        detected = null;
        boolean changing = oldOrigin != null && !currentOnly;
        LinearLayout page = screen(changing ? "切换服务器" : "连接服务器");
        LinearLayout card = Ui.card(page);
        if (changing) card.addView(Ui.text(this, "当前服务器\n" + oldOrigin, 16, Ui.INK));
        EditText server = input(card, changing ? "新服务器地址" : "服务器地址",
                "s7-server", address, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        server.setHint("https://sync.example.com");
        server.setEnabled(!currentOnly);
        status(card, "仅连接你信任的 HTTPS 服务器。");
        if (changing) card.addView(Ui.text(this,
                "需重新登录，原资料保留在本机，不会上传到新服务器。", 14, AMBER));
        Button next = action(page, changing ? "切换并登录" : "下一步", "s7-next", true,
                () -> prepareLogin(changing));
        next.setEnabled(false);
        Runnable detect = () -> {
            address = server.getText().toString().trim();
            detected = null;
            next.setEnabled(false);
            server.setEnabled(false);
            String candidate = address;
            run("正在检测连接…", cancellation -> NativeAccount.detect(candidate, cancellation), found -> {
                detected = found;
                address = found.config.syncServer.toString();
                server.setText(address);
                server.setEnabled(!currentOnly);
                detected = found;
                next.setEnabled(true);
                feedback("连接正常 · 支持账号密码登录", GREEN);
                if (changing && address.equals(oldOrigin)) {
                    next.setEnabled(false);
                    feedback("已在使用此服务器。", Ui.MUTED);
                }
            }, () -> server.setEnabled(!currentOnly));
        };
        action(page, "检测连接", "s7-detect", false, detect);
        page.removeView(next);
        page.addView(next);
        server.setOnEditorActionListener((view, id, event) -> { if (inFlight == null) detect.run(); return true; });
        server.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {
                address = s.toString();
                detected = null;
                next.setEnabled(false);
                if (inFlight == null) feedback("请检测连接。", Ui.MUTED);
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        Button cancel = action(page, "取消", "s7-cancel", false, this::finish);
        cancel.setOnClickListener(v -> onBackPressed());
        Ui.showPage(this, page);
        if (currentOnly) detect.run();
    }

    private void prepareLogin(boolean changing) {
        if (detected == null) return;
        if (!changing) { showLogin(); return; }
        run("正在核对原服务器待发资料…", cancellation -> {
            cancellation.check();
            return AccountWorkspace.pending(getApplicationContext());
        }, count -> {
            if (count == 0) showLogin();
            else new AlertDialog.Builder(this).setTitle("切换前有待发资料")
                    .setMessage("有 " + count + " 条资料尚未发送。可以先同步至原服务器，也可以保留在原账号下。")
                    .setNegativeButton("取消切换", null)
                    .setNeutralButton("保留在本机，继续切换", (d, b) -> showLogin())
                    .setPositiveButton("先同步", (d, b) -> syncOld()).show();
        }, null);
    }

    private void syncOld() {
        ForegroundSync.pauseSwitch();
        switchingPaused = true;
        run("正在同步到原服务器…", cancellation -> {
            SyncConsentStore.State state = SyncConsentStore.load(getApplicationContext());
            if (state.expectedKey == null) throw new SyncHttp.Failure("sync_disabled");
            SyncRound.Result result = SyncTransfer.runAutomatic(getApplicationContext(),
                    AccountLoginProtocol.Config.nativeConfig(oldOrigin), state.generation, cancellation, () -> {});
            if (result.uploadBudgetReached || result.downloadBudgetReached || AccountWorkspace.pending(getApplicationContext()) > 0)
                throw new SyncHttp.Failure("sync_pending");
            return true;
        }, ignored -> { releasePause(); showLogin(); }, this::releasePause);
    }

    private static final int AUTH_BG = 0xffe5f1ff, AUTH_INK = 0xff162b50;
    private static final int AUTH_BLUE = 0xff185fe3, AUTH_RED = 0xffc92541;
    private static final int AUTH_BORDER = 0xffc4d3e9, AUTH_DISABLED = 0xffe5ebf6;

    private LinearLayout authScreen(String heading, Runnable backAction) {
        LinearLayout page = Ui.column(this);
        page.setBackgroundColor(AUTH_BG);
        page.setFocusableInTouchMode(true);
        page.requestFocus();
        getWindow().setStatusBarColor(AUTH_BG);
        getWindow().setNavigationBarColor(android.graphics.Color.WHITE);
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        Button back = Ui.button(this, "‹  账号与同步", AUTH_BG, false);
        back.setGravity(android.view.Gravity.START | android.view.Gravity.CENTER_VERTICAL);
        back.setTextColor(AUTH_INK);
        back.setOnClickListener(v -> {
            if (inFlight == null) backAction.run();
        });
        Ui.addButton(page, back);
        LinearLayout headingRow = new LinearLayout(this);
        headingRow.setGravity(android.view.Gravity.CENTER_VERTICAL);
        headingRow.setPadding(Ui.dp(this, 22), 0, Ui.dp(this, 13), Ui.dp(this, 8));
        TextView title = Ui.text(this, heading, 26, AUTH_INK);
        title.setTypeface(null, android.graphics.Typeface.BOLD);
        headingRow.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        headingRow.addView(new AccountBanner(this), new LinearLayout.LayoutParams(
                Ui.dp(this, 146), Ui.dp(this, 86)));
        page.addView(headingRow);
        return page;
    }

    private LinearLayout authCard(LinearLayout page) {
        LinearLayout card = Ui.column(this);
        card.setPadding(Ui.dp(this, 22), Ui.dp(this, 16), Ui.dp(this, 22), Ui.dp(this, 24));
        card.setBackground(Ui.shape(this, android.graphics.Color.WHITE, 24));
        page.addView(card, new LinearLayout.LayoutParams(-1, -2, 1));
        return card;
    }

    private Button authAction(LinearLayout parent, String label, String id, boolean primary, Runnable run) {
        Button button = action(parent, label, id, primary, run);
        button.setTextColor(primary ? new android.content.res.ColorStateList(
                new int[][]{{-android.R.attr.state_enabled}, {}}, new int[]{0xff617694, android.graphics.Color.WHITE})
                : android.content.res.ColorStateList.valueOf(AUTH_BLUE));
        if (primary) {
            android.graphics.drawable.StateListDrawable states = new android.graphics.drawable.StateListDrawable();
            states.addState(new int[]{-android.R.attr.state_enabled}, Ui.shape(this, AUTH_DISABLED, 9));
            states.addState(new int[]{}, Ui.shape(this, AUTH_BLUE, 9));
            button.setBackground(new android.graphics.drawable.RippleDrawable(
                    android.content.res.ColorStateList.valueOf(0x25ffffff), states, null));
        } else button.setBackground(Ui.shape(this, android.graphics.Color.TRANSPARENT, 8));
        return button;
    }

    private Button authLink(LinearLayout parent, String label, String id, Runnable run) {
        Button button = authAction(parent, label, id, false, run);
        button.setTextSize(14);
        return button;
    }

    private Button serverBadge(LinearLayout parent, Runnable changeAddress) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        TextView server = Ui.text(this, "●  " + detected.config.syncServer + "\n已连接", 13, GREEN);
        server.setTypeface(null, android.graphics.Typeface.BOLD);
        row.addView(server, new LinearLayout.LayoutParams(0, -2, 1));
        Button change = null;
        if (!currentOnly && changeAddress != null) {
            change = Ui.button(this, "更换", android.graphics.Color.TRANSPARENT, false);
            change.setTextColor(AUTH_BLUE);
            change.setContentDescription("s7-change-address");
            change.setOnClickListener(v -> { if (inFlight == null) changeAddress.run(); });
            row.addView(change, new LinearLayout.LayoutParams(-2, Ui.dp(this, 48)));
        }
        parent.addView(row);
        View rule = new View(this);
        rule.setBackgroundColor(0xffe0e7f1);
        parent.addView(rule, new LinearLayout.LayoutParams(-1, Ui.dp(this, 1)));
        return change;
    }

    private void formTitle(LinearLayout parent, String label) {
        TextView title = Ui.text(this, label, 14, AUTH_INK);
        title.setTypeface(null, android.graphics.Typeface.BOLD);
        LinearLayout.LayoutParams margin = new LinearLayout.LayoutParams(-1, -2);
        margin.topMargin = Ui.dp(this, 14);
        parent.addView(title, margin);
    }

    private android.graphics.drawable.Drawable outline(int color) {
        android.graphics.drawable.GradientDrawable border = Ui.shape(this, android.graphics.Color.WHITE, 9);
        border.setStroke(Ui.dp(this, 1), color);
        return border;
    }

    private EditText authInput(LinearLayout parent, String id, String initial, int type, String hint) {
        EditText edit = new EditText(this);
        edit.setSingleLine(true);
        edit.setContentDescription(id);
        edit.setInputType(type);
        edit.setImeOptions(android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
                | android.view.inputmethod.EditorInfo.IME_ACTION_NEXT);
        edit.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        edit.setSaveEnabled(false);
        edit.setText(initial);
        edit.setHint(hint);
        edit.setTextColor(AUTH_INK);
        edit.setTextSize(16);
        edit.setHintTextColor(Ui.MUTED);
        edit.setPadding(Ui.dp(this, 12), 0, Ui.dp(this, 12), 0);
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(-1, Ui.dp(this, 48));
        size.topMargin = Ui.dp(this, 7);
        parent.addView(edit, size);
        edit.setBackground(outline(AUTH_BORDER));
        return edit;
    }

    private TextView fieldMessage(LinearLayout parent, String id) {
        TextView message = Ui.text(this, "", 12, Ui.MUTED);
        message.setContentDescription(id);
        message.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        LinearLayout.LayoutParams space = new LinearLayout.LayoutParams(-1, -2);
        space.topMargin = Ui.dp(this, 5);
        parent.addView(message, space);
        return message;
    }

    private void hideFormKeyboard(EditText field) {
        android.view.inputmethod.InputMethodManager keyboard =
                (android.view.inputmethod.InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
        if (keyboard != null) keyboard.hideSoftInputFromWindow(field.getWindowToken(), 0);
    }

    private void observe(EditText field, Runnable changed) {
        field.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override public void afterTextChanged(Editable s) { changed.run(); }
        });
    }

    private void showLogin() { showLogin(false); }

    private void showLogin(boolean registered) {
        if (detected == null) { showServer(); return; }
        new Credentials(false, registered, "").show();
    }

    private void showRegister() {
        if (detected == null) { showServer(); return; }
        if (!detected.registration) { showRegistrationClosed(); return; }
        new Credentials(true, false, "").show();
    }

    private void showRegistrationClosed() {
        LinearLayout page = authScreen("注册账号", this::showLogin);
        LinearLayout card = authCard(page);
        serverBadge(card, this::showServer);
        formTitle(card, "当前服务器未开放注册");
        card.addView(Ui.text(this, "已有账号仍可登录，或联系管理员开通账号。", 14, Ui.MUTED));
        authAction(card, "去登录", "s7-back-login", true, this::showLogin);
        if (!currentOnly) authLink(card, "更换服务器", "s7-register-change", this::showServer);
        Ui.showPage(this, page);
    }

    private void showRegistrationUnknown(String email) {
        LinearLayout page = authScreen("注册账号", this::showLogin);
        LinearLayout card = authCard(page);
        serverBadge(card, this::showServer);
        formTitle(card, "用户名");
        card.addView(Ui.text(this, username, 16, AUTH_INK));
        TextView notice = Ui.text(this, "网络异常，暂时无法确认注册结果。请先尝试登录，避免重复创建账号。", 14, AMBER);
        notice.setPadding(Ui.dp(this, 12), Ui.dp(this, 12), Ui.dp(this, 12), Ui.dp(this, 12));
        notice.setBackground(Ui.shape(this, 0xfffff3df, 10));
        card.addView(notice);
        authAction(card, "去登录", "s7-back-login", true, this::showLogin);
        authLink(card, "返回注册", "s7-return-register", () -> new Credentials(true, false, email).show());
        Ui.showPage(this, page);
    }

    private final class Credentials {
        final boolean registration, registered;
        final String priorEmail;
        final LinearLayout page, card;
        EditText user, password, email;
        LinearLayout passwordFrame, emailFields;
        TextView userMessage, passwordMessage, emailMessage;
        Button change, reveal, addEmail, submit, alternate, forgot, recheck;
        boolean busy, revealed, failedUser, failedEmail, failedPassword;

        Credentials(boolean registration, boolean registered, String priorEmail) {
            this.registration = registration;
            this.registered = registered;
            this.priorEmail = priorEmail;
            page = authScreen(registration ? "注册账号" : "登录账号", () -> {
                if (password != null) password.getText().clear();
                if (registration) showLogin();
                else showServer();
            });
            card = authCard(page);
        }

        void show() {
            change = serverBadge(card, () -> {
                password.getText().clear();
                showServer();
            });
            status(card, registered ? "注册成功，请使用刚设置的密码登录。" : "");
            if (registered) {
                feedback.setTextColor(GREEN);
                feedback.setPadding(Ui.dp(NativeAccountActivity.this, 10), Ui.dp(NativeAccountActivity.this, 8),
                        Ui.dp(NativeAccountActivity.this, 10), Ui.dp(NativeAccountActivity.this, 8));
                feedback.setBackground(Ui.shape(NativeAccountActivity.this, 0xffe0f4eb, 8));
            } else feedback.setVisibility(View.GONE);
            formTitle(card, "用户名");
            user = authInput(card, registration ? "s7-register-username" : "s7-username",
                    username, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD,
                    registration ? "例如 lin_2026" : "请输入用户名或已验证邮箱");
            userMessage = fieldMessage(card, "s7-username-feedback");
            formTitle(card, "密码");
            passwordFrame = new LinearLayout(NativeAccountActivity.this);
            passwordFrame.setGravity(android.view.Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams passwordSize = new LinearLayout.LayoutParams(-1, Ui.dp(NativeAccountActivity.this, 48));
            passwordSize.topMargin = Ui.dp(NativeAccountActivity.this, 7);
            card.addView(passwordFrame, passwordSize);
            password = authInput(passwordFrame, registration ? "s7-register-password" : "s7-password", "",
                    InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD,
                    registration ? "设置 12–128 个字符的密码" : "请输入登录密码");
            password.setBackgroundColor(android.graphics.Color.TRANSPARENT);
            password.setLayoutParams(new LinearLayout.LayoutParams(0, -1, 1));
            password.setImeOptions(android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
                    | android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
            reveal = Ui.button(NativeAccountActivity.this, "", android.graphics.Color.TRANSPARENT, false);
            reveal.setContentDescription("显示密码");
            reveal.setTooltipText("显示密码");
            reveal.setCompoundDrawablesWithIntrinsicBounds(Ui.icon(NativeAccountActivity.this, "eye", Ui.MUTED), null, null, null);
            reveal.setPadding(Ui.dp(NativeAccountActivity.this, 10), 0, 0, 0);
            passwordFrame.addView(reveal, new LinearLayout.LayoutParams(Ui.dp(NativeAccountActivity.this, 44), -1));
            reveal.setOnClickListener(v -> setRevealed(!revealed));
            passwordMessage = fieldMessage(card, "s7-password-feedback");
            if (registration) {
                addEmail = authLink(card, "›  添加邮箱（选填）", "s7-add-email", this::toggleEmail);
                addEmail.setGravity(android.view.Gravity.START | android.view.Gravity.CENTER_VERTICAL);
                if (!detected.mail) card.addView(Ui.text(NativeAccountActivity.this,
                        "当前服务器未开启邮件找回", 12, Ui.MUTED));
                emailFields = Ui.column(NativeAccountActivity.this);
                card.addView(emailFields);
                formTitle(emailFields, "邮箱（选填）");
                email = authInput(emailFields, "s7-register-email", priorEmail,
                        InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS, "name@example.com");
                emailMessage = fieldMessage(emailFields, "s7-email-feedback");
                emailFields.setVisibility(priorEmail.isEmpty() ? View.GONE : View.VISIBLE);
                if (!priorEmail.isEmpty()) addEmail.setText("⌄  邮箱（选填）");
                email.setImeOptions(android.view.inputmethod.EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
                        | android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
                email.setOnEditorActionListener((view, id, event) -> { submit(); return true; });
                observe(email, () -> { if (!busy) { failedEmail = false; validate(); } });
                email.setOnFocusChangeListener((v, hasFocus) -> validate());
            }
            submit = authAction(card, registration ? "注册账号" : "登录",
                    registration ? "s7-submit-register" : "s7-login", true, this::submit);
            if (registration) alternate = authLink(card, "已有账号？  去登录", "s7-back-login", () -> {
                password.getText().clear();
                showLogin();
            });
            else if (reauthAccount == null) {
                LinearLayout links = new LinearLayout(NativeAccountActivity.this);
                card.addView(links);
                LinearLayout left = Ui.column(NativeAccountActivity.this);
                LinearLayout right = Ui.column(NativeAccountActivity.this);
                links.addView(left, new LinearLayout.LayoutParams(0, -2, 1));
                links.addView(right, new LinearLayout.LayoutParams(0, -2, 1));
                alternate = authLink(left, "注册账号", "s7-register", () -> {
                    password.getText().clear();
                    showRegister();
                });
                forgot = authLink(right, "忘记密码", "s7-forgot", () -> {
                    password.getText().clear();
                    showForgot();
                });
            }
            recheck = authLink(card, "重新检测服务器", "s7-recheck", () -> {
                password.getText().clear();
                showServer();
            });
            recheck.setVisibility(View.GONE);
            observe(user, () -> {
                if (!busy) {
                    username = user.getText().toString();
                    failedUser = false;
                    validate();
                }
            });
            observe(password, () -> {
                if (!busy) { failedPassword = false; validate(); }
            });
            user.setOnFocusChangeListener((v, hasFocus) -> validate());
            password.setOnFocusChangeListener((v, hasFocus) -> {
                if (!hasFocus && revealed) setRevealed(false);
                validate();
            });
            // A window can lose focus without moving focus to a different field.
            password.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
                final android.view.ViewTreeObserver.OnWindowFocusChangeListener focus = hasFocus -> {
                    if (!hasFocus && revealed) setRevealed(false);
                };
                @Override public void onViewAttachedToWindow(View view) {
                    view.getViewTreeObserver().addOnWindowFocusChangeListener(focus);
                }
                @Override public void onViewDetachedFromWindow(View view) {
                    view.getViewTreeObserver().removeOnWindowFocusChangeListener(focus);
                }
            });
            user.setOnEditorActionListener((v, id, event) -> { password.requestFocus(); return true; });
            password.setOnEditorActionListener((v, id, event) -> { submit(); return true; });
            validate();
            Ui.showPage(NativeAccountActivity.this, page);
            // The server test fills fields by their normal input controls.
            if (registered) password.requestFocus();
        }

        void toggleEmail() {
            boolean open = emailFields.getVisibility() != View.VISIBLE;
            // Keep a filled or invalid address visible until the user clears it.
            if (!open && email.length() != 0) return;
            emailFields.setVisibility(open ? View.VISIBLE : View.GONE);
            addEmail.setText(open ? "⌄  邮箱（选填）" : "›  添加邮箱（选填）");
            validate();
        }

        void setRevealed(boolean shown) {
            revealed = shown;
            int start = password.getSelectionStart(), end = password.getSelectionEnd();
            password.setTransformationMethod(shown ? null : android.text.method.PasswordTransformationMethod.getInstance());
            if (start >= 0 && end >= 0) password.setSelection(Math.min(start, password.length()), Math.min(end, password.length()));
            reveal.setTooltipText(shown ? "隐藏密码" : "显示密码");
            reveal.setContentDescription(shown ? "隐藏密码" : "显示密码");
            reveal.setCompoundDrawablesWithIntrinsicBounds(
                    Ui.icon(NativeAccountActivity.this, shown ? "eye-off" : "eye", Ui.MUTED), null, null, null);
        }

        void hint(TextView view, String text, boolean error, boolean good) {
            view.setText(text);
            view.setTextColor(error ? AUTH_RED : good ? GREEN : Ui.MUTED);
            view.setVisibility(text.isEmpty() ? View.GONE : View.VISIBLE);
        }

        String usernameText() { return user.getText().toString(); }
        String emailText() { return email == null ? "" : email.getText().toString(); }

        boolean valid() {
            String name = usernameText();
            return (registration ? AccountFormRules.username(name) : !name.trim().isEmpty() && name.length() <= 254)
                    && AccountFormRules.password(password.getText(), registration)
                    && AccountFormRules.email(emailText()) && !failedUser && !failedEmail && !failedPassword;
        }

        void validate() {
            if (submit == null || busy) return;
            String name = usernameText();
            boolean userValid = AccountFormRules.username(name);
            boolean userInvalid = registration && !name.isEmpty() && !userValid;
            String userHint = registration
                    ? (userValid ? "用户名格式正确" : "3–64 位，英文字母或数字开头，可含 . _ -")
                    : "";
            if (registration && failedUser) userHint = "用户名已被使用，换一个试试。";
            hint(userMessage, userHint, userInvalid || failedUser, registration && userValid && !failedUser);
            user.setBackground(outline(userInvalid || failedUser ? AUTH_RED : user.hasFocus() ? AUTH_BLUE : AUTH_BORDER));

            int length = AccountFormRules.passwordLength(password.getText());
            boolean passError = failedPassword || length < 0 || length > 128 || (registration && length > 0 && length < 12);
            String passHint = registration ? "可使用密码管理器生成安全密码。" : "";
            if (registration && length > 0) {
                passHint = "已输入 " + length + " 个字符";
                if (length < 12) passHint += " · 还差 " + (12 - length) + " 个，至少需要 12 个。";
                else if (length <= 128) passHint += " · 密码长度符合要求";
            }
            if (length > 128) passHint = "已输入 " + length + " 个字符，最多允许 128 个。";
            if (length < 0) passHint = "密码含无效字符，请重新输入。";
            if (failedPassword) passHint = "账号或密码错误，请重新输入。";
            hint(passwordMessage, passHint, passError, registration && length >= 12 && length <= 128 && !failedPassword);
            passwordFrame.setBackground(outline(passError ? AUTH_RED : password.hasFocus() ? AUTH_BLUE : AUTH_BORDER));
            if (email != null) {
                boolean emailValid = AccountFormRules.email(emailText());
                hint(emailMessage, failedEmail ? "邮箱已被使用，请修改或留空。"
                        : emailValid ? "可留空。" : "请输入有效邮箱地址。", failedEmail || !emailValid, false);
                email.setBackground(outline(failedEmail || !emailValid ? AUTH_RED : email.hasFocus() ? AUTH_BLUE : AUTH_BORDER));
            }
            submit.setEnabled(valid());
        }

        void lock(boolean locked) {
            busy = locked;
            for (View control : new View[]{user, password, reveal, change, addEmail, email, alternate, forgot, recheck})
                if (control != null) control.setEnabled(!locked);
            submit.setText(locked ? (registration ? "正在注册…" : "正在登录…") : registration ? "注册账号" : "登录");
            submit.setEnabled(!locked && valid());
        }

        void submit() {
            if (busy || inFlight != null || !valid()) return;
            username = usernameText();
            String loginName = registration ? username : username.trim();
            String mail = emailText();
            NativeAccount.Capability capability = detected;
            hideFormKeyboard(password);
            setRevealed(false);
            failedUser = failedEmail = failedPassword = false;
            lock(true);
            char[] secret = takeSecret(password);
            feedback.setVisibility(View.VISIBLE);
            feedback.setBackgroundColor(android.graphics.Color.TRANSPARENT);
            if (registration) {
                runWithFailure("正在注册…", cancellation -> {
                    try {
                        NativeAccount.register(capability, loginName, secret, mail, cancellation);
                        return true;
                    } finally { Arrays.fill(secret, '\0'); }
                }, ignored -> showLogin(true), error -> {
                    Arrays.fill(secret, '\0');
                    failed(error, mail);
                });
            } else {
                ForegroundSync.pauseSwitch();
                switchingPaused = true;
                runWithFailure("正在登录…", cancellation -> {
                    try {
                        NativeAccount.Proof verified = NativeAccount.login(capability, loginName, secret, cancellation);
                        if (reauthAccount != null && !reauthAccount.equals(verified.scope.account))
                            throw new SyncHttp.Failure("identity");
                        activated = AccountWorkspace.activate(getApplicationContext(), verified.scope, verified.token, cancellation);
                        return verified;
                    } finally { Arrays.fill(secret, '\0'); }
                }, verified -> {
                    committed = true;
                    proof = verified;
                    ForegroundSync.install(getApplication(), verified.scope.config);
                    releasePause();
                    if (reauthScopes != 0) enable(reauthScopes);
                    else if (activated.expectedKey != null && activated.selectedScopes != 0) openStatus();
                    else showFirstSync();
                }, error -> {
                    Arrays.fill(secret, '\0');
                    failed(error, mail);
                });
            }
        }

        void failed(Exception error, String mail) {
            String code = error instanceof SyncHttp.Failure ? ((SyncHttp.Failure) error).code : "";
            if (registration && (code.equals("network") || code.equals("timeout") || code.equals("response"))) {
                showRegistrationUnknown(mail);
                return;
            }
            if (registration && code.equals("forbidden")) {
                detected = new NativeAccount.Capability(detected.config, false, detected.mail, detected.external);
                showRegistrationClosed();
                return;
            }
            lock(false);
            if (registration && code.equals("username_taken")) {
                failedUser = true;
                user.requestFocus();
                feedback("用户名已被使用。请更换用户名，或使用已有账号登录。", AUTH_RED);
            } else if (registration && code.equals("email_taken")) {
                failedEmail = true;
                emailFields.setVisibility(View.VISIBLE);
                addEmail.setText("⌄  邮箱（选填）");
                email.requestFocus();
                feedback("邮箱已被使用，请修改或留空。", AUTH_RED);
            } else if (!registration && code.equals("unauthorized")) {
                failedPassword = true;
                password.requestFocus();
                feedback("账号或密码错误，请重新输入。", AUTH_RED);
            } else {
                feedback(message(error), AMBER);
                if (code.equals("tls") || code.equals("redirect") || code.equals("unsupported") || code.equals("unavailable"))
                    recheck.setVisibility(View.VISIBLE);
            }
            validate();
        }
    }

    private void showForgot() {
        LinearLayout page = screen("忘记密码");
        LinearLayout card = Ui.card(page);
        card.addView(Ui.text(this, detected.config.syncServer.toString(), 16, Ui.MUTED));
        if (detected.mail) {
            EditText user = input(card, "用户名", "s7-forgot-username", username, InputType.TYPE_CLASS_TEXT);
            status(card, "若账号已绑定已验证的邮箱，请查收重置链接。");
            action(page, "发送重置链接", "s7-submit-forgot", true, () -> {
                String loginName = user.getText().toString().trim();
                if (loginName.isEmpty()) {feedback("请输入用户名。", AMBER); return;}
                run("正在提交…", cancellation -> { NativeAccount.forgot(detected, loginName, cancellation); return true; },
                        ignored -> feedback("如果账号已绑定已验证邮箱，请查收重置链接。", GREEN), null);
            });
        } else {
            status(card, "服务器尚未配置邮件。请联系管理员协助重置密码。");
        }
        action(page, "返回登录", "s7-back-login", false, this::showLogin);
        Ui.showPage(this, page);
    }

    private void showFirstSync() {
        LinearLayout page = authScreen("同步内容", this::openStatus);
        LinearLayout card = authCard(page);
        serverBadge(card, null);
        formTitle(card, "登录成功 · 选择同步范围");
        String name = activated.displayName == null ? activated.account.toString() : activated.displayName;
        card.addView(Ui.text(this, name, 16, AUTH_INK));
        CheckBox[] boxes = new CheckBox[KINDS.length];
        final int[] selection = {activated.selectedScopes & SyncConsentStore.SELECTED_SCOPES};
        for (int i = 0; i < KINDS.length; i++) {
            final int bit = 1 << KINDS[i];
            CheckBox box = new CheckBox(this);
            boxes[i] = box;
            box.setText(LABELS[i]);
            box.setTextColor(AUTH_INK);
            box.setMinimumHeight(Ui.dp(this, 48));
            box.setButtonTintList(new android.content.res.ColorStateList(
                    new int[][]{{android.R.attr.state_checked}, {}}, new int[]{AUTH_BLUE, AUTH_BORDER}));
            box.setChecked((selection[0] & bit) != 0);
            card.addView(box);
        }
        status(card, "含已有与新增资料，授权管理员可查看。自动学习和临时剪贴板仅留在本机。");
        Button sync = authAction(card, "开启同步", "s7-first-sync", true, () -> enable(selection[0]));
        sync.setEnabled(selection[0] != 0);
        for (int i = 0; i < boxes.length; i++) {
            final int bit = 1 << KINDS[i];
            boxes[i].setOnCheckedChangeListener((box, checked) -> {
                if (checked) selection[0] |= bit;
                else selection[0] &= ~bit;
                sync.setEnabled(selection[0] != 0);
            });
        }
        authLink(card, "暂不开启", "s7-only-login", this::openStatus);
        Ui.showPage(this, page);
    }

    private void enable(int selected) {
        NativeAccount.Proof verified = proof;
        if (selected == 0 || verified == null) return;
        run("正在准备同步…", cancellation -> {
            SyncConsentStore.State state = AccountWorkspace.authorize(getApplicationContext(),
                    verified.scope, verified.token, cancellation);
            return SyncConsentController.enable(getApplicationContext(), verified.scope.config,
                    state, cancellation, () -> {}, selected);
        }, result -> openStatus(), () -> {
            // A failed or expired proof must be obtained again.
            proof = null;
            new AlertDialog.Builder(this).setTitle("同步准备未完成")
                    .setMessage("账号已登录。返回账号与同步后可重新核对账号、设备和密钥。")
                    .setPositiveButton("返回", (d, b) -> openStatus()).show();
        });
    }

    private void openStatus() {
        proof = null;
        Intent target = new Intent(this, AccountSyncActivity.class);
        target.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP);
        startActivity(target);
        finish();
    }

    private static char[] takeSecret(EditText password) {
        Editable text = password.getText();
        char[] value = new char[text.length()];
        text.getChars(0, text.length(), value, 0);
        text.clear();
        return value;
    }

    private <T> void run(String message, Operation<T> operation, Completed<T> completed, Runnable failed) {
        runWithFailure(message, operation, completed, error -> {
            if (failed != null) failed.run();
            feedback(message(error), AMBER);
        });
    }

    private <T> void runWithFailure(String message, Operation<T> operation, Completed<T> completed, Failed failed) {
        if (inFlight != null) return;
        SyncHttp.Cancellation cancellation = new SyncHttp.Cancellation();
        inFlight = cancellation;
        feedback(message, Ui.MUTED);
        try {
            SyncWorker.EXECUTOR.execute(() -> {
                try {
                    T result = operation.run(cancellation);
                    runOnUiThread(() -> {
                        if (inFlight != cancellation) return;
                        inFlight = null;
                        if (!isDestroyed() && !isFinishing()) completed.accept(result);
                        else releasePause();
                    });
                } catch (IOException | RuntimeException error) {
                    runOnUiThread(() -> {
                        if (inFlight != cancellation) return;
                        inFlight = null;
                        releasePause();
                        if (isDestroyed() || isFinishing()) return;
                        failed.accept(error);
                    });
                }
            });
        } catch (RejectedExecutionException busy) {
            inFlight = null;
            releasePause();
            failed.accept(new SyncHttp.Failure("busy"));
        }
    }

    static String message(Exception error) {
        if (error instanceof SyncHttp.Failure) {
            switch (((SyncHttp.Failure) error).code) {
                case "server": return "请输入有效的 HTTPS 服务器地址。";
                case "tls": return "无法验证服务器证书，请核对域名和系统时间。";
                case "redirect": return "服务器返回了跳转，请核对原地址。";
                case "unsupported": case "response": return "服务不兼容，请联系管理员或更新服务器。";
                case "unauthorized": return "账号或密码错误，请重新输入。";
                case "forbidden": return "账号或操作未获授权，请联系管理员。";
                case "limited": return "操作过于频繁，请在 10 分钟后重试。";
                case "account_taken": return "用户名或邮箱已被使用，请修改后重试。";
                case "identity": return "登录账号与当前账号不一致。";
                case "cancelled": return "操作已取消。";
                case "timeout": case "network": return "无法连接服务器，请检查网络后重试。";
                case "invalid": return "服务器未接受资料，请核对输入格式。";
                case "unavailable": return "服务暂不可用，请稍后重新检测。";
                case "busy": return "页面正忙，请稍后重试。";
                case "sync_disabled": case "sync_pending": return "原服务器仍有待发资料，请核对原站同步状态。";
            }
        }
        return "操作未完成，请稍后重试。";
    }

    private void releasePause() {
        if (switchingPaused) {
            switchingPaused = false;
            ForegroundSync.resumeSwitch();
        }
    }

    @Override public void onBackPressed() {
        if (committed) { openStatus(); return; }
        if (inFlight != null) inFlight.cancel();
        finish();
    }

    @Override protected void onDestroy() {
        if (inFlight != null) inFlight.cancel();
        else releasePause();
        proof = null;
        super.onDestroy();
    }
}
