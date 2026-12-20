// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"io"
	"mime"
	"net"
	"net/http"
	"strings"
	"time"
)

type localInput struct {
	Login        string `json:"login"`
	Username     string `json:"username"`
	Password     string `json:"password"`
	Email        string `json:"email"`
	NewPassword  string `json:"new_password"`
	Request      string `json:"request"`
	Token        string `json:"token"`
	Account      string `json:"account_id"`
	Device       string `json:"device_id"`
	Registration *bool  `json:"registration_open"`
	External     *bool  `json:"oidc_enabled"`
}

// Native registration must not create a browser session. Login grants only
// a short-lived identity; device enrollment still requires a separate request.
func (api *API) nativePassword(ctx context.Context, w http.ResponseWriter, op string, dec *json.Decoder, source string) error {
	if op == "native-register" {
		var in struct {
			Username string `json:"username"`
			Password string `json:"password"`
			Email    string `json:"email"`
		}
		if dec.Decode(&in) != nil || dec.Decode(new(any)) != io.EOF {
			return ErrInvalid
		}
		if err := api.Store.LimitLocalOperation(ctx, "register", source); err != nil {
			return err
		}
		if _, err := api.Store.RegisterLocalAccount(ctx, api.local.issuer, in.Username, in.Email, in.Password); err != nil {
			return err
		}
		write(w, 200, map[string]bool{"ok": true})
		return nil
	}
	var in struct {
		Login    string `json:"login"`
		Password string `json:"password"`
	}
	if dec.Decode(&in) != nil || dec.Decode(new(any)) != io.EOF {
		return ErrInvalid
	}
	a, err := api.Store.AuthenticateLocal(ctx, api.local.issuer, in.Login, in.Password, source)
	if err != nil {
		return err
	}
	api.writeNativeIdentity(w, a.Subject, a.Epoch, time.Now())
	return nil
}

