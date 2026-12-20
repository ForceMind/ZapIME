// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"archive/tar"
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func fixtureR2() r2Settings {
	return r2Settings{
		AccountID: strings.Repeat("a", 32), Bucket: "zapime-ci", Jurisdiction: "default",
		AccessKeyID: strings.Repeat("b", 32), SecretAccessKey: strings.Repeat("c", 64),
	}
}

func TestR2ConfigurationAndVault(t *testing.T) {
	config := fixtureR2()
	for jurisdiction, want := range map[string]string{
		"default": "", "eu": ".eu", "us": ".us", "fedramp": ".fedramp",
	} {
		config.Jurisdiction = jurisdiction
		got, err := config.endpoint()
		if err != nil || got != "https://"+config.AccountID+want+".r2.cloudflarestorage.com" {
			t.Fatal("wrong fixed endpoint", err)
		}
	}
	for _, invalid := range []r2Settings{
		{AccountID: "a.example.com", Bucket: config.Bucket, Jurisdiction: "default", AccessKeyID: config.AccessKeyID, SecretAccessKey: config.SecretAccessKey},
		{AccountID: config.AccountID, Bucket: "../bucket", Jurisdiction: "default", AccessKeyID: config.AccessKeyID, SecretAccessKey: config.SecretAccessKey},
		{AccountID: config.AccountID, Bucket: config.Bucket, Jurisdiction: "https://example.org", AccessKeyID: config.AccessKeyID, SecretAccessKey: config.SecretAccessKey},
		{AccountID: config.AccountID, Bucket: config.Bucket, Jurisdiction: "default", AccessKeyID: config.AccessKeyID, SecretAccessKey: "wrong"},
	} {
		if _, err := invalid.endpoint(); err == nil {
			t.Fatal("unsafe configuration accepted")
		}
	}
	vault := consoleTestVault(t)
	config = fixtureR2()
	encrypted, err := vault.sealR2(config)
	if err != nil || bytes.Contains(encrypted, []byte(config.SecretAccessKey)) || bytes.Contains(encrypted, []byte(config.AccessKeyID)) {
		t.Fatal("settings encryption failed", err)
	}
	reopened, err := vault.openR2(encrypted)
	if err != nil || reopened != config {
		t.Fatal("settings could not be reopened")
	}
	wrong, _ := NewConsoleKeyVault(bytes.Repeat([]byte{0x81}, 32))
	if _, err = wrong.openR2(encrypted); !errors.Is(err, ErrConsoleKeyUnavailable) {
		t.Fatal("incorrect master key accepted")
	}
	encrypted[len(encrypted)-1] ^= 1
	if _, err = vault.openR2(encrypted); !errors.Is(err, ErrConsoleKeyUnavailable) {
		t.Fatal("tampered settings accepted")
	}
}

type rejectedR2Probe struct{ ObjectStore }

func (rejectedR2Probe) Probe(context.Context) error { return errObject }

