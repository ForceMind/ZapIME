// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"database/sql"
	"errors"
	"net/mail"
	"strings"
	"unicode/utf8"

	"github.com/ForceMind/ZapIME/services/sync/internal/oidcauth"
	"github.com/jackc/pgx/v5/pgconn"
)

var (
	ErrLocalUsernameTaken = errors.New("username_taken")
	ErrLocalEmailTaken    = errors.New("email_already_verified")
)

type LocalAccount struct {
	AccountID       string
	Username        string
	Issuer          string
	Subject         string
	Email           string
	EmailVerified   bool
	Admin           bool
	Epoch           int64
	InitialPassword bool
}

// Local identity bindings refer to the existing account UUID. Unverified
// addresses neither establish identity nor reserve an email from its owner.
func migrateLocalAccounts(ctx context.Context, tx *sql.Tx) error {
	_, err := tx.ExecContext(ctx, `CREATE TABLE IF NOT EXISTS zapime_local_accounts(
		account_id uuid PRIMARY KEY REFERENCES zapime_accounts(id),
		issuer text NOT NULL CHECK(octet_length(issuer) BETWEEN 1 AND 1024),
		username text NOT NULL UNIQUE CHECK(username ~ '^[a-z0-9][a-z0-9._-]{2,63}$'),
		email text NOT NULL DEFAULT '' CHECK(octet_length(email)<=254),
		email_verified boolean NOT NULL DEFAULT false CHECK(NOT email_verified OR email<>''),
		is_admin boolean NOT NULL DEFAULT false,
		password_hash text CHECK(octet_length(password_hash)<=256),
		credential_epoch bigint NOT NULL DEFAULT 1 CHECK(credential_epoch>0));
	ALTER TABLE zapime_local_accounts ADD COLUMN IF NOT EXISTS initial_password boolean NOT NULL DEFAULT false;
	CREATE UNIQUE INDEX IF NOT EXISTS zapime_local_email_verified ON zapime_local_accounts(email) WHERE email_verified;
	CREATE TABLE IF NOT EXISTS zapime_local_settings(
		id integer PRIMARY KEY CHECK(id=1),
		registration_enabled boolean NOT NULL DEFAULT false,
		oidc_enabled boolean NOT NULL DEFAULT true,
		bootstrap_account uuid REFERENCES zapime_local_accounts(account_id));
	INSERT INTO zapime_local_settings(id) VALUES(1) ON CONFLICT DO NOTHING;
	CREATE TABLE IF NOT EXISTS zapime_local_tokens(
		token_hash bytea PRIMARY KEY CHECK(octet_length(token_hash)=32),
		account_id uuid NOT NULL REFERENCES zapime_local_accounts(account_id),
		purpose text NOT NULL CHECK(purpose IN ('reset','verify-email')),
		credential_epoch bigint NOT NULL CHECK(credential_epoch>0),
		expires_at timestamptz NOT NULL,
		UNIQUE(account_id,purpose));
	CREATE TABLE IF NOT EXISTS zapime_local_limits(
		bucket_hash bytea PRIMARY KEY CHECK(octet_length(bucket_hash)=32),
		window_start timestamptz NOT NULL,attempts integer NOT NULL CHECK(attempts>0));
	CREATE INDEX IF NOT EXISTS zapime_local_limits_expiry ON zapime_local_limits(window_start)`)
	return err
}

func normalizeLocalUsername(value string) (string, error) {
	if len(value) < 3 || len(value) > 64 {
		return "", ErrInvalid
	}
	for i, b := range []byte(value) {
		if (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') {
			continue
		}
		if i == 0 || !strings.ContainsRune("._-", rune(b)) {
			return "", ErrInvalid
		}
	}
	return strings.ToLower(value), nil
}

func normalizeLocalEmail(value string) (string, error) {
	if value == "" {
		return "", nil
	}
	if len(value) > 254 {
		return "", ErrInvalid
	}
	for _, b := range []byte(value) {
		if b < 33 || b > 126 {
			return "", ErrInvalid
		}
	}
	address, err := mail.ParseAddress(value)
	if err != nil || address.Name != "" || address.Address != value || strings.Count(value, "@") != 1 {
		return "", ErrInvalid
	}
	return strings.ToLower(value), nil
}

func validLocalPassword(password string) bool {
	if len(password) > 512 || !utf8.ValidString(password) || strings.ContainsRune(password, 0) {
		return false
	}
	n := utf8.RuneCountInString(password)
	return n >= 12 && n <= 128
}

func normalizeLocalLogin(value string) (string, bool, error) {
	if strings.Contains(value, "@") {
		email, err := normalizeLocalEmail(value)
		return email, true, err
	}
	username, err := normalizeLocalUsername(value)
	return username, false, err
}

