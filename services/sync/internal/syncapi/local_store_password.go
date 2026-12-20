// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"database/sql"
	"encoding/base64"
	"errors"
	"net/netip"
	"strings"
	"time"

	"golang.org/x/crypto/argon2"
)

const localPasswordPrefix = "$argon2id$v=19$m=65536,t=3,p=2$"

var localPasswordWorkers = make(chan struct{}, 4)
var passwordEncoding = base64.RawStdEncoding.Strict()

func deriveLocalPassword(ctx context.Context, password string, salt []byte) ([]byte, error) {
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	select {
	case localPasswordWorkers <- struct{}{}:
		defer func() { <-localPasswordWorkers }()
	default:
		return nil, ErrLimit
	}
	input := []byte(password)
	defer clear(input)
	hash := argon2.IDKey(input, salt, 3, 64*1024, 2, 32)
	if err := ctx.Err(); err != nil {
		clear(hash)
		return nil, err
	}
	return hash, nil
}

func localPasswordHash(ctx context.Context, password string) (string, error) {
	if !validLocalPassword(password) {
		return "", ErrInvalid
	}
	salt := make([]byte, 16)
	if _, err := rand.Read(salt); err != nil {
		return "", err
	}
	hash, err := deriveLocalPassword(ctx, password, salt)
	if err != nil {
		return "", err
	}
	defer clear(hash)
	return localPasswordPrefix + passwordEncoding.EncodeToString(salt) + "$" + passwordEncoding.EncodeToString(hash), nil
}

func verifyLocalPassword(ctx context.Context, password, encoded string) (bool, error) {
	// Use a fixed-cost dummy derivation for absent accounts, pending passwords,
	// or invalid on-disk hashes. Parameter values are pinned by the prefix.
	// A corrupt or missing hash can never authenticate.
	salt, expected := make([]byte, 16), make([]byte, 32)
	valid := false
	if strings.HasPrefix(encoded, localPasswordPrefix) {
		fields := strings.Split(strings.TrimPrefix(encoded, localPasswordPrefix), "$")
		if len(fields) == 2 && len(fields[0]) == 22 && len(fields[1]) == 43 {
			decodedSalt, saltErr := passwordEncoding.DecodeString(fields[0])
			decodedHash, hashErr := passwordEncoding.DecodeString(fields[1])
			if saltErr == nil && hashErr == nil && len(decodedSalt) == 16 && len(decodedHash) == 32 {
				salt, expected, valid = decodedSalt, decodedHash, true
			}
		}
	}
	defer clear(expected)
	hash, err := deriveLocalPassword(ctx, password, salt)
	if err != nil {
		return false, err
	}
	defer clear(hash)
	matches := subtle.ConstantTimeCompare(hash, expected) == 1
	return valid && matches, nil
}

func normalizeLocalSource(value string) string {
	addr, err := netip.ParseAddr(value)
	if err != nil {
		endpoint, parseErr := netip.ParseAddrPort(value)
		if parseErr != nil {
			return "unknown"
		}
		addr = endpoint.Addr()
	}
	addr = addr.Unmap().WithZone("")
	if addr.Is6() {
		return netip.PrefixFrom(addr, 64).Masked().String()
	}
	return addr.String()
}

// Persistent fixed-window limits survive service restart. Admit the source
// first to bound the number of per-login buckets a caller can create.
func (s *Store) chargeLocalLimit(ctx context.Context, purpose, key string, cap int) error {
	_, err := s.reserveLocalLimit(ctx, purpose, key, cap)
	return err
}

func (s *Store) reserveLocalLimit(ctx context.Context, purpose, key string, cap int) (time.Time, error) {
	digest := sha256.Sum256([]byte(purpose + "\x00" + key))
	var window time.Time
	err := s.DB.QueryRowContext(ctx, `INSERT INTO zapime_local_limits(bucket_hash,window_start,attempts) VALUES($1,clock_timestamp(),1)
	ON CONFLICT(bucket_hash) DO UPDATE SET
		window_start=CASE WHEN zapime_local_limits.window_start<=clock_timestamp()-interval '10 minutes' THEN clock_timestamp() ELSE zapime_local_limits.window_start END,
		attempts=CASE WHEN zapime_local_limits.window_start<=clock_timestamp()-interval '10 minutes' THEN 1 ELSE zapime_local_limits.attempts+1 END
	WHERE zapime_local_limits.window_start<=clock_timestamp()-interval '10 minutes' OR zapime_local_limits.attempts<$2
	RETURNING window_start`, digest[:], cap).Scan(&window)
	if errors.Is(err, sql.ErrNoRows) {
		return time.Time{}, ErrLimit
	}
	return window, err
}

// Account budgets count failures and outstanding derivations. Put a slot
// back after a successful password check, preserving other concurrent failed
// attempts and never adjusting a newer fixed window.
func (s *Store) refundLocalLimit(ctx context.Context, purpose, key string, window time.Time) error {
	digest := sha256.Sum256([]byte(purpose + "\x00" + key))
	tx, err := s.DB.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	var attempts int
	err = tx.QueryRowContext(ctx, `SELECT attempts FROM zapime_local_limits WHERE bucket_hash=$1 AND window_start=$2 FOR UPDATE`,
		digest[:], window).Scan(&attempts)
	if errors.Is(err, sql.ErrNoRows) {
		return nil
	}
	if err != nil {
		return err
	}
	if attempts == 1 {
		_, err = tx.ExecContext(ctx, `DELETE FROM zapime_local_limits WHERE bucket_hash=$1`, digest[:])
	} else {
		_, err = tx.ExecContext(ctx, `UPDATE zapime_local_limits SET attempts=attempts-1 WHERE bucket_hash=$1`, digest[:])
	}
	if err != nil {
		return err
	}
	return tx.Commit()
}

