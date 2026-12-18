// SPDX-License-Identifier: GPL-3.0-only
package oidcauth

import (
	"crypto/rand"
	"crypto/rsa"
	"encoding/base64"
	"github.com/go-jose/go-jose/v4"
	"github.com/go-jose/go-jose/v4/jwt"
	"time"
)

// LocalIssuer owns a process-only signing key. Restart invalidates outstanding
// browser exchanges, never persisted device credentials. External keys cannot
// issue local identities even when administrators enable both login paths.
type LocalIssuer struct {
	signer   jose.Signer
	verifier Verifier
}

func NewLocalIssuer(origin string) (*LocalIssuer, error) {
	policy := AccessPolicy{Issuer: origin + "/account", Audience: origin, ClientID: "zapime-native", Scope: enrollmentScope, MaxLifetime: 5 * time.Minute}
	if !policy.valid() {
		return nil, ErrConfiguration
	}
	k, e := rsa.GenerateKey(rand.Reader, 3072)
	if e != nil {
		return nil, e
	}
	signer, e := jose.NewSigner(jose.SigningKey{Algorithm: jose.RS256, Key: k}, (&jose.SignerOptions{}).WithType("at+jwt").WithHeader("kid", "local"))
	if e != nil {
		return nil, e
	}
	return &LocalIssuer{signer, Verifier{policy, jose.JSONWebKeySet{Keys: []jose.JSONWebKey{{Key: &k.PublicKey, KeyID: "local", Use: "sig", Algorithm: "RS256"}}}}}, nil
}
func (l *LocalIssuer) Issue(id string, epoch int64, auth time.Time) (string, error) {
	nonce := make([]byte, 32)
	if _, e := rand.Read(nonce); e != nil {
		return "", e
	}
	now := time.Now()
	p := l.verifier.policy
	if !ValidSubject(p.Issuer, id) || auth.After(now) || now.Sub(auth) > 2*time.Minute {
		return "", ErrInvalidAccessToken
	}
	claims := map[string]any{"iss": p.Issuer, "sub": id, "aud": p.Audience, "jti": base64.RawURLEncoding.EncodeToString(nonce), "iat": now.Unix(), "auth_time": auth.Unix(), "exp": now.Add(4 * time.Minute).Unix(), "client_id": p.ClientID, "scope": enrollmentScope, "credential_epoch": epoch}
	return jwt.Signed(l.signer).Claims(claims).Serialize()
}
func (l *LocalIssuer) Verify(token string, now time.Time) (Subject, error) {
	proof, e := l.verifier.Verify(token, now)
	if e == nil {
		proof.local = true
	}
	return proof, e
}
func (s Subject) LocalEpoch() (int64, bool) { return s.epoch, s.local }
func (v *Verifier) Issuer() string          { return v.policy.Issuer }
