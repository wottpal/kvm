// Package webguard tells web browsers from native clients, for the device's
// switch that turns browser access off (FORK.md D16). It is plain Go, so it
// builds and tests on any host.
package webguard

import (
	"net/http"
	"strings"
)

// IsBrowser reports whether r comes from a web browser (D16). Browsers send
// Origin or Sec-Fetch-Site with what a page sends, and every browser's
// User-Agent starts with "Mozilla/", which is all a navigation over plain
// HTTP carries. Native clients (the BlitzKVM engine, curl, URLSession) send
// none of them. Firefox lets a page set User-Agent on requests to its own
// origin, but no page can drop Origin, which every WebSocket handshake and
// POST carries: what starts a session or changes state is always caught.
func IsBrowser(r *http.Request) bool {
	return r.Header.Get("Origin") != "" || r.Header.Get("Sec-Fetch-Site") != "" ||
		strings.HasPrefix(r.Header.Get("User-Agent"), "Mozilla/")
}
