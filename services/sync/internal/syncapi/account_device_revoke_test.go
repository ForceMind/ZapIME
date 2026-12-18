// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/rsa"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"

	"github.com/ForceMind/ZapIME/services/sync/internal/oidcauth"
	"github.com/go-jose/go-jose/v4"
	"github.com/go-jose/go-jose/v4/jwt"
)

func TestPostgresAccountDeviceRevocation(t *testing.T) {
	s := migrationDatabase(t)
	ctx := context.Background()
	var newDatabase bool
	if err := s.DB.QueryRow(`SELECT device_revoke_issued_after IS NULL FROM zapime_schema`).Scan(&newDatabase); err != nil || !newDatabase {
		t.Fatal("fresh database has an upgrade-only token cutoff", err)
	}
	const subject = "synthetic-revocation-subject"
	const otherSubject = "synthetic-other-account-subject"
	key, err := rsa.GenerateKey(rand.Reader, 2048)
	if err != nil {
		t.Fatal(err)
	}
	keys, err := json.Marshal(jose.JSONWebKeySet{Keys: []jose.JSONWebKey{{Key: &key.PublicKey, KeyID: "fixture"}}})
	if err != nil {
		t.Fatal(err)
	}
	verifier, err := oidcauth.NewVerifier(oidcauth.AccessPolicy{Issuer: enrollmentIssuer, Audience: enrollmentResource,
		ClientID: enrollmentClient, Scope: enrollmentScope, MaxLifetime: time.Minute}, bytes.NewReader(keys))
	if err != nil {
		t.Fatal(err)
	}
	signer, err := jose.NewSigner(jose.SigningKey{Algorithm: jose.RS256, Key: key},
		(&jose.SignerOptions{}).WithType("at+jwt").WithHeader("kid", "fixture"))
	if err != nil {
		t.Fatal(err)
	}
	sign := func(sub, audience, jti string, authTime *jwt.NumericDate) string {
		t.Helper()
		now := time.Now()
		wire, err := jwt.Signed(signer).Claims(jwt.Claims{Issuer: enrollmentIssuer, Subject: sub, Audience: jwt.Audience{audience},
			ID: jti, IssuedAt: jwt.NewNumericDate(now), Expiry: jwt.NewNumericDate(now.Add(time.Minute))}).
			Claims(map[string]any{"client_id": enrollmentClient, "scope": enrollmentScope, "auth_time": authTime}).Serialize()
		if err != nil {
			t.Fatal("sign synthetic authentication proof")
		}
		return wire
	}
	fresh := func() string {
		return sign(subject, enrollmentResource, id(t), jwt.NewNumericDate(time.Now()))
	}
	api := NewAPIWithOIDC(s, verifier)
	api.AllowAutomaticEnrollment = true
	ownerCredential, owner := provision(t, s)
	otherCredential, otherOwner := provision(t, s)
	if err = s.BindOIDCSubject(ctx, owner.AccountID, enrollmentIssuer, subject); err != nil {
		t.Fatal(err)
	}
	if err = s.BindOIDCSubject(ctx, otherOwner.AccountID, enrollmentIssuer, otherSubject); err != nil {
		t.Fatal(err)
	}
	add := func(actor Identity) Credential {
		t.Helper()
		device, err := s.AddDevice(ctx, actor, "Synthetic member")
		if err != nil {
			t.Fatal(err)
		}
		return device
	}
	member, target, targetTwo, other := add(owner), add(owner), add(owner), add(otherOwner)
	call := func(access, deviceToken, targetID string) *httptest.ResponseRecorder {
		body, _ := json.Marshal(map[string]string{"device_id": targetID})
		r := httptest.NewRequest(http.MethodPost, "/v1/account/devices/revoke", bytes.NewReader(body))
		r.Header.Set("Content-Type", "application/json")
		r.Header.Set("Authorization", "Bearer "+access)
		if deviceToken != "" {
			r.Header.Set("X-ZapIME-Device", deviceToken)
		}
		out := httptest.NewRecorder()
		api.ServeHTTP(out, r)
		return out
	}
	check := func(access, deviceToken, targetID string, status int) {
		t.Helper()
		out := call(access, deviceToken, targetID)
		if out.Code != status {
			t.Fatal("wrong revoke status", out.Code, "wanted", status)
		}
		if status == 200 && out.Body.String() != "{\"revoked\":true}\n" {
			t.Fatal("invalid success shape")
		}
	}
	check(fresh(), "", target.DeviceID, 401)
	check(member.Token, member.Token, target.DeviceID, 401)
	check(fresh(), "Bearer "+member.Token, target.DeviceID, 401)
	check(sign(subject, enrollmentResource, id(t), nil), member.Token, target.DeviceID, 401)
	check(sign(subject, enrollmentResource, id(t), jwt.NewNumericDate(time.Now().Add(-6*time.Minute))), member.Token, target.DeviceID, 401)
	check(sign(subject, enrollmentResource, id(t), jwt.NewNumericDate(time.Now().Add(time.Minute))), member.Token, target.DeviceID, 401)
	check(sign(subject, "https://wrong.example.test", id(t), jwt.NewNumericDate(time.Now())), member.Token, target.DeviceID, 401)
	check(sign(subject, enrollmentResource, "", jwt.NewNumericDate(time.Now())), member.Token, target.DeviceID, 401)
	check(sign(otherSubject, enrollmentResource, id(t), jwt.NewNumericDate(time.Now())), member.Token, target.DeviceID, 401)
	check(fresh(), otherCredential.Token, target.DeviceID, 401)
	check(fresh(), member.Token, member.DeviceID, 403)
	check(fresh(), member.Token, owner.DeviceID, 403)
	check(fresh(), ownerCredential.Token, owner.DeviceID, 403)
	check(fresh(), member.Token, other.DeviceID, 403)
	check(fresh(), member.Token, "invalid", 400)
	if _, err = s.Authenticate(ctx, target.Token); err != nil {
		t.Fatal("rejected requests revoked target", err)
	}
	// A normal device token still cannot revoke another member by itself.
	actor, err := s.Authenticate(ctx, member.Token)
	if err != nil || s.Revoke(ctx, actor, target.DeviceID) != ErrForbidden {
		t.Fatal("ordinary member gained owner permissions", err)
	}
	login := fresh()
	if out := enrollmentCall(api, "/v1/account-login", login, nil); out.Code != 200 {
		t.Fatal("ordinary login rejected", out.Code)
	}
	check(login, member.Token, target.DeviceID, 401)
	legacy := fresh()
	legacyReq, _, _, _ := signedEnrollmentTest(t, owner.AccountID, legacy)
	if out := enrollmentCall(api, enrollmentEndpoint, legacy, legacyReq); out.Code != 200 {
		t.Fatal("legacy enrollment rejected", out.Code)
	}
	check(legacy, member.Token, target.DeviceID, 401)
	automatic := fresh()
	installation := newAutomaticInstallation(t)
	automaticReq := installation.request(t, owner.AccountID, subject, automatic, "Synthetic automatic installation")
	if out := enrollmentCall(api, automaticPath, automatic, automaticReq); out.Code != 200 {
		t.Fatal("automatic enrollment rejected", out.Code)
	}
	check(automatic, member.Token, target.DeviceID, 401)
	// The two successful changes are mutually exclusive for one JTI, including
	// simultaneous requests for different targets.
	access := fresh()
	start, results := make(chan struct{}), make(chan int, 2)
	for _, selected := range []Credential{target, targetTwo} {
		go func() {
			<-start
			results <- call(access, member.Token, selected.DeviceID).Code
		}()
	}
	close(start)
	a, b := <-results, <-results
	if !(a == 200 && b == 401 || b == 200 && a == 401) {
		t.Fatal("JTI allowed repeated concurrent actions", a, b)
	}
	if out := enrollmentCall(api, "/v1/account-login", access, nil); out.Code != 401 {
		t.Fatal("revocation token reused as login", out.Code)
	}
	req, _, _, _ := signedEnrollmentTest(t, owner.AccountID, access)
	if out := enrollmentCall(api, enrollmentEndpoint, access, req); out.Code != 401 {
		t.Fatal("revocation token reused for enrollment", out.Code)
	}
	if out := enrollmentCall(api, automaticPath, access, installation.request(t, owner.AccountID, subject, access, automaticReq.Name)); out.Code != 401 {
		t.Fatal("revocation token reused for automatic enrollment", out.Code)
	}
	var live, revoked Credential
	for _, selected := range []Credential{target, targetTwo} {
		if _, err = s.Authenticate(ctx, selected.Token); err == nil {
			live = selected
		} else if err == ErrUnauthorized {
			revoked = selected
		}
	}
	if live.DeviceID == "" || revoked.DeviceID == "" {
		t.Fatal("revocation did not affect exactly one target")
	}
	check(fresh(), revoked.Token, live.DeviceID, 401)
	check(fresh(), member.Token, revoked.DeviceID, 403)
	check(fresh(), member.Token, live.DeviceID, 200)
	if _, err = s.Authenticate(ctx, ownerCredential.Token); err != nil {
		t.Fatal("owner authorization changed", err)
	}
	if _, err = s.Authenticate(ctx, member.Token); err != nil {
		t.Fatal("current member authorization changed", err)
	}
	if _, err = s.Authenticate(ctx, other.Token); err != nil {
		t.Fatal("other account authorization changed", err)
	}
	page, err := s.Pull(ctx, owner, 0, 1)
	if err != nil || page.Head != 0 {
		t.Fatal("device management altered data revision", err)
	}
	// Recreate the schema6 login ledger shape in this isolated database. A
	// still-valid access token used for login before the upgrade is rejected
	// even though the previous schema never recorded its JTI.
	beforeUpgrade := fresh()
	if out := enrollmentCall(api, "/v1/account-login", beforeUpgrade, nil); out.Code != 200 {
		t.Fatal("ordinary pre-upgrade login rejected", out.Code)
	}
	if _, err = s.DB.Exec(`DROP TABLE zapime_oidc_token_uses; ALTER TABLE zapime_schema DROP COLUMN device_revoke_issued_after;
        UPDATE zapime_schema SET version=6`); err != nil {
		t.Fatal("prepare previous login schema", err)
	}
	if err = s.Migrate(ctx); err != nil {
		t.Fatal("upgrade existing schema6", err)
	}
	var cutoff time.Time
	if err = s.DB.QueryRow(`SELECT device_revoke_issued_after FROM zapime_schema`).Scan(&cutoff); err != nil {
		t.Fatal("upgrade cutoff missing", err)
	}
	upgradeTarget := add(owner)
	check(beforeUpgrade, member.Token, upgradeTarget.DeviceID, 401)
	if err = s.Migrate(ctx); err != nil {
		t.Fatal("repeat upgrade", err)
	}
	var stableCutoff time.Time
	if err = s.DB.QueryRow(`SELECT device_revoke_issued_after FROM zapime_schema`).Scan(&stableCutoff); err != nil || !cutoff.Equal(stableCutoff) {
		t.Fatal("repeated migration changed authentication cutoff", err)
	}
	// JWT NumericDate has whole-second precision. Wait for the next issuance
	// second if the upgrade and this synthetic request share a timestamp.
	time.Sleep(time.Until(cutoff.Add(time.Second)))
	check(fresh(), member.Token, upgradeTarget.DeviceID, 200)
}
