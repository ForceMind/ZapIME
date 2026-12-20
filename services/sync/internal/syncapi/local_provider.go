// SPDX-License-Identifier: GPL-3.0-only
package syncapi

import (
	"context"
	"crypto/subtle"
	"encoding/base64"
	"encoding/json"
	"github.com/ForceMind/ZapIME/services/sync/internal/oidcauth"
	"mime"
	"net/http"
	"net/url"
	"os"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"
)

const nativeClient = "zapime-native"
const browserNonce = "__Host-zapime-flow"

var nativeID = regexp.MustCompile("^[A-Za-z0-9_-]{43}$")
var verifierID = regexp.MustCompile("^[A-Za-z0-9._~-]{43,128}$")

type authFlow struct {
	client, callback, state, challenge, browser, subject string
	epoch                                                int64
	deadline, auth                                       time.Time
}
type localProvider struct {
	issuer           string
	links            []byte
	signer           *oidcauth.LocalIssuer
	mu               sync.Mutex
	flows            map[string]authFlow
	mailURL, mailKey string
}

func ValidLocalOrigin(origin string) bool {
	u, e := url.Parse(origin)
	return e == nil && consoleHTTPS(origin) && u.Path == "" && !strings.Contains(origin, "#") && origin == "https://"+u.Host
}
func (api *API) EnableLocalAccounts() error {
	if api.Console == nil || api.ConsoleVault == nil || !ValidLocalOrigin(api.Console.Origin) {
		return oidcauth.ErrConfiguration
	}
	origin := api.Console.Origin
	l := &localProvider{issuer: origin + "/account", flows: make(map[string]authFlow), mailURL: os.Getenv("ZAPIME_LOCAL_MAIL_ENDPOINT"), mailKey: os.Getenv("ZAPIME_LOCAL_MAIL_TOKEN")}
	if (l.mailURL == "") != (l.mailKey == "") || (l.mailURL != "" && !consoleHTTPS(l.mailURL)) || (api.oidc != nil && api.oidc.Issuer() == l.issuer) {
		return oidcauth.ErrConfiguration
	}
	var e error
	if path := os.Getenv("ZAPIME_ASSETLINKS_FILE"); path != "" {
		raw, err := os.ReadFile(path)
		var statements []json.RawMessage
		if err != nil || len(raw) > 65536 || json.Unmarshal(raw, &statements) != nil || statements == nil {
			return oidcauth.ErrConfiguration
		}
		if len(statements) > 0 {
			l.links = raw
		}
	}
	l.signer, e = oidcauth.NewLocalIssuer(origin)
	if e != nil {
		return e
	}
	api.local = l
	return nil
}
func (api *API) externalOn(ctx context.Context) bool {
	if api.oidc == nil {
		return false
	}
	if api.local == nil {
		return true
	}
	on, e := api.Store.LocalOIDCEnabled(ctx)
	return e == nil && on
}
func (api *API) verifyExternal(ctx context.Context, token string, now time.Time) (oidcauth.Subject, error) {
	if !api.externalOn(ctx) {
		return oidcauth.Subject{}, ErrUnauthorized
	}
	return api.oidc.Verify(token, now)
}
func (api *API) verifyLogin(ctx context.Context, token string, now time.Time) (oidcauth.Subject, error) {
	if api.local != nil {
		if proof, e := api.local.signer.Verify(token, now); e == nil {
			iss, id, _, _ := proof.Claims()
			epoch, _ := proof.LocalEpoch()
			return proof, api.Store.CheckLocalEpoch(ctx, iss, id, epoch)
		}
	}
	return api.verifyExternal(ctx, token, now)
}

