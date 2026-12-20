// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"database/sql"
	"errors"

	"github.com/jackc/pgx/v5/pgconn"
)

// ReissueInitialLocalAdmin is available to the trusted local installer only.
// Both the pending state and the credential epoch must match the snapshot
// confirmed by the operator. A concurrent reissue or first change wins once.
func (s *Store) ReissueInitialLocalAdmin(ctx context.Context, issuer, accountID string, epoch int64, password string) (LocalAccount, error) {
	if !validID(accountID) || epoch < 1 || !validLocalPassword(password) {
		return LocalAccount{}, ErrInvalid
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
	a, err := lockInitialAdmin(ctx, tx, issuer, accountID, epoch)
	if err != nil {
		return LocalAccount{}, err
	}
	if err = changeLocalPasswordTx(ctx, tx, a, hash, "account.initial-password-reissue"); err != nil {
		return LocalAccount{}, err
	}
	a.Epoch++
	return a, tx.Commit()
}

func lockInitialAdmin(ctx context.Context, tx *sql.Tx, issuer, accountID string, epoch int64) (LocalAccount, error) {
	if err := lockLocalActiveAccount(ctx, tx, accountID); err != nil {
		return LocalAccount{}, err
	}
	var id string
	err := tx.QueryRowContext(ctx, `SELECT COALESCE(bootstrap_account::text,'') FROM zapime_local_settings WHERE id=1`).Scan(&id)
	if err != nil {
		return LocalAccount{}, err
	}
	if id != accountID {
		return LocalAccount{}, ErrUnauthorized
	}
	a, err := readLocalAccount(ctx, tx, id)
	if err != nil {
		return LocalAccount{}, err
	}
	if !a.Admin || !a.InitialPassword || a.Issuer != issuer || a.Epoch != epoch {
		return LocalAccount{}, ErrUnauthorized
	}
	return a, queryLocalCredentialEpoch(ctx, tx, issuer, id, epoch, true)
}

func (s *Store) CompleteInitialLocalAdmin(ctx context.Context, issuer, login, username, current, newPassword, source string) error {
	username, err := normalizeLocalUsername(username)
	if err != nil || !validLocalPassword(newPassword) || current == newPassword {
		return ErrInvalid
	}
	a, err := s.authenticateLocal(ctx, issuer, login, current, source)
	if err != nil {
		return err
	}
	if !a.Admin || !a.InitialPassword {
		return ErrUnauthorized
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
	a, err = lockInitialAdmin(ctx, tx, issuer, a.AccountID, a.Epoch)
	if err != nil {
		return err
	}
	if err = updateLocalAdminCredentials(ctx, tx, a, username, hash, "account.initial-password-complete"); err != nil {
		return err
	}
	return tx.Commit()
}

// ChangeLocalAdminCredentials requires a live administrator session as well
// as the current password. After the account lock, recheck that both remain
// valid before changing its username and optionally replacing its password.
func (s *Store) ChangeLocalAdminCredentials(ctx context.Context, actor ConsoleActor, username, current, newPassword, source string) error {
	username, err := normalizeLocalUsername(username)
	if err != nil || (newPassword != "" && (!validLocalPassword(newPassword) || current == newPassword)) {
		return ErrInvalid
	}
	if !actor.Admin || actor.Subject != actor.AccountID {
		return ErrForbidden
	}
	a, err := s.LocalAccountByID(ctx, actor.AccountID)
	if err != nil {
		return err
	}
	if !a.Admin || a.Issuer != actor.Issuer || a.InitialPassword {
		return ErrForbidden
	}
	a, err = s.AuthenticateLocal(ctx, actor.Issuer, a.Username, current, source)
	if err != nil {
		return err
	}
	if a.AccountID != actor.AccountID {
		return ErrUnauthorized
	}
	if username == a.Username && newPassword == "" {
		return ErrInvalid
	}
	var hash string
	if newPassword != "" {
		hash, err = localPasswordHash(ctx, newPassword)
		if err != nil {
			return err
		}
	}
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	if err = checkLocalEpochTx(ctx, tx, a.Issuer, a.Subject, a.Epoch); err != nil {
		return err
	}
	if err = requireLocalAdmin(ctx, tx, actor); err != nil {
		return err
	}
	if err = updateLocalAdminCredentials(ctx, tx, a, username, hash, "account.credentials-change"); err != nil {
		return err
	}
	return tx.Commit()
}

func updateLocalAdminCredentials(ctx context.Context, tx *sql.Tx, a LocalAccount, username, hash, action string) error {
	_, err := tx.ExecContext(ctx, `UPDATE zapime_local_accounts
	SET username=$2,password_hash=COALESCE(NULLIF($3,''),password_hash),initial_password=false WHERE account_id=$1`, a.AccountID, username, hash)
	if err != nil {
		var pg *pgconn.PgError
		if errors.As(err, &pg) && pg.Code == "23505" && pg.ConstraintName == "zapime_local_accounts_username_key" {
			return ErrLocalUsernameTaken
		}
		return err
	}
	if err = InvalidateLocalCredentialsTx(ctx, tx, a.AccountID); err != nil {
		return err
	}
	return auditLocalAccount(ctx, tx, a, action)
}
