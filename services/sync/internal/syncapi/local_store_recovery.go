// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"database/sql"
	"encoding/base64"
	"errors"

	"github.com/jackc/pgx/v5/pgconn"
)

const (
	localResetToken = "reset"
	localEmailToken = "verify-email"
)

func localOneTimeTokenHash(token string) ([]byte, error) {
	if len(token) != 43 {
		return nil, ErrUnauthorized
	}
	decoded, err := base64.RawURLEncoding.Strict().DecodeString(token)
	if err != nil || len(decoded) != 32 {
		return nil, ErrUnauthorized
	}
	defer clear(decoded)
	return consoleHash(token), nil
}

func issueLocalTokenTx(ctx context.Context, tx *sql.Tx, account LocalAccount, purpose string) (string, error) {
	token, err := randomConsoleSecret()
	if err != nil {
		return "", err
	}
	// One unconsumed token per account and purpose. An explicit reissue
	// replaces the prior token. Only its irreversible digest is retained.
	_, err = tx.ExecContext(ctx, `INSERT INTO zapime_local_tokens(token_hash,account_id,purpose,credential_epoch,expires_at)
	VALUES($1,$2,$3,$4,clock_timestamp()+interval '30 minutes')
	ON CONFLICT(account_id,purpose) DO UPDATE SET token_hash=excluded.token_hash,
	credential_epoch=excluded.credential_epoch,expires_at=excluded.expires_at`,
		consoleHash(token), account.AccountID, purpose, account.Epoch)
	if err != nil {
		return "", err
	}
	return token, nil
}

func localTokenAccount(ctx context.Context, q localQueryRow, hash []byte, purpose string) (LocalAccount, error) {
	var a LocalAccount
	err := q.QueryRowContext(ctx, `SELECT `+localAccountFields+`
	FROM zapime_local_tokens t JOIN zapime_local_accounts l ON l.account_id=t.account_id
	WHERE t.token_hash=$1 AND t.purpose=$2 AND t.credential_epoch=l.credential_epoch AND t.expires_at>clock_timestamp()`,
		hash, purpose).Scan(localAccountScan(&a)...)
	a.Subject = a.AccountID
	if errors.Is(err, sql.ErrNoRows) {
		return LocalAccount{}, ErrUnauthorized
	}
	return a, err
}

func lockLocalToken(ctx context.Context, tx *sql.Tx, a LocalAccount, hash []byte, purpose string) (LocalAccount, error) {
	var locked string
	// Lock the account before checking the token so token replacement,
	// revocation and resetting the password share one serialization point.
	if err := tx.QueryRowContext(ctx, `SELECT id::text FROM zapime_accounts WHERE id=$1 FOR UPDATE`, a.AccountID).Scan(&locked); err != nil {
		if errors.Is(err, sql.ErrNoRows) {
			return LocalAccount{}, ErrUnauthorized
		}
		return LocalAccount{}, err
	}
	current, err := localTokenAccount(ctx, tx, hash, purpose)
	if err != nil {
		return LocalAccount{}, err
	}
	if current.AccountID != a.AccountID || current.Epoch != a.Epoch {
		return LocalAccount{}, ErrUnauthorized
	}
	return current, nil
}

// LocalAdminCreate reserves a normal account with no credential. The user
// must consume the private single-use setup token to establish a password.
func (s *Store) LocalAdminCreate(ctx context.Context, actor ConsoleActor, issuer, username, email string) (LocalAccount, string, error) {
	username, err := normalizeLocalUsername(username)
	if err != nil {
		return LocalAccount{}, "", err
	}
	email, err = normalizeLocalEmail(email)
	if err != nil {
		return LocalAccount{}, "", err
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return LocalAccount{}, "", err
	}
	defer tx.Rollback()
	if err = lockLocalAdmin(ctx, tx, actor, actor.AccountID); err != nil {
		return LocalAccount{}, "", err
	}
	a, err := insertLocalAccount(ctx, tx, issuer, username, email, nil, false)
	if err != nil {
		return LocalAccount{}, "", err
	}
	token, err := issueLocalTokenTx(ctx, tx, a, localResetToken)
	if err != nil {
		return LocalAccount{}, "", err
	}
	if err = consoleAuditTx(ctx, tx, actor, a.AccountID, "account.create"); err != nil {
		return LocalAccount{}, "", err
	}
	if err = tx.Commit(); err != nil {
		return LocalAccount{}, "", err
	}
	return a, token, nil
}

// LocalAdminReset creates a one-time setup link. The live password and
// existing devices stay usable until the user actually changes the password.
func (s *Store) LocalAdminReset(ctx context.Context, actor ConsoleActor, target string) (string, error) {
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return "", err
	}
	defer tx.Rollback()
	if err = lockLocalAdmin(ctx, tx, actor, target); err != nil {
		return "", err
	}
	a, err := readLocalAccount(ctx, tx, target)
	if err != nil {
		return "", err
	}
	if a.InitialPassword {
		return "", ErrForbidden
	}
	token, err := issueLocalTokenTx(ctx, tx, a, localResetToken)
	if err != nil {
		return "", err
	}
	if err = consoleAuditTx(ctx, tx, actor, target, "account.password-reset-issue"); err != nil {
		return "", err
	}
	if err = tx.Commit(); err != nil {
		return "", err
	}
	return token, nil
}