// Browser handles and redemption codes have distinct domains. Keep both
// short-lived and bounded. A restart safely cancels unfinished sign-ins.
func (l *localProvider) put(prefix string, f authFlow) (string, error) {
	id, e := randomConsoleSecret()
	if e != nil {
		return "", e
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	now := time.Now()
	for k, entry := range l.flows {
		if !now.Before(entry.deadline) {
			delete(l.flows, k)
		}
	}
	if len(l.flows) >= 2048 {
		return "", ErrLimit
	}
	l.flows[prefix+id] = f
	return id, nil
}
func (l *localProvider) get(prefix, id, browser string, consume bool) (authFlow, bool) {
	l.mu.Lock()
	defer l.mu.Unlock()
	key := prefix + id
	f, ok := l.flows[key]
	if !ok || !time.Now().Before(f.deadline) || subtle.ConstantTimeCompare([]byte(browser), []byte(f.browser)) != 1 {
		return authFlow{}, false
	}
	if consume {
		delete(l.flows, key)
	}
	return f, true
}
func (l *localProvider) browserFlow(r *http.Request, id string, consume bool) (authFlow, bool) {
	c, e := r.Cookie(browserNonce)
	if e != nil || !nativeID.MatchString(c.Value) {
		return authFlow{}, false
	}
	return l.get("request:", id, c.Value, consume)
}
func nativePlatform(origin, callback string) string {
	if callback == origin+"/account-login/callback" {
		return "android"
	}
	u, e := url.Parse(callback)
	if e != nil {
		return ""
	}
	n, e := strconv.Atoi(u.Port())
	if e == nil && n >= 1024 && n <= 65535 && callback == "http://127.0.0.1:"+strconv.Itoa(n)+"/callback" {
		return "windows"
	}
	return ""
}
func nativeParams(q url.Values, keys string) bool {
	if len(q) != len(strings.Fields(keys)) {
		return false
	}
	for _, k := range strings.Fields(keys) {
		if len(q[k]) != 1 || q.Get(k) == "" {
			return false
		}
	}
	return true
}
func (api *API) authorizeNative(w http.ResponseWriter, r *http.Request) {
	q, e := url.ParseQuery(r.URL.RawQuery)
	keys := "response_type client_id redirect_uri scope resource state code_challenge_method code_challenge"
	if q.Get("prompt") == "login" && q.Get("max_age") == "0" {
		keys += " prompt max_age"
	}
	origin := api.Console.Origin
	f := authFlow{callback: q.Get("redirect_uri"), state: q.Get("state"), challenge: q.Get("code_challenge"), deadline: time.Now().Add(5 * time.Minute)}
	f.client = nativePlatform(origin, f.callback)
	if e != nil || r.Method != "GET" || !consoleNoBody(r) || !nativeParams(q, keys) || q.Get("response_type") != "code" || q.Get("client_id") != nativeClient || q.Get("scope") != "openid zapime.device_enrollment" || q.Get("resource") != origin || q.Get("code_challenge_method") != "S256" || f.client == "" || !nativeID.MatchString(f.state) || !nativeID.MatchString(f.challenge) {
		failure(w, ErrInvalid)
		return
	}
	f.browser, e = randomConsoleSecret()
	if e != nil {
		failure(w, e)
		return
	}
	id, e := api.local.put("request:", f)
	if e != nil {
		failure(w, e)
		return
	}
	consoleSetCookie(w, browserNonce, f.browser, 300)
	http.Redirect(w, r, "/console/?request="+id, http.StatusSeeOther)
}
func (api *API) tokenNative(ctx context.Context, w http.ResponseWriter, r *http.Request) {
	r.Body = http.MaxBytesReader(w, r.Body, 4096)
	typ, _, e := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if e != nil || typ != "application/x-www-form-urlencoded" || r.Method != "POST" || r.URL.RawQuery != "" || r.ParseForm() != nil {
		failure(w, ErrInvalid)
		return
	}
	q := r.PostForm
	if !nativeParams(q, "grant_type code redirect_uri client_id resource code_verifier") || q.Get("grant_type") != "authorization_code" || q.Get("client_id") != nativeClient || q.Get("resource") != api.Console.Origin || !verifierID.MatchString(q.Get("code_verifier")) {
		failure(w, ErrInvalid)
		return
	}
	f, ok := api.local.get("code:", q.Get("code"), "", true)
	challenge := base64.RawURLEncoding.EncodeToString(consoleHash(q.Get("code_verifier")))
	if !ok || f.callback != q.Get("redirect_uri") || subtle.ConstantTimeCompare([]byte(challenge), []byte(f.challenge)) != 1 || api.Store.CheckLocalEpoch(ctx, api.local.issuer, f.subject, f.epoch) != nil {
		write(w, 400, map[string]string{"error": "invalid_grant"})
		return
	}
	api.writeNativeIdentity(w, f.subject, f.epoch, f.auth)
}

func (api *API) writeNativeIdentity(w http.ResponseWriter, subject string, epoch int64, auth time.Time) {
	token, e := api.local.signer.Issue(subject, epoch, auth)
	if e != nil {
		failure(w, e)
		return
	}
	write(w, 200, map[string]any{"access_token": token, "token_type": "Bearer", "expires_in": 240, "scope": "openid zapime.device_enrollment"})
}
func (api *API) finishLocal(ctx context.Context, w http.ResponseWriter, r *http.Request, id string, a LocalAccount) error {
	if a.InitialPassword {
		return ErrUnauthorized
	}
	now := time.Now()
	if id != "" {
		f, ok := api.local.browserFlow(r, id, true)
		if !ok {
			return ErrUnauthorized
		}
		f.browser = ""
		f.subject = a.Subject
		f.epoch = a.Epoch
		f.auth = now
		f.deadline = now.Add(90 * time.Second)
		code, e := api.local.put("code:", f)
		if e != nil {
			return e
		}
		consoleSetCookie(w, browserNonce, "", -1)
		write(w, 200, map[string]any{"ok": true, "redirect": f.callback + "?code=" + code + "&state=" + f.state})
		return nil
	}
	token, e := api.local.signer.Issue(a.Subject, a.Epoch, now)
	if e != nil {
		return e
	}
	proof, e := api.local.signer.Verify(token, time.Now())
	if e != nil {
		return e
	}
	session, e := api.Store.createConsoleSession(ctx, proof)
	if e != nil {
		return e
	}
	consoleSetCookie(w, consoleCookie, session, 1800)
	write(w, 200, map[string]bool{"ok": true})
	return nil
}
