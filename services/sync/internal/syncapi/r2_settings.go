// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"crypto/rand"
	"database/sql"
	"encoding/json"
	"errors"
	"regexp"
	"time"
)

// The settings are written only after a successful object probe and committed
// in the same transaction as the administrator's audit record. Keeping the
// bucket identity immutable preserves the meaning of existing v2 references.
const r2StorageSchema = `CREATE TABLE IF NOT EXISTS zapime_r2_settings(
 id integer PRIMARY KEY CHECK(id=1),
 encrypted_settings bytea NOT NULL CHECK(octet_length(encrypted_settings) BETWEEN 28 AND 2048));`

const r2SettingsAAD = "ZapIME/server-r2-settings/v1"

var (
	errStorageLocked = errors.New("storage_locked")
	r2AccountPattern = regexp.MustCompile(`^[0-9a-f]{32}$`)
	r2BucketPattern  = regexp.MustCompile(`^[a-z0-9][a-z0-9.-]{1,61}[a-z0-9]$`)
	r2KeyPattern     = regexp.MustCompile(`^[0-9a-fA-F]{32}$`)
	r2SecretPattern  = regexp.MustCompile(`^[0-9a-fA-F]{64}$`)
)

type r2Settings struct {
	AccountID       string `json:"account_id"`
	Bucket          string `json:"bucket"`
	Jurisdiction    string `json:"jurisdiction"`
	AccessKeyID     string `json:"access_key_id"`
	SecretAccessKey string `json:"secret_access_key"`
}

type storageStatus struct {
	Backend       string `json:"backend"`
	Editable      bool   `json:"editable"`
	AccountID     string `json:"account_id"`
	Bucket        string `json:"bucket"`
	Jurisdiction  string `json:"jurisdiction"`
	AccessKeyHint string `json:"access_key_hint"`
}

type configuredR2 struct {
	status  storageStatus
	objects ObjectStore
}

func (c r2Settings) endpoint() (string, error) {
	if !r2AccountPattern.MatchString(c.AccountID) || !r2BucketPattern.MatchString(c.Bucket) ||
		!r2KeyPattern.MatchString(c.AccessKeyID) || !r2SecretPattern.MatchString(c.SecretAccessKey) {
		return "", ErrInvalid
	}
	prefix := c.AccountID
	switch c.Jurisdiction {
	case "default":
	case "eu", "us", "fedramp":
		prefix += "." + c.Jurisdiction
	default:
		return "", ErrInvalid
	}
	return "https://" + prefix + ".r2.cloudflarestorage.com", nil
}

func (c r2Settings) sameBucket(other r2Settings) bool {
	return c.AccountID == other.AccountID && c.Bucket == other.Bucket && c.Jurisdiction == other.Jurisdiction
}

func (v *ConsoleKeyVault) sealR2(config r2Settings) ([]byte, error) {
	if v == nil {
		return nil, ErrConsoleKeyUnavailable
	}
	if _, err := config.endpoint(); err != nil {
		return nil, err
	}
	body, err := json.Marshal(config)
	if err != nil {
		return nil, err
	}
	defer clear(body)
	nonce := make([]byte, v.aead.NonceSize())
	if _, err = rand.Read(nonce); err != nil {
		return nil, err
	}
	return v.aead.Seal(nonce, nonce, body, []byte(r2SettingsAAD)), nil
}

func (v *ConsoleKeyVault) openR2(encrypted []byte) (r2Settings, error) {
	var config r2Settings
	if v == nil || len(encrypted) < 28 || len(encrypted) > 2048 {
		return config, ErrConsoleKeyUnavailable
	}
	n := v.aead.NonceSize()
	body, err := v.aead.Open(nil, encrypted[:n], encrypted[n:], []byte(r2SettingsAAD))
	if err != nil {
		return config, ErrConsoleKeyUnavailable
	}
	defer clear(body)
	if consoleStrictJSON(body, &config) != nil {
		return r2Settings{}, ErrConsoleKeyUnavailable
	}
	if _, err = config.endpoint(); err != nil {
		return r2Settings{}, ErrConsoleKeyUnavailable
	}
	return config, nil
}