func localRequestSource(r *http.Request) string {
	host, _, e := net.SplitHostPort(r.RemoteAddr)
	if e != nil {
		return "unknown"
	}
	return host
}
func (api *API) serveLocal(ctx context.Context, w http.ResponseWriter, r *http.Request) bool {
	switch r.URL.Path {
	case "/console/auth/authorize":
		api.authorizeNative(w, r)
		return true
	case "/console/auth/token":
		api.tokenNative(ctx, w, r)
		return true
	case "/console/auth/login", "/console/auth/callback":
		if !api.externalOn(ctx) {
			failure(w, ErrForbidden)
			return true
		}
	}
	const prefix = "/console/api/local/"
	if !strings.HasPrefix(r.URL.Path, prefix) {
		return false
	}
	op := strings.TrimPrefix(r.URL.Path, prefix)
	err := api.localRequest(ctx, w, r, op)
	if errors.Is(err, ErrLimit) && (strings.HasPrefix(op, "native-") || op == "forgot") {
		w.Header().Set("Retry-After", "600")
	}
	if errors.Is(err, ErrLocalUsernameTaken) || errors.Is(err, ErrLocalEmailTaken) {
		write(w, 409, map[string]string{"error": err.Error()})
	} else if err != nil {
		failure(w, err)
	}
	return true
}
func (api *API) localRequest(ctx context.Context, w http.ResponseWriter, r *http.Request, op string) error {
	l, s := api.local, api.Store
	if op == "native-config" {
		if r.Method != "GET" || r.URL.RawQuery != "" || r.ContentLength != 0 {
			return ErrInvalid
		}
		open, err := s.LocalRegistrationEnabled(ctx)
		if err != nil {
			return err
		}
		write(w, 200, map[string]any{"origin": api.Console.Origin, "protocol": 1, "registration_open": open, "mail_enabled": l.mailURL != "", "oidc_enabled": api.externalOn(ctx)})
		return nil
	}
	if op == "config" && r.Method == "GET" {
		client := ""
		if r.URL.RawQuery != "" {
			q := r.URL.Query()
			if len(q) != 1 || len(q["request"]) != 1 {
				return ErrInvalid
			}
			f, ok := l.browserFlow(r, q.Get("request"), false)
			if !ok {
				return ErrUnauthorized
			}
			client = f.client
		}
		open, e := s.LocalRegistrationEnabled(ctx)
		if e != nil {
			return e
		}
		write(w, 200, map[string]any{"enabled": true, "registration_open": open, "oidc_available": api.oidc != nil, "oidc_enabled": api.externalOn(ctx), "mail_enabled": l.mailURL != "", "client": client})
		return nil
	}
	if op == "devices" && r.Method == "GET" {
		actor, e := api.consoleActor(ctx, w, r, false)
		if e != nil {
			return e
		}
		return api.localDevices(ctx, w, actor, r.URL.Query().Get("account_id"), "")
	}
	typ, _, e := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if r.Method != "POST" || r.URL.RawQuery != "" || len(r.Header.Values("Origin")) != 1 || r.Header.Get("Origin") != api.Console.Origin || e != nil || typ != "application/json" {
		return ErrInvalid
	}
	r.Body = http.MaxBytesReader(w, r.Body, 8192)
	dec := json.NewDecoder(r.Body)
	dec.DisallowUnknownFields()
	if op == "native-login" || op == "native-register" {
		return api.nativePassword(ctx, w, op, dec, localRequestSource(r))
	}
	var in localInput
	if dec.Decode(&in) != nil || dec.Decode(new(any)) != io.EOF {
		return ErrInvalid
	}
	source := localRequestSource(r)
	if op == "verify" || op == "reset" {
		if e = s.LimitLocalOperation(ctx, "consume", source); e != nil {
			return e
		}
	}
	reply := map[string]any{"ok": true}
	switch op {
	case "login", "register":
		if in.Request != "" {
			if _, ok := l.browserFlow(r, in.Request, false); !ok {
				return ErrUnauthorized
			}
		}
		var a LocalAccount
		if op == "register" {
			if e = s.LimitLocalOperation(ctx, "register", source); e != nil {
				return e
			}
			a, e = s.RegisterLocalAccount(ctx, l.issuer, in.Username, in.Email, in.Password)
		} else {
			a, e = s.authenticateLocal(ctx, l.issuer, in.Login, in.Password, source)
		}
		if e != nil {
			return e
		}
		if a.InitialPassword {
			if op != "login" || in.Request != "" {
				return ErrUnauthorized
			}
			// The initial password only proves access to the first-change
			// screen. It may not create a session or a device login proof.
			write(w, 200, map[string]any{"ok": true, "initial_password": true, "username": a.Username})
			return nil
		}
		return api.finishLocal(ctx, w, r, in.Request, a)
	case "complete-initial":
		e = s.CompleteInitialLocalAdmin(ctx, l.issuer, in.Login, in.Username, in.Password, in.NewPassword, source)
	case "forgot":
		if l.mailURL == "" {
			return ErrForbidden
		}
		email, token, err := s.IssueLocalForgot(ctx, l.issuer, in.Login, source)
		if err != nil {
			return err
		}
		if token != "" {
			api.queueLocalMail("reset", email, token)
		}
	case "reset":
		e = s.ConsumeLocalPasswordReset(ctx, in.Token, in.Password)
	case "verify":
		e = s.ConsumeLocalEmailVerification(ctx, in.Token)
	default:
		actor, err := api.consoleActor(ctx, w, r, true)
		if err != nil {
			return err
		}
		if actor.Issuer != l.issuer {
			return ErrForbidden
		}
		switch op {
		case "change":
			e = s.ChangeLocalPassword(ctx, actor.AccountID, in.Password, in.NewPassword, source)
			if e == nil {
				consoleSetCookie(w, consoleCookie, "", -1)
			}
		case "admin-credentials":
			e = s.ChangeLocalAdminCredentials(ctx, actor, in.Username, in.Password, in.NewPassword, source)
			if e == nil {
				consoleSetCookie(w, consoleCookie, "", -1)
			}
		case "send-verification":
			if l.mailURL == "" {
				return ErrForbidden
			}
			email, token, err := s.IssueLocalEmailVerification(ctx, actor.AccountID)
			if err != nil {
				return err
			}
			if !api.queueLocalMail("verify", email, token) {
				return ErrLimit
			}
		default:
			if !actor.Admin && !(op == "signout" && actor.AccountID == in.Account) {
				return ErrForbidden
			}
			if err = api.confirmPassword(ctx, r, actor, in.Password); err != nil {
				return err
			}
			var token string
			switch op {
			case "settings":
				if in.Registration == nil || in.External == nil || (*in.External && api.oidc == nil) {
					return ErrInvalid
				}
				e = s.SetLocalRegistration(ctx, actor, *in.Registration, *in.External)
			case "create":
				_, token, e = s.LocalAdminCreate(ctx, actor, l.issuer, in.Username, in.Email)
			case "reset-user":
				token, e = s.LocalAdminReset(ctx, actor, in.Account)
			case "signout":
				if !validID(in.Device) {
					return ErrInvalid
				}
				return api.localDevices(ctx, w, actor, in.Account, in.Device)
			default:
				return ErrInvalid
			}
			if token != "" {
				reply["reset_url"] = api.Console.Origin + "/console/#reset=" + token
			}
		}
	}
	if e != nil {
		return e
	}
	write(w, 200, reply)
	return nil
}
func (api *API) confirmPassword(ctx context.Context, r *http.Request, actor ConsoleActor, password string) error {
	a, e := api.Store.LocalAccountByID(ctx, actor.AccountID)
	if e != nil {
		return ErrUnauthorized
	}
	proof, e := api.Store.AuthenticateLocal(ctx, api.local.issuer, a.Username, password, localRequestSource(r))
	if e != nil {
		return e
	}
	if proof.AccountID != actor.AccountID || proof.Issuer != actor.Issuer {
		return ErrUnauthorized
	}
	return nil
}
func (api *API) localDevices(ctx context.Context, w http.ResponseWriter, actor ConsoleActor, account, device string) error {
	if !validID(account) || !(actor.Admin || actor.AccountID == account) {
		return ErrForbidden
	}
	tx, _, e := api.consoleLock(ctx, actor, account, false)
	if e != nil {
		return e
	}
	defer tx.Rollback()
	result := map[string]any{"ok": true}
	action := "devices.list"
	if device == "" {
		rows, err := tx.QueryContext(ctx, `SELECT id::text,name,role,expires_at,revoked_at FROM zapime_devices WHERE account_id=$1 ORDER BY expires_at DESC LIMIT 250`, account)
		if err != nil {
			return err
		}
		var list = []Device{}
		for rows.Next() {
			var d Device
			if err = rows.Scan(&d.ID, &d.Name, &d.Role, &d.ExpiresAt, &d.RevokedAt); err != nil {
				rows.Close()
				return err
			}
			list = append(list, d)
		}
		rows.Close()
		if err = rows.Err(); err != nil {
			return err
		}
		result["devices"] = list
	} else {
		if device == actor.Device.DeviceID {
			return ErrForbidden
		}
		action = "devices.signout"
		res, err := tx.ExecContext(ctx, `UPDATE zapime_devices SET revoked_at=coalesce(revoked_at,now()) WHERE id=$1 AND account_id=$2 AND role='member'`, device, account)
		if err != nil {
			return err
		}
		if n, err := res.RowsAffected(); err != nil || n != 1 {
			return ErrForbidden
		}
		if _, err = tx.ExecContext(ctx, `DELETE FROM zapime_console_sessions WHERE device_id=$1 AND account_id=$2`, device, account); err != nil {
			return err
		}
	}
	if e = consoleAuditTx(ctx, tx, actor, account, action); e != nil {
		return e
	}
	if e = tx.Commit(); e != nil {
		return e
	}
	write(w, 200, result)
	return nil
}

// Never accept an endpoint from the account holder. Bound delivery concurrency
// and keep reset capability in a fragment, outside HTTP requests and logs.
var mailSlots = make(chan struct{}, 8)

func (api *API) queueLocalMail(kind, email, token string) bool {
	select {
	case mailSlots <- struct{}{}:
	default:
		return false
	}
	go func() {
		defer func() { <-mailSlots }()
		payload, _ := json.Marshal(map[string]string{"to": email, "purpose": kind, "url": api.Console.Origin + "/console/#" + kind + "=" + token})
		defer clear(payload)
		req, e := http.NewRequest("POST", api.local.mailURL, bytes.NewReader(payload))
		if e != nil {
			return
		}
		req.Header.Set("Authorization", "Bearer "+api.local.mailKey)
		req.Header.Set("Content-Type", "application/json")
		client := http.Client{Timeout: 8 * time.Second, CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
		res, e := client.Do(req)
		if e == nil {
			res.Body.Close()
		}
	}()
	return true
}
