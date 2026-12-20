/* SPDX-License-Identifier: GPL-3.0-only */
"use strict";
(() => {
  const API = "/console/api";
  const LOCAL = API + "/local";
  const messages = {
    unauthorized: "会话已失效，请重新登录。", forbidden: "没有此操作的权限。",
    account_banned: "此账号已被封禁，暂时无法访问用户中心或云同步。",
    conflict: "另一设备已修改这条资料。草稿已保留，请查看最新版本后再决定如何保存。",
    revision_conflict: "另一设备已修改这条资料。草稿已保留，请查看最新版本后再决定如何保存。",
    invalid_request: "提交内容未通过检查，请检查字段后重试。",
    console_key_unavailable: "旧资料待迁移。请回到已解锁的原设备，或先使用恢复包与恢复码恢复原密钥。",
    legacy_account: "此账号已有加密资料，请在持有原密钥的设备上确认迁移。",
    password_reset_unavailable: "登录服务尚未配置密码重置能力。",
    password_reset_identity_ambiguous: "此账号绑定了多个登录身份，请在登录服务中核对后重置密码。",
    duplicate_dictionary_entry: "相同的词条和编码已经存在，请修改草稿后再保存。",
    csrf_failed: "页面验证已失效，请重新载入后再操作。",
    record_expired: "这条剪贴板已过期，请重新载入列表。",
    record_deleted: "这条资料已删除，请重新载入列表。",
    not_found: "这条资料已不存在，请重新载入列表。",
    username_taken: "此用户名已被使用，请换一个用户名。",
    email_already_verified: "此邮箱已被其他账号验证，请联系管理员。",
    limit_reached: "操作频率过高，请稍后再试。"
  };
  class APIError extends Error {
    constructor(status, code) { super(messages[code] || (status === 409 ? messages.conflict : status === 410 ? messages.record_expired : "请求失败，请稍后重试。")); this.status = status; this.code = code; }
  }
  function newGate() {
    let generation = 0;
    return { advance: () => ++generation, current: (value) => generation === value, value: () => generation };
  }
  function validRevision(value) { return Number.isSafeInteger(value) && value >= 0; }
  function validKeyState(value) { return ["available", "empty", "required", "legacy"].includes(value); }
  function safeContent(content) {
    return content?.type === "dictionary" ? Number.isSafeInteger(content.weight) : content?.type === "clipboard" && validRevision(content.expires_at_ms);
  }
  function buildMutation(view, content, deleted, uuid) {
    const revision = view ? view.server_revision : 0;
    if (!validRevision(revision)) throw new Error("资料版本超出网页安全处理范围，请使用原设备处理。");
    if (!safeContent(content)) throw new Error("资料数值超出网页安全处理范围，请使用原设备处理。");
    return { operation_id: uuid(), record_id: view ? view.record.id : uuid(), base_revision: revision, deleted, content: { ...content } };
  }
  async function request(path, options = {}) {
    const headers = { Accept: "application/json" };
    if (options.body !== undefined) headers["Content-Type"] = "application/json";
    if (options.csrf) headers["X-CSRF-Token"] = options.csrf;
    if (options.account) headers["X-Console-Account-ID"] = options.account;
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), 20000);
    try {
      const response = await fetch(path, { method: options.method || "GET", credentials: "same-origin", cache: "no-store", redirect: "error", headers, signal: controller.signal, ...(options.body !== undefined ? { body: JSON.stringify(options.body) } : {}) });
      let value = {};
      if (response.status !== 204) {
        try { value = await response.json(); } catch { throw new APIError(response.status, "invalid_response"); }
      }
      if (!response.ok) throw new APIError(response.status, typeof value.error === "string" ? value.error : "request_failed");
      return value;
    } finally { clearTimeout(timer); }
  }
  // Node's built-in runner verifies protocol and asynchronous isolation without a browser.
  if (typeof module !== "undefined" && module.exports) { module.exports = { APIError, buildMutation, newGate, request, safeContent, validRevision }; return; }

  const app = document.getElementById("app");
  const adminMode = location.pathname.startsWith("/console/admin");
  const gate = newGate();
  const accountsGate = newGate();
  const configGate = newGate();
  const devicesGate = newGate();
  const storageGate = newGate();
  const storagePath = API + "/admin/storage";
  const authTokenPattern = /^[A-Za-z0-9_-]{43}$/;
  const queryRequest = new URLSearchParams(location.search || "").getAll("request");
  const nativeRequest = queryRequest.length === 1 && authTokenPattern.test(queryRequest[0]) ? queryRequest[0] : "";
  const invalidRequest = queryRequest.length > 0 && !nativeRequest;
  const tokenParams = new URLSearchParams((location.hash || "").replace(/^#/, ""));
  let linkMode = "";
  let authToken = "";
  for (const mode of ["reset", "verify"]) {
    if (!tokenParams.has(mode)) continue;
    linkMode = mode;
    if (tokenParams.size === 1 && tokenParams.getAll(mode).length === 1 && authTokenPattern.test(tokenParams.get(mode))) authToken = tokenParams.get(mode);
  }
  if (linkMode && typeof history !== "undefined") history.replaceState(null, "", location.pathname + (location.search || ""));
  let storageOpen = false;
  let storage = null;
  let storageDraft = null;
  let storageBusy = false;
  let storageLoading = false;
  let storageTested = false;
  let storageConfirm = false;
  let storageError = "";
  let storageNotice = "";
  let expiryTimer;
  let searchTimer;
  const uncertainAccounts = new Map();
  const state = { session: null, kind: "dictionary", rows: [], accounts: [], account: null, next: "", accountNext: "", loading: false, error: "", notice: "", editor: null, confirm: null, busy: false, unknown: false, unknownAction: "", keyRequired: false, keyState: "available", filter: "", accountsLoading: false, accountsError: "", started: false,
    config: null, configLoading: false, configError: "", authMode: linkMode || "login", authLogin: "", authEmail: "",
    security: false, adminCredentials: false, adminName: "", initialLogin: "", credentialsUnknown: false, credentialField: "",
    localPanel: null, resetURL: "", resetFor: "", resetTarget: "", devices: [], devicesVisible: false, devicesLoading: false, devicesError: "" };
  function el(tag, attrs = {}, ...children) {
    const node = document.createElement(tag);
    for (const [key, value] of Object.entries(attrs)) {
      if (value === undefined || value === null || value === false) continue;
      if (key.startsWith("on")) node.addEventListener(key.slice(2).toLowerCase(), value);
      else if (key === "class") node.className = value;
      else if (key === "value") node.value = value;
      else if (key === "checked" || key === "disabled") node[key] = value;
      else node.setAttribute(key, String(value));
    }
    for (const child of children.flat(Infinity)) {
      if (child === undefined || child === null || child === false) continue;
      node.append(child instanceof Node ? child : document.createTextNode(String(child)));
    }
    return node;
  }
  const btn = (text, click, cls = "", disabled = false, attrs = {}) => el("button", { type: "button", class: cls, onclick: click, disabled, "data-focus": typeof text === "string" ? text : undefined, ...attrs }, text);
  function dateText(value) { const d = new Date(value); return Number.isNaN(d.getTime()) ? "未知" : new Intl.DateTimeFormat("zh-CN", { dateStyle: "medium", timeStyle: "short" }).format(d); }
  function accountID(account) { return account.account_id; }
  function accountName(account) { return account.username || account.display_name || account.account_id; }
  function errorText(error) { return error instanceof APIError ? error.message : "网络连接中断或响应超时，请检查连接后重试。"; }
  function authenticated(path, options = {}) { return request(path, { ...options, account: state.session?.account_id }); }
  function clearPrivate() {
    clearStorage(); storageOpen = false;
    clearTimeout(expiryTimer); clearTimeout(searchTimer);
    gate.advance(); accountsGate.advance(); devicesGate.advance(); configGate.advance(); state.rows = []; state.accounts = []; state.account = null; state.editor = null; state.confirm = null; state.next = ""; state.accountNext = ""; state.filter = ""; state.keyRequired = false; state.notice = ""; state.error = ""; state.unknown = false; state.unknownAction = ""; state.busy = false; state.loading = false; state.accountsLoading = false;
    state.security = false; state.localPanel = null; state.resetURL = ""; state.resetFor = ""; state.resetTarget = ""; state.devices = []; state.devicesVisible = false; state.devicesLoading = false; state.devicesError = ""; state.configLoading = false;
    state.adminCredentials = false; state.adminName = ""; state.initialLogin = ""; state.credentialsUnknown = false; state.credentialField = "";
    state.checking = false; state.checkError = ""; state.inflightAction = ""; state.keyState = "available"; uncertainAccounts.clear();
    state.suspended = document.visibilityState === "hidden";
  }
  function authFailure(error) {
    if (!(error instanceof APIError) || ![401, 403].includes(error.status)) return false;
    const text = error.code === "account_banned" || error.code === "banned" ? messages.account_banned : error.status === 401 ? messages.unauthorized : "页面验证或访问权限已失效，请重新登录。";
    const legacy = state.session && state.session.local === undefined;
    clearPrivate(); state.session = null; state.authMode = "login"; state.error = text;
    if (legacy && !state.config) state.config = legacyConfig();
    render(); if (!state.config) loadConfig(); return true;
  }
  // Password confirmation and an expired browser session share HTTP 401.
  // Verify the live session before retaining any protected DOM or draft.
  async function sensitiveFailure(error, generation) {
    if (!(error instanceof APIError)) return false;
    if (error.status === 403) return authFailure(error);
    if (error.status !== 401) return false;
    const previous = state.session;
    state.checking = true; render();
    try {
      const current = await request(API + "/session");
      if (!gate.current(generation)) return true;
      state.checking = false;
      if (current.account_id === previous.account_id && current.csrf_token === previous.csrf_token && current.admin === previous.admin) {
        state.session = current; return false;
      }
      clearPrivate(); state.session = current;
      if (adminMode && !current.admin) { state.session = null; state.error = messages.forbidden; render(); return true; }
      if (adminMode) await loadAccounts(); else await loadRows();
      return true;
    } catch (checkError) {
      if (!gate.current(generation) || authFailure(checkError)) return true;
      state.checking = false; state.busy = false; state.inflightAction = "";
      state.checkError = "暂时无法核对当前登录会话，资料已收起，请重试。"; render(); return true;
    }
  }
  function announce(message) { state.notice = message; }
  function navigate(kind) {
    if (state.busy || state.checking || state.checkError || state.suspended) return;
    state.kind = kind; state.editor = null; state.confirm = null; state.notice = ""; state.security = false; state.localPanel = null; state.resetURL = "";
    devicesGate.advance(); state.devices = []; state.devicesVisible = false; state.devicesLoading = false;
    if (!adminMode || !state.unknown) { state.error = ""; state.unknown = false; }
    loadRows();
  }
  function legacyConfig() {
    return { enabled: false, registration_open: false, oidc_available: true, oidc_enabled: true, mail_enabled: false, client: "" };
  }
  async function loadConfig() {
    const generation = configGate.advance();
    state.configLoading = true; state.configError = ""; render();
    try {
      const config = await request(LOCAL + "/config" + (nativeRequest ? "?request=" + encodeURIComponent(nativeRequest) : ""));
      if (!configGate.current(generation)) return;
      if (!["enabled", "registration_open", "oidc_available", "oidc_enabled", "mail_enabled"].every((key) => typeof config[key] === "boolean") ||
          !["", "windows", "android"].includes(config.client) || Boolean(config.client) !== Boolean(nativeRequest)) throw new APIError(502, "invalid_response");
      state.config = config;
    } catch (error) {
      if (!configGate.current(generation)) return;
      if (!nativeRequest && error instanceof APIError && error.status === 404) state.config = legacyConfig();
      else { state.config = null; state.configError = nativeRequest ? "登录请求已失效或暂时不可用。请回到输入法重新发起登录。" : "暂时无法读取站点的登录配置，请检查连接后重试。"; }
    }
    if (!configGate.current(generation)) return;
    state.configLoading = false; render();
  }
  function localError(error) {
    if (!(error instanceof APIError)) return errorText(error);
    if (error.status === 401) return "账号或密码不正确，或验证已失效，请重新核对。";
    if (error.status === 429) return messages.limit_reached;
    if (error.status === 410) return "此入口已过期或使用过，请重新申请。";
    if (error.code === "username_taken" || error.code === "email_already_verified") return messages[error.code];
    if (error.status === 409) return "当前账号或设置状态已变化，请核对后重试。";
    return errorText(error);
  }
  function validPassword(password) {
    return [...password].length >= 12 && [...password].length <= 128 && new TextEncoder().encode(password).length <= 512 && !password.includes("\u0000");
  }
  function validUsername(username) { return typeof username === "string" && /^[A-Za-z0-9][A-Za-z0-9_.-]{2,63}$/.test(username); }
  function inputValue(id) { return document.getElementById(id)?.value || ""; }
  function localView(mode) {
    if (state.busy) return;
    gate.advance(); state.authMode = mode; state.error = ""; state.notice = "";
    if (!["reset", "verify"].includes(mode)) { authToken = ""; linkMode = ""; }
    render();
  }
  function safeNativeRedirect(value) {
    if (typeof value !== "string" || !nativeRequest) return null;
    try {
      const u = new URL(value);
      if (u.username || u.password || u.hash) return null;
      if (state.config.client === "windows" && u.protocol === "http:" && u.hostname === "127.0.0.1" && Number(u.port) >= 1024 && u.pathname === "/callback") return u.href;
      if (state.config.client === "android" && u.origin === location.origin && u.protocol === "https:" && u.pathname === "/account-login/callback") return u.href;
    } catch { }
    return null;
  }
  async function submitLogin(event) {
    event.preventDefault();
    if (state.busy || state.configLoading || !state.config?.enabled || invalidRequest) return;
    const mode = state.authMode;
    if (!["login", "register", "forgot", "reset", "verify"].includes(mode)) return;
    const login = inputValue("local-login").trim();
    const password = inputValue("local-password");
    const email = inputValue("local-email").trim();
    let body;
    if (mode === "login") {
      state.authLogin = login;
      if (!login || !password) { state.error = "请填写账号和密码。"; render(); return; }
      body = { login, password };
    } else if (mode === "register") {
      if (!state.config.registration_open || adminMode) return;
      state.authLogin = login; state.authEmail = email;
      if (!validUsername(login)) { state.error = "用户名须为 3–64 位英文字母、数字、点、下划线或短横线，且以字母或数字开头。"; render(); return; }
      if (!validPassword(password)) { state.error = "密码须为 12–128 个字符，且不超过 512 字节。"; render(); return; }
      body = { username: login, password, email };
    } else if (mode === "forgot") {
      if (!state.config.mail_enabled) return;
      state.authLogin = login;
      if (!login) { state.error = "请填写用户名或已验证的邮箱。"; render(); return; }
      body = { login };
    } else if (mode === "reset") {
      if (!authToken) return;
      if (!validPassword(password) || password !== inputValue("local-repeat")) { state.error = "请设置 12–128 个字符的密码，并确认两次输入一致。"; render(); return; }
      body = { token: authToken, password };
    } else {
      if (!authToken) return;
      body = { token: authToken };
    }
    if (nativeRequest && ["login", "register"].includes(mode)) body.request = nativeRequest;
    const generation = gate.advance();
    state.busy = true; state.error = ""; state.notice = ""; render();
    try {
      const result = await request(LOCAL + "/" + mode, { method: "POST", body });
      if (!gate.current(generation)) return;
      if (result.ok !== true) throw new APIError(502, "invalid_response");
      state.busy = false;
      if (mode === "login" || mode === "register") {
        state.authEmail = ""; state.authLogin = "";
        if (result.initial_password === true) {
          if (nativeRequest || mode !== "login" || !validUsername(result.username)) throw new APIError(502, "invalid_response");
          clearPrivate(); state.session = null;
          state.initialLogin = result.username; state.adminName = result.username;
          render(); return;
        }
        if (nativeRequest) {
          const redirect = safeNativeRedirect(result.redirect);
          if (!redirect) throw new APIError(502, "invalid_response");
          state.authMode = "returned"; render(); location.assign(redirect); return;
        }
        clearPrivate(); state.authMode = "login"; await session(); return;
      }
      if (mode === "forgot") {
        state.notice = "若账号符合条件，邮件将发出。请检查邮箱，或联系管理员协助重置。";
      } else {
        authToken = ""; linkMode = ""; state.authMode = "login";
        state.notice = mode === "reset" ? "密码已更新，请使用新密码重新登录。原资料和同步密钥保持不变。" : "邮箱验证成功，可以使用该邮箱登录或找回密码。";
      }
    } catch (error) {
      if (!gate.current(generation)) return;
      state.busy = false; state.error = ["reset", "verify"].includes(mode) && error instanceof APIError && [400, 401, 410].includes(error.status) ? "此入口无效、已过期或已经使用，请重新申请。" : localError(error);
      if (mode === "register" && error instanceof APIError && error.status === 403) {
        state.error = "暂时无法注册，请联系管理员。"; await loadConfig();
      }
    }
    render();
  }
  async function session() {
    const generation = gate.advance();
    state.loading = true; state.error = ""; render();
    try {
      const result = await request(API + "/session");
      if (!gate.current(generation)) return;
      state.session = result;
      if (result.local === undefined) state.config = legacyConfig();
      if (adminMode && !result.admin) { state.session = null; state.error = messages.forbidden; state.loading = false; render(); if (!state.config) loadConfig(); return; }
      state.loading = false;
      if (result.local !== undefined && !state.config) loadConfig();
      if (adminMode) await loadAccounts(); else await loadRows();
    } catch (error) {
      if (!gate.current(generation)) return;
      state.loading = false;
      if (!(error instanceof APIError && error.status === 401)) state.error = errorText(error);
      render(); if (!state.config) loadConfig();
    }
  }
  async function revalidateSession() {
    if (!state.session || state.checking) return;
    const previous = state.session;
    if (storageOpen) clearStorage();
    const generation = gate.advance(); accountsGate.advance(); devicesGate.advance(); state.resetURL = ""; state.localPanel = null; state.devicesLoading = false;
    const pendingSearch = Boolean(searchTimer); clearTimeout(searchTimer); searchTimer = undefined;
    const interrupted = state.busy; const action = state.inflightAction;
    const checkingCredentials = state.adminCredentials && (state.credentialsUnknown || (interrupted && action === "local-admin-credentials"));
    const attemptedName = checkingCredentials ? state.adminName : "";
    const reloadRows = state.loading; const reloadAccounts = state.accountsLoading || pendingSearch;
    state.checking = true; state.checkError = ""; state.busy = false; state.loading = false; state.accountsLoading = false; state.inflightAction = "";
    render();
    try {
      const result = await request(API + "/session");
      if (!gate.current(generation)) return;
      if (result.account_id !== previous.account_id || result.csrf_token !== previous.csrf_token || result.admin !== previous.admin) {
        clearPrivate(); state.session = result;
        if (adminMode && !result.admin) { state.session = null; state.error = messages.forbidden; render(); return; }
        if (result.local !== undefined && !state.config) loadConfig();
        if (adminMode) await loadAccounts(); else await loadRows();
        return;
      }
      state.session = result; state.checking = false;
      if (storageOpen) { await loadStorage(); return; }
      if (state.devicesVisible) await loadDevices();
      if (interrupted) {
        if (action?.startsWith("local-")) {
          state.confirm = null;
          state.error = "页面重新激活前的提交结果待核实，请核对最新状态后再操作。";
          if (action === "local-admin-credentials") state.credentialsUnknown = true;
          if (action === "local-settings") await loadConfig();
          if (action === "local-create") await loadAccounts();
        } else {
          state.unknown = true; state.unknownAction = adminMode ? action : "";
          state.error = action === "password-reset" ? "密码重置结果待核实，请核对后再操作。" : "页面重新激活前的提交结果待核实，请先重新载入核对。";
          if (adminMode && state.account) uncertainAccounts.set(accountID(state.account), { action, error: state.error });
        }
      }
      if (reloadAccounts && !state.adminCredentials) await loadAccounts();
      if (!gate.current(generation)) return;
      if (reloadRows && !state.editor) { await loadRows(); return; }
      render();
    } catch (error) {
      if (!gate.current(generation)) return;
      if (authFailure(error)) {
        if (checkingCredentials && error.status === 401) {
          state.authLogin = attemptedName;
          state.notice = "保存结果待核实。请先使用新凭据登录，若未修改成功，可使用原凭据重新登录。"; render();
        }
        return;
      }
      state.checking = false; state.checkError = "暂时无法核对当前登录会话。确认之前已收起资料，请检查连接后重试。"; render();
    }
  }
  async function loadAccounts(after = "", append = false) {
    clearTimeout(searchTimer); searchTimer = undefined;
    const generation = accountsGate.advance(); state.accountsLoading = true; state.accountsError = ""; render();
    try {
      const query = new URLSearchParams(); if (after) query.set("after", after);
      if (state.filter.trim()) query.set("q", state.filter.trim());
      const result = await authenticated(API + "/admin/accounts?" + query);
      if (!accountsGate.current(generation)) return;
      if (!Array.isArray(result.accounts)) throw new APIError(502, "invalid_response");
      state.accounts = append ? state.accounts.concat(result.accounts) : result.accounts;
      state.accountNext = result.next_after || "";
      const selected = state.account && result.accounts.find((v) => accountID(v) === accountID(state.account));
      if (selected) state.account = selected;
    } catch (error) { if (!accountsGate.current(generation) || authFailure(error)) return; state.accountsError = errorText(error); }
    if (!accountsGate.current(generation)) return;
    state.accountsLoading = false; render();
  }
  function chooseAccount(account) {
    if (state.busy || state.checking || state.checkError || state.suspended) return;
    gate.advance(); devicesGate.advance(); state.account = account; state.rows = []; state.next = ""; state.editor = null; state.confirm = null; state.error = ""; state.notice = ""; state.unknown = false; state.unknownAction = ""; state.keyRequired = false; state.loading = false;
    state.resetURL = ""; state.localPanel = null; state.devices = []; state.devicesVisible = false; state.devicesLoading = false; state.devicesError = "";
    const uncertain = uncertainAccounts.get(accountID(account));
    if (uncertain) { state.unknown = true; state.unknownAction = uncertain.action; state.error = uncertain.error; }
    // Viewing another account's contents is a separate, deliberate, audited action.
    state.started = false; render();
  }
  async function loadRows(after = "", append = false, keepDraft = false) {
    if (keepDraft && state.editor) return lookupLatest();
    if (adminMode && !state.account) return;
    const generation = gate.advance();
    state.loading = true; if (!adminMode || !state.unknown) state.error = ""; state.confirm = null; state.keyRequired = false;
    if (!keepDraft) state.editor = null;
    if (!append) state.rows = [];
    state.started = true; render();
    const query = new URLSearchParams({ kind: state.kind }); if (after) query.set("after", after);
    const path = adminMode ? "/admin/accounts/" + encodeURIComponent(accountID(state.account)) + "/records" : "/records";
    try {
      const result = await authenticated(API + path + "?" + query);
      if (!gate.current(generation)) return;
      if (!Array.isArray(result.records) || !validKeyState(result.key_state)) throw new APIError(502, "invalid_response");
      state.keyState = result.key_state; state.keyRequired = result.key_state !== "available"; if (!adminMode) state.unknown = false;
      state.rows = state.keyRequired ? [] : append ? state.rows.concat(result.records) : result.records;
      state.next = result.next_after || "";
      if (state.keyRequired) state.editor = null;
    } catch (error) { if (!gate.current(generation) || authFailure(error)) return; state.error = errorText(error); }
    if (!gate.current(generation)) return;
    state.loading = false; render();
  }
  async function lookupLatest(continuing = false) {
    const draft = state.editor;
    if (!draft || state.loading || state.busy) return;
    const target = draft.view?.record.id || draft.pending?.record_id;
    if (!target) return;
    const generation = gate.advance();
    const lookup = continuing && draft.lookup ? draft.lookup : { after: "", pages: 0, more: false };
    draft.lookup = lookup; draft.checked = false; draft.latest = null; draft.conflict = true;
    state.loading = true; state.error = ""; render();
    try {
      for (let count = 0; count < 10; count++) {
        const query = new URLSearchParams({ kind: state.kind, limit: "40" }); if (lookup.after) query.set("after", lookup.after);
        const result = await authenticated(API + "/records?" + query);
        if (!gate.current(generation) || state.editor !== draft) return;
        if (!Array.isArray(result.records) || !validKeyState(result.key_state)) throw new APIError(502, "invalid_response");
        if (result.key_state !== "available") { state.rows = []; state.editor = null; state.keyState = result.key_state; state.keyRequired = true; state.next = ""; break; }
        lookup.pages++;
        const latest = result.records.find((entry) => entry.record.id === target);
        if (latest) {
          draft.latest = latest; draft.checked = true; lookup.more = false; state.unknown = false;
          state.rows = state.rows.map((entry) => entry.record.id === target ? latest : entry); break;
        }
        const next = result.next_after || "";
        if (next && next <= lookup.after) throw new APIError(502, "invalid_response");
        lookup.after = next; lookup.more = Boolean(next);
        if (!next) { draft.checked = true; state.unknown = false; state.rows = state.rows.filter((entry) => entry.record.id !== target); break; }
      }
    } catch (error) { if (!gate.current(generation) || authFailure(error)) return; state.error = errorText(error); }
    if (!gate.current(generation)) return;
    state.loading = false; render();
  }
  async function logout() {
    if (state.busy) return;
    const reloadConfig = state.session.local !== undefined;
    const csrf = state.session.csrf_token; const account = state.session.account_id; clearPrivate(); state.session = null; state.authMode = "login"; state.loading = true; render();
    try { await request("/console/auth/logout", { method: "POST", csrf, account }); }
    catch { state.error = "退出请求未确认，请关闭本页并在登录服务中核对会话。"; }
    state.loading = false; render(); if (reloadConfig || !state.config) loadConfig();
  }
  function startEdit(view = null) {
    if (state.checking || state.checkError || state.suspended) return;
    state.confirm = null; state.notice = "";
    state.editor = { view, text: view?.record.content.text || "", code: view?.record.content.code || "", error: "", conflict: false, checked: false, latest: null };
    render(); document.getElementById("record-text")?.focus();
  }
  function draftContent(editor) {
    const old = editor.view?.record.content;
    if (state.kind === "clipboard") return { ...old, text: editor.text };
    return { type: "dictionary", scheme: old?.scheme || "pinyin", code: editor.code.trim().replaceAll(" ", "").toLowerCase(), text: editor.text.trim(), weight: old?.weight || 0 };
  }
  async function mutate(body, method, path, success) {
    if (state.busy || state.unknown) return;
    const generation = gate.value(); state.busy = true; state.error = ""; render();
    try {
      await authenticated(API + path, { method, body, csrf: state.session.csrf_token });
      if (!gate.current(generation)) return;
      state.busy = false; state.editor = null; state.confirm = null; announce(success); await loadRows();
    } catch (error) {
      if (!gate.current(generation) || authFailure(error)) return;
      state.busy = false;
      if (error instanceof APIError && error.code === "duplicate_dictionary_entry") {
        state.error = error.message;
      } else if (error instanceof APIError && error.status === 409) {
        if (state.editor) state.editor.conflict = true;
        state.error = messages.conflict;
      } else if (error instanceof APIError && (error.status === 410 || error.code === "record_expired" || error.code === "record_deleted")) {
        state.editor = null; state.confirm = null; announce(error.code === "record_deleted" ? messages.record_deleted : messages.record_expired); await loadRows(); return;
      } else if (!(error instanceof APIError) || error.status >= 500 || error.code === "invalid_response") {
        state.unknown = true; state.error = "提交结果待核实。请先重新载入核对，避免重复修改。草稿暂时保留。";
      } else state.error = errorText(error);
      render();
    }
  }
  function save(event) {
    event.preventDefault();
    const editor = state.editor;
    if (!editor || state.busy || state.unknown || editor.conflict || state.checking || state.checkError || state.suspended) return;
    if (!editor.text.trim()) { editor.error = "请填写正文。"; render(); document.getElementById("record-text")?.focus(); return; }
    if (new TextEncoder().encode(editor.text).length > 65536) { editor.error = "正文不能超过 64 KiB。"; render(); return; }
    const content = draftContent(editor);
    if (state.kind === "dictionary" && !/^[a-z0-9']{1,128}$/.test(content.code)) { editor.error = "拼音或编码须为 1–128 个英文字母、数字或英文单引号。"; render(); document.getElementById("record-code")?.focus(); return; }
    if (state.kind === "clipboard" && content.expires_at_ms <= Date.now()) { state.editor = null; announce(messages.record_expired); loadRows(); return; }
    try {
      const body = buildMutation(editor.view, content, false, () => crypto.randomUUID());
      editor.pending = body;
      mutate(body, editor.view ? "PUT" : "POST", "/records" + (editor.view ? "/" + encodeURIComponent(editor.view.record.id) : ""), "资料已保存，变更将同步到你的其他设备。");
    } catch (error) { editor.error = error.message; render(); }
  }
  function remove(view) {
    if (state.checking || state.checkError || state.suspended) return;
    try { mutate(buildMutation(view, view.record.content, true, () => crypto.randomUUID()), "DELETE", "/records/" + encodeURIComponent(view.record.id), "资料已删除，变更将同步到你的其他设备。"); }
    catch (error) { state.error = error.message; render(); }
  }
  async function accountAction(action) {
    if (state.busy || !state.account || state.checking || state.checkError || state.suspended) return;
    const generation = gate.value(); const target = accountID(state.account);
    const localReset = state.account.local === true && action === "password-reset";
    const needsPassword = state.session.local === true && (localReset || action !== "password-reset");
    const password = needsPassword ? inputValue("admin-account-password") : "";
    if (needsPassword && !password) { state.error = "请输入管理员密码确认操作。"; render(); return; }
    if (localReset && !needsPassword) return;
    state.busy = true; state.inflightAction = action; state.error = ""; state.resetURL = ""; render();
    try {
      const result = await authenticated(localReset ? LOCAL + "/reset-user" : API + "/admin/accounts/" + encodeURIComponent(target) + "/" + action, { method: "POST", csrf: state.session.csrf_token, body: localReset ? { account_id: target, password } : needsPassword ? { password } : {} });
      if (!gate.current(generation)) return;
      if (localReset) {
        state.resetURL = validatedResetURL(result.reset_url);
        if (!state.resetURL) throw new APIError(502, "invalid_response");
        state.resetFor = accountName(state.account);
        state.resetTarget = target;
      } else if (action === "password-reset" ? result.accepted !== true : result.account_id !== target || result.banned !== (action === "ban")) throw new APIError(502, "invalid_response");
      if (action !== "password-reset") {
        // Authorization counts are only authoritative after a fresh directory read.
        state.account = { ...state.account, banned: action === "ban" };
        delete state.account.authorized_devices;
        state.accounts = state.accounts.map((v) => accountID(v) === target ? state.account : v);
      }
      state.confirm = null; announce(localReset ? "已签发一次性密码重置入口，请通过可信渠道发送给本人。" : action === "password-reset" ? "登录服务已受理密码重置，请用户按登录服务指引设置新密码。资料密钥未改变。" : action === "ban" ? "账号已封禁，已有会话和新的云同步访问均会被拒绝。" : "账号已解封，已恢复访问资格。");
      if (state.session.local && action !== "password-reset") await loadAccounts();
    } catch (error) {
      if (!gate.current(generation) || (needsPassword ? await sensitiveFailure(error, generation) : authFailure(error)) || !gate.current(generation)) return;
      const known = error instanceof APIError && (error.status < 500 || error.code === "password_reset_unavailable");
      state.error = known ? needsPassword ? localError(error) : errorText(error) : action === "password-reset" ? localReset ? "密码重置结果待核实。未收到有效入口，请核对后再决定是否签发。" : "密码重置结果待核实，请到登录服务核对后再操作。" : "变更结果待核实，请重新获取账号状态。";
      if (!known) { state.unknown = true; state.unknownAction = action; uncertainAccounts.set(target, { action, error: state.error }); }
    }
    if (!gate.current(generation)) return;
    state.busy = false; state.inflightAction = ""; render();
  }
  async function refreshAccount() {
    const target = accountID(state.account); const generation = gate.value(); state.loading = true; render();
    try {
      const result = await authenticated(API + "/admin/accounts?q=" + encodeURIComponent(target));
      if (!gate.current(generation)) return;
      const fresh = result.accounts?.find((v) => accountID(v) === target);
      if (!fresh) throw new APIError(404, "not_found");
      state.account = fresh; state.accounts = state.accounts.map((v) => accountID(v) === target ? fresh : v); state.confirm = null;
      if (state.unknownAction !== "password-reset") { uncertainAccounts.delete(target); state.unknown = false; state.unknownAction = ""; state.error = ""; }
      announce(state.unknownAction === "password-reset" ? "账号状态已刷新。密码重置结果仍待核实，请到登录服务核对。" : "已重新获取账号状态。");
    } catch (error) { if (!gate.current(generation) || authFailure(error)) return; state.error = errorText(error); }
    if (!gate.current(generation)) return;
    state.loading = false; render();
  }
  function validatedResetURL(value) {
    if (typeof value !== "string") return "";
    try {
      const u = new URL(value, location.origin);
      const fragment = new URLSearchParams(u.hash.slice(1));
      if (u.origin === location.origin && u.protocol === "https:" && !u.username && !u.password && u.pathname === "/console/" && !u.search &&
          fragment.size === 1 && fragment.getAll("reset").length === 1 && authTokenPattern.test(fragment.get("reset"))) return u.href;
    } catch { }
    return "";
  }
  function openLocalPanel(type) {
    if (state.busy || state.checking || state.suspended || !state.session.local) return;
    state.localPanel = { type, username: "", email: "", registration_open: state.config?.registration_open, oidc_enabled: state.config?.oidc_enabled };
    state.confirm = null; state.resetURL = ""; state.error = ""; state.notice = ""; render();
  }
  async function submitAdmin(event) {
    event.preventDefault();
    if (state.busy || state.checking || state.suspended || !state.session.local || !state.localPanel) return;
    const panel = state.localPanel;
    const password = inputValue("local-admin-password");
    if (!password) { state.error = "请输入管理员密码确认操作。"; render(); return; }
    let body;
    if (panel.type === "create") {
      panel.username = inputValue("create-username").trim(); panel.email = inputValue("create-email").trim();
      if (!validUsername(panel.username)) { state.error = "用户名须为 3–64 位英文字母、数字、点、下划线或短横线，且以字母或数字开头。"; render(); return; }
      body = { username: panel.username, email: panel.email, password };
    } else {
      body = { registration_open: panel.registration_open, oidc_enabled: panel.oidc_enabled, password };
    }
    const generation = gate.value();
    state.busy = true; state.inflightAction = "local-" + panel.type; state.error = ""; state.resetURL = ""; render();
    try {
      const result = await authenticated(LOCAL + "/" + panel.type, { method: "POST", csrf: state.session.csrf_token, body });
      if (!gate.current(generation)) return;
      if (panel.type === "create") {
        state.resetURL = validatedResetURL(result.reset_url);
        if (!state.resetURL) throw new APIError(502, "invalid_response");
        state.resetFor = panel.username;
        state.resetTarget = "";
        announce("已创建普通用户，请将一次性设密入口发送给本人。");
      } else {
        if (result.ok !== true) throw new APIError(502, "invalid_response");
        announce("账号注册与外部登录设置已保存。");
      }
      state.localPanel = null; state.busy = false; state.inflightAction = "";
      if (panel.type === "create") await loadAccounts(); else await loadConfig();
    } catch (error) {
      if (!gate.current(generation) || await sensitiveFailure(error, generation)) return;
      state.busy = false; state.inflightAction = "";
      if (!(error instanceof APIError) || error.status >= 500) {
        state.localPanel = null;
        state.error = panel.type === "create" ? "创建结果待核实，请刷新用户目录，确认该账号是否存在后再操作。" : "设置结果待核实，请重新获取站点配置。";
        if (panel.type === "create") await loadAccounts(); else await loadConfig();
      } else state.error = localError(error);
    }
    render();
  }
  function deviceTarget() { return adminMode ? state.account && accountID(state.account) : state.session?.account_id; }
  async function loadDevices() {
    const target = deviceTarget();
    if (!target || !state.session?.local || state.suspended) return;
    const generation = devicesGate.advance();
    state.devicesVisible = true; state.devicesLoading = true; state.devicesError = ""; state.devices = []; render();
    try {
      const result = await authenticated(LOCAL + "/devices?account_id=" + encodeURIComponent(target));
      if (!devicesGate.current(generation) || target !== deviceTarget()) return;
      if (!Array.isArray(result.devices) || !result.devices.every((v) => typeof v.id === "string" && typeof v.name === "string")) throw new APIError(502, "invalid_response");
      state.devices = result.devices;
    } catch (error) {
      if (!devicesGate.current(generation) || authFailure(error)) return;
      state.devicesError = errorText(error);
    }
    if (!devicesGate.current(generation)) return;
    state.devicesLoading = false; render();
  }
  function activeDevice(device) {
    const expiry = new Date(device.expires_at).getTime();
    return !device.revoked_at && Number.isFinite(expiry) && expiry > Date.now();
  }
  function canSignout(device) { return activeDevice(device) && device.role !== "owner" && device.id !== state.session?.device_id; }
  async function signoutDevice() {
    const target = deviceTarget(); const device = state.confirm?.device;
    if (state.busy || state.checking || state.suspended || !target || !device || !state.devices.some((v) => v.id === device.id && canSignout(v))) return;
    const password = inputValue("device-password");
    if (!password) { state.error = "请输入当前账号密码。"; render(); return; }
    const generation = gate.value(); state.busy = true; state.inflightAction = "local-signout"; state.error = ""; render();
    try {
      const result = await authenticated(LOCAL + "/signout", { method: "POST", csrf: state.session.csrf_token, body: { account_id: target, device_id: device.id, password } });
      if (!gate.current(generation)) return;
      if (result.ok !== true) throw new APIError(502, "invalid_response");
      announce("已下线指定设备，设备上的本地资料仍会保留。");
      state.busy = false; state.inflightAction = ""; state.confirm = null; await loadDevices();
      if (adminMode && gate.current(generation)) await loadAccounts();
    } catch (error) {
      if (!gate.current(generation) || await sensitiveFailure(error, generation)) return;
      state.busy = false; state.inflightAction = "";
      if (!(error instanceof APIError) || error.status >= 500) {
        state.confirm = null; state.error = "下线结果待核实，请刷新设备状态后再操作。"; await loadDevices();
      } else state.error = localError(error);
    }
    if (gate.current(generation)) render();
  }
  function openSecurity() {
    if (state.busy || state.checking || state.suspended) return;
    gate.advance(); state.rows = []; state.loading = false; state.editor = null; state.confirm = null; state.security = true; state.error = ""; state.notice = ""; render();
  }
  async function securityAction(event, action) {
    event?.preventDefault();
    if (state.busy || state.checking || state.suspended || !state.session?.local || !state.security) return;
    let body = {};
    if (action === "change") {
      const password = inputValue("security-old-password");
      const replacement = inputValue("security-new-password");
      if (!password || !validPassword(replacement) || replacement !== inputValue("security-repeat-password")) {
        state.error = "请核对当前密码，新密码须为 12–128 个字符，且两次输入一致。"; render(); return;
      }
      body = { password, new_password: replacement };
    } else if (!state.config?.mail_enabled || !state.session.email_present || state.session.email_verified) return;
    const generation = gate.value();
    state.busy = true; state.inflightAction = "local-" + action; state.error = ""; render();
    try {
      const result = await authenticated(LOCAL + "/" + action, { method: "POST", csrf: state.session.csrf_token, body });
      if (!gate.current(generation)) return;
      if (result.ok !== true) throw new APIError(502, "invalid_response");
      if (action === "change") {
        clearPrivate(); state.session = null; state.authMode = "login"; state.notice = "密码已更新，请使用新密码重新登录。原资料和同步密钥保持不变。"; render(); return;
      }
      announce("若邮箱符合条件，验证邮件将发出。请检查邮箱。");
    } catch (error) {
      if (!gate.current(generation)) return;
      if (action === "change" ? await sensitiveFailure(error, generation) : authFailure(error)) return;
      state.error = action === "change" && (!(error instanceof APIError) || error.status >= 500) ? "修改结果待核实，请重新登录核对当前密码是否有效。" : localError(error);
    }
    if (!gate.current(generation)) return;
    state.busy = false; state.inflightAction = ""; render();
  }
  function initialAdminExit(check = false) {
    if (state.busy) return;
    const username = check ? state.adminName : state.initialLogin;
    clearPrivate(); state.session = null; state.authMode = "login"; state.authLogin = username;
    if (check) state.notice = "保存结果待核实。请先使用新的账号密码登录，若未修改成功，可使用原凭据重新登录。";
    render();
  }
  function updateCredentialsButton() {
    const button = document.getElementById("admin-credentials-save");
    if (!button) return;
    const original = state.initialLogin || state.session?.username || "";
    const changed = state.adminName.trim().toLowerCase() !== original.toLowerCase() ||
      Boolean(inputValue("admin-new-password") || inputValue("admin-repeat-password"));
    button.disabled = state.busy || state.credentialsUnknown || !changed;
  }
  async function checkAdminChange() {
    if (state.busy || !state.adminCredentials || !state.credentialsUnknown) return;
    await revalidateSession();
    if (state.adminCredentials && state.session && !state.checkError && !state.checking) {
      state.credentialsUnknown = false; state.error = "";
      state.notice = "当前登录仍有效，请核对用户名和密码后再决定是否保存。"; render();
    }
  }
  async function submitAdminCredentials(event) {
    event.preventDefault();
    const initial = Boolean(state.initialLogin);
    if (state.busy || state.checking || state.checkError || state.suspended || state.credentialsUnknown ||
        (!initial && (!state.adminCredentials || !state.session?.admin || !state.session.local))) return;
    const original = initial ? state.initialLogin : state.session.username;
    const username = state.adminName.trim().toLowerCase();
    const password = inputValue("admin-current-password");
    const replacement = inputValue("admin-new-password");
    const repeat = inputValue("admin-repeat-password");
    const fail = (field, message) => {
      state.credentialField = field; state.error = message; render();
      document.getElementById(field)?.focus();
    };
    if (!validUsername(username)) return fail("admin-username", "用户名须为 3–64 位英文字母、数字、点、下划线或短横线，且以字母或数字开头。");
    if (!password) return fail("admin-current-password", "请填写当前密码。");
    if (initial || replacement || repeat) {
      if (!validPassword(replacement) || replacement === password) return fail("admin-new-password", "请设置与当前密码不同的 12–128 个字符的新密码，且不超过 512 字节。");
      if (repeat !== replacement) return fail("admin-repeat-password", "两次输入的新密码不一致。");
    } else if (username === original) return;
    const generation = gate.advance();
    const body = { username, password, new_password: replacement };
    if (initial) body.login = state.initialLogin;
    state.busy = true; state.inflightAction = "local-admin-credentials"; state.error = ""; state.notice = ""; state.credentialField = ""; render();
    try {
      const options = { method: "POST", body };
      const result = initial ? await request(LOCAL + "/complete-initial", options) :
        await authenticated(LOCAL + "/admin-credentials", { ...options, csrf: state.session.csrf_token });
      if (!gate.current(generation)) return;
      if (result.ok !== true) throw new APIError(502, "invalid_response");
      clearPrivate(); state.session = null; state.authMode = "login"; state.authLogin = username;
      state.notice = "保存成功，请重新登录。原有词库、剪贴板和管理权限已保留。";
      render(); return;
    } catch (error) {
      if (!gate.current(generation)) return;
      if (!initial && await sensitiveFailure(error, generation)) return;
      if (!gate.current(generation)) return;
      if (!(error instanceof APIError) || error.status >= 500) {
        state.credentialsUnknown = true;
        state.error = "保存结果待核实。请先核对登录状态，再决定是否重试。";
      } else {
        state.error = localError(error);
        if (error.code === "username_taken") state.credentialField = "admin-username";
        if (error.status === 401) state.credentialField = "admin-current-password";
      }
    }
    state.busy = false; state.inflightAction = ""; render();
    if (state.credentialField) document.getElementById(state.credentialField)?.focus();
  }
  async function enableMaterial() {
    if (state.checking || state.checkError || state.suspended) return;
    const consent = document.getElementById("escrow-consent"); if (!consent?.checked || state.busy) return;
    const generation = gate.value(); state.busy = true; render();
    try {
      await authenticated(API + "/material/enable", { method: "POST", csrf: state.session.csrf_token, body: { consent: true } });
      if (!gate.current(generation)) return;
      state.busy = false; announce("已启用网页资料管理。"); await loadRows();
    } catch (error) {
      if (!gate.current(generation) || authFailure(error)) return;
      state.busy = false; state.error = error instanceof APIError ? errorText(error) : "开通结果待核实，请重新载入检查。"; render();
    }
  }
  function brand() { return el("div", { class: "brand" }, el("span", { class: "logo", "aria-hidden": "true" }, "ϟ"), el("div", {}, "ZapIME", el("small", {}, "闪电输入法"))); }
  function accountField(id, label, options = {}, hint = "") {
    return el("label", { class: "field", for: id }, label, el("input", { id, name: id, disabled: state.busy, oninput: () => {}, ...options }), hint && el("span", { class: "hint" }, hint));
  }
  function passwordField(id, label, autocomplete = "current-password", hint = "", options = {}) {
    const input = el("input", { id, name: id, type: "password", autocomplete, maxlength: 256, required: true, disabled: state.busy, oninput: () => {}, ...options });
    let revealed = false;
    const toggle = btn("显示", () => {
      revealed = !revealed;
      input.setAttribute("type", revealed ? "text" : "password");
      toggle.textContent = revealed ? "隐藏" : "显示";
      toggle.setAttribute("aria-pressed", String(revealed));
    }, "password-visibility link small", state.busy || Boolean(options.disabled), { "aria-label": "显示或隐藏" + label, "aria-pressed": "false", "data-focus": id + "-visibility" });
    return el("div", { class: "field" }, el("label", { for: id }, label), el("div", { class: "password-wrap" }, input, toggle), hint && el("span", { class: "hint" }, hint));
  }
  function submitButton(label) { return el("button", { type: "submit", class: "primary", disabled: state.busy }, state.busy ? "正在处理…" : label); }
  function secretResult() {
    if (!state.resetURL) return null;
    return el("section", { class: "reset-result", role: "region", "aria-label": "一次性设密入口" },
      el("h3", {}, "一次性设密入口"),
      el("p", {}, "目标账号：" + state.resetFor),
      el("p", {}, "请通过可信渠道发送给本人。入口包含一次性凭据，请勿公开。"),
      accountField("reset-url-result", "重置链接", { value: state.resetURL, readonly: true, autocomplete: "off", spellcheck: "false" }),
      btn("关闭入口", () => { state.resetURL = ""; state.resetFor = ""; state.resetTarget = ""; render(); }, "small"));
  }
  function clearStorageDraft() {
    for (const field of ["storage-key", "storage-secret"]) {
      const input = document.getElementById(field);
      if (input) input.value = "";
    }
    if (storageDraft) {
      storageDraft.access_key_id = "";
      storageDraft.secret_access_key = "";
    }
    storageDraft = null;
    storageTested = false;
    storageConfirm = false;
  }
  function clearStorage() {
    storageGate.advance();
    clearStorageDraft();
    storage = null;
    storageBusy = false;
    storageLoading = false;
    storageError = "";
    storageNotice = "";
  }
  function chooseAdminPage(open) {
    const credentials = open === "credentials";
    if (!adminMode || !state.session?.admin || (credentials && !state.session.local) || state.busy || storageBusy || state.checking || state.checkError || state.suspended ||
        (state.adminCredentials === credentials && storageOpen === (open === true))) return;
    gate.advance(); accountsGate.advance(); devicesGate.advance();
    clearTimeout(searchTimer); searchTimer = undefined;
    state.account = null; state.rows = []; state.next = ""; state.editor = null; state.confirm = null; state.error = ""; state.notice = ""; state.loading = false; state.accountsLoading = false; state.started = false; state.unknown = false; state.unknownAction = "";
    state.localPanel = null; state.resetURL = ""; state.resetFor = ""; state.resetTarget = ""; state.devices = []; state.devicesVisible = false; state.devicesLoading = false;
    clearStorage();
    state.adminCredentials = credentials; state.adminName = credentials ? state.session.username : ""; state.credentialsUnknown = false; state.credentialField = "";
    storageOpen = open === true;
    if (credentials) render();
    else if (storageOpen) loadStorage(); else loadAccounts();
  }
  const storageRegions = { default: "默认", eu: "欧盟", us: "美国", fedramp: "FedRAMP" };
  function validStorage(value) {
    return value && ["postgres", "r2", "s3"].includes(value.backend) && typeof value.editable === "boolean" &&
      (value.backend !== "s3" || !value.editable) &&
      ["account_id", "bucket", "jurisdiction", "access_key_hint"].every((key) => typeof value[key] === "string") &&
      (value.backend !== "r2" || (/^[a-fA-F0-9]{32}$/.test(value.account_id) && /^[a-z0-9][a-z0-9.-]{1,61}[a-z0-9]$/.test(value.bucket) &&
        Object.hasOwn(storageRegions, value.jurisdiction) && /^[a-fA-F0-9]{4}$/.test(value.access_key_hint)));
  }
  function newStorageDraft() {
    storageDraft = { account_id: storage.account_id, bucket: storage.bucket, jurisdiction: storage.jurisdiction || "default", access_key_id: "", secret_access_key: "" };
    storageError = ""; storageNotice = ""; storageTested = false; storageConfirm = false;
  }
  function updateStorage(value) {
    if (!validStorage(value)) throw new APIError(502, "invalid_response");
    clearStorageDraft();
    storage = value;
    if (storage.backend === "postgres" && storage.editable) newStorageDraft();
  }
  async function loadStorage() {
    if (!storageOpen || !state.session?.admin) return;
    clearStorage();
    const generation = storageGate.value();
    storageLoading = true; render();
    try {
      const value = await authenticated(storagePath);
      if (!storageGate.current(generation)) return;
      updateStorage(value);
    } catch (error) {
      if (!storageGate.current(generation) || authFailure(error)) return;
      storageError = "暂时无法读取存储配置，请检查连接后重试。";
    }
    if (!storageGate.current(generation)) return;
    storageLoading = false; render();
  }
  function editStorage(field, value) {
    if (!storageDraft || storageBusy || storageConfirm || (storage.backend === "r2" && !["access_key_id", "secret_access_key"].includes(field))) return;
    storageDraft[field] = value;
    const changed = storageTested || storageError || storageNotice;
    storageTested = false; storageError = ""; storageNotice = "";
    if (changed) render();
  }
  function validStorageDraft() {
    const draft = storageDraft;
    return draft && /^[a-fA-F0-9]{32}$/.test(draft.account_id) && /^[a-z0-9][a-z0-9.-]{1,61}[a-z0-9]$/.test(draft.bucket) &&
      Object.hasOwn(storageRegions, draft.jurisdiction) && /^[a-fA-F0-9]{32}$/.test(draft.access_key_id) && /^[a-fA-F0-9]{64}$/.test(draft.secret_access_key);
  }
  async function submitStorage(enable) {
    if (!storageOpen || !state.session?.admin || state.suspended || state.checking || storageBusy || !storage?.editable || !storageDraft ||
        (enable && (!storageTested || !storageConfirm))) return;
    if (!storageFieldsMatch()) return;
    if (!validStorageDraft()) {
      storageError = "请输入有效的账户 ID、存储桶、区域和访问密钥。"; render(); return;
    }
    const generation = storageGate.advance();
    storageBusy = true; storageTested = false; storageConfirm = false; storageError = ""; storageNotice = "";
    const updating = storage.backend === "r2";
    render();
    try {
      const value = await authenticated(storagePath + (enable ? "/enable" : "/test"), { method: "POST", csrf: state.session.csrf_token, body: { ...storageDraft } });
      if (!storageGate.current(generation)) return;
      if (enable) {
        updateStorage(value);
        storageNotice = updating ? "访问密钥已更新。" : "R2 已启用，新同步资料将写入此存储桶。";
      } else {
        if (value?.ok !== true) throw new APIError(502, "invalid_response");
        storageTested = true; storageNotice = "连接测试通过。";
      }
    } catch (error) {
      if (!storageGate.current(generation) || authFailure(error)) return;
      if (enable && (!(error instanceof APIError) || error.code === "invalid_response" || error.status >= 500 && error.code !== "storage_unavailable")) {
        clearStorageDraft(); storage = null;
        storageError = "提交结果待核实，请重新读取存储配置后再操作。";
      } else if (error instanceof APIError && error.code === "storage_locked") {
        clearStorageDraft(); storage = null;
        storageError = "当前存储已变化或已锁定，请重新读取配置。";
      } else if (error instanceof APIError && error.status === 429) storageError = "当前有存储操作正在进行，请稍后核对配置再重试。";
      else if (error instanceof APIError && error.status === 400) storageError = "提交内容未通过检查，请核对账户、桶名、区域和密钥。";
      else storageError = "连接失败，请核对桶名、区域和读写权限后重试。当前存储配置未更改。";
    }
    if (!storageGate.current(generation)) return;
    storageBusy = false; render();
  }
  function storageFieldsMatch() {
    const fields = { "storage-account": "account_id", "storage-bucket": "bucket", "storage-key": "access_key_id", "storage-secret": "secret_access_key", "storage-region": "jurisdiction" };
    for (const [id, key] of Object.entries(fields)) {
      const input = document.getElementById(id);
      if (input && input.value !== storageDraft[key]) {
        storageTested = false; storageConfirm = false; storageNotice = "";
        storageError = "输入内容已变化，请重新测试连接。";
        render(); return false;
      }
    }
    return true;
  }
  function storageRegionField() {
    const select = el("select", { id: "storage-region", disabled: storage.backend === "r2" || storageBusy || storageConfirm,
      onchange: (event) => editStorage("jurisdiction", event.target.value) },
      Object.entries(storageRegions).map(([value, label]) => el("option", { value }, label)));
    select.value = storageDraft.jurisdiction;
    return el("label", { class: "field", for: "storage-region" }, "管辖区域", select);
  }
  function confirmStorage() {
    if (!storageBusy && storageTested && storageDraft && storageFieldsMatch()) {
      storageConfirm = true; render(); document.getElementById("storage-confirm")?.focus();
    }
  }
  function storageField(id, field, label, secret = false) {
    const locked = storage.backend === "r2" && !secret;
    return el("label", { class: "field", for: id }, label, el("input", {
      id, type: secret ? "password" : "text", value: storageDraft[field], autocomplete: "off", spellcheck: "false", autocapitalize: "off",
      maxlength: field === "secret_access_key" ? 64 : field === "bucket" ? 63 : 32, disabled: locked || storageBusy || storageConfirm,
      placeholder: field === "account_id" ? "32 位账户标识" : field === "bucket" ? "zapime-private" : undefined,
      oninput: (event) => editStorage(field, event.target.value)
    }));
  }
  function storagePage() {
    if (storageLoading) return el("section", { class: "card" }, busyState("正在读取存储设置…"));
    if (!storage) return el("section", { class: "card" }, statePanel("暂时无法确认存储配置", storageError || "请重新读取后再继续。", btn("重新读取配置", loadStorage, "primary")));
    const local = storage.backend === "postgres";
    const configured = storage.backend === "r2";
    const badge = (label, neutral = false) => el("span", { class: "badge" + (neutral ? " neutral" : "") }, label);
    const status = (icon, name, tag, detail) => el("div", { class: "storage-heading" },
      el("span", { class: "storage-icon", "aria-hidden": "true" }, icon), el("div", {}, el("h2", {}, name, tag), el("p", { class: "muted" }, detail)));
    const legacy = storage.backend === "s3";
    const region = storageRegions[storage.jurisdiction] || "";
    const update = configured;
    return [
      el("section", { class: "card storage-card", "aria-label": "服务器本地存储" },
        status("▤", "服务器本地存储", badge(local ? "使用中" : "保留历史资料", !local),
          local ? "资料保存在本机 PostgreSQL 数据库中。" : "已有本地资料仍保存在 PostgreSQL 数据库中。")),
      el("section", { class: "card storage-card", "aria-label": "Cloudflare R2", "aria-busy": storageBusy },
        status("☁", legacy ? "已有对象存储" : "Cloudflare R2", badge(local ? "可选" : "使用中", local),
          legacy ? "由服务器配置管理，当前仅显示状态。" : local ? "启用后，新资料写入 R2，已有资料仍从原位置读取。" : "新资料写入 R2，已有资料仍从原位置读取。"),
        configured && el("div", { class: "storage-summary" },
          el("p", {}, "存储桶　", storage.bucket, "　/　", region),
          el("p", {}, "访问密钥 ID　••••••••", storage.access_key_hint, "　已加密保存"),
          el("p", { class: "muted" }, "更新密钥时锁定原桶，验证通过后才能保存。")),
        storageError && el("div", { class: "notice error", role: "alert" }, storageError),
        storageNotice && el("div", { class: "notice success", role: "status" }, storageNotice),
        storageBusy && busyState("正在验证连接，请稍候…"),
        configured && !storageDraft && storage.editable && btn("更新密钥", () => { newStorageDraft(); render(); }, "primary"),
        storageDraft && el("div", { class: "storage-fields" },
          el("div", { class: "storage-grid" },
            storageField("storage-account", "account_id", "Cloudflare 账户 ID"),
            storageField("storage-bucket", "bucket", "存储桶名称"),
            storageField("storage-key", "access_key_id", "访问密钥 ID", true),
            storageField("storage-secret", "secret_access_key", "访问密钥", true),
            storageRegionField()),
          el("div", { class: "storage-actions" }, el("p", { class: "storage-hint" }, "请使用私有存储桶，仅授予该桶读写权限。"),
            el("div", { class: "form-actions" },
              update && btn("取消更新", () => { clearStorageDraft(); storageError = ""; storageNotice = ""; render(); }, "", storageBusy || storageConfirm),
              btn(storageError ? "重新测试" : "测试连接", () => submitStorage(false), "storage-test", storageBusy || storageConfirm),
              btn(update ? "保存密钥" : "保存并启用", confirmStorage, "primary", storageBusy || storageConfirm || !storageTested))),
          storageConfirm && el("dialog", { id: "storage-confirm", class: "storage-confirm", "aria-label": update ? "确认更新密钥" : "确认启用 R2", oncancel: (event) => { event.preventDefault(); storageConfirm = false; render(); } },
            el("h3", {}, update ? "确认更新 R2 访问密钥？" : "将新同步资料写入 R2？"),
            el("p", {}, "存储桶　", storageDraft.bucket, "　/　", storageRegions[storageDraft.jurisdiction]),
            el("p", {}, "历史资料保留在原位置，不自动迁移。"),
            el("p", {}, "启用后需保留该桶，不能直接更换或删除。"),
            el("div", { class: "form-actions" }, btn("取消", () => { storageConfirm = false; render(); }), btn(update ? "确认更新密钥" : "确认保存并启用", () => submitStorage(true), "primary")))))
    ];
  }
  function adminSettings() {
    if (!state.session.local) return null;
    const panel = state.localPanel;
    return el("section", { class: "card local-admin", "aria-label": "账号设置" }, el("div", { class: "local-admin-head" }, el("h2", {}, "账号管理"), btn("＋ 创建用户", () => openLocalPanel("create"), "primary small", state.busy || state.unknown)),
      state.configError && el("div", { class: "notice error", role: "alert" }, state.configError, btn("重新读取配置", loadConfig, "small", state.configLoading || state.busy)),
      state.configLoading && busyState("正在读取站点配置…"),
      state.config?.enabled && el("div", { class: "configuration-switches" },
        el("button", { type: "button", class: "setting-switch", role: "switch", "aria-checked": String(state.config.registration_open), disabled: state.busy || state.unknown,
          onclick: () => { openLocalPanel("settings"); if (state.localPanel?.type !== "settings") return; state.localPanel.registration_open = !state.config.registration_open; render(); } }, el("span", { class: "switch-track", "aria-hidden": "true" }), "开放注册"),
        el("button", { type: "button", class: "setting-switch", role: "switch", "aria-checked": String(state.config.oidc_enabled), disabled: state.busy || state.unknown || !state.config.oidc_available,
          onclick: () => { openLocalPanel("settings"); if (state.localPanel?.type !== "settings") return; state.localPanel.oidc_enabled = !state.config.oidc_enabled; render(); } }, el("span", { class: "switch-track", "aria-hidden": "true" }), "外部登录（OIDC）"),
        !state.config.oidc_available && el("span", { class: "record-sub" }, "外部登录尚未配置。")),
      panel && ["settings", "create"].includes(panel.type) && el("form", { method: "post", class: "local-admin-form", onsubmit: submitAdmin },
        el("h3", {}, panel.type === "create" ? "创建普通用户" : "确认修改账号设置"),
        panel.type === "create" ? [
          accountField("create-username", "用户名", { autocomplete: "off", value: panel.username, maxlength: 64, required: true, autocapitalize: "none", spellcheck: "false", oninput: (e) => { panel.username = e.target.value; } }),
          accountField("create-email", "邮箱（选填）", { type: "email", autocomplete: "off", value: panel.email, maxlength: 254, oninput: (e) => { panel.email = e.target.value; } }),
          el("p", { class: "record-sub" }, "创建后获得一次性设密入口，由本人设置密码。")
        ] : [
          el("p", {}, "开放注册：" + (panel.registration_open ? "开启" : "关闭") + " · 外部登录：" + (panel.oidc_enabled ? "开启" : "关闭")),
          el("p", { class: "record-sub" }, "变更需要管理员重新验证。")
        ],
        passwordField("local-admin-password", "管理员密码"),
        el("div", { class: "form-actions" }, btn("取消", () => { state.localPanel = null; render(); }, "", state.busy), submitButton(panel.type === "create" ? "创建并签发设密入口" : "保存设置"))),
      !state.resetTarget && secretResult());
  }
  function devicesPanel() {
    if (!state.session.local) return null;
    if (!state.devicesVisible) return btn("设备管理", loadDevices, "small", state.busy || state.unknown);
    const selected = state.confirm?.type === "signout" ? state.confirm.device : null;
    return el("section", { class: "devices-panel", "aria-label": "设备管理" },
      el("div", { class: "local-admin-head" }, el("h3", {}, "设备管理"), btn("刷新设备", loadDevices, "link small", state.busy || state.devicesLoading)),
      state.devicesError && el("p", { class: "field-error", role: "alert" }, state.devicesError),
      state.devicesLoading ? busyState("正在读取设备授权…") : el("ul", { class: "device-list" }, state.devices.map((device) => el("li", {},
        el("div", { class: "device-title" }, el("strong", {}, device.name), el("small", {}, device.id),
          el("span", { class: "badge " + (activeDevice(device) ? "" : "neutral") }, device.revoked_at ? "已撤销" : device.id === state.session.device_id ? "当前设备" : activeDevice(device) ? "已授权" : "已过期")),
        btn("下线设备", () => { if (!canSignout(device)) return; state.confirm = { type: "signout", device }; state.resetURL = ""; state.error = ""; render(); }, "danger small", state.busy || !canSignout(device))))),
      !state.devicesLoading && !state.devicesError && !state.devices.length && el("p", { class: "muted" }, "没有已登记的设备。"),
      selected && el("section", { class: "inline-confirm" }, el("h3", {}, "确认下线「" + selected.name + "」？"), el("p", {}, "设备标识：" + selected.id + "。目标设备下次联网需核对授权。"),
        passwordField("device-password", adminMode ? "管理员密码" : "当前密码"),
        el("div", { class: "form-actions" }, btn("取消下线", () => { state.confirm = null; render(); }, "", state.busy), btn(state.busy ? "正在处理…" : "确认下线", signoutDevice, "danger", state.busy))),
      btn("收起设备", () => { devicesGate.advance(); state.devices = []; state.devicesVisible = false; state.devicesLoading = false; state.confirm = null; render(); }, "link small", state.busy));
  }
  function securityCard() {
    return el("section", { class: "card security-card", "aria-label": "账号安全" }, el("div", { class: "account-head" },
      el("h2", {}, accountName(state.session)),
      el("p", { class: "muted" }, "邮箱：" + (state.session.email_verified ? "已验证" : state.session.email_present ? "未验证" : "未设置")),
      state.session.email_present && !state.session.email_verified && state.config?.mail_enabled && btn("发送邮箱验证邮件", () => securityAction(null, "send-verification"), "small", state.busy),
      !state.session.email_verified && !state.config?.mail_enabled && el("p", { class: "record-sub" }, "未开通邮件找回，可联系管理员协助重置密码。")),
      el("form", { method: "post", class: "editor", onsubmit: (event) => securityAction(event, "change") }, el("h2", {}, "修改密码"),
        passwordField("security-old-password", "当前密码"),
        passwordField("security-new-password", "新密码", "new-password", "12–128 个字符，最多 512 字节。"),
        passwordField("security-repeat-password", "再次输入新密码", "new-password"),
        el("p", { class: "record-sub" }, "修改成功后，旧会话失效，所有设备需要重新登录。"),
        el("div", { class: "form-actions" }, submitButton("确认修改密码"))),
      el("div", { class: "account-head" }, devicesPanel()));
  }
  function adminCredentialsCard(initial) {
    const disabled = state.busy || state.credentialsUnknown;
    const invalid = (field) => state.credentialField === field ? "true" : undefined;
    const passwordOptions = (field, required) => ({ required, disabled, "aria-invalid": invalid(field), oninput: updateCredentialsButton });
    return [
      initial && el("div", { class: "initial-account-banner", role: "status" }, el("strong", {}, "首次登录"),
        el("p", {}, "安装时已自动生成登录信息。请先修改初始密码，用户名可保留或更换。")),
      el("section", { class: "card admin-credentials-card", "aria-label": "管理员账号" },
        el("div", { class: "admin-credentials-heading" }, el("h2", {}, "登录信息"), el("span", { class: "admin-local-badge" }, "本地账号")),
        el("form", { method: "post", onsubmit: submitAdminCredentials, "aria-busy": state.busy },
          el("div", { class: "admin-credentials-grid" },
            accountField("admin-username", "管理员用户名", {
              value: state.adminName, autocomplete: "username", maxlength: 64, required: true, disabled, "aria-invalid": invalid("admin-username"),
              autocapitalize: "none", spellcheck: "false", oninput: (e) => { state.adminName = e.target.value; updateCredentialsButton(); }
            }, "3–64 位，支持英文字母、数字、点、下划线和短横线。"),
            passwordField("admin-current-password", "当前密码", "current-password", initial ? "请输入安装向导生成的密码。" : "", passwordOptions("admin-current-password", true)),
            passwordField("admin-new-password", "新密码", "new-password", initial ? "12–128 个字符，且不能与初始密码相同。" : "仅修改用户名时可留空。", passwordOptions("admin-new-password", initial)),
            passwordField("admin-repeat-password", "确认新密码", "new-password", "", passwordOptions("admin-repeat-password", initial))),
          el("p", { class: "record-sub" }, "保存后需重新登录，原有词库、剪贴板和管理权限保留。"),
          el("div", { class: "admin-credentials-actions form-actions" },
            state.credentialsUnknown ? btn(initial ? "返回登录核对" : "重新核对会话", initial ? () => initialAdminExit(true) : checkAdminChange, "primary") :
              el("button", { type: "submit", id: "admin-credentials-save", class: "primary",
                disabled: state.busy || state.adminName.trim().toLowerCase() === (state.initialLogin || state.session?.username || "").toLowerCase() }, state.busy ? "正在保存…" : "保存并重新登录"))))
    ];
  }
  function initialAdminPage() {
    const name = state.initialLogin;
    const nav = [btn("用户管理", () => {}, "", true), btn("存储设置", () => {}, "", true),
      btn("管理员账号", () => {}, "active", true, { "aria-current": "page" }), btn("返回用户中心", () => {}, "", true)];
    return el("div", { class: "shell" }, el("aside", { class: "sidebar" }, brand(), el("nav", { class: "nav", "aria-label": "主要导航" }, nav)),
      el("div", { class: "workspace" }, el("header", { class: "topbar" }, el("span", { class: "crumb" }, "管理后台 / 管理员账号"),
        el("div", { class: "identity" }, el("span", { class: "avatar", "aria-hidden": "true" }, name.slice(0, 1)), el("span", { class: "identity-name" }, name),
          btn("退出", () => initialAdminExit(), "link small", state.busy))),
        el("main", { id: "main", class: "content", tabindex: "-1" }, el("h1", {}, "管理员账号"), notice(), adminCredentialsCard(true))));
  }
  function notice() {
    return [state.error && el("div", { class: "notice error", role: "alert" }, state.error,
      state.unknown && state.unknownAction !== "password-reset" && btn(adminMode ? "重新获取账号状态" : "重新载入核对", () => {
        if (adminMode) return refreshAccount();
        if (state.editor) state.editor.conflict = true;
        return loadRows("", false, Boolean(state.editor));
      }, "small", state.busy)),
      state.notice && el("div", { class: "notice success", role: "status" }, state.notice)];
  }
  function busyState(text) { return el("div", { class: "state", role: "status" }, el("span", { class: "loading", "aria-hidden": "true" }), el("p", {}, text)); }
  function statePanel(title, description, action) { return el("div", { class: "state" }, el("div", { class: "state-symbol", "aria-hidden": "true" }, "◇"), el("h2", {}, title), el("p", {}, description), action); }
  function tabs() {
    return el("div", { class: "tabs", role: "group", "aria-label": "资料类别" },
      btn(adminMode ? "词库" : "我的词库", () => navigate("dictionary"), state.kind === "dictionary" ? "active" : "", state.busy, { "aria-pressed": state.kind === "dictionary" }),
      btn("云剪贴板", () => navigate("clipboard"), state.kind === "clipboard" ? "active" : "", state.busy, { "aria-pressed": state.kind === "clipboard" }));
  }
  function migration() {
    const empty = state.keyState === "empty"; const legacy = state.keyState === "legacy";
    return el("section", { class: "migration" }, el("span", { class: "badge neutral" }, empty ? "尚未启用网页管理" : legacy ? "旧数据待核验" : "旧资料待迁移"), el("h2", {}, empty ? "在网页上管理你的同步资料" : legacy ? "先核验旧资料的密钥来源" : "在原设备确认资料管理授权"),
      el("p", {}, empty ? "此账号尚无同步资料和已登记的资料密钥。确认托管后即可在网页添加词条。" : "资料尚未开放网页读取。这里不会把未能解密的资料显示为空词库。"),
      !empty && (legacy ? el("p", {}, "这个账号有同步历史，但尚无可信的密钥登记。请保留原设备、原密钥、恢复包和恢复码，先核验旧数据及密钥来源。仅导入恢复包不能自动完成网页开通；本页不会替换原密钥。") : el("ol", {}, el("li", {}, "回到已解锁的原设备，确认正在使用同一账号。"), el("li", {}, "如原设备不可用，先在支持恢复的客户端中使用恢复包与恢复码恢复原密钥。"), el("li", {}, "打开安卓版「账号与同步」→「启用网页资料管理」，在持有原密钥的设备上明确确认托管，再返回本页重新载入。"))),
      el("p", {}, "启用托管后，服务器可用账户密钥解密同步资料。获授权的管理员可查看已同步词条与剪贴板。密码重置不能恢复资料密钥。"),
      btn("重新载入", () => loadRows(), "primary", state.busy),
      !adminMode && empty && el("div", {},
        el("label", { class: "check" }, el("input", { id: "escrow-consent", type: "checkbox", disabled: state.busy, onchange: (event) => { const button = document.getElementById("enable-material"); if (button) button.disabled = !event.target.checked; } }), "我同意服务器托管本账号的同步密钥，并知悉授权管理员可查看已同步词条和剪贴板。"),
        btn("启用网页资料管理", enableMaterial, "primary", true, { id: "enable-material" })));
  }
  function row(view) {
    const record = view.record; const c = record.content;
    const safe = validRevision(view.server_revision) && safeContent(c);
    const actions = !adminMode && el("div", { class: "row-actions" }, btn("编辑", () => startEdit(view), "link small", state.busy || state.unknown || !safe, { "aria-label": "编辑这条" + (state.kind === "dictionary" ? "词条" : "剪贴板") }), btn("删除", () => { state.confirm = { type: "delete", view }; render(); }, "link small danger", state.busy || state.unknown || !safe, { "aria-label": "删除这条" + (state.kind === "dictionary" ? "词条" : "剪贴板") }));
    const tr = el("tr", {}, el("td", {}, el("div", { class: "record-text" }, c.text), state.kind === "clipboard" && el("div", { class: "record-sub" }, "有效期至 " + dateText(c.expires_at_ms), c.pinned ? " · 已置顶" : ""), !safe && !adminMode && el("div", { class: "record-sub" }, "数值超出网页安全处理范围，请使用原设备编辑或删除。")), state.kind === "dictionary" && el("td", { class: "reading" }, c.code), !adminMode && el("td", { class: "actions" }, actions));
    if (state.confirm?.type !== "delete" || state.confirm.view.record.id !== record.id) return tr;
    return [tr, el("tr", {}, el("td", { colspan: state.kind === "dictionary" ? 3 : 2, class: "inline-confirm" },
      el("h3", {}, state.kind === "dictionary" ? "删除这条词条？" : "删除这条剪贴板？"), el("p", {}, "删除将同步到你的其他设备。"),
      el("div", { class: "form-actions" }, btn("取消", () => { state.confirm = null; render(); }, "", state.busy), btn(state.busy ? "正在删除…" : "确认删除", () => remove(view), "danger", state.busy || state.unknown))))];
  }
  function records() {
    if (state.loading) return busyState("正在载入" + (state.kind === "dictionary" ? "词库" : "云剪贴板") + "…");
    if (state.keyRequired) return migration();
    if (state.kind === "clipboard") state.rows = state.rows.filter((entry) => entry.record.content.expires_at_ms > Date.now());
    if (state.error && !state.rows.length && !state.editor) return statePanel("资料暂时无法载入", "请检查连接后重新载入。读取成功前不会显示空列表。", btn("重新载入", () => loadRows(), "primary"));
    if (!state.rows.length && state.next) return statePanel("这一页没有可显示的资料", "仍有后续资料，继续载入后才能确认列表是否为空。", btn("继续载入资料", () => loadRows(state.next, true), "primary", state.busy));
    if (!state.rows.length) return statePanel(state.kind === "dictionary" ? "词库还是空的" : "还没有云剪贴板", state.kind === "dictionary" ? adminMode ? "该账号还没有可读取的同步词条。" : "添加常用词条，在其他设备上也能使用。" : "仅显示在设备上手动保存并同步的剪贴板。", !adminMode && state.kind === "dictionary" && btn("＋ 添加词条", () => startEdit(), "primary"));
    return [el("table", { class: "table", "aria-label": state.kind === "dictionary" ? "已同步词条" : "已同步剪贴板" }, el("thead", {}, el("tr", {}, el("th", { scope: "col" }, state.kind === "dictionary" ? "词条" : "内容"), state.kind === "dictionary" && el("th", { scope: "col", class: "reading" }, "拼音 / 编码"), !adminMode && el("th", { scope: "col", class: "actions" }, "操作"))), el("tbody", {}, state.rows.map(row))),
      state.next && el("div", { class: "pagination" }, btn("载入更多", () => loadRows(state.next, true), "small", state.busy)),
      el("div", { class: "table-footer" }, "本页已读取 " + state.rows.length + " 条" + (state.next ? " · 还有更多资料" : " · 已到列表末尾"))];
  }
  function editor() {
    const draft = state.editor; const clipboard = state.kind === "clipboard";
    if (clipboard && draft.view.record.content.expires_at_ms <= Date.now()) return statePanel("这条剪贴板已过期", state.busy ? "正在核对已提交请求的结果，请稍候。" : "请重新载入列表。", !state.busy && btn("重新载入", () => loadRows(), "primary"));
    return el("form", { class: "editor", onsubmit: save }, el("h2", {}, (draft.view ? "编辑" : "添加") + (clipboard ? "剪贴板" : "词条")),
      el("label", { class: "field", for: "record-text" }, clipboard ? "剪贴板正文" : "词条", el(clipboard ? "textarea" : "input", { id: "record-text", value: draft.text, required: true, maxlength: 65536, autocomplete: "off", disabled: state.busy, oninput: (event) => { draft.text = event.target.value; }, "aria-describedby": draft.error ? "field-error" : undefined })),
      !clipboard && el("label", { class: "field", for: "record-code" }, draft.view?.record.content.scheme === "english" ? "英文编码" : "拼音", el("input", { id: "record-code", value: draft.code, required: true, maxlength: 128, autocomplete: "off", autocapitalize: "none", spellcheck: "false", disabled: state.busy, oninput: (event) => { draft.code = event.target.value; } }), el("span", { class: "hint" }, "英文字母、数字或英文单引号；拼音中的空格会在保存时去除。")),
      clipboard && el("p", { class: "record-sub" }, "原有效期及置顶状态保持不变。有效期至 " + dateText(draft.view.record.content.expires_at_ms)),
      draft.error && el("p", { id: "field-error", class: "field-error", role: "alert" }, draft.error),
      draft.conflict && el("div", { class: "notice" }, "草稿已保留。先查看最新版本，再重新决定保存内容。", btn(state.loading ? "正在查找最新版本…" : "查看最新版本", () => lookupLatest(), "small", state.busy || state.loading)),
      draft.lookup?.more && !state.loading && !draft.latest && el("div", { class: "notice" }, "已查找 " + draft.lookup.pages + " 页，尚有后续资料；尚未确认这条资料是否存在。", btn("继续查找最新版本", () => lookupLatest(true), "small", state.busy)),
      draft.checked && el("div", { class: "notice" }, el("strong", {}, draft.latest ? "最新版本" : "已查到列表末尾，未找到这条资料"), draft.latest ? [el("p", { class: "record-text" }, draft.latest.record.content.text), draft.latest.record.content.code && el("p", {}, "编码：" + draft.latest.record.content.code)] : el("p", {}, "这条资料已删除、过期或不在当前类别。草稿保留供你核对，不会自动新增或重试。"), draft.latest && btn("使用最新版本号保留草稿", () => { draft.view = draft.latest; draft.conflict = false; draft.checked = false; state.error = ""; render(); }, "small", !validRevision(draft.latest.server_revision) || !safeContent(draft.latest.record.content))),
      el("div", { class: "form-actions" }, el("button", { type: "submit", class: "primary", disabled: state.busy || state.loading || state.unknown || draft.conflict }, state.busy ? "正在保存…" : "保存"), btn("取消", () => { gate.advance(); state.loading = false; state.editor = null; if (!state.unknown) state.error = ""; render(); }, "", state.busy)),
      el("p", { class: "record-sub" }, "服务端确认后变更才会显示为已保存。"));
  }
  function recordCard() { return el("section", { class: "card", "aria-label": "同步资料", "aria-busy": state.loading || state.busy }, el("div", { class: "card-toolbar" }, tabs(), !adminMode && state.kind === "dictionary" && !state.editor && !state.keyRequired && btn("＋ 添加词条", () => startEdit(), "primary small", state.loading || state.busy || state.unknown || Boolean(state.error))), state.editor ? editor() : records()); }
  function accountConfirmation() {
    const type = state.confirm?.type;
    if (!["ban", "unban", "password-reset"].includes(type)) return null;
    const name = accountName(state.account); const banned = state.account.banned;
    const localReset = type === "password-reset" && state.account.local === true;
    return el("section", { class: "inline-confirm", role: "region", "aria-label": "确认账号操作" }, el("h3", {}, type === "password-reset" ? "为「" + name + "」发起密码重置？" : (type === "ban" ? "确认封禁「" : "确认解封「") + name + "」？"),
      el("p", {}, "账号：" + accountID(state.account) + " · 当前状态：" + (banned ? "已封禁" : "正常")),
      el("p", {}, localReset ? "核实用户身份后签发一次性重置入口。本人设置新密码后，旧会话失效。重置密码与同步密钥恢复分别处理。" : type === "password-reset" ? "由登录服务引导用户设置新密码。现有词库、剪贴板和资料密钥保持原状；重置密码不等于恢复资料密钥。" : type === "ban" ? "用户将无法访问用户中心或继续云同步，已有会话也会被拒绝。设备上已有的本地资料仍会保留。" : "将恢复此账号访问用户中心和云同步的资格。"),
      state.session.local && (localReset || type !== "password-reset") && passwordField("admin-account-password", "管理员密码"),
      el("div", { class: "form-actions" }, btn("取消", () => { state.confirm = null; render(); }, "", state.busy), btn(state.busy ? "正在处理…" : localReset ? "签发一次性重置入口" : type === "password-reset" ? "发起重置" : type === "ban" ? "确认封禁" : "确认解封", () => accountAction(type), type === "ban" || localReset ? "danger" : "primary", state.busy || state.unknown)));
  }
  function directory() {
    const filtered = state.accounts;
    return el("section", { class: "card directory", "aria-label": "注册用户目录" }, el("div", { class: "card-toolbar" }, el("h2", {}, "用户目录"), el("p", {}, "搜索后选择用户查看详情"), el("label", { class: "search", for: "account-search" }, "查找注册账号", el("input", { id: "account-search", type: "search", placeholder: state.config?.enabled ? "用户名或账号 ID" : "账号 ID 前缀或完整登录标识", value: state.filter, disabled: state.busy, oninput: (event) => { state.filter = event.target.value; clearTimeout(searchTimer); accountsGate.advance(); searchTimer = setTimeout(() => loadAccounts(), 300); } }))),
      state.accountsError && el("div", { class: "notice error", role: "alert" }, state.accountsError, btn("重试目录", () => loadAccounts(), "small")),
      state.accountsLoading ? busyState("正在载入账号…") : el("ul", { class: "user-list" }, filtered.map((account) => el("li", {}, btn([el("span", { class: "user-title" }, accountName(account), el("small", {}, accountID(account)), accountFacts(account) && el("small", {}, accountFacts(account))), el("span", { class: "badge" + (account.banned ? " blocked" : "") }, account.banned ? "已封禁" : "正常")], () => chooseAccount(account), "user-item" + (state.account && accountID(state.account) === accountID(account) ? " active" : ""), state.busy, { "aria-pressed": Boolean(state.account && accountID(state.account) === accountID(account)) })))),
      !state.accountsLoading && !state.accountsError && !filtered.length && el("div", { class: "state" }, el("p", {}, state.filter.trim() ? "没有找到匹配的注册账号。" : "暂无注册账号。")),
      state.accountNext && el("div", { class: "pagination" }, btn("载入更多用户", () => loadAccounts(state.accountNext, true), "small", state.busy || state.accountsLoading)));
  }
  function accountFacts(account) {
    const values = [];
    if (typeof account.admin === "boolean") values.push(account.admin ? "管理员" : "普通用户");
    if (validRevision(account.authorized_devices)) values.push("已授权设备 " + account.authorized_devices + " 台");
    return values.join(" · ");
  }
  function adminDetail() {
    if (!state.account) return el("section", { class: "card" }, statePanel("选择一个账号", "从左侧目录选择注册用户，再点击资料类别进行查看。"));
    const account = state.account;
    const resetEnabled = account.local === true ? state.session.local === true : state.session.password_reset_available;
    return el("section", { class: "card", "aria-label": "所选账号详情" }, el("div", { class: "account-head" }, el("div", { class: "page-heading" }, el("h2", {}, accountName(account)), el("span", { class: "badge" + (account.banned ? " blocked" : "") }, account.banned ? "已封禁" : "正常")), el("p", { class: "account-id" }, "账号标识 · " + accountID(account)),
      accountFacts(account) && el("p", { class: "record-sub" }, accountFacts(account)),
      el("div", { class: "account-actions" }, btn("重置密码", () => { state.confirm = { type: "password-reset" }; state.resetURL = ""; render(); }, "small", state.busy || !resetEnabled || state.unknown, { title: resetEnabled ? account.local === true ? "为本人签发一次性重置入口" : "由登录服务受理" : messages.password_reset_unavailable }), btn(account.banned ? "解封账号" : "封禁账号", () => { state.confirm = { type: account.banned ? "unban" : "ban" }; state.resetURL = ""; render(); }, account.banned ? "small" : "danger small", state.busy || state.unknown || accountID(account) === state.session.account_id), btn("刷新状态", refreshAccount, "link small", state.busy || state.loading)),
      state.session.local && el("div", { class: "account-actions" }, devicesPanel()),
      accountID(account) === state.session.account_id && el("p", { class: "record-sub" }, "当前管理员账号不能在此封禁自己。"),
      !resetEnabled && el("p", { class: "record-sub" }, messages.password_reset_unavailable)),
      state.unknownAction === "password-reset" && el("div", { class: "inline-confirm" }, el("h3", {}, "密码重置结果待核实"), el("p", {}, account.local === true ? "未取得有效重置入口，请先与用户核对，再决定是否签发新的入口。" : "请先到登录服务核对。以下操作仅清除本页待核实提示，不会再次发起重置或声称重置成功。"), btn(account.local === true ? "我已与用户核对" : "我已到登录服务核对", () => { uncertainAccounts.delete(accountID(account)); state.unknown = false; state.unknownAction = ""; state.error = ""; state.confirm = null; announce(account.local === true ? "已清除待核实提示，可以重新核对操作。" : "已清除本页待核实提示；密码重置状态以登录服务结果为准。"); render(); }, "small", state.busy)),
      accountConfirmation(), state.resetTarget === accountID(account) && secretResult(), el("div", { class: "card-toolbar" }, tabs()), el("p", { class: "audit-note" }, "此次查看会记录管理员、目标账号、资料类别和时间。正文仅供读取，不写入审计日志。"),
      state.started ? records() : statePanel("点击资料类别开始查看", "仅在权限与审计记录均确认后载入正文。", btn("查看词库", () => navigate("dictionary"), "primary")));
  }
  function login() {
    if (invalidRequest || state.config?.enabled || state.configLoading || state.configError || nativeRequest || linkMode || !state.config) return localLogin();
    return el("div", { class: "login-layout" }, el("aside", { class: "login-intro" }, brand(), el("h1", {}, adminMode ? "管理后台" : "用户中心")),
      el("main", { id: "main", class: "login-form" }, el("div", { class: "login-panel" }, el("h2", {}, adminMode ? "登录管理后台" : "管理我的同步资料"), el("p", {}, "使用与手机相同的账号登录。"), state.error && el("div", { class: "notice error", role: "alert" }, state.error),
        state.loading ? busyState("正在核对会话…") : state.config.oidc_available && state.config.oidc_enabled ? btn("使用账号登录 →", () => { location.assign("/console/auth/login" + (adminMode ? "?return_to=admin" : "")); }, "primary") : el("p", { role: "alert" }, "站点暂未开放登录，请联系管理员。"),
        el("div", { class: "login-note" }, "这里只展示已同步到当前账号的词条与剪贴板。服务端托管模式下，获授权管理员可查看同步正文。", el("p", { class: "record-sub" }, "登录取消后可重新尝试。资料密钥恢复与密码重置分别处理。")))));
  }
  function localLogin() {
    const mode = state.authMode;
    const client = state.config?.client;
    const headings = { login: adminMode ? "登录管理后台" : "登录闪电账号", register: "创建闪电账号", forgot: "找回密码", reset: "设置新密码", verify: "验证邮箱", returned: "已完成登录", initialHelp: "找不到初始密码？" };
    const description = client === "windows" ? "登录后将返回 Windows 输入法。" : client === "android" ? "登录后将返回 Android 输入法。" : adminMode ? "首次登录请使用安装终端显示的账号。" : "登录后即可管理同步资料。";
    let content;
    if (invalidRequest) content = el("p", { role: "alert" }, "登录请求无效。请回到输入法重新发起登录。");
    else if (state.loading || state.configLoading || !state.config && !state.configError) content = busyState("正在核对登录配置…");
    else if (state.configError) content = [el("div", { class: "notice error", role: "alert" }, state.configError), btn("重新读取配置", loadConfig, "primary")];
    else if (mode === "returned") content = [el("div", { class: "notice success" }, "身份已核验，正在返回输入法。"), el("p", {}, "等待应用确认。如果没有返回，请回到输入法重新发起登录。")];
    else if (!state.config?.enabled) content = el("p", { role: "alert" }, "内置登录未启用，请联系管理员。");
    else if (["reset", "verify"].includes(mode) && !authToken) content = [el("p", { role: "alert" }, "此入口无效，请重新申请。"), btn("返回登录", () => localView("login"), "primary")];
    else if (mode === "register" && (!state.config.registration_open || adminMode)) content = [el("p", { role: "alert" }, "当前未开放注册，请联系管理员。"), btn("返回登录", () => localView("login"), "primary")];
    else {
      const loginField = (label, autocomplete = "username") => accountField("local-login", label, { value: state.authLogin, autocomplete, maxlength: 254, required: true, autocapitalize: "none", spellcheck: "false", oninput: (e) => { state.authLogin = e.target.value; } });
      const back = btn("返回登录", () => localView("login"), "link", state.busy);
      if (mode === "login") content = [
        el("form", { method: "post", class: "local-auth-form", onsubmit: submitLogin },
          loginField("用户名或已验证邮箱"), passwordField("local-password", "密码"),
          el("div", { class: "forgot-link" }, btn("忘记密码？", () => localView("forgot"), "link", state.busy),
            adminMode && btn("找不到初始密码？", () => localView("initialHelp"), "link", state.busy)),
          submitButton("登录")),
        !adminMode && state.config.registration_open && el("div", { class: "auth-switch" }, "没有账号？", btn("立即注册", () => localView("register"), "link", state.busy)),
        !nativeRequest && state.config.oidc_available && state.config.oidc_enabled && el("div", { class: "external-login" }, btn("使用外部账号登录（OIDC）", () => { location.assign("/console/auth/login" + (adminMode ? "?return_to=admin" : "")); }, "", state.busy)),
        adminMode && el("div", { class: "auth-switch" }, el("a", { href: "/console/" }, "进入用户中心"))
      ];
      else if (mode === "register") content = [
        el("form", { method: "post", class: "local-auth-form", onsubmit: submitLogin },
          loginField("用户名"),
          accountField("local-email", "邮箱（选填）", { type: "email", autocomplete: "email", value: state.authEmail, maxlength: 254, oninput: (e) => { state.authEmail = e.target.value; } }, state.config.mail_enabled ? "验证后可用于找回密码。" : "站点启用邮件服务并验证后可用于找回密码。"),
          passwordField("local-password", "设置密码", "new-password", "12–128 个字符，最多 512 字节。"),
          submitButton("注册并登录")),
        el("div", { class: "auth-switch" }, "已有账号？", back)
      ];
      else if (mode === "initialHelp") content = [
        el("p", { class: "notice" }, "首次改密前，请联系服务器管理员在 SSH 终端运行以下命令，并按提示重新生成初始密码。旧初始密码将失效。"),
        el("pre", { class: "initial-password-command" }, "sudo zapime reissue-admin"),
        el("p", { class: "record-sub" }, "已经完成首次改密的账号，请使用原有密码找回流程。"),
        el("div", { class: "auth-switch" }, back)
      ];
      else if (mode === "forgot") content = [
        state.config.mail_enabled ? el("form", { method: "post", class: "local-auth-form", onsubmit: submitLogin }, loginField("用户名或已验证邮箱"), submitButton("发送重置邮件")) : el("div", { class: "notice" }, "站点未配置邮件找回密码。请联系管理员核实身份并签发一次性重置入口。"),
        state.config.mail_enabled && el("p", { class: "muted" }, "没有已验证的邮箱？请联系管理员协助重置。"),
        el("div", { class: "auth-switch" }, back)
      ];
      else if (mode === "reset") content = [
        el("form", { method: "post", class: "local-auth-form", onsubmit: submitLogin }, passwordField("local-password", "新密码", "new-password", "12–128 个字符，最多 512 字节。"), passwordField("local-repeat", "再次输入新密码", "new-password"),
          el("p", { class: "record-sub" }, "重置成功后所有旧会话失效，需要重新登录。同步密钥和原资料保持不变。"), submitButton("确认重置")),
        el("div", { class: "auth-switch" }, back)
      ];
      else content = [el("form", { method: "post", class: "local-auth-form", onsubmit: submitLogin }, el("p", {}, "确认使用此一次性入口验证邮箱。"), submitButton("确认验证邮箱")), el("div", { class: "auth-switch" }, back)];
    }
    return el("main", { id: "main", class: "local-login", tabindex: "-1" }, el("section", { class: "local-login-card" },
      brand(), el("h1", {}, headings[mode] || headings.login), el("p", { class: "local-login-subtitle" }, mode === "login" || mode === "register" ? description : "闪电账号安全"),
      state.error && el("div", { class: "notice error", role: "alert" }, state.error),
      state.notice && el("div", { class: "notice success", role: "status" }, state.notice),
      content));
  }
  function render() {
    const activeID = document.activeElement?.id;
    const activeLabel = document.activeElement?.getAttribute?.("data-focus");
    const restoreFocus = () => {
      if (!activeID && !activeLabel) return;
      const target = activeID ? document.getElementById(activeID) : [...(app.querySelectorAll?.("button[data-focus]") || [])].find((button) => button.getAttribute("data-focus") === activeLabel);
      (target && !target.disabled ? target : document.getElementById("main"))?.focus({ preventScroll: true });
    };
    clearTimeout(expiryTimer);
    if (state.checking || state.checkError || state.suspended) {
      app.replaceChildren(el("main", { id: "main", class: "noscript", tabindex: "-1" }, brand(), state.checkError ? statePanel("暂时无法核对会话", state.checkError, btn("重新核对会话", revalidateSession, "primary")) : busyState("正在核对当前会话，资料已收起…")));
      return;
    }
    const expiring = state.editor;
    if (expiring?.view?.record.content.type === "clipboard") {
      const remaining = expiring.view.record.content.expires_at_ms - Date.now();
      if (remaining > 0 || !state.busy) expiryTimer = setTimeout(() => { if (state.editor !== expiring || !state.session) return; if (expiring.view.record.content.expires_at_ms > Date.now() || state.busy) { render(); return; } state.editor = null; announce(messages.record_expired); loadRows(); }, Math.min(Math.max(remaining, 0), 2147483647));
    }
    if (!state.editor && state.kind === "clipboard" && state.rows.length) {
      const nextExpiry = Math.min(...state.rows.map((entry) => entry.record.content.expires_at_ms));
      const remaining = nextExpiry - Date.now();
      expiryTimer = setTimeout(() => {
        const now = Date.now(); state.rows = state.rows.filter((entry) => entry.record.content.expires_at_ms > now);
        if (state.confirm?.view?.record.content.expires_at_ms <= now) state.confirm = null;
        render();
      }, Math.min(Math.max(remaining, 0), 2147483647));
    }
    const live = document.getElementById("live");
    if (live) live.textContent = state.error || state.notice || (state.busy ? "正在提交，请稍候。" : state.loading ? "正在载入资料。" : "");
    document.title = "ZapIME · " + (adminMode ? "管理后台" : "用户中心");
    if (!state.session) { app.replaceChildren(state.initialLogin ? initialAdminPage() : login()); restoreFocus(); return; }
    const name = accountName(state.session) || "当前账号";
    const nav = adminMode ? [btn([el("span", { class: "nav-icon", "aria-hidden": "true" }, "▤"), "用户管理"], () => chooseAdminPage(false), storageOpen || state.adminCredentials ? "" : "active", state.busy || storageBusy, { "aria-current": storageOpen || state.adminCredentials ? undefined : "page" }),
      btn("存储设置", () => chooseAdminPage(true), storageOpen ? "active" : "", state.busy || storageBusy, { "aria-current": storageOpen ? "page" : undefined })] : [btn([el("span", { class: "nav-icon", "aria-hidden": "true" }, "▤"), "我的词库"], () => navigate("dictionary"), !state.security && state.kind === "dictionary" ? "active" : "", state.busy), btn([el("span", { class: "nav-icon", "aria-hidden": "true" }, "▣"), "云剪贴板"], () => navigate("clipboard"), !state.security && state.kind === "clipboard" ? "active" : "", state.busy)];
    if (state.session.local && !adminMode) nav.push(btn("账号安全", openSecurity, state.security ? "active" : "", state.busy));
    if (state.session.local && adminMode && state.session.admin) nav.push(btn("管理员账号", () => chooseAdminPage("credentials"), state.adminCredentials ? "active" : "", state.busy || storageBusy, { "aria-current": state.adminCredentials ? "page" : undefined }));
    if (state.session.admin) nav.push(btn([el("span", { class: "nav-icon", "aria-hidden": "true" }, "⚙"), adminMode ? "返回用户中心" : "管理后台"], () => { clearPrivate(); location.assign(adminMode ? "/console/" : "/console/admin/"); }, "", state.busy || storageBusy));
    app.replaceChildren(el("div", { class: "shell" }, el("aside", { class: "sidebar" }, brand(), el("nav", { class: "nav", "aria-label": "主要导航" }, nav)),
      el("div", { class: "workspace" }, el("header", { class: "topbar" }, el("span", { class: "crumb" }, adminMode ? "管理后台 / " + (state.adminCredentials ? "管理员账号" : storageOpen ? "存储设置" : "用户管理") : "用户中心 / " + (state.security ? "账号安全" : state.kind === "dictionary" ? "我的词库" : "云剪贴板")), el("div", { class: "identity" }, el("span", { class: "avatar", "aria-hidden": "true" }, name.slice(0, 1)), el("span", { class: "identity-name" }, name), btn("退出", logout, "link small", state.busy || storageBusy))),
        el("main", { id: "main", class: "content", tabindex: "-1" },
          el("h1", {}, adminMode ? state.adminCredentials ? "管理员账号" : storageOpen ? "存储设置" : "用户管理" : state.security ? "账号安全" : state.kind === "dictionary" ? "我的词库" : "云剪贴板"),
          !storageOpen && notice(),
          adminMode ? state.adminCredentials ? adminCredentialsCard(false) : storageOpen ? storagePage() : [adminSettings(), el("div", { class: "account-layout" }, directory(), adminDetail())] : state.security ? securityCard() : recordCard(),
          !adminMode && !state.security && el("p", { class: "footnote" }, "离线设备会在下次成功同步时取得变更。")))));
    restoreFocus();
    if (storageOpen && storageConfirm) document.getElementById("storage-confirm")?.showModal?.();
  }
  // Returning from another identity-provider session must never reveal cached data.
  function start() { if (nativeRequest || invalidRequest || linkMode) { render(); if (!invalidRequest) loadConfig(); } else session(); }
  window.addEventListener("pageshow", (event) => { if (event.persisted) { clearPrivate(); state.session = null; start(); } });
  window.addEventListener("pagehide", () => { clearPrivate(); authToken = ""; state.session = null; state.authLogin = ""; state.authEmail = ""; app.replaceChildren(); });
  window.addEventListener("focus", () => { if (document.visibilityState !== "hidden") revalidateSession(); });
  document.addEventListener("visibilitychange", () => { state.suspended = document.visibilityState === "hidden"; if (state.suspended) { state.resetURL = ""; if (storageOpen) clearStorage(); } if (!state.suspended && state.session) revalidateSession(); else render(); });
  start();
})();
