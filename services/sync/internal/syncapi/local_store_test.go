// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"errors"
	"strings"
	"testing"
	"time"
)

const (
	localTestIssuer   = "https://sync.example.test/auth"
	localTestPassword = "synthetic password 1"
	localNewPassword  = "synthetic password 2"
	localTestIP       = "127.0.0.1"
)

func TestLocalPasswordArgon2id(t *testing.T) {
	ctx := context.Background()
	first, err := localPasswordHash(ctx, localTestPassword)
	if err != nil {
		t.Fatal(err)
	}
	second, err := localPasswordHash(ctx, localTestPassword)
	if err != nil || first == second || !strings.HasPrefix(first, localPasswordPrefix) || strings.Contains(first, localTestPassword) {
		t.Fatal("password derivation format or independent salt failed", err)
	}
	for _, tt := range []struct {
		password, encoded string
		want              bool
	}{
		{localTestPassword, first, true},
		{localNewPassword, first, false},
		{localTestPassword, "", false},
		{localTestPassword, strings.Replace(first, "m=65536", "m=9999999", 1), false},
	} {
		ok, err := verifyLocalPassword(ctx, tt.password, tt.encoded)
		if err != nil || ok != tt.want {
			t.Fatal("incorrect verifier result", err)
		}
	}
	for _, value := range []string{"too-short", strings.Repeat("哈", 129), "synthetic\x00password"} {
		if validLocalPassword(value) {
			t.Fatal("out of range password accepted")
		}
	}
	if !validLocalPassword("合成密码示例包含十二个字符") || !validLocalPassword("  synthetic pass  ") {
		t.Fatal("supported password rejected")
	}
	if username, err := normalizeLocalUsername("LiN.Z_H-ou"); err != nil || username != "lin.z_h-ou" {
		t.Fatal("incorrect username normalization", err)
	}
	for _, username := range []string{"ab", "名字abc", "-abc", " user", "a@b.com"} {
		if _, err := normalizeLocalUsername(username); !errors.Is(err, ErrInvalid) {
			t.Fatal("invalid username accepted")
		}
	}
	for _, email := range []string{"name <a@b.com>", "a@b.com\r\n", "a@b.com, c@d.com"} {
		if _, err := normalizeLocalEmail(email); !errors.Is(err, ErrInvalid) {
			t.Fatal("invalid email accepted")
		}
	}
	if normalizeLocalSource("127.0.0.1:1234") != "127.0.0.1" || normalizeLocalSource("[2001:db8::1]:1234") != normalizeLocalSource("2001:db8::2") {
		t.Fatal("IP or subnet rate limit normalization failed")
	}
}

func testLocalConsoleActor(t *testing.T, s *Store, a LocalAccount) (ConsoleActor, string) {
	t.Helper()
	ctx := context.Background()
	deviceID, err := UUID()
	if err != nil {
		t.Fatal(err)
	}
	token, tokenDigest, err := newToken()
	if err != nil {
		t.Fatal(err)
	}
	session, err := randomConsoleSecret()
	if err != nil {
		t.Fatal(err)
	}
	expires := time.Now().Add(30 * time.Minute)
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback()
	if _, err = tx.ExecContext(ctx, `INSERT INTO zapime_devices(id,account_id,name,role,token_hash,expires_at) VALUES($1,$2,'Synthetic local test','member',$3,$4)`,
		deviceID, a.AccountID, tokenDigest, expires); err != nil {
		t.Fatal(err)
	}
	if _, err = tx.ExecContext(ctx, `INSERT INTO zapime_console_sessions(session_hash,csrf_hash,account_id,device_id,device_token_hash,issuer,subject,expires_at)
		VALUES($1,$2,$3,$4,$5,$6,$7,$8)`, consoleHash(session), consoleHash(consoleCSRF(session)), a.AccountID, deviceID, tokenDigest, a.Issuer, a.Subject, expires); err != nil {
		t.Fatal(err)
	}
	if err = tx.Commit(); err != nil {
		t.Fatal(err)
	}
	actor := ConsoleActor{AccountID: a.AccountID, Issuer: a.Issuer, Subject: a.Subject, Admin: a.Admin, sessionHash: consoleHash(session),
		Device: Identity{AccountID: a.AccountID, DeviceID: deviceID, Role: "member", ExpiresAt: expires, tokenHash: tokenDigest}}
	return actor, token
}