func (s *Store) ConsumeLocalPasswordReset(ctx context.Context, token, newPassword string) error {
	if !validLocalPassword(newPassword) {
		return ErrInvalid
	}
	digest, err := localOneTimeTokenHash(token)
	if err != nil {
		return err
	}
	a, err := localTokenAccount(ctx, s.DB, digest, localResetToken)
	if err != nil {
		return err
	}
	hash, err := localPasswordHash(ctx, newPassword)
	if err != nil {
		return err
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	a, err = lockLocalToken(ctx, tx, a, digest, localResetToken)
	if err != nil {
		return err
	}
	if a.InitialPassword {
		return ErrForbidden
	}
	if err = changeLocalPasswordTx(ctx, tx, a, hash, "account.password-reset"); err != nil {
		return err
	}
	return tx.Commit()
}

// IssueLocalEmailVerification may only be called for the authenticated
// account. The caller delivers the token to the returned address privately.
func (s *Store) IssueLocalEmailVerification(ctx context.Context, accountID string) (string, string, error) {
	if !validID(accountID) {
		return "", "", ErrInvalid
	}
	if err := s.chargeLocalLimit(ctx, "verify-email:account", accountID, 3); err != nil {
		return "", "", err
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return "", "", err
	}
	defer tx.Rollback()
	if err = lockLocalActiveAccount(ctx, tx, accountID); err != nil {
		return "", "", err
	}
	a, err := readLocalAccount(ctx, tx, accountID)
	if err != nil {
		return "", "", err
	}
	if a.Email == "" || a.EmailVerified {
		return "", "", ErrInvalid
	}
	token, err := issueLocalTokenTx(ctx, tx, a, localEmailToken)
	if err != nil {
		return "", "", err
	}
	if err = tx.Commit(); err != nil {
		return "", "", err
	}
	return a.Email, token, nil
}

func (s *Store) ConsumeLocalEmailVerification(ctx context.Context, token string) error {
	digest, err := localOneTimeTokenHash(token)
	if err != nil {
		return err
	}
	a, err := localTokenAccount(ctx, s.DB, digest, localEmailToken)
	if err != nil {
		return err
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	if err = lockLocalActiveAccount(ctx, tx, a.AccountID); err != nil {
		return err
	}
	a, err = lockLocalToken(ctx, tx, a, digest, localEmailToken)
	if err != nil {
		return err
	}
	if a.Email == "" || a.EmailVerified {
		return ErrUnauthorized
	}
	if _, err = tx.ExecContext(ctx, `UPDATE zapime_local_accounts SET email_verified=true WHERE account_id=$1`, a.AccountID); err != nil {
		var pg *pgconn.PgError
		if errors.As(err, &pg) && pg.Code == "23505" && pg.ConstraintName == "zapime_local_email_verified" {
			return ErrLocalEmailTaken
		}
		return err
	}
	if _, err = tx.ExecContext(ctx, `DELETE FROM zapime_local_tokens WHERE token_hash=$1`, digest); err != nil {
		return err
	}
	if err = auditLocalAccount(ctx, tx, a, "account.email-verify"); err != nil {
		return err
	}
	return tx.Commit()
}

// IssueLocalForgot does not expose whether the account or email exists.
// The HTTP entry must give the same response for empty delivery and success.
func (s *Store) IssueLocalForgot(ctx context.Context, issuer, login, source string) (string, string, error) {
	if err := s.LimitLocalOperation(ctx, "forgot", source); err != nil {
		return "", "", err
	}
	name, byEmail, err := normalizeLocalLogin(login)
	if err != nil {
		return "", "", nil
	}
	a, _, err := s.lookupLocalLogin(ctx, issuer, name, byEmail)
	if errors.Is(err, ErrUnauthorized) || (err == nil && !a.EmailVerified) {
		return "", "", nil
	}
	if err != nil {
		return "", "", err
	}
	if err = s.chargeLocalLimit(ctx, "forgot:account", a.AccountID, 3); errors.Is(err, ErrLimit) {
		return "", "", nil
	} else if err != nil {
		return "", "", err
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return "", "", err
	}
	defer tx.Rollback()
	if err = lockLocalActiveAccount(ctx, tx, a.AccountID); errors.Is(err, ErrUnauthorized) {
		return "", "", nil
	} else if err != nil {
		return "", "", err
	}
	a, err = readLocalAccount(ctx, tx, a.AccountID)
	if err != nil {
		return "", "", err
	}
	if !a.EmailVerified {
		return "", "", nil
	}
	token, err := issueLocalTokenTx(ctx, tx, a, localResetToken)
	if err != nil {
		return "", "", err
	}
	if err = tx.Commit(); err != nil {
		return "", "", err
	}
	return a.Email, token, nil
}