const localAccountFields = `l.account_id::text,l.username,l.issuer,l.email,l.email_verified,l.is_admin,l.credential_epoch,l.initial_password`

func localAccountScan(a *LocalAccount) []any {
	return []any{&a.AccountID, &a.Username, &a.Issuer, &a.Email, &a.EmailVerified, &a.Admin, &a.Epoch, &a.InitialPassword}
}

func (s *Store) LocalAccountByID(ctx context.Context, accountID string) (LocalAccount, error) {
	if !validID(accountID) {
		return LocalAccount{}, ErrInvalid
	}
	return readLocalAccount(ctx, s.DB, accountID)
}

type localQueryRow interface {
	QueryRowContext(context.Context, string, ...any) *sql.Row
}

func readLocalAccount(ctx context.Context, q localQueryRow, id string) (LocalAccount, error) {
	var a LocalAccount
	err := q.QueryRowContext(ctx, `SELECT `+localAccountFields+` FROM zapime_local_accounts l WHERE l.account_id=$1`, id).Scan(localAccountScan(&a)...)
	a.Subject = a.AccountID
	if errors.Is(err, sql.ErrNoRows) {
		return LocalAccount{}, ErrUnauthorized
	}
	return a, err
}

func (s *Store) LocalAdminStatus(ctx context.Context) (string, error) {
	var id string
	err := s.DB.QueryRowContext(ctx, `SELECT COALESCE(bootstrap_account::text,'') FROM zapime_local_settings WHERE id=1`).Scan(&id)
	return id, err
}

func (s *Store) LocalRegistrationEnabled(ctx context.Context) (bool, error) {
	var enabled bool
	err := s.DB.QueryRowContext(ctx, `SELECT registration_enabled FROM zapime_local_settings WHERE id=1`).Scan(&enabled)
	return enabled, err
}

func (s *Store) LocalOIDCEnabled(ctx context.Context) (bool, error) {
	var enabled bool
	err := s.DB.QueryRowContext(ctx, `SELECT oidc_enabled FROM zapime_local_settings WHERE id=1`).Scan(&enabled)
	return enabled, err
}

func insertLocalAccount(ctx context.Context, tx *sql.Tx, issuer, username, email string, passwordHash any, admin bool) (LocalAccount, error) {
	id, err := UUID()
	if err != nil {
		return LocalAccount{}, err
	}
	if !oidcauth.ValidSubject(issuer, id) {
		return LocalAccount{}, ErrInvalid
	}
	a := LocalAccount{AccountID: id, Subject: id, Issuer: issuer, Username: username, Email: email, Admin: admin, Epoch: 1}
	if _, err = tx.ExecContext(ctx, `INSERT INTO zapime_accounts(id) VALUES($1)`, id); err != nil {
		return LocalAccount{}, err
	}
	if _, err = tx.ExecContext(ctx, `INSERT INTO zapime_local_accounts(account_id,issuer,username,email,password_hash,is_admin) VALUES($1,$2,$3,$4,$5,$6)`, id, issuer, username, email, passwordHash, admin); err != nil {
		var pg *pgconn.PgError
		if errors.As(err, &pg) && pg.Code == "23505" && pg.ConstraintName == "zapime_local_accounts_username_key" {
			return LocalAccount{}, ErrLocalUsernameTaken
		}
		return LocalAccount{}, err
	}
	if _, err = tx.ExecContext(ctx, `INSERT INTO zapime_oidc_subjects(issuer,subject,account_id) VALUES($1,$2,$3)`, issuer, id, id); err != nil {
		return LocalAccount{}, err
	}
	return a, nil
}

// BootstrapLocalAdmin is a trusted installer operation. It may adopt a new
// internal administrator on an existing OIDC installation, but never attaches
// a password to an existing account by matching a name or email.
func (s *Store) BootstrapLocalAdmin(ctx context.Context, issuer, username, password string, registrationOpen, oidcEnabled bool) (LocalAccount, error) {
	a, _, err := s.bootstrapLocalAdmin(ctx, issuer, username, password, registrationOpen, oidcEnabled, false)
	return a, err
}

// BootstrapInitialLocalAdmin reports whether this request actually created the
// administrator so a concurrent installer cannot display unused credentials.
func (s *Store) BootstrapInitialLocalAdmin(ctx context.Context, issuer, username, password string, registrationOpen, oidcEnabled bool) (LocalAccount, bool, error) {
	return s.bootstrapLocalAdmin(ctx, issuer, username, password, registrationOpen, oidcEnabled, true)
}

