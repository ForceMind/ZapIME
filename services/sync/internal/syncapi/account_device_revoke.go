// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"database/sql"
	"net/http"
	"time"

	"github.com/ForceMind/ZapIME/services/sync/internal/oidcauth"
)

func (api *API) accountDeviceRevoke(ctx context.Context, w http.ResponseWriter, r *http.Request) {
	if (api.oidc == nil && api.local == nil) || r.Method != http.MethodPost {
		write(w, http.StatusNotFound, map[string]string{"error": "not_found"})
		return
	}
	if r.URL.RawQuery != "" || r.URL.ForceQuery {
		failure(w, ErrInvalid)
		return
	}
	access, err := loginBearer(r)
	device := r.Header.Values("X-ZapIME-Device")
	if err != nil || len(device) != 1 {
		failure(w, ErrUnauthorized)
		return
	}
	proof, err := api.verifyLogin(ctx, access, time.Now())
	if err != nil || !proof.RecentAuthentication(time.Now()) {
		failure(w, ErrUnauthorized)
		return
	}
	actor, err := api.Store.Authenticate(ctx, device[0])
	if err != nil {
		failure(w, err)
		return
	}
	var input struct {
		DeviceID string `json:"device_id"`
	}
	r.Body = http.MaxBytesReader(w, r.Body, 4096)
	if err = decode(w, r, &input); err != nil {
		failure(w, err)
		return
	}
	if err = api.Store.revokeAccountDevice(ctx, actor, proof, input.DeviceID); err != nil {
		failure(w, err)
		return
	}
	write(w, http.StatusOK, map[string]bool{"revoked": true})
}

// Call under the account lock. Login and enrollment may intentionally share
// their existing token, but a revocation token is exclusive to its one action.
func markLoginToken(ctx context.Context, tx *sql.Tx, account string, proof oidcauth.Subject) error {
	issuer, subject, tokenID, expires := proof.Claims()
	if err := lockEnrollmentToken(ctx, tx, issuer, tokenID); err != nil {
		return err
	}
	if !time.Now().Before(expires) {
		return ErrUnauthorized
	}
	if _, err := tx.ExecContext(ctx, `DELETE FROM zapime_oidc_token_uses
        WHERE account_id=$1 AND expires_at<=clock_timestamp()`, account); err != nil {
		return err
	}
	result, err := tx.ExecContext(ctx, `INSERT INTO zapime_oidc_token_uses(issuer,token_id,subject,account_id,purpose,expires_at)
        VALUES($1,$2,$3,$4,'login',$5) ON CONFLICT(issuer,token_id) DO UPDATE
        SET expires_at=GREATEST(zapime_oidc_token_uses.expires_at,excluded.expires_at)
        WHERE zapime_oidc_token_uses.purpose='login' AND zapime_oidc_token_uses.account_id=excluded.account_id
        AND zapime_oidc_token_uses.subject=excluded.subject`, issuer, tokenID, subject, account, expires)
	if err != nil {
		return err
	}
	count, err := result.RowsAffected()
	if err != nil {
		return err
	}
	if count != 1 {
		return ErrUnauthorized
	}
	return nil
}

func (s *Store) loginAccount(ctx context.Context, proof oidcauth.Subject) (string, error) {
	account, err := s.ResolveOIDCAccount(ctx, proof)
	if err != nil {
		return "", err
	}
	tx, err := s.lockEnrollment(ctx, account, proof)
	if err != nil {
		return "", err
	}
	defer tx.Rollback()
	if err = markLoginToken(ctx, tx, account, proof); err != nil {
		return "", err
	}
	return account, tx.Commit()
}

func (s *Store) revokeAccountDevice(ctx context.Context, actor Identity, proof oidcauth.Subject, target string) error {
	if !validID(target) {
		return ErrInvalid
	}
	if target == actor.DeviceID {
		return ErrForbidden
	}
	tx, _, err := s.lock(ctx, actor)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	issuer, subject, tokenID, expires := proof.Claims()
	var bound bool
	if err = tx.QueryRowContext(ctx, `SELECT EXISTS(SELECT 1 FROM zapime_oidc_subjects
        WHERE account_id=$1 AND issuer=$2 AND subject=$3)`, actor.AccountID, issuer, subject).Scan(&bound); err != nil {
		return err
	}
	if epoch, local := proof.LocalEpoch(); local {
		if err = checkLocalEpochTx(ctx, tx, issuer, subject, epoch); err != nil {
			return err
		}
	}
	if !bound {
		return ErrUnauthorized
	}
	if err = lockEnrollmentToken(ctx, tx, issuer, tokenID); err != nil {
		return err
	}
	if now := time.Now(); !proof.RecentAuthentication(now) || !now.Before(actor.ExpiresAt) {
		return ErrUnauthorized
	}
	// Schema6 account login did not persist token IDs. Require a newly issued
	// proof after that upgrade so a still-live old login token cannot revoke.
	var issuedAfter sql.NullTime
	if err = tx.QueryRowContext(ctx, `SELECT device_revoke_issued_after FROM zapime_schema WHERE id=1`).Scan(&issuedAfter); err != nil {
		return err
	}
	if issuedAfter.Valid && !proof.IssuedAfter(issuedAfter.Time) {
		return ErrUnauthorized
	}
	var priorEnrollment bool
	if err = tx.QueryRowContext(ctx, `SELECT EXISTS(SELECT 1 FROM zapime_device_enrollments WHERE issuer=$1 AND token_id=$2)
        OR EXISTS(SELECT 1 FROM zapime_automatic_enrollment_tokens WHERE issuer=$1 AND token_id=$2)`, issuer, tokenID).Scan(&priorEnrollment); err != nil {
		return err
	}
	if priorEnrollment {
		return ErrUnauthorized
	}
	if _, err = tx.ExecContext(ctx, `DELETE FROM zapime_oidc_token_uses WHERE account_id=$1 AND expires_at<=clock_timestamp()`, actor.AccountID); err != nil {
		return err
	}
	consumed, err := tx.ExecContext(ctx, `INSERT INTO zapime_oidc_token_uses(issuer,token_id,subject,account_id,purpose,expires_at)
        VALUES($1,$2,$3,$4,'revoke',$5) ON CONFLICT DO NOTHING`, issuer, tokenID, subject, actor.AccountID, expires)
	if err != nil {
		return err
	}
	count, err := consumed.RowsAffected()
	if err != nil {
		return err
	}
	if count != 1 {
		return ErrUnauthorized
	}
	result, err := tx.ExecContext(ctx, `UPDATE zapime_devices SET revoked_at=clock_timestamp()
        WHERE account_id=$1 AND id=$2 AND role='member' AND revoked_at IS NULL`, actor.AccountID, target)
	if err != nil {
		return err
	}
	count, err = result.RowsAffected()
	if err != nil {
		return err
	}
	if count != 1 {
		return ErrForbidden
	}
	if !proof.RecentAuthentication(time.Now()) {
		return ErrUnauthorized
	}
	return tx.Commit()
}