func (s *Store) newR2(config r2Settings) (ObjectStore, error) {
	endpoint, err := config.endpoint()
	if err != nil {
		return nil, err
	}
	if s.r2Factory != nil {
		return s.r2Factory(config)
	}
	return NewS3Objects(endpoint, config.Bucket, config.AccessKeyID, config.SecretAccessKey, "auto", false)
}

func (s *Store) configuredR2(config r2Settings, objects ObjectStore) *configuredR2 {
	if s.r2Cache {
		objects = NewCachedObjects(objects, 16*1024*1024, 10*time.Minute)
	}
	return &configuredR2{status: storageStatus{
		Backend: "r2", Editable: true, AccountID: config.AccountID, Bucket: config.Bucket,
		Jurisdiction: config.Jurisdiction, AccessKeyHint: config.AccessKeyID[len(config.AccessKeyID)-4:],
	}, objects: objects}
}

// LoadObjectSettings is called once by the host after opening the database,
// before any storage-aware migration, startup check, import or export.
// Legacy installations with env-provided S3 retain their configured backend.
func (s *Store) LoadObjectSettings(ctx context.Context, vault *ConsoleKeyVault, useOnlineCache bool) error {
	s.r2Cache = useOnlineCache
	var exists bool
	if err := s.DB.QueryRowContext(ctx, `SELECT to_regclass('zapime_r2_settings') IS NOT NULL`).Scan(&exists); err != nil {
		return err
	}
	if !exists {
		return nil
	}
	var encrypted []byte
	err := s.DB.QueryRowContext(ctx, `SELECT encrypted_settings FROM zapime_r2_settings WHERE id=1`).Scan(&encrypted)
	if errors.Is(err, sql.ErrNoRows) {
		return nil
	}
	if err != nil {
		return err
	}
	if s.Objects != nil {
		return errStorageLocked
	}
	config, err := vault.openR2(encrypted)
	if err != nil {
		return err
	}
	objects, err := s.newR2(config)
	if err != nil {
		return err
	}
	s.r2State.Store(s.configuredR2(config, objects))
	return nil
}

// ObjectBackend returns the authoritative object backend or nil for inline
// PostgreSQL mode. Publication after a successful admin transaction is atomic;
// in-flight operations may finish using their existing backend reference.
func (s *Store) ObjectBackend() ObjectStore {
	if dynamic := s.r2State.Load(); dynamic != nil {
		return dynamic.objects
	}
	return s.Objects
}

func (s *Store) storageStatus(vault *ConsoleKeyVault) storageStatus {
	if dynamic := s.r2State.Load(); dynamic != nil {
		return dynamic.status
	}
	if s.Objects != nil {
		return storageStatus{Backend: "s3"}
	}
	return storageStatus{Backend: "postgres", Editable: vault != nil}
}

// Validate the real backend without consulting cached ciphertext. Rotation
// is restricted to the exact same account, bucket and jurisdiction. R2
// bucket-level read/write credentials must also read persisted object history.
func probeHistoricalObjects(ctx context.Context, tx *sql.Tx, objects ObjectStore) error {
	rows, err := tx.QueryContext(ctx, `SELECT change FROM zapime_operations
 WHERE change->>'storage_version'='2' ORDER BY account_id,revision LIMIT 8`)
	if err != nil {
		return err
	}
	var refs []objectRef
	for rows.Next() {
		var raw []byte
		var ref objectRef
		if err = rows.Scan(&raw); err == nil {
			if json.Unmarshal(raw, &ref) != nil || ref.Version != 2 || !objectPattern.MatchString(ref.key()) {
				err = errObject
			} else {
				refs = append(refs, ref)
			}
		}
		if err != nil {
			_ = rows.Close()
			return err
		}
	}
	err = rows.Err()
	_ = rows.Close()
	if err != nil {
		return err
	}
	for _, ref := range refs {
		body, err := objects.Get(ctx, ref.key())
		if err != nil || !validObject(ref.key(), body) {
			return errObject
		}
	}
	return nil
}