func (s *Store) LimitLocalOperation(ctx context.Context, operation, source string) error {
	var cap int
	switch operation {
	case "login":
		cap = 300
	case "register", "forgot":
		cap = 20
	case "consume":
		cap = 60
	default:
		return ErrInvalid
	}
	// Periodically remove expired buckets with bounded work. SKIP LOCKED
	// avoids waiting for another request's rate counter.
	if _, err := s.DB.ExecContext(ctx, `DELETE FROM zapime_local_limits WHERE bucket_hash IN
		(SELECT bucket_hash FROM zapime_local_limits WHERE window_start<=clock_timestamp()-interval '10 minutes'
		ORDER BY window_start,bucket_hash LIMIT 64 FOR UPDATE SKIP LOCKED)`); err != nil {
		return err
	}
	return s.chargeLocalLimit(ctx, operation+":source", normalizeLocalSource(source), cap)
}

func (s *Store) lookupLocalLogin(ctx context.Context, issuer, login string, email bool) (LocalAccount, string, error) {
	var a LocalAccount
	var hash sql.NullString
	err := s.DB.QueryRowContext(ctx, `SELECT `+localAccountFields+`,l.password_hash
	FROM zapime_local_accounts l JOIN zapime_accounts a ON a.id=l.account_id
	WHERE l.issuer=$1 AND a.disabled_at IS NULL AND (($3 AND l.email=$2 AND l.email_verified) OR (NOT $3 AND l.username=$2))`,
		issuer, login, email).Scan(append(localAccountScan(&a), &hash)...)
	if errors.Is(err, sql.ErrNoRows) {
		return LocalAccount{}, "", ErrUnauthorized
	}
	a.Subject = a.AccountID
	return a, hash.String, err
}

func (s *Store) AuthenticateLocal(ctx context.Context, issuer, login, password, source string) (LocalAccount, error) {
	a, err := s.authenticateLocal(ctx, issuer, login, password, source)
	if err != nil {
		return LocalAccount{}, err
	}
	if a.InitialPassword {
		return LocalAccount{}, ErrUnauthorized
	}
	return a, nil
}

// authenticateLocal verifies credentials, including the initial password.
// Only the first-login and initial-password-completion endpoints can use this.
func (s *Store) authenticateLocal(ctx context.Context, issuer, login, password, source string) (LocalAccount, error) {
	if err := s.LimitLocalOperation(ctx, "login", source); err != nil {
		return LocalAccount{}, err
	}
	name, email, formatErr := normalizeLocalLogin(login)
	if !validLocalPassword(password) {
		return LocalAccount{}, ErrUnauthorized
	}
	var a LocalAccount
	var hash string
	var err error
	if formatErr == nil {
		a, hash, err = s.lookupLocalLogin(ctx, issuer, name, email)
		if err != nil && !errors.Is(err, ErrUnauthorized) {
			return LocalAccount{}, err
		}
	}
	bucket := a.AccountID
	if bucket == "" {
		bucket = issuer + "\x00" + name
	}
	window, err := s.reserveLocalLimit(ctx, "login:account", bucket, 12)
	if err != nil {
		return LocalAccount{}, err
	}
	ok, err := verifyLocalPassword(ctx, password, hash)
	if err != nil {
		// A derivation rejected by the process-wide memory budget isn't a
		// wrong password attempt.
		if errors.Is(err, ErrLimit) {
			_ = s.refundLocalLimit(ctx, "login:account", bucket, window)
		}
		return LocalAccount{}, err
	}
	if !ok || a.AccountID == "" {
		return LocalAccount{}, ErrUnauthorized
	}
	// A password reset may race the derivation. Check the exact epoch again
	// before returning a usable identity. Each consumer must do likewise in
	// its own locked transaction.
	if err = queryLocalCredentialEpoch(ctx, s.DB, a.Issuer, a.Subject, a.Epoch, a.InitialPassword); err != nil {
		return LocalAccount{}, err
	}
	if err = s.refundLocalLimit(ctx, "login:account", bucket, window); err != nil {
		return LocalAccount{}, err
	}
	return a, nil
}

func (s *Store) ChangeLocalPassword(ctx context.Context, accountID, current, newPassword, source string) error {
	if !validLocalPassword(newPassword) {
		return ErrInvalid
	}
	a, err := s.LocalAccountByID(ctx, accountID)
	if err != nil {
		return err
	}
	a, err = s.AuthenticateLocal(ctx, a.Issuer, a.Username, current, source)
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
	if err = checkLocalEpochTx(ctx, tx, a.Issuer, a.Subject, a.Epoch); err != nil {
		return err
	}
	if err = changeLocalPasswordTx(ctx, tx, a, hash, "account.password-change"); err != nil {
		return err
	}
	return tx.Commit()
}

func changeLocalPasswordTx(ctx context.Context, tx *sql.Tx, a LocalAccount, hash, action string) error {
	if _, err := tx.ExecContext(ctx, `UPDATE zapime_local_accounts SET password_hash=$2 WHERE account_id=$1`, a.AccountID, hash); err != nil {
		return err
	}
	if err := InvalidateLocalCredentialsTx(ctx, tx, a.AccountID); err != nil {
		return err
	}
	return auditLocalAccount(ctx, tx, a, action)
}