func (s *Store) bootstrapLocalAdmin(ctx context.Context, issuer, username, password string, registrationOpen, oidcEnabled, initialPassword bool) (LocalAccount, bool, error) {
	username, err := normalizeLocalUsername(username)
	if err != nil || !validLocalPassword(password) {
		return LocalAccount{}, false, ErrInvalid
	}
	id, err := s.LocalAdminStatus(ctx)
	if err != nil {
		return LocalAccount{}, false, err
	}
	if id != "" {
		a, err := s.LocalAccountByID(ctx, id)
		if err != nil {
			return LocalAccount{}, false, err
		}
		if (!initialPassword && a.Username != username) || a.Issuer != issuer || !a.Admin {
			return LocalAccount{}, false, ErrForbidden
		}
		return a, false, nil
	}
	hash, err := localPasswordHash(ctx, password)
	if err != nil {
		return LocalAccount{}, false, err
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return LocalAccount{}, false, err
	}
	defer tx.Rollback()
	if err = tx.QueryRowContext(ctx, `SELECT COALESCE(bootstrap_account::text,'') FROM zapime_local_settings WHERE id=1 FOR UPDATE`).Scan(&id); err != nil {
		return LocalAccount{}, false, err
	}
	if id != "" {
		a, err := readLocalAccount(ctx, tx, id)
		if err != nil {
			return LocalAccount{}, false, err
		}
		if (!initialPassword && a.Username != username) || a.Issuer != issuer || !a.Admin {
			return LocalAccount{}, false, ErrForbidden
		}
		return a, false, tx.Commit()
	}
	a, err := insertLocalAccount(ctx, tx, issuer, username, "", hash, true)
	if err != nil {
		return LocalAccount{}, false, err
	}
	if initialPassword {
		if _, err = tx.ExecContext(ctx, `UPDATE zapime_local_accounts SET initial_password=true WHERE account_id=$1`, a.AccountID); err != nil {
			return LocalAccount{}, false, err
		}
		a.InitialPassword = true
	}
	if _, err = tx.ExecContext(ctx, `UPDATE zapime_local_settings SET bootstrap_account=$1,registration_enabled=$2,oidc_enabled=$3 WHERE id=1`, a.AccountID, registrationOpen, oidcEnabled); err != nil {
		return LocalAccount{}, false, err
	}
	if err = auditLocalAccount(ctx, tx, a, "account.bootstrap"); err != nil {
		return LocalAccount{}, false, err
	}
	return a, true, tx.Commit()
}

func (s *Store) RegisterLocalAccount(ctx context.Context, issuer, username, email, password string) (LocalAccount, error) {
	username, err := normalizeLocalUsername(username)
	if err != nil || !validLocalPassword(password) {
		return LocalAccount{}, ErrInvalid
	}
	email, err = normalizeLocalEmail(email)
	if err != nil {
		return LocalAccount{}, err
	}
	enabled, err := s.LocalRegistrationEnabled(ctx)
	if err != nil {
		return LocalAccount{}, err
	}
	if !enabled {
		return LocalAccount{}, ErrForbidden
	}
	hash, err := localPasswordHash(ctx, password)
	if err != nil {
		return LocalAccount{}, err
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return LocalAccount{}, err
	}
	defer tx.Rollback()
	if err = tx.QueryRowContext(ctx, `SELECT registration_enabled FROM zapime_local_settings WHERE id=1 FOR SHARE`).Scan(&enabled); err != nil {
		return LocalAccount{}, err
	}
	if !enabled {
		return LocalAccount{}, ErrForbidden
	}
	a, err := insertLocalAccount(ctx, tx, issuer, username, email, hash, false)
	if err != nil {
		return LocalAccount{}, err
	}
	if err = auditLocalAccount(ctx, tx, a, "account.register"); err != nil {
		return LocalAccount{}, err
	}
	return a, tx.Commit()
}

func lockLocalActiveAccount(ctx context.Context, tx *sql.Tx, id string) error {
	var locked string
	err := tx.QueryRowContext(ctx, `SELECT id::text FROM zapime_accounts WHERE id=$1 AND disabled_at IS NULL FOR UPDATE`, id).Scan(&locked)
	if errors.Is(err, sql.ErrNoRows) {
		return ErrUnauthorized
	}
	return err
}

// CheckLocalEpoch rejects a proof minted before a password change. Call its
// transaction variant under the account lock before writing a session or
// authorizing another device.
func (s *Store) CheckLocalEpoch(ctx context.Context, issuer, subject string, epoch int64) error {
	if !validID(subject) || epoch < 1 {
		return ErrUnauthorized
	}
	return queryLocalEpoch(ctx, s.DB, issuer, subject, epoch)
}

func checkLocalEpochTx(ctx context.Context, tx *sql.Tx, issuer, subject string, epoch int64) error {
	if !validID(subject) || epoch < 1 {
		return ErrUnauthorized
	}
	if err := lockLocalActiveAccount(ctx, tx, subject); err != nil {
		return err
	}
	return queryLocalEpoch(ctx, tx, issuer, subject, epoch)
}

