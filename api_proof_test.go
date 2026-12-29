package kvm

import (
	"bytes"
	"crypto/hmac"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func (at *apiAccessTest) proof(body string) (int, string) {
	at.t.Helper()
	request := httptest.NewRequest(http.MethodPost, "http://example.com/api/proof", strings.NewReader(body))
	recorder := httptest.NewRecorder()
	at.router.ServeHTTP(recorder, request)
	var answer struct {
		Proof string `json:"proof"`
	}
	_ = json.Unmarshal(recorder.Body.Bytes(), &answer)
	return recorder.Code, answer.Proof
}

func proofRequest(id, nonce string) string { return `{"token":"` + id + `","nonce":"` + nonce + `"}` }

// The client's side, from the token alone.
func expectedProof(t *testing.T, secret, id, nonce string) string {
	t.Helper()
	raw, err := hex.DecodeString(nonce)
	if err != nil {
		t.Fatal(err)
	}
	key := sha256.Sum256([]byte(secret))
	mac := hmac.New(sha256.New, key[:])
	mac.Write([]byte("jetkvm-token-proof-v1\n" + id + "\n"))
	mac.Write(raw)
	return hex.EncodeToString(mac.Sum(nil))
}

func TestProofShowsThatTheDeviceKnowsTheToken(t *testing.T) {
	at := setupAPIAccessTest(t)
	created, err := rpcCreateAPIToken("agent", "control", "other", 0)
	if err != nil {
		t.Fatal(err)
	}
	other, err := rpcCreateAPIToken("other", "admin", "other", 0)
	if err != nil {
		t.Fatal(err)
	}
	nonce := hex.EncodeToString(bytes.Repeat([]byte{7}, 32))

	code, proof := at.proof(proofRequest(created.ID, nonce))
	if code != http.StatusOK || proof != expectedProof(t, created.Token, created.ID, nonce) {
		t.Fatalf("got %d %q", code, proof)
	}
	// Another nonce or another token gives another proof.
	if _, again := at.proof(proofRequest(created.ID, hex.EncodeToString(bytes.Repeat([]byte{8}, 32)))); again == "" || again == proof {
		t.Fatalf("the nonce doesn't change the proof: %q", again)
	}
	if _, theirs := at.proof(proofRequest(other.ID, nonce)); theirs == "" || theirs == proof {
		t.Fatalf("the token doesn't change the proof: %q", theirs)
	}
	// A proof isn't a use of the token.
	if used := rpcGetAPIAccess().Tokens[0].LastUsedAt; used != nil {
		t.Fatalf("last used %v", used)
	}
}

func TestProofOnlyForATokenThatWorks(t *testing.T) {
	at := setupAPIAccessTest(t)
	created, err := rpcCreateAPIToken("agent", "view", "other", 1)
	if err != nil {
		t.Fatal(err)
	}
	nonce := strings.Repeat("ab", 32)
	request := proofRequest(created.ID, nonce)
	if code, _ := at.proof(request); code != http.StatusOK {
		t.Fatalf("got %d", code)
	}
	for name, body := range map[string]string{
		"no body":      "",
		"no token":     `{"nonce":"` + nonce + `"}`,
		"short nonce":  proofRequest(created.ID, "abcd"),
		"long nonce":   proofRequest(created.ID, nonce+"ab"),
		"not a nonce":  proofRequest(created.ID, strings.Repeat("zz", 32)),
		"endless body": request + strings.Repeat(" ", apiProofMaxBody),
	} {
		if code, proof := at.proof(body); code != http.StatusBadRequest || proof != "" {
			t.Errorf("%s: got %d %q", name, code, proof)
		}
	}
	if code, proof := at.proof(proofRequest("0000000000000000", nonce)); code != http.StatusUnauthorized || proof != "" {
		t.Errorf("unknown token: got %d %q", code, proof)
	}
	at.now = at.now.Add(25 * time.Hour)
	if code, proof := at.proof(request); code != http.StatusUnauthorized || proof != "" {
		t.Errorf("expired token: got %d %q", code, proof)
	}
	at.now = at.now.Add(-25 * time.Hour)
	config.APIAccess.Enabled = false
	if code, proof := at.proof(request); code != http.StatusForbidden || proof != "" {
		t.Errorf("access off: got %d %q", code, proof)
	}
	config.APIAccess.Enabled = true
	if err := rpcRevokeAPIToken(created.ID); err != nil {
		t.Fatal(err)
	}
	if code, proof := at.proof(request); code != http.StatusUnauthorized || proof != "" {
		t.Errorf("revoked token: got %d %q", code, proof)
	}
}

// BlitzKVM's tests have the same values (AgentRouteTests.testProofValue).
func TestProofValue(t *testing.T) {
	key := sha256.Sum256([]byte("jk_test"))
	got := hex.EncodeToString(apiTokenProof(key[:], "0123456789abcdef", bytes.Repeat([]byte{7}, 32)))
	if want := "471d277a1c893f665d8b7d24207c7b16c48b36df5918c8a28382c06e4458d2f9"; got != want {
		t.Fatalf("got %s, want %s", got, want)
	}
}