func (api *API) changeStorage(ctx context.Context, actor ConsoleActor, input r2Settings, enable bool) (storageStatus, error) {
	if !actor.Admin {
		return storageStatus{}, ErrForbidden
	}
	if api.ConsoleVault == nil {
		return storageStatus{}, ErrConsoleKeyUnavailable
	}
	if _, err := input.endpoint(); err != nil {
		return storageStatus{}, err
	}
	s := api.Store
	if s.Objects != nil {
		return storageStatus{}, errStorageLocked
	}
	if !s.r2Mu.TryLock() {
		return storageStatus{}, ErrLimit
	}
	defer s.r2Mu.Unlock()
	tx, _, err := api.consoleLock(ctx, actor, actor.AccountID, false)
	if err != nil {
		return storageStatus{}, err
	}
	defer tx.Rollback()
	// All administrators serialize activation and test; the transaction
	// keeps the old settings intact when a probe or validation fails.
	var locked bool
	if err = tx.QueryRowContext(ctx, `SELECT pg_try_advisory_xact_lock(7442002)`).Scan(&locked); err != nil {
		return storageStatus{}, err
	}
	if !locked {
		return storageStatus{}, ErrLimit
	}
	var encrypted []byte
	err = tx.QueryRowContext(ctx, `SELECT encrypted_settings FROM zapime_r2_settings WHERE id=1`).Scan(&encrypted)
	switch {
	case err == nil:
		previous, err := api.ConsoleVault.openR2(encrypted)
		if err != nil {
			return storageStatus{}, err
		}
		if !input.sameBucket(previous) {
			return storageStatus{}, errStorageLocked
		}
	case !errors.Is(err, sql.ErrNoRows):
		return storageStatus{}, err
	}
	objects, err := s.newR2(input)
	if err != nil {
		return storageStatus{}, err
	}
	if err = objects.Probe(ctx); err != nil {
		return storageStatus{}, errObject
	}
	if err = probeHistoricalObjects(ctx, tx, objects); err != nil {
		return storageStatus{}, err
	}
	// Recheck the live privilege after network I/O, before committing
	// storage configuration. The account lock protects concurrent revoke.
	if api.local != nil && actor.Issuer == api.local.issuer {
		err = requireLocalAdmin(ctx, tx, actor)
	} else {
		err = requireConsoleActor(ctx, tx, actor)
	}
	if err != nil {
		return storageStatus{}, err
	}
	if !enable {
		if err = consoleAuditTx(ctx, tx, actor, actor.AccountID, "storage.test"); err != nil {
			return storageStatus{}, err
		}
		return s.storageStatus(api.ConsoleVault), tx.Commit()
	}
	sealed, err := api.ConsoleVault.sealR2(input)
	if err != nil {
		return storageStatus{}, err
	}
	if _, err = tx.ExecContext(ctx, `INSERT INTO zapime_r2_settings(id,encrypted_settings)
 VALUES(1,$1) ON CONFLICT(id) DO UPDATE SET encrypted_settings=EXCLUDED.encrypted_settings`, sealed); err != nil {
		return storageStatus{}, err
	}
	if err = consoleAuditTx(ctx, tx, actor, actor.AccountID, "storage.enable"); err != nil {
		return storageStatus{}, err
	}
	if err = tx.Commit(); err != nil {
		return storageStatus{}, err
	}
	dynamic := s.configuredR2(input, objects)
	s.r2State.Store(dynamic)
	return dynamic.status, nil
}
