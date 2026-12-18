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

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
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

    private void showLogin() {
        if (detected == null) { showServer(); return; }
        LinearLayout page = screen("登录账号");
        LinearLayout card = Ui.card(page);
        card.addView(Ui.text(this, "✓  " + detected.config.syncServer, 16, GREEN));
        if (!currentOnly) action(card, "更换服务器地址", "s7-change-address", false, this::showServer);
        EditText user = input(card, "用户名", "s7-username", username, InputType.TYPE_CLASS_TEXT);
        EditText password = input(card, "密码", "s7-password", "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        CheckBox showPassword = new CheckBox(this);
        showPassword.setText("显示密码");
        showPassword.setOnCheckedChangeListener((v, checked) -> {
            password.setTransformationMethod(checked ? null : android.text.method.PasswordTransformationMethod.getInstance());
            password.setSelection(password.length());
        });
        card.addView(showPassword);
        status(card, "");
        Runnable login = () -> {
            if (inFlight != null) return;
            username = user.getText().toString().trim();
            char[] secret = takeSecret(password);
            if (username.isEmpty() || secret.length == 0 || secret.length > 128) {
                Arrays.fill(secret, '\0');
                feedback("请填写用户名和密码。", AMBER);
                return;
            }
            NativeAccount.Capability capability = detected;
            String loginName = username;
            ForegroundSync.pauseSwitch();
            switchingPaused = true;
            run("正在登录…", cancellation -> {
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
            }, () -> { Arrays.fill(secret, '\0'); releasePause(); });
        };
        action(page, "登录", "s7-login", true, login);
        password.setOnEditorActionListener((view, id, event) -> { login.run(); return true; });
        if (reauthAccount == null) {
            action(page, "注册账号", "s7-register", false, this::showRegister);
            action(page, "忘记密码", "s7-forgot", false, this::showForgot);
        }
        Ui.showPage(this, page);
    }

    private void showRegister() {
        if (!detected.registration) {
            new AlertDialog.Builder(this).setTitle("注册关闭").setMessage("请联系管理员创建账号。")
                    .setPositiveButton("返回登录", null).show();
            return;
        }
        LinearLayout page = screen("注册账号");
        LinearLayout card = Ui.card(page);
        card.addView(Ui.text(this, detected.config.syncServer.toString(), 16, Ui.MUTED));
        EditText user = input(card, "用户名", "s7-register-username", username, InputType.TYPE_CLASS_TEXT);
        EditText password = input(card, "密码 · 至少 12 个字符", "s7-register-password", "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        EditText email = input(card, "邮箱（选填）", "s7-register-email", "",
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS);
        status(card, "");
        action(page, "注册账号", "s7-submit-register", true, () -> {
            username = user.getText().toString().trim();
            String loginName = username, mail = email.getText().toString().trim();
            char[] secret = takeSecret(password);
            if (secret.length < 12 || secret.length > 128 || !loginName.matches("[a-zA-Z0-9][a-zA-Z0-9._-]{2,63}")) {
                Arrays.fill(secret, '\0');
                feedback("请输入有效用户名及 12–128 个字符的密码。", AMBER);
                return;
            }
            run("正在注册…", cancellation -> {
                NativeAccount.register(detected, loginName, secret, mail, cancellation);
                return true;
            }, ignored -> { showLogin(); feedback("注册成功，请登录。", GREEN); },
                    () -> Arrays.fill(secret, '\0'));
        });
        action(page, "返回登录", "s7-back-login", false, this::showLogin);
        Ui.showPage(this, page);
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
        LinearLayout page = screen("登录成功 · 选择同步范围");
        LinearLayout card = Ui.card(page);
        String name = activated.displayName == null ? activated.account.toString() : activated.displayName;
        card.addView(Ui.text(this, name + "\n" + proof.scope.config.syncServer, 16, Ui.INK));
        CheckBox[] boxes = new CheckBox[KINDS.length];
        final int[] selection = {activated.selectedScopes & SyncConsentStore.SELECTED_SCOPES};
        for (int i = 0; i < KINDS.length; i++) {
            final int bit = 1 << KINDS[i];
            CheckBox box = new CheckBox(this);
            boxes[i] = box;
            box.setText(LABELS[i]);
            box.setChecked((selection[0] & bit) != 0);
            card.addView(box);
        }
        status(card, "含已有与新增资料，授权管理员可查看。自动学习和临时剪贴板仅留在本机。");
        Button sync = action(page, "开启同步", "s7-first-sync", true, () -> enable(selection[0]));
        sync.setEnabled(selection[0] != 0);
        for (int i = 0; i < boxes.length; i++) {
            final int bit = 1 << KINDS[i];
            boxes[i].setOnCheckedChangeListener((box, checked) -> {
                if (checked) selection[0] |= bit;
                else selection[0] &= ~bit;
                sync.setEnabled(selection[0] != 0);
            });
        }
        action(page, "仅登录", "s7-only-login", false, this::openStatus);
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
                        if (failed != null) failed.run();
                        feedback(message(error), AMBER);
                    });
                }
            });
        } catch (RejectedExecutionException busy) {
            inFlight = null;
            releasePause();
            if (failed != null) failed.run();
            feedback("页面正忙，请稍后重试。", AMBER);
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
