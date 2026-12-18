// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"encoding/base64"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"testing"
	"time"
)

func TestBuiltinNativeAndConsole(t *testing.T) {
	ctx := context.Background()
	const origin = "https://sync.example"
	const pw = "synthetic-test-only"
	const local = "/console/api/local/"
	const session = "/console/api/session"
	s := migrationDatabase(t)
	api := NewAPI(s)
	api.Console = &Console{Origin: origin}
	api.ConsoleVault = consoleTestVault(t)
	api.AllowAutomaticEnrollment = true
	if err := api.EnableLocalAccounts(); err != nil {
		t.Fatal(err)
	}
	issuer := api.local.issuer
	admin, e := s.BootstrapLocalAdmin(ctx, issuer, "testadmin", pw, true, false)
	if e != nil {
		t.Fatal(e)
	}
	var cookie *http.Cookie
	var current string
	call := func(path, body string, want int) *httptest.ResponseRecorder {
		t.Helper()
		method := "GET"
		if body != "" {
			method = "POST"
		}
		req := httptest.NewRequest(method, origin+path, strings.NewReader(body))
		req.Header.Set("Origin", origin)
		req.Header.Set("Content-Type", "application/json")
		if path == "/console/auth/token" {
			req.Header.Set("Content-Type", "application/x-www-form-urlencoded")
		}
		if cookie != nil {
			req.AddCookie(cookie)
			req.Header.Set("X-CSRF-Token", consoleCSRF(cookie.Value))
		}
		req.Header.Set("X-Console-Account-ID", current)
		w := httptest.NewRecorder()
		api.ServeHTTP(w, req)
		if w.Code != want {
			t.Fatalf("%s status %d want %d", strings.Split(path, "?")[0], w.Code, want)
		}
		return w
	}
	field := func(w *httptest.ResponseRecorder, k string) string {
		t.Helper()
		var m map[string]any
		if json.Unmarshal(w.Body.Bytes(), &m) != nil {
			t.Fatal("json")
		}
		v, _ := m[k].(string)
		if v == "" {
			t.Fatal(k)
		}
		return v
	}
	getCookie := func(w *httptest.ResponseRecorder) *http.Cookie {
		t.Helper()
		c := w.Result().Cookies()
		if len(c) != 1 || !c[0].HttpOnly || !c[0].Secure {
			t.Fatal("missing secure session")
		}
		return c[0]
	}
	user := getCookie(call(local+"register", `{"username":"testuser","password":"`+pw+`"}`, 200))
	cookie = user
	account := field(call(session, "", 200), "account_id")
	current = account
	call(local+"devices?account_id="+admin.AccountID, "", 403)
	call(local+"settings", `{"registration_open":false,"oidc_enabled":false,"password":"`+pw+`"}`, 403)
	a, e := s.LocalAccountByID(ctx, account)
	if e != nil || a.Admin {
		t.Fatal("registration")
	}
	var last string
	var devices []string
	for _, callback := range []string{"http://127.0.0.1:56879/callback", origin + "/account-login/callback"} {
		cookie = nil
		verifier, _ := randomConsoleSecret()
		state, _ := randomConsoleSecret()
		q := url.Values{"response_type": {"code"}, "client_id": {nativeClient}, "redirect_uri": {callback}, "scope": {"openid zapime.device_enrollment"}, "resource": {origin}, "state": {state}, "code_challenge_method": {"S256"}, "code_challenge": {base64.RawURLEncoding.EncodeToString(consoleHash(verifier))}}
		start := call("/console/auth/authorize?"+q.Encode(), "", 303)
		loc, _ := start.Result().Location()
		id := loc.Query().Get("request")
		call(local+"config?request="+id, "", 401)
		cookie = getCookie(start)
		call(local+"config?request="+id, "", 200)
		login := `{"request":"` + id + `","login":"testuser","password":"` + pw + `"}`
		reply := call(local+"login", login, 200)
		call(local+"login", login, 401)
		redirect := field(reply, "redirect")
		u, e := url.Parse(redirect)
		if e != nil || !strings.HasPrefix(redirect, callback+"?") || u.Query().Get("state") != state {
			t.Fatal("callback")
		}
		cookie = nil
		form := url.Values{"client_id": {nativeClient}, "grant_type": {"authorization_code"}, "redirect_uri": {callback}, "resource": {origin}, "code_verifier": {verifier}, "code": {u.Query().Get("code")}}
		last = field(call("/console/auth/token", form.Encode(), 200), "access_token")
		call("/console/auth/token", form.Encode(), 400)
		lookup := httptest.NewRequest("GET", "/v1/account-login", nil)
		lookup.Header.Set("Authorization", "Bearer "+last)
		lookup.Header.Set("X-ZapIME-Account-Display", "1")
		identity := httptest.NewRecorder()
		api.ServeHTTP(identity, lookup)
		if field(identity, "account_id") != account || field(identity, "display_name") != "testuser" {
			t.Fatal("wrong identity")
		}
		inst := newAutomaticInstallation(t)
		if w := enrollmentCall(api, automaticPath, last, inst.requestAt(t, account, a.Subject, last, "Sample device", issuer, origin)); w.Code != 200 {
			t.Fatalf("automatic enrollment %d", w.Code)
		}
		devices = append(devices, inst.token)
		q.Set("redirect_uri", callback+".example")
		call("/console/auth/authorize?"+q.Encode(), "", 400)
	}
	cookie = getCookie(call(local+"login", `{"login":"testadmin","password":"`+pw+`"}`, 200))
	current = admin.AccountID
	adminSession := cookie
	call(local+"settings", `{"registration_open":false,"oidc_enabled":false,"password":"`+pw+`"}`, 200)
	call(local+"register", `{"username":"testother","password":"`+pw+`"}`, 403)
	reset := field(call(local+"reset-user", `{"account_id":"`+account+`","password":"`+pw+`"}`, 200), "reset_url")
	cookie = nil
	body := `{"password":"different-fixture-pass","token":"` + strings.TrimPrefix(reset, origin+"/console/#reset=") + `"}`
	call(local+"reset", body, 200)
	if _, e := api.verifyLogin(ctx, last, time.Now()); e == nil {
		t.Fatal("native credential survived reset")
	}
	for _, token := range devices {
		if _, err := s.Authenticate(ctx, token); err == nil {
			t.Fatal("device survived reset")
		}
	}
	cookie = user
	call(session, "", 401)
	password := "{\"password\":\"" + pw + "\"}"
	credentials := "{\"login\":\"testuser\",\"password\":\"different-fixture-pass\"}"
	user = getCookie(call(local+"login", credentials, 200))
	cookie = adminSession
	target := "/console/api/admin/accounts/" + account + "/"
	call(target+"ban", "{}", 401)
	call(target+"ban", password, 200)
	call(local+"login", credentials, 401)
	call(target+"unban", password, 200)
	cookie = user
	call(session, "", 401)
	cookie = getCookie(call(local+"login", credentials, 200))
	if field(call(session, "", 200), "account_id") != account {
		t.Fatal("identity changed")
	}
	current = account
	call("/console/api/admin/accounts", "", 403)
}
