package kvm

import (
	"crypto/hmac"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"io"
	"net/http"
	"slices"

	"github.com/gin-gonic/gin"
)

// Over plain HTTP, a client can't tell this JetKVM from whatever else has its
// address on another network, and would hand it the token. So it may first ask
// for a proof that only a device with that token's hash can give (D24). The
// client knows the token, so it can check the proof, and the token stays
// unsent until then.

const (
	apiProofContext    = "jetkvm-token-proof-v1"
	apiProofNonceBytes = 32
	apiProofMaxBody    = 1024
)

// apiTokenProof is what the holder of a token compares: the key is the
// SHA-256 hash of the token, which the JetKVM stores.
func apiTokenProof(tokenHash []byte, tokenID string, nonce []byte) []byte {
	mac := hmac.New(sha256.New, tokenHash)
	mac.Write([]byte(apiProofContext + "\n" + tokenID + "\n"))
	mac.Write(nonce)
	return mac.Sum(nil)
}

// apiTokenHashByID is the stored hash of a token that works now.
func apiTokenHashByID(id string) ([]byte, *apiError) {
	ensureConfigLoaded()
	apiAccessMu.Lock()
	defer apiAccessMu.Unlock()
	if !config.APIAccess.Enabled {
		return nil, apiDisabledError()
	}
	index := slices.IndexFunc(config.APIAccess.Tokens, func(t APIToken) bool { return t.ID == id })
	if index < 0 {
		return nil, apiRevokedError()
	}
	token := config.APIAccess.Tokens[index]
	if apiErr := apiExpiredError(&token, apiNow()); apiErr != nil {
		return nil, apiErr
	}
	hash, err := hex.DecodeString(token.Hash)
	if err != nil || len(hash) != sha256.Size {
		return nil, apiRevokedError()
	}
	return hash, nil
}

func handleAPIProof(c *gin.Context) {
	var request struct {
		Token string `json:"token"`
		Nonce string `json:"nonce"`
	}
	body, err := io.ReadAll(http.MaxBytesReader(c.Writer, c.Request.Body, apiProofMaxBody))
	if err == nil {
		err = json.Unmarshal(body, &request)
	}
	nonce, nonceErr := hex.DecodeString(request.Nonce)
	if err != nil || request.Token == "" || nonceErr != nil || len(nonce) != apiProofNonceBytes {
		writeAPIError(c, nil, &apiError{Status: http.StatusBadRequest, Code: -32602, Message: "Send the ID of a token as token, and 32 random bytes in hexadecimal digits as nonce."})
		return
	}
	hash, apiErr := apiTokenHashByID(request.Token)
	if apiErr != nil {
		writeAPIError(c, nil, apiErr)
		return
	}
	c.JSON(http.StatusOK, gin.H{"proof": hex.EncodeToString(apiTokenProof(hash, request.Token, nonce))})
}
