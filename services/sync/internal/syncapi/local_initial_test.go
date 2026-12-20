// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func TestPostgresInitialAdminLifecycle(t *testing.T) {
	ctx := context.Background()
	s := migrationDatabase(t)
	const origin = "https://sync.example"
	const initial = "synthetic-initial-password"
	const reissued = "synthetic-reissued-password"
	const changed = "synthetic-changed-password"
	const later = "synthetic-later-password"

	api := NewAPI(s)
	api.Console = &Console{Origin: origin}
	api.ConsoleVault = consoleTestVault(t)
	if err := api.EnableLocalAccounts(); err != nil {
		t.Fatal(err)
	}
	issuer := api.local.issuer
	admin, created, err := s.BootstrapInitialLocalAdmin(ctx, issuer, "admin_first", initial, true, false)
	if err != nil || !created || !admin.InitialPassword || !admin.Admin {
		t.Fatal("initial creation failed", err)
	}
	replay, created, err := s.BootstrapInitialLocalAdmin(ctx, issuer, "admin_other", changed, false, true)
	if err != nil || created || replay != admin {
		t.Fatal("installer retry changed administrator", err)
	}
	if _, err = s.RegisterLocalAccount(ctx, issuer, "taken_name", "", initial); err != nil {
		t.Fatal("registration policy did not survive retry", err)
	}
	if err = s.CheckLocalEpoch(ctx, issuer, admin.AccountID, admin.Epoch); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("pending administrator can obtain a normal login proof", err)
	}
	var cookie *http.Cookie
	call := func(route string, fields map[string]string, sameOrigin bool, want int) *httptest.ResponseRecorder {
		t.Helper()
		method, body := "GET", ""
		if fields != nil {
			method = "POST"
			payload, e := json.Marshal(fields)
			if e != nil {
				t.Fatal(e)
			}
			body = string(payload)
		}
		req := httptest.NewRequest(method, origin+route, strings.NewReader(body))
		req.Header.Set("Content-Type", "application/json")
		if sameOrigin {
			req.Header.Set("Origin", origin)
		}
		if cookie != nil {
			req.AddCookie(cookie)
			req.Header.Set("X-Console-Account-ID", admin.AccountID)
			req.Header.Set("X-CSRF-Token", consoleCSRF(cookie.Value))
		}
		w := httptest.NewRecorder()
		api.ServeHTTP(w, req)
		if w.Code != want || w.Header().Get("Cache-Control") != "no-store" {
			t.Fatalf("%s status %d want %d", route, w.Code, want)
		}
		for _, password := range []string{initial, reissued, changed, later} {
			if strings.Contains(w.Body.String(), password) {
				t.Fatal("response contains credentials")
			}
		}
		return w
	}
	const local = "/console/api/local/"
	const session = "/console/api/session"
	login := func(name, password string, want int) *httptest.ResponseRecorder {
		return call(local+"login", map[string]string{"login": name, "password": password}, true, want)
	}
	firstLogin := func(password string) {
		t.Helper()
		w := login("ADMIN_FIRST", password, 200)
		var reply map[string]any
		if json.Unmarshal(w.Body.Bytes(), &reply) != nil || len(reply) != 3 ||
			reply["ok"] != true || reply["initial_password"] != true || reply["username"] != admin.Username ||
			w.Header().Get("Set-Cookie") != "" {
			t.Fatal("first login must only return a setup indication")
		}
	}
	firstLogin(initial)
	call(local+"native-login", map[string]string{"login": admin.Username, "password": initial}, true, 401)
	call(session, nil, true, 401)
	// Confirm that neither browser login nor the native attempt made a session.
	var count int
	if err = s.DB.QueryRow(`SELECT count(*) FROM zapime_devices WHERE account_id=$1`, admin.AccountID).Scan(&count); err != nil || count != 0 {
		t.Fatal("pending first login created a device", err)
	}
	proofToken, err := api.local.signer.Issue(admin.Subject, admin.Epoch, time.Now())
	if err != nil {
		t.Fatal(err)
	}
	proof, err := api.local.signer.Verify(proofToken, time.Now())
	if err != nil {
		t.Fatal(err)
	}
	if _, err = s.createConsoleSession(ctx, proof); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("pending first login accepted through a proof", err)
	}
	admin, err = s.ReissueInitialLocalAdmin(ctx, issuer, admin.AccountID, admin.Epoch, reissued)
	if err != nil || !admin.InitialPassword || admin.Epoch != 2 {
		t.Fatal("initial reissue failed", err)
	}
	if _, err = s.ReissueInitialLocalAdmin(ctx, issuer, admin.AccountID, admin.Epoch-1, later); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("stale reissue accepted", err)
	}
	login(admin.Username, initial, 401)
	firstLogin(reissued)
	complete := map[string]string{"login": admin.Username, "username": "taken_name", "password": reissued, "new_password": changed}
	call(local+"complete-initial", complete, false, 400)
	call(local+"complete-initial", complete, true, 409)
	firstLogin(reissued)
	complete["username"] = "admin_final"
	complete["new_password"] = reissued
	call(local+"complete-initial", complete, true, 400)
	complete["new_password"] = changed
	completed := call(local+"complete-initial", complete, true, 200)
	if completed.Header().Get("Set-Cookie") != "" {
		t.Fatal("first password completion must require fresh login")
	}
	if _, err = s.ReissueInitialLocalAdmin(ctx, issuer, admin.AccountID, admin.Epoch+1, initial); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("completed administrator accepted initial reissue", err)
	}
	status, err := s.LocalAccountByID(ctx, admin.AccountID)
	if err != nil || status.InitialPassword || status.Username != "admin_final" || status.Epoch != 3 || !status.Admin {
		t.Fatal("initial completion changed account identity or epoch incorrectly", err)
	}
	login(admin.Username, reissued, 401)
	w := login(status.Username, changed, 200)
	cookies := w.Result().Cookies()
	if len(cookies) != 1 || cookies[0].Value == "" {
		t.Fatal("normal admin login missing secure session")
	}
	cookie = cookies[0]
	call(session, nil, true, 200)
	call("/console/api/admin/accounts", nil, true, 200)
	credentials := map[string]string{"username": "taken_name", "password": changed, "new_password": later}
	call(local+"admin-credentials", credentials, true, 409)
	call(session, nil, true, 200)
	credentials["username"] = "admin_renamed"
	credentials["new_password"] = ""
	change := call(local+"admin-credentials", credentials, true, 200)
	if len(change.Result().Cookies()) != 1 || change.Result().Cookies()[0].MaxAge != -1 {
		t.Fatal("old session cookie not cleared")
	}
	call(session, nil, true, 401)
	cookie = nil
	w = login("admin_renamed", changed, 200)
	cookie = w.Result().Cookies()[0]
	credentials["new_password"] = later
	call(local+"admin-credentials", credentials, true, 200)
	call(session, nil, true, 401)
	cookie = nil
	login("admin_renamed", changed, 401)
	w = login("admin_renamed", later, 200)
	cookie = w.Result().Cookies()[0]
	call(session, nil, true, 200)
	final, err := s.LocalAccountByID(ctx, admin.AccountID)
	if err != nil || final.AccountID != admin.AccountID || !final.Admin || final.Epoch != 5 || final.InitialPassword {
		t.Fatal("daily updates changed administrator identity or state", err)
	}
}