func exerciseR2Console(t *testing.T, objects ObjectStore) {
	t.Helper()
	ctx := context.Background()
	s := migrationDatabase(t)
	api := NewAPI(s)
	api.Console = &Console{Origin: "https://sync.example.test"}
	api.ConsoleVault = consoleTestVault(t)
	if err := api.EnableLocalAccounts(); err != nil {
		t.Fatal(err)
	}
	const password = "synthetic-r2-test-only"
	actor, err := s.BootstrapLocalAdmin(ctx, api.local.issuer, "testadmin", password, true, false)
	if err != nil {
		t.Fatal(err)
	}
	user, err := s.RegisterLocalAccount(ctx, api.local.issuer, "testuser", "", password)
	if err != nil {
		t.Fatal(err)
	}
	login := func(username string) *http.Cookie {
		t.Helper()
		body, _ := json.Marshal(map[string]string{"login": username, "password": password})
		r := httptest.NewRequest(http.MethodPost, "/console/api/local/login", bytes.NewReader(body))
		r.Header.Set("Content-Type", "application/json")
		r.Header.Set("Origin", api.Console.Origin)
		w := httptest.NewRecorder()
		api.ServeHTTP(w, r)
		cookies := w.Result().Cookies()
		if w.Code != 200 || len(cookies) != 1 || !cookies[0].Secure || !cookies[0].HttpOnly {
			t.Fatal("local login failed", w.Code)
		}
		return cookies[0]
	}
	config := fixtureR2()
	wrongKey := strings.Repeat("d", 64)
	emptyKey := strings.Repeat("e", 64)
	// Inject only at the outbound object transport boundary. The product
	// factory always derives its HTTPS endpoint from validated R2 inputs.
	s.r2Factory = func(input r2Settings) (ObjectStore, error) {
		if input.SecretAccessKey == wrongKey {
			return rejectedR2Probe{objects}, nil
		}
		if input.SecretAccessKey == emptyKey {
			return &testObjects{data: map[string][]byte{}}, nil
		}
		return objects, nil
	}
	adminCookie, userCookie := login("testadmin"), login("testuser")
	csrf, userCSRF := consoleCSRF(adminCookie.Value), consoleCSRF(userCookie.Value)
	call := func(action string, input any, cookie *http.Cookie, account, csrf string, status int) *httptest.ResponseRecorder {
		t.Helper()
		path := "/console/api/admin/storage" + action
		method := http.MethodGet
		var body []byte
		if input != nil {
			method = http.MethodPost
			body, _ = json.Marshal(input)
		}
		r := httptest.NewRequest(method, path, bytes.NewReader(body))
		r.AddCookie(cookie)
		r.Header.Set("X-Console-Account-ID", account)
		r.Header.Set("X-CSRF-Token", csrf)
		r.Header.Set("Origin", api.Console.Origin)
		r.Header.Set("Content-Type", "application/json")
		w := httptest.NewRecorder()
		api.ServeHTTP(w, r)
		if w.Code != status || bytes.Contains(w.Body.Bytes(), []byte(config.SecretAccessKey)) ||
			bytes.Contains(w.Body.Bytes(), []byte(config.AccessKeyID)) || bytes.Contains(w.Body.Bytes(), []byte(wrongKey)) {
			t.Fatalf("unexpected storage endpoint result: %s status %d (want %d)", action, w.Code, status)
		}
		return w
	}
	admin := func(action string, input any, status int) *httptest.ResponseRecorder {
		t.Helper()
		return call(action, input, adminCookie, actor.AccountID, csrf, status)
	}
	checkStatus := func(backend string, editable bool) {
		t.Helper()
		w := admin("", nil, 200)
		var got storageStatus
		if json.Unmarshal(w.Body.Bytes(), &got) != nil || got.Backend != backend || got.Editable != editable {
			t.Fatal("storage status differs")
		}
	}
	countSettings := func(want int) []byte {
		t.Helper()
		var count int
		if err := s.DB.QueryRow(`SELECT count(*) FROM zapime_r2_settings`).Scan(&count); err != nil || count != want {
			t.Fatal("wrong persisted settings count", err)
		}
		if want == 0 {
			return nil
		}
		var cipher []byte
		if err := s.DB.QueryRow(`SELECT encrypted_settings FROM zapime_r2_settings WHERE id=1`).Scan(&cipher); err != nil {
			t.Fatal(err)
		}
		return cipher
	}
	checkStatus("postgres", true)
	call("", nil, userCookie, user.AccountID, userCSRF, 403)
	call("/test", config, userCookie, user.AccountID, userCSRF, 403)
	call("/enable", config, adminCookie, actor.AccountID, "wrong", 403)
	call("/enable", config, adminCookie, user.AccountID, csrf, 401)
	admin("/test", map[string]string{"endpoint": "https://unsafe.example"}, 400)
	s.r2Mu.Lock()
	admin("/enable", config, 429)
	s.r2Mu.Unlock()
	legacy := &Store{DB: s.DB, Objects: objects}
	api.Store = legacy
	checkStatus("s3", false)
	admin("/enable", config, 409)
	api.Store = s
	_, device := provision(t, s)
	oldOp := operation(t)
	if _, err := s.Push(ctx, device, oldOp); err != nil {
		t.Fatal("local storage failed", err)
	}
	admin("/test", config, 200)
	countSettings(0)
	checkStatus("postgres", true)
	bad := config
	bad.SecretAccessKey = wrongKey
	admin("/enable", bad, 503)
	countSettings(0)
	admin("/enable", config, 200)
	saved := countSettings(1)
	checkStatus("r2", true)
	newOp := operation(t)
	if _, err := s.Push(ctx, device, newOp); err != nil {
		t.Fatal("external write failed", err)
	}
	var oldJSON, newJSON []byte
	if err := s.DB.QueryRow(`SELECT change FROM zapime_operations WHERE operation_id=$1`, oldOp.OperationID).Scan(&oldJSON); err != nil ||
		bytes.Contains(oldJSON, []byte("storage_version")) {
		t.Fatal("inline history rewritten", err)
	}
	if err := s.DB.QueryRow(`SELECT change FROM zapime_operations WHERE operation_id=$1`, newOp.OperationID).Scan(&newJSON); err != nil ||
		!bytes.Contains(newJSON, []byte("storage_version")) {
		t.Fatal("new operation not external", err)
	}
	bad = config
	bad.Bucket = "another-bucket"
	admin("/test", bad, 409)
	admin("/enable", bad, 409)
	bad = config
	bad.SecretAccessKey = emptyKey
	admin("/test", bad, 503)
	admin("/enable", bad, 503)
	if got := countSettings(1); !bytes.Equal(got, saved) {
		t.Fatal("failed changes modified settings")
	}
	rotated := config
	rotated.SecretAccessKey = strings.Repeat("f", 64)
	admin("/enable", rotated, 200)
	encrypted := countSettings(1)
	opened, err := api.ConsoleVault.openR2(encrypted)
	if err != nil || opened != rotated {
		t.Fatal("credential rotation failed")
	}
	restart := &Store{DB: s.DB, r2Factory: s.r2Factory}
	if err = restart.LoadObjectSettings(ctx, nil, false); !errors.Is(err, ErrConsoleKeyUnavailable) {
		t.Fatal("missing master key accepted", err)
	}
	if err = legacy.LoadObjectSettings(ctx, api.ConsoleVault, false); !errors.Is(err, errStorageLocked) {
		t.Fatal("env storage overrode persisted storage", err)
	}
	if err = restart.LoadObjectSettings(ctx, api.ConsoleVault, false); err != nil {
		t.Fatal(err)
	}
	if err = restart.CheckConfiguration(ctx); err != nil {
		t.Fatal(err)
	}
	page, err := restart.Pull(ctx, device, 0, 10)
	if err != nil || len(page.Changes) != 2 || page.Changes[0].Operation != oldOp || page.Changes[1].Operation != newOp {
		t.Fatal("mixed storage not readable after restart", err)
	}
	var archive bytes.Buffer
	if err = restart.ExportObjects(ctx, &archive); err != nil {
		t.Fatal(err)
	}
	tr := tar.NewReader(bytes.NewReader(archive.Bytes()))
	if _, err = tr.Next(); err != nil {
		t.Fatal("archive omitted R2 history", err)
	}
	restore := &testObjects{data: map[string][]byte{}}
	if err = ImportObjects(ctx, restore, bytes.NewReader(archive.Bytes())); err != nil {
		t.Fatal("archive import failed", err)
	}
	var audits int
	if err = s.DB.QueryRow(`SELECT count(*) FROM zapime_console_audit WHERE action='storage.enable'`).Scan(&audits); err != nil || audits != 2 {
		t.Fatal("successful storage changes not audited exactly once", err)
	}
}

