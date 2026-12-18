// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"context"
	"encoding/json"
	"errors"
	"github.com/ForceMind/ZapIME/services/sync/internal/syncapi"
	"io"
	"os"
	"time"
)

func localAdmin(store *syncapi.Store, cmd string) error {
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	origin := os.Getenv("ZAPIME_CONSOLE_ORIGIN")
	if os.Getenv("ZAPIME_BUILTIN_ACCOUNTS") != "1" || !syncapi.ValidLocalOrigin(origin) {
		return errors.New("invalid_local_configuration")
	}
	id, err := store.LocalAdminStatus(ctx)
	if err != nil {
		return errors.New("admin_status_failed")
	}
	if cmd == "bootstrap-local-admin" {
		var in struct {
			Username string `json:"username"`
			Password string `json:"password"`
			Open     bool   `json:"registration_open"`
			External bool   `json:"oidc_enabled"`
		}
		d := json.NewDecoder(io.LimitReader(os.Stdin, 8192))
		d.DisallowUnknownFields()
		if d.Decode(&in) != nil || d.Decode(new(any)) != io.EOF {
			return errors.New("invalid_initial_admin")
		}
		if id == "" {
			a, e := store.BootstrapLocalAdmin(ctx, origin+"/account", in.Username, in.Password, in.Open, in.External)
			if e != nil {
				return errors.New("local_admin_setup_failed")
			}
			id = a.AccountID
		}
	}
	return json.NewEncoder(os.Stdout).Encode(map[string]any{"ready": id != "", "account_id": id})
}