func TestPostgresLocalAccountLifecycle(t *testing.T) {
	s := migrationDatabase(t)
	ctx := context.Background()
	old, _ := provision(t, s)
	if err := s.BindOIDCSubject(ctx, old.AccountID, "https://external.example.test", "linzhou"); err != nil {
		t.Fatal(err)
	}
	if oidc, err := s.LocalOIDCEnabled(ctx); err != nil || !oidc {
		t.Fatal("old external issuer should remain enabled before local setup", err)
	}
	if _, err := s.RegisterLocalAccount(ctx, localTestIssuer, "linzhou", "", localTestPassword); !errors.Is(err, ErrForbidden) {
		t.Fatal("public registration initially open", err)
	}
	admin, err := s.BootstrapLocalAdmin(ctx, localTestIssuer, "admin", localTestPassword, true, false)
	if err != nil || !admin.Admin || admin.AccountID == old.AccountID {
		t.Fatal("incorrect first administrator", err)
	}
	bootstrapID, err := s.LocalAdminStatus(ctx)
	if err != nil || bootstrapID != admin.AccountID {
		t.Fatal("bootstrap state", err)
	}
	replay, err := s.BootstrapLocalAdmin(ctx, localTestIssuer, "ADMIN", localNewPassword, false, true)
	if err != nil || replay != admin {
		t.Fatal("setup retry changed administrator", err)
	}
	if open, err := s.LocalRegistrationEnabled(ctx); err != nil || !open {
		t.Fatal("setup retry changed registration policy", err)
	}
	if oidc, err := s.LocalOIDCEnabled(ctx); err != nil || oidc {
		t.Fatal("setup retry changed OIDC policy", err)
	}
	if _, err = s.BootstrapLocalAdmin(ctx, localTestIssuer, "other-admin", localNewPassword, false, true); !errors.Is(err, ErrForbidden) {
		t.Fatal("second bootstrap accepted", err)
	}
	if _, err = s.AuthenticateLocal(ctx, localTestIssuer, "ADMIN", localTestPassword, localTestIP); err != nil {
		t.Fatal("original bootstrap password no longer authenticates", err)
	}
	if _, err = s.AuthenticateLocal(ctx, localTestIssuer, "admin", localNewPassword, localTestIP); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("setup retry replaced password", err)
	}
	actor, _ := testLocalConsoleActor(t, s, admin)
	a, err := s.RegisterLocalAccount(ctx, localTestIssuer, "Linzhou", "sample@example.test", localTestPassword)
	if err != nil || a.Admin || a.AccountID == old.AccountID || a.Username != "linzhou" || a.EmailVerified {
		t.Fatal("public registration failed or matched a legacy identity", err)
	}
	if _, err = s.RegisterLocalAccount(ctx, localTestIssuer, "LINZHOU", "", localTestPassword); !errors.Is(err, ErrLocalUsernameTaken) {
		t.Fatal("duplicate case insensitive username accepted", err)
	}
	var count int
	if err = s.DB.QueryRowContext(ctx, `SELECT count(*) FROM zapime_accounts`).Scan(&count); err != nil || count != 3 {
		t.Fatal("failed registration left an orphan account", err)
	}
	if _, err = s.AuthenticateLocal(ctx, localTestIssuer, a.Email, localTestPassword, localTestIP); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("unverified email accepted", err)
	}
	if email, token, err := s.IssueLocalForgot(ctx, localTestIssuer, a.Username, localTestIP); err != nil || email != "" || token != "" {
		t.Fatal("unverified email recovery issued", err)
	}
	if err := s.SetLocalRegistration(ctx, actor, false, true); err != nil {
		t.Fatal(err)
	}
	if _, err := s.RegisterLocalAccount(ctx, localTestIssuer, "second", "", localTestPassword); !errors.Is(err, ErrForbidden) {
		t.Fatal("closed registration accepted", err)
	}
	userActor, _ := testLocalConsoleActor(t, s, a)
	userActor.Admin = true
	if err = s.SetLocalRegistration(ctx, userActor, true, false); !errors.Is(err, ErrForbidden) {
		t.Fatal("non-admin changed registration policy", err)
	}
	if _, err = s.LocalAdminReset(ctx, userActor, admin.AccountID); !errors.Is(err, ErrForbidden) {
		t.Fatal("non-admin issued administrator reset", err)
	}
	if err := s.SetLocalRegistration(ctx, actor, true, false); err != nil {
		t.Fatal(err)
	}
	b, err := s.RegisterLocalAccount(ctx, localTestIssuer, "second", a.Email, localTestPassword)
	if err != nil || b.AccountID == a.AccountID || b.EmailVerified {
		t.Fatal("unverified address incorrectly reserved", err)
	}
	email, token, err := s.IssueLocalEmailVerification(ctx, a.AccountID)
	if err != nil || email != a.Email {
		t.Fatal("verification issue failed", err)
	}
	if err = s.ConsumeLocalEmailVerification(ctx, token); err != nil {
		t.Fatal("verification consumption failed", err)
	}
	if err = s.ConsumeLocalEmailVerification(ctx, token); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("verification replay accepted", err)
	}
	if _, err = s.AuthenticateLocal(ctx, localTestIssuer, "SAMPLE@example.test", localTestPassword, localTestIP); err != nil {
		t.Fatal("verified mail login rejected", err)
	}
	_, token, err = s.IssueLocalEmailVerification(ctx, b.AccountID)
	if err != nil {
		t.Fatal(err)
	}
	if err = s.ConsumeLocalEmailVerification(ctx, token); !errors.Is(err, ErrLocalEmailTaken) {
		t.Fatal("duplicate email verification accepted", err)
	}
	if _, token, err = s.IssueLocalForgot(ctx, localTestIssuer, a.Username, localTestIP); err != nil || token == "" {
		t.Fatal("verified email recovery unavailable", err)
	}
	// A replacement admin-issued token invalidates the earlier mailed link.
	reset, err := s.LocalAdminReset(ctx, actor, a.AccountID)
	if err != nil {
		t.Fatal(err)
	}
	if err = s.ConsumeLocalPasswordReset(ctx, token, localNewPassword); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("replaced password reset accepted", err)
	}
	oldConsole, oldDevice := testLocalConsoleActor(t, s, a)
	if err = s.ConsumeLocalPasswordReset(ctx, reset, localNewPassword); err != nil {
		t.Fatal("password reset failed", err)
	}
	if _, err = s.Authenticate(ctx, oldDevice); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("pre-reset device still valid", err)
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		t.Fatal(err)
	}
	if err := requireConsoleActor(ctx, tx, oldConsole); !errors.Is(err, ErrUnauthorized) {
		t.Error("pre-reset console still valid", err)
	}
	tx.Rollback()
	if err = s.CheckLocalEpoch(ctx, a.Issuer, a.Subject, a.Epoch); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("pre-reset authorization proof still valid", err)
	}
	if _, err = s.AuthenticateLocal(ctx, localTestIssuer, a.Username, localTestPassword, localTestIP); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("pre-reset password still valid", err)
	}
	if got, err := s.AuthenticateLocal(ctx, localTestIssuer, a.Username, localNewPassword, localTestIP); err != nil || got.AccountID != a.AccountID || got.Epoch != a.Epoch+1 {
		t.Fatal("reset changed account identity or failed to advance epoch", err)
	}
	if err = s.ConsumeLocalPasswordReset(ctx, reset, localTestPassword); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("reset replay accepted", err)
	}
	created, setup, err := s.LocalAdminCreate(ctx, actor, localTestIssuer, "created-user", "")
	if err != nil || setup == "" || created.Admin {
		t.Fatal("administrator account creation failed", err)
	}
	if _, err = s.AuthenticateLocal(ctx, localTestIssuer, created.Username, localTestPassword, localTestIP); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("pending setup account authenticated", err)
	}
	if err = s.ConsumeLocalPasswordReset(ctx, setup, localTestPassword); err != nil {
		t.Fatal("first password setting failed", err)
	}
	if err = s.ChangeLocalPassword(ctx, created.AccountID, localNewPassword, localTestPassword, localTestIP); !errors.Is(err, ErrUnauthorized) {
		t.Fatal("password change without current password accepted", err)
	}
	if err = s.ChangeLocalPassword(ctx, created.AccountID, localTestPassword, localNewPassword, localTestIP); err != nil {
		t.Fatal("password change failed", err)
	}
	if got, err := s.AuthenticateLocal(ctx, localTestIssuer, created.Username, localNewPassword, localTestIP); err != nil || got.AccountID != created.AccountID || got.Epoch != created.Epoch+2 {
		t.Fatal("changed password has wrong identity", err)
	}
}

