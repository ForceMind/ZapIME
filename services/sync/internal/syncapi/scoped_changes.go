// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"database/sql"
)

func scopedKind(kind int) bool {
	return kind == 1 || kind == 3 || kind == 4 || kind == 5
}

// Older inline changes include their kind, but immutable object references
// contain only the account and content hash. Backfill those from the durable
// store during migration, never as part of an authenticated scoped pull.
func (s *Store) migrateScopedOperations(ctx context.Context, tx *sql.Tx) error {
	if _, err := tx.ExecContext(ctx, `ALTER TABLE zapime_operations ADD COLUMN IF NOT EXISTS kind smallint CHECK(kind BETWEEN 1 AND 5);
        UPDATE zapime_operations SET kind=(change->'operation'->>'kind')::smallint
        WHERE kind IS NULL AND change ? 'operation';
        UPDATE zapime_operations o SET kind=r.kind FROM zapime_records r
        WHERE o.kind IS NULL AND o.account_id=r.account_id AND o.revision=r.revision AND o.change=r.change`); err != nil {
		return err
	}
	type reference struct {
		account  string
		revision int64
		body     []byte
	}
	lastAccount, lastRevision := "00000000-0000-0000-0000-000000000000", int64(0)
	for {
		rows, err := tx.QueryContext(ctx, `SELECT account_id::text,revision,change FROM zapime_operations
            WHERE kind IS NULL AND (account_id,revision)>($1::uuid,$2) ORDER BY account_id,revision LIMIT 100`, lastAccount, lastRevision)
		if err != nil {
			return err
		}
		var batch []reference
		for rows.Next() {
			var ref reference
			if err = rows.Scan(&ref.account, &ref.revision, &ref.body); err != nil {
				rows.Close()
				return err
			}
			batch = append(batch, ref)
		}
		rows.Close()
		if err = rows.Err(); err != nil {
			return err
		}
		if len(batch) == 0 {
			break
		}
		for _, ref := range batch {
			change, err := s.decodeChange(ctx, ref.account, ref.body)
			if err != nil || change.Revision != ref.revision {
				return errObject
			}
			if _, err = tx.ExecContext(ctx, `UPDATE zapime_operations SET kind=$3 WHERE account_id=$1 AND revision=$2`,
				ref.account, ref.revision, change.Operation.Kind); err != nil {
				return err
			}
			lastAccount, lastRevision = ref.account, ref.revision
		}
	}
	_, err := tx.ExecContext(ctx, `ALTER TABLE zapime_operations ALTER COLUMN kind SET NOT NULL;
        CREATE INDEX IF NOT EXISTS zapime_operations_kind_revision ON zapime_operations(account_id,kind,revision)`)
	return err
}

// Scoped history counts only operations of a single kind. Revisions within
// Changes retain their account-wide meaning, including tombstones and replays.
func (s *Store) PullScoped(ctx context.Context, actor Identity, kind int, after int64, limit int) (ScopedPage, error) {
	if !scopedKind(kind) || after < 0 || limit < 1 || limit > 100 {
		return ScopedPage{}, ErrInvalid
	}
	tx, _, err := s.lock(ctx, actor)
	if err != nil {
		return ScopedPage{}, err
	}
	defer tx.Rollback()
	page := ScopedPage{Kind: kind, After: after, NextCursor: after, Changes: []Change{}}
	if err = tx.QueryRowContext(ctx, `SELECT count(*) FROM zapime_operations WHERE account_id=$1 AND kind=$2`, actor.AccountID, kind).Scan(&page.Head); err != nil {
		return ScopedPage{}, err
	}
	if after > page.Head {
		return ScopedPage{}, ErrCursor
	}
	rows, err := tx.QueryContext(ctx, `SELECT revision,change FROM zapime_operations WHERE account_id=$1 AND kind=$2
        ORDER BY revision OFFSET $3 LIMIT $4`, actor.AccountID, kind, after, limit)
	if err != nil {
		return ScopedPage{}, err
	}
	defer rows.Close()
	var revisions []int64
	var bodies [][]byte
	for rows.Next() {
		var revision int64
		var body []byte
		if err = rows.Scan(&revision, &body); err != nil {
			return ScopedPage{}, err
		}
		revisions = append(revisions, revision)
		bodies = append(bodies, body)
	}
	if err = rows.Err(); err != nil {
		return ScopedPage{}, err
	}
	rows.Close()
	page.Changes, err = s.decodeChanges(ctx, actor.AccountID, bodies)
	if err != nil {
		return ScopedPage{}, err
	}
	for i, change := range page.Changes {
		if change.Operation.Kind != kind || change.Revision != revisions[i] {
			return ScopedPage{}, errObject
		}
	}
	page.NextCursor += int64(len(page.Changes))
	return page, tx.Commit()
}
