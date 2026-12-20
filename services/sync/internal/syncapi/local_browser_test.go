// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"os/exec"
	"testing"
	"time"
)

// Browser runs only on an isolated CI host. The ephemeral leaf pin belongs
// to this fixture alone and never enters a deployed trust store.
func TestBuiltinBrowser(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("ZAPIME_BROWSER_TEST") != "1" {
		t.Skip("isolated browser job only")
	}
	s := migrationDatabase(t)
	api := NewAPI(s)
	srv := httptest.NewTLSServer(api)
	defer srv.Close()
	api.Console = &Console{Origin: srv.URL}
	api.ConsoleVault = consoleTestVault(t)
	if err := api.EnableLocalAccounts(); err != nil {
		t.Fatal(err)
	}
	pw, _ := randomConsoleSecret()
	if _, created, err := s.BootstrapInitialLocalAdmin(context.Background(), api.local.issuer, "fixtureadmin", pw, true, false); err != nil || !created {
		t.Fatal(err)
	}
	pin := sha256.Sum256(srv.Certificate().RawSubjectPublicKeyInfo)
	code := make(chan string, 1)
	state, _ := randomConsoleSecret()
	verifier, _ := randomConsoleSecret()
	receiver := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/callback" || r.URL.Query().Get("state") != state || !nativeID.MatchString(r.URL.Query().Get("code")) {
			http.NotFound(w, r)
			return
		}
		select {
		case code <- r.URL.Query().Get("code"):
		default:
			t.Error("duplicate callback")
		}
		w.Write([]byte("Verified"))
	}))
	defer receiver.Close()
	callback := receiver.URL + "/callback"
	q := url.Values{"response_type": {"code"}, "client_id": {nativeClient}, "redirect_uri": {callback}, "scope": {"openid zapime.device_enrollment"}, "resource": {srv.URL}, "state": {state}, "code_challenge_method": {"S256"}, "code_challenge": {base64.RawURLEncoding.EncodeToString(consoleHash(verifier))}}
	newAdminPassword, _ := randomConsoleSecret()
	laterAdminPassword, _ := randomConsoleSecret()
	input, _ := json.Marshal(map[string]string{"origin": srv.URL, "start": srv.URL + "/console/auth/authorize?" + q.Encode(), "pin": base64.StdEncoding.EncodeToString(pin[:]), "pw": pw, "newAdminPassword": newAdminPassword, "laterAdminPassword": laterAdminPassword})
	ctx, cancel := context.WithTimeout(context.Background(), 100*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, "node", "consoleweb/browser.cjs")
	cmd.Stdin = bytes.NewReader(input)
	cmd.Stdout = os.Stdout
	if err := cmd.Run(); err != nil {
		t.Fatal(err)
	}
	select {
	case id := <-code:
		form := url.Values{"client_id": {nativeClient}, "grant_type": {"authorization_code"}, "redirect_uri": {callback}, "resource": {srv.URL}, "code_verifier": {verifier}, "code": {id}}
		res, e := srv.Client().PostForm(srv.URL+"/console/auth/token", form)
		if e != nil {
			t.Fatal(e)
		}
		defer res.Body.Close()
		var reply map[string]any
		if res.StatusCode != 200 || json.NewDecoder(res.Body).Decode(&reply) != nil {
			t.Fatal("exchange")
		}
		token, _ := reply["access_token"].(string)
		if enrollmentCall(api, "/v1/account-login", token, nil).Code != 200 {
			t.Fatal("identity")
		}
	default:
		t.Fatal("no loopback callback")
	}
}
