// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
)

func TestInstallingAndMaintenanceAreIndependent(t *testing.T) {
	root := t.TempDir()
	installing, frozen := filepath.Join(root, "installing"), filepath.Join(root, "frozen")
	const probe = "/.well-known/zapime-deploy/0123456789abcdef0123456789abcdef"
	handler := deploymentHandler(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { w.WriteHeader(200) }), probe, frozen)
	check := func(method, path string, want int) {
		t.Helper()
		w := httptest.NewRecorder()
		handler.ServeHTTP(w, httptest.NewRequest(method, path, nil))
		if w.Code != want || (want != 200 && w.Header().Get("Cache-Control") != "no-store") {
			t.Fatalf("%s %s got %d", method, path, w.Code)
		}
	}
	if err := os.WriteFile(installing, nil, 0600); err != nil {
		t.Fatal(err)
	}
	check("GET", probe, 204)
	check("GET", "/healthz", 200)
	for _, path := range []string{probe + "?x", probe + "0", "/console/", "/console/admin/", "/console/api/local/native-config", "/v1/changes"} {
		check("GET", path, 503)
	}
	for _, path := range []string{"/healthz", probe, "/console/api/local/native-register", "/v1/changes"} {
		check("POST", path, 503)
	}
	if err := os.WriteFile(frozen, nil, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(installing); err != nil {
		t.Fatal(err)
	}
	check("GET", "/console/", 503)
	if err := os.Remove(frozen); err != nil {
		t.Fatal(err)
	}
	check("GET", "/console/", 200)
}