func TestPostgresInitialAdminMigrationPreservesLegacy(t *testing.T) {
	ctx := context.Background()
	s := migrationDatabase(t)
	old, err := s.BootstrapLocalAdmin(ctx, localTestIssuer, "legacy_admin", localTestPassword, true, false)
	if err != nil {
		t.Fatal(err)
	}
	if _, err = s.DB.Exec(`ALTER TABLE zapime_local_accounts DROP COLUMN initial_password; UPDATE zapime_schema SET version=9`); err != nil {
		t.Fatal(err)
	}
	if err = s.Migrate(ctx); err != nil {
		t.Fatal(err)
	}
	unchanged, err := s.AuthenticateLocal(ctx, old.Issuer, old.Username, localTestPassword, localTestIP)
	if err != nil || old != unchanged {
		t.Fatal("schema9 migration changed legacy credentials", err)
	}
	if _, err = s.ReissueInitialLocalAdmin(ctx, old.Issuer, old.AccountID, old.Epoch, localNewPassword); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("legacy administrator allowed initial-password reissue", err)
	}
}

func TestPostgresInitialAdminReissueRacesCompletion(t *testing.T) {
	ctx := context.Background()
	s := migrationDatabase(t)
	admin, created, err := s.BootstrapInitialLocalAdmin(ctx, localTestIssuer, "admin_first", localTestPassword, false, false)
	if err != nil || !created {
		t.Fatal("fixture creation failed", err)
	}
	start := make(chan struct{})
	reissued := make(chan error, 1)
	completed := make(chan error, 1)
	go func() {
		<-start
		_, e := s.ReissueInitialLocalAdmin(ctx, admin.Issuer, admin.AccountID, admin.Epoch, "synthetic-rotated-password")
		reissued <- e
	}()
	go func() {
		<-start
		completed <- s.CompleteInitialLocalAdmin(ctx, admin.Issuer, admin.Username, "admin_final", localTestPassword, localNewPassword, localTestIP)
	}()
	close(start)
	reissueErr, completeErr := <-reissued, <-completed
	if (reissueErr == nil) == (completeErr == nil) {
		t.Fatal("expected exactly one credential change to commit")
	}
	if (reissueErr != nil && !errors.Is(reissueErr, ErrUnauthorized)) ||
		(completeErr != nil && !errors.Is(completeErr, ErrUnauthorized)) {
		t.Fatal("unexpected concurrent change error")
	}
	current, err := s.LocalAccountByID(ctx, admin.AccountID)
	if err != nil || current.Epoch != admin.Epoch+1 || current.InitialPassword != (reissueErr == nil) {
		t.Fatal("inconsistent first-login state after concurrent change", err)
	}
}
