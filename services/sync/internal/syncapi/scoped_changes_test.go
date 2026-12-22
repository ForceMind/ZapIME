// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/http/httptest"
	"testing"
)

func TestPostgresScopedChanges(t *testing.T) {
	s := migrationDatabase(t)
	ctx := context.Background()
	credential, actor := provision(t, s)
	member, err := s.AddDevice(ctx, actor, "Synthetic member")
	if err != nil {
		t.Fatal(err)
	}
	memberActor, err := s.Authenticate(ctx, member.Token)
	if err != nil {
		t.Fatal(err)
	}
	objects := &countedObjects{testObjects: testObjects{data: map[string][]byte{}}}
	s.Objects = objects
	changes := make([]Change, 0, 7)
	for _, kind := range []int{2, 1, 4, 3, 1, 5} {
		op := operation(t)
		op.Kind = kind
		change, err := s.Push(ctx, actor, op)
		if err != nil {
			t.Fatal(err)
		}
		changes = append(changes, change)
	}
	deleted := changes[1].Operation
	deleted.OperationID, deleted.BaseRevision, deleted.Deleted = id(t), changes[1].Revision, true
	last, err := s.Push(ctx, memberActor, deleted)
	if err != nil {
		t.Fatal(err)
	}
	changes = append(changes, last)
	if retry, err := s.Push(ctx, memberActor, deleted); err != nil || retry != last {
		t.Fatal("immutable tombstone replay changed", err)
	}
	// An unrelated account and an unavailable excluded object must never be read.
	_, other := provision(t, s)
	if _, err := s.Push(ctx, other, operation(t)); err != nil {
		t.Fatal(err)
	}
	var ref objectRef
	var raw []byte
	if err = s.DB.QueryRow(`SELECT change FROM zapime_operations WHERE account_id=$1 AND revision=1`, actor.AccountID).Scan(&raw); err != nil || json.Unmarshal(raw, &ref) != nil {
		t.Fatal("read synthetic object reference", err)
	}
	delete(objects.data, ref.key())
	objects.gets = 0
	api := NewAPI(s)
	call := func(token, endpoint string) *httptest.ResponseRecorder {
		r := httptest.NewRequest(http.MethodGet, endpoint, nil)
		r.Header.Set("Authorization", "Bearer "+token)
		out := httptest.NewRecorder()
		api.ServeHTTP(out, r)
		return out
	}
	check := func(kind int, after, next, head int64, want []Change) {
		t.Helper()
		out := call(credential.Token, fmt.Sprintf("/v1/changes/scoped?kind=%d&after=%d&limit=2", kind, after))
		var page ScopedPage
		var shape map[string]json.RawMessage
		if out.Code != 200 || json.Unmarshal(out.Body.Bytes(), &page) != nil || json.Unmarshal(out.Body.Bytes(), &shape) != nil || len(shape) != 5 ||
			page.Kind != kind || page.After != after || page.NextCursor != next || page.Head != head || page.Changes == nil || len(page.Changes) != len(want) {
			t.Fatal("scoped page shape or ordinal mismatch", out.Code)
		}
		for i := range want {
			if page.Changes[i] != want[i] {
				t.Fatal("changed account revision or selected body")
			}
		}
	}
	check(1, 0, 2, 3, []Change{changes[1], changes[4]})
	check(1, 2, 3, 3, []Change{last})
	check(1, 3, 3, 3, nil)
	check(3, 0, 1, 1, []Change{changes[3]})
	check(4, 0, 1, 1, []Change{changes[2]})
	if objects.gets != 5 {
		t.Fatal("read an unselected object", objects.gets)
	}
	check(5, 0, 1, 1, []Change{changes[5]})
	for _, query := range []string{"kind=2&after=0&limit=2", "kind=6&after=0&limit=2", "kind=1&after=-1&limit=2", "kind=1&after=0&limit=101", "kind=1&after=0&limit=0", "kind=1&after=0", "kind=1&kind=4&after=0&limit=2", "kind=1&after=0&limit=2&extra=1"} {
		if out := call(credential.Token, "/v1/changes/scoped?"+query); out.Code != 400 {
			t.Fatal("invalid query accepted", query, out.Code)
		}
	}
	if out := call(credential.Token, "/v1/changes/scoped?kind=1&after=4&limit=2"); out.Code != 409 {
		t.Fatal("future category cursor accepted", out.Code)
	}
	if err := s.Revoke(ctx, actor, memberActor.DeviceID); err != nil {
		t.Fatal(err)
	}
	if out := call(member.Token, "/v1/changes/scoped?kind=1&after=0&limit=2"); out.Code != 401 {
		t.Fatal("revoked device read scoped history", out.Code)
	}
	if _, err := s.PullScoped(ctx, memberActor, 1, 0, 2); !errors.Is(err, ErrUnauthorized) || objects.gets != 6 {
		t.Fatal("stale device authorization read object", err, objects.gets)
	}
	if out := call(credential.Token, "/v1/changes?after=0&limit=100"); out.Code != 503 {
		t.Fatal("legacy pull stopped checking all selected objects", out.Code)
	}
}

func TestPostgresScopedMigrationFromSchema6(t *testing.T) {
	s := migrationDatabase(t)
	ctx := context.Background()
	_, actor := provision(t, s)
	inline, err := s.Push(ctx, actor, operation(t))
	if err != nil {
		t.Fatal(err)
	}
	objects := &countedObjects{testObjects: testObjects{data: map[string][]byte{}}}
	s.Objects = objects
	op := operation(t)
	op.Kind = 3
	first, err := s.Push(ctx, actor, op)
	if err != nil {
		t.Fatal(err)
	}
	op.OperationID, op.BaseRevision = id(t), first.Revision
	second, err := s.Push(ctx, actor, op)
	if err != nil {
		t.Fatal(err)
	}
	if _, err = s.DB.Exec(`DROP INDEX zapime_operations_kind_revision; ALTER TABLE zapime_operations DROP COLUMN kind; UPDATE zapime_schema SET version=6`); err != nil {
		t.Fatal("prepare actual previous metadata shape", err)
	}
	objects.fail = true
	if err = s.Migrate(ctx); err == nil {
		t.Fatal("migration accepted missing historical object")
	}
	var version int
	if err = s.DB.QueryRow(`SELECT version FROM zapime_schema`).Scan(&version); err != nil || version != 6 {
		t.Fatal("failed migration advanced schema", version, err)
	}
	objects.fail = false
	if err = s.Migrate(ctx); err != nil {
		t.Fatal("migrate mixed inline and object-backed history", err)
	}
	if err = s.Migrate(ctx); err != nil {
		t.Fatal("repeat migration", err)
	}
	page, err := s.PullScoped(ctx, actor, 3, 0, 100)
	if err != nil || page.Head != 2 || page.NextCursor != 2 || len(page.Changes) != 2 || page.Changes[0] != first || page.Changes[1] != second {
		t.Fatal("migration changed historical object order/content", err)
	}
	legacy, err := s.Pull(ctx, actor, 0, 100)
	if err != nil || legacy.Head != 3 || len(legacy.Changes) != 3 || legacy.Changes[0] != inline || legacy.Changes[1] != first || legacy.Changes[2] != second {
		t.Fatal("migration changed legacy history", err)
	}
}