func TestPostgresLocalLimitAndResetSingleUse(t *testing.T) {
	s := migrationDatabase(t)
	ctx := context.Background()
	if err := s.chargeLocalLimit(ctx, "synthetic-test", "test", 1); err != nil {
		t.Fatal(err)
	}
	if err := s.chargeLocalLimit(ctx, "synthetic-test", "test", 1); !errors.Is(err, ErrLimit) {
		t.Fatal("budget exceeded", err)
	}
	if _, err := s.DB.ExecContext(ctx, `UPDATE zapime_local_limits SET window_start=clock_timestamp()-interval '11 minutes'`); err != nil {
		t.Fatal(err)
	}
	if err := s.chargeLocalLimit(ctx, "synthetic-test", "test", 1); err != nil {
		t.Fatal("expired rate limit persisted", err)
	}
	admin, err := s.BootstrapLocalAdmin(ctx, localTestIssuer, "admin", localTestPassword, true, false)
	if err != nil {
		t.Fatal(err)
	}
	// Legitimate repeated sensitive operations use a fresh password check.
	// Successful verification must not exhaust the failed-password budget.
	for range 13 {
		if _, err := s.AuthenticateLocal(ctx, localTestIssuer, admin.Username, localTestPassword, localTestIP); err != nil {
			t.Fatal("success exhausted the failed-password budget", err)
		}
	}
	for range 12 {
		if _, err := s.AuthenticateLocal(ctx, localTestIssuer, admin.Username, localNewPassword, localTestIP); !errors.Is(err, ErrUnauthorized) {
			t.Fatal("incorrect password result", err)
		}
	}
	if _, err := s.AuthenticateLocal(ctx, localTestIssuer, admin.Username, localTestPassword, localTestIP); !errors.Is(err, ErrLimit) {
		t.Fatal("failed password budget was bypassed", err)
	}
	if _, err := s.DB.ExecContext(ctx, `UPDATE zapime_local_limits SET window_start=clock_timestamp()-interval '11 minutes'`); err != nil {
		t.Fatal(err)
	}
	if _, err := s.AuthenticateLocal(ctx, localTestIssuer, admin.Username, localTestPassword, localTestIP); err != nil {
		t.Fatal("failed password budget did not expire", err)
	}
	actor, _ := testLocalConsoleActor(t, s, admin)
	a, token, err := s.LocalAdminCreate(ctx, actor, localTestIssuer, "single-use", "")
	if err != nil {
		t.Fatal(err)
	}
	results := make(chan error, 2)
	for range 2 {
		go func() { results <- s.ConsumeLocalPasswordReset(ctx, token, localNewPassword) }()
	}
	success, rejected := 0, 0
	for range 2 {
		err := <-results
		switch {
		case err == nil:
			success++
		case errors.Is(err, ErrUnauthorized):
			rejected++
		default:
			t.Fatal(err)
		}
	}
	if success != 1 || rejected != 1 {
		t.Fatal("concurrent reset did not consume the token exactly once", success, rejected)
	}
	if got, err := s.LocalAccountByID(ctx, a.AccountID); err != nil || got.Epoch != a.Epoch+1 {
		t.Fatal("concurrent reset advanced epoch more than once", err)
	}
}