func queryLocalEpoch(ctx context.Context, q localQueryRow, issuer, subject string, epoch int64) error {
	return queryLocalCredentialEpoch(ctx, q, issuer, subject, epoch, false)
}

func queryLocalCredentialEpoch(ctx context.Context, q localQueryRow, issuer, subject string, epoch int64, initialPassword bool) error {
	var live bool
	err := q.QueryRowContext(ctx, `SELECT EXISTS(SELECT 1 FROM zapime_local_accounts l JOIN zapime_accounts a ON a.id=l.account_id
	WHERE l.issuer=$1 AND l.account_id=$2 AND l.credential_epoch=$3 AND l.password_hash IS NOT NULL AND a.disabled_at IS NULL AND l.initial_password=$4)`, issuer, subject, epoch, initialPassword).Scan(&live)
	if err != nil {
		return err
	}
	if !live {
		return ErrUnauthorized
	}
	return nil
}

func auditLocalAccount(ctx context.Context, tx *sql.Tx, a LocalAccount, action string) error {
	return consoleAuditTx(ctx, tx, ConsoleActor{AccountID: a.AccountID, Issuer: a.Issuer, Subject: a.Subject}, a.AccountID, action)
}

func requireLocalAdmin(ctx context.Context, tx *sql.Tx, actor ConsoleActor) error {
	if !actor.Admin {
		return ErrForbidden
	}
	if err := requireConsoleActor(ctx, tx, actor); err != nil {
		return err
	}
	// External administrators have already been authenticated against the
	// operator's pinned issuer/subject policy by consoleActor.
	var admin bool
	err := tx.QueryRowContext(ctx, `SELECT is_admin AND NOT initial_password FROM zapime_local_accounts WHERE account_id=$1 AND issuer=$2`, actor.AccountID, actor.Issuer).Scan(&admin)
	if errors.Is(err, sql.ErrNoRows) {
		return nil
	}
	if err != nil {
		return err
	}
	if !admin || actor.Subject != actor.AccountID {
		return ErrForbidden
	}
	return nil
}

func lockLocalAdmin(ctx context.Context, tx *sql.Tx, actor ConsoleActor, target string) error {
	if !validID(actor.AccountID) || !validID(target) || !actor.Admin {
		return ErrForbidden
	}
	// Match consoleLock's sorted account locks to avoid deadlocks with
	// concurrent sync, directory and administrator mutations.
	first, second := actor.AccountID, target
	if first > second {
		first, second = second, first
	}
	var locked string
	if err := tx.QueryRowContext(ctx, `SELECT id::text FROM zapime_accounts WHERE id=$1 FOR UPDATE`, first).Scan(&locked); err != nil {
		if errors.Is(err, sql.ErrNoRows) {
			return ErrInvalid
		}
		return err
	}
	if second != first {
		if err := tx.QueryRowContext(ctx, `SELECT id::text FROM zapime_accounts WHERE id=$1 FOR UPDATE`, second).Scan(&locked); err != nil {
			if errors.Is(err, sql.ErrNoRows) {
				return ErrInvalid
			}
			return err
		}
	}
	return requireLocalAdmin(ctx, tx, actor)
}

func (s *Store) SetLocalRegistration(ctx context.Context, actor ConsoleActor, enabled, oidcEnabled bool) error {
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	if err = lockLocalAdmin(ctx, tx, actor, actor.AccountID); err != nil {
		return err
	}
	if _, err = tx.ExecContext(ctx, `UPDATE zapime_local_settings SET registration_enabled=$1,oidc_enabled=$2 WHERE id=1`, enabled, oidcEnabled); err != nil {
		return err
	}
	if err = consoleAuditTx(ctx, tx, actor, actor.AccountID, "account.settings"); err != nil {
		return err
	}
	return tx.Commit()
}

// InvalidateLocalCredentialsTx runs under the target account row lock. Every
// old device credential and browser session becomes unusable, and proofs
// carrying the prior epoch cannot authorize new sessions or devices.
func InvalidateLocalCredentialsTx(ctx context.Context, tx *sql.Tx, accountID string) error {
	for _, query := range []string{
		`UPDATE zapime_local_accounts SET credential_epoch=credential_epoch+1 WHERE account_id=$1`,
		`UPDATE zapime_devices SET revoked_at=COALESCE(revoked_at,clock_timestamp()) WHERE account_id=$1`,
		`DELETE FROM zapime_console_sessions WHERE account_id=$1`,
		`DELETE FROM zapime_local_tokens WHERE account_id=$1`,
	} {
		if _, err := tx.ExecContext(ctx, query, accountID); err != nil {
			return err
		}
	}
	return nil
}
