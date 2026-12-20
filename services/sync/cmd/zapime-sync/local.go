// SPDX-License-Identifier: GPL-3.0-only
package main

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"os"
	"time"

	"github.com/ForceMind/ZapIME/services/sync/internal/syncapi"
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
	var created bool
	var a syncapi.LocalAccount
	if cmd == "bootstrap-local-admin" {
		var in struct {
			Username        string `json:"username"`
			Password        string `json:"password"`
			Open            bool   `json:"registration_open"`
			External        bool   `json:"oidc_enabled"`
			InitialPassword bool   `json:"initial_password"`
		}
		d := json.NewDecoder(io.LimitReader(os.Stdin, 8192))
		d.DisallowUnknownFields()
		if d.Decode(&in) != nil || d.Decode(new(any)) != io.EOF {
			return errors.New("invalid_initial_admin")
		}
		if id == "" {
			if in.InitialPassword {
				a, created, err = store.BootstrapInitialLocalAdmin(ctx, origin+"/account", in.Username, in.Password, in.Open, in.External)
			} else {
				a, err = store.BootstrapLocalAdmin(ctx, origin+"/account", in.Username, in.Password, in.Open, in.External)
			}
			if err != nil {
				return errors.New("local_admin_setup_failed")
			}
			id = a.AccountID
		}
	} else if cmd == "reissue-local-admin" {
		var in struct {
			AccountID       string `json:"account_id"`
			CredentialEpoch int64  `json:"credential_epoch"`
			Password        string `json:"password"`
		}
		d := json.NewDecoder(io.LimitReader(os.Stdin, 8192))
		d.DisallowUnknownFields()
		if d.Decode(&in) != nil || d.Decode(new(any)) != io.EOF {
			return errors.New("invalid_initial_admin")
		}
		a, err = store.ReissueInitialLocalAdmin(ctx, origin+"/account", in.AccountID, in.CredentialEpoch, in.Password)
		if err != nil {
			return errors.New("local_admin_reissue_failed")
		}
		id = a.AccountID
	}
	if id != "" && a.AccountID == "" {
		a, err = store.LocalAccountByID(ctx, id)
		if err != nil {
			return errors.New("admin_status_failed")
		}
	}
	reply := map[string]any{"ready": id != "", "account_id": id, "initial_password": a.InitialPassword}
	if a.InitialPassword {
		reply["username"] = a.Username
		reply["credential_epoch"] = a.Epoch
	}
	if cmd == "bootstrap-local-admin" {
		reply["created"] = created
	}
	return json.NewEncoder(os.Stdout).Encode(reply)
}
