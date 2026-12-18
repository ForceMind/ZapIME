// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"encoding/json"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func TestBuiltinDynamicClient(t *testing.T) {
	ctx := context.Background()
	const origin = "https://sync.example:8443"
	const user = "synthetic"
	const pw = "synthetic-only-password"
	s := migrationDatabase(t)
	api := NewAPI(s)
	api.Console = &Console{Origin: origin}
	api.ConsoleVault = consoleTestVault(t)
	api.AllowAutomaticEnrollment = true
	if err := api.EnableLocalAccounts(); err != nil {
		t.Fatal(err)
	}
	if _, err := s.BootstrapLocalAdmin(ctx, api.local.issuer, "firstadmin", pw, true, false); err != nil {
		t.Fatal(err)
	}
	call := func(route, source, body string, want int) map[string]any {
		t.Helper()
		method := "GET"
		if body != "" {
			method = "POST"
		}
		req := httptest.NewRequest(method, origin+"/console/api/local/native-"+route, strings.NewReader(body))
		if source != "" {
			req.Header.Set("Origin", source)
		}
		req.Header.Set("Content-Type", "application/json")
		w := httptest.NewRecorder()
		api.ServeHTTP(w, req)
		if w.Code != want || w.Header().Get("Set-Cookie") != "" || w.Header().Get("Cache-Control") != "no-store" || strings.Contains(w.Body.String(), pw) {
			t.Fatalf("unexpected native %s response %d", route, w.Code)
		}
		if want == 429 && w.Header().Get("Retry-After") != "600" {
			t.Fatal("missing retry delay")
		}
		var reply map[string]any
		if json.Unmarshal(w.Body.Bytes(), &reply) != nil {
			t.Fatal("response shape")
		}
		return reply
	}
	config := call("config", "", "", 200)
	if config["protocol"] != float64(1) || config["origin"] != origin || config["registration_open"] != true || len(config) != 5 {
		t.Fatal("discovery mismatch")
	}
	call("config?request=x", "", "", 400)
	reg := `{"username":"synthetic","password":"` + pw + `"}`
	call("register", "https://other.example", reg, 400)
	if r := call("register", origin, reg, 200); len(r) != 1 || r["ok"] != true {
		t.Fatal("registration must not sign in")
	}
	call("register", origin, reg, 409)
	login := `{"login":"synthetic","password":"` + pw + `"}`
	call("login", "", login, 400)
	call("login", origin, login+"{}", 400)
	call("login", origin, reg, 400)
	call("login", origin, strings.Replace(login, pw, "invalid-password", 1), 401)
	result := call("login", origin, login, 200)
	token, _ := result["access_token"].(string)
	if len(result) != 4 || result["expires_in"] != float64(240) || result["token_type"] != "Bearer" {
		t.Fatal("identity response")
	}
	if _, err := api.verifyLogin(ctx, token, time.Now()); err != nil {
		t.Fatal(err)
	}
	other := NewAPI(migrationDatabase(t))
	other.Console = &Console{Origin: "https://second.example"}
	other.ConsoleVault = consoleTestVault(t)
	other.AllowAutomaticEnrollment = true
	if err := other.EnableLocalAccounts(); err != nil {
		t.Fatal(err)
	}
	if _, err := other.Store.BootstrapLocalAdmin(ctx, other.local.issuer, user, pw, false, false); err != nil {
		t.Fatal(err)
	}
	if _, err := other.verifyLogin(ctx, token, time.Now()); err == nil {
		t.Fatal("another server accepted the first server's native identity")
	}
	var count int
	if err := s.DB.QueryRow("SELECT count(*) FROM zapime_automatic_devices").Scan(&count); err != nil || count != 0 {
		t.Fatal("login enrolled a device")
	}
	account, err := s.AuthenticateLocal(ctx, api.local.issuer, user, pw, "192.0.2.1")
	if err != nil {
		t.Fatal(err)
	}
	if err = s.ChangeLocalPassword(ctx, account.AccountID, pw, "replacement-synthetic-password", "192.0.2.1"); err != nil {
		t.Fatal(err)
	}
	if _, err = api.verifyLogin(ctx, token, time.Now()); err == nil {
		t.Fatal("password rotation did not revoke identity")
	}
	for n := 0; n < 11; n++ {
		call("login", origin, login, 401)
	}
	call("login", origin, login, 429)
}