func TestPostgresR2Console(t *testing.T) {
	exerciseR2Console(t, &testObjects{data: map[string][]byte{}})
}

func TestPostgresR2ConsoleRealObjectStorage(t *testing.T) {
	// The same HTTP and database assertions with real S3 conditional writes,
	// reads and probes against the dedicated CI MinIO instance.
	exerciseR2Console(t, liveObjects(t, "zapime-ci"))
}

func TestPostgresR2Schema8Upgrade(t *testing.T) {
	s := migrationDatabase(t)
	ctx := context.Background()
	_, device := provision(t, s)
	op := operation(t)
	if _, err := s.Push(ctx, device, op); err != nil {
		t.Fatal(err)
	}
	if _, err := s.DB.Exec(`DROP TABLE zapime_r2_settings; UPDATE zapime_schema SET version=8`); err != nil {
		t.Fatal(err)
	}
	// Existing installations start without the new table and its master
	// key only when storage is still inline or provided by the environment.
	restart := &Store{DB: s.DB}
	if err := restart.LoadObjectSettings(ctx, nil, false); err != nil {
		t.Fatal(err)
	}
	if err := restart.Migrate(ctx); err != nil {
		t.Fatal(err)
	}
	if err := restart.CheckConfiguration(ctx); err != nil {
		t.Fatal(err)
	}
	var count, version int
	if err := s.DB.QueryRow(`SELECT count(*) FROM zapime_r2_settings`).Scan(&count); err != nil || count != 0 {
		t.Fatal("migration implicitly configured object storage", err)
	}
	if err := s.DB.QueryRow(`SELECT version FROM zapime_schema`).Scan(&version); err != nil || version != 10 {
		t.Fatal("schema8 not upgraded", err)
	}
	page, err := restart.Pull(ctx, device, 0, 10)
	if err != nil || len(page.Changes) != 1 || page.Changes[0].Operation != op {
		t.Fatal("schema8 history not preserved", err)
	}
}
