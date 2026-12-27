package websecure

import (
	"bytes"
	"crypto/ecdsa"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"fmt"
	"math/big"
	"net"
	"os"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/rs/zerolog"
)

func newTestSigner(t *testing.T) (*SelfSigner, string) {
	t.Helper()
	dir := t.TempDir()
	store := NewCertStore(dir, nil)
	store.LoadCertificates()
	return NewSelfSigner(store, &defaultLogger, "jetkvm.local", "JetKVM", "JetKVM", "JetKVM CA"), dir
}

func leafNames(t *testing.T, cert *tls.Certificate) []string {
	t.Helper()
	if cert == nil || len(cert.Certificate) == 0 {
		t.Fatal("no certificate")
	}
	leaf, err := x509.ParseCertificate(cert.Certificate[0])
	if err != nil {
		t.Fatal(err)
	}
	return leaf.DNSNames
}

// Every TLS handshake asks for its SNI's certificate in its own goroutine,
// before any authentication; distinct names must not race on the store's map
// (a concurrent map write is fatal) nor mint two CAs (D15).
func TestSelfSignerConcurrentHandshakes(t *testing.T) {
	signer, _ := newTestSigner(t)
	const n = 16
	certs := make([]*tls.Certificate, n)
	var wg sync.WaitGroup
	for i := 0; i < n; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			certs[i], _ = signer.GetCertificate(&tls.ClientHelloInfo{ServerName: fmt.Sprintf("host-%d.local", i%4)})
		}(i)
	}
	wg.Wait()

	ca := signer.store.GetCertificate(selfSignerCAMagicName)
	if ca == nil {
		t.Fatal("no CA")
	}
	for i, cert := range certs {
		if cert == nil || len(cert.Certificate) != 2 || string(cert.Certificate[1]) != string(ca.Certificate[0]) {
			t.Fatalf("certificate %d is not signed by the stored CA", i)
		}
	}
}

// An unauthenticated client picks the SNI: after maxSelfSignedHosts names the
// signer answers with the default domain's certificate instead of minting
// (and storing) one per name (D15).
func TestSelfSignerCapsMintedHosts(t *testing.T) {
	signer, dir := newTestSigner(t)
	for i := 0; i < maxSelfSignedHosts+20; i++ {
		if _, err := signer.GetCertificate(&tls.ClientHelloInfo{ServerName: fmt.Sprintf("junk-%d.example", i)}); err != nil {
			t.Fatal(err)
		}
	}

	files, err := os.ReadDir(dir)
	if err != nil {
		t.Fatal(err)
	}
	crts := 0
	for _, f := range files {
		if strings.HasSuffix(f.Name(), ".crt") {
			crts++
		}
	}
	// The CA, maxSelfSignedHosts names, and the default domain's certificate.
	if want := maxSelfSignedHosts + 2; crts > want {
		t.Fatalf("%d certificates stored, want at most %d", crts, want)
	}

	cert, _ := signer.GetCertificate(&tls.ClientHelloInfo{ServerName: "one-more.example"})
	if names := leafNames(t, cert); len(names) != 1 || names[0] != "jetkvm.local" {
		t.Fatalf("over the cap the certificate names %v, want the default domain", names)
	}
	// Names already issued keep their certificate.
	cert, _ = signer.GetCertificate(&tls.ClientHelloInfo{ServerName: "junk-0.example"})
	if names := leafNames(t, cert); len(names) != 1 || names[0] != "junk-0.example" {
		t.Fatalf("an issued name now gets %v", names)
	}
}

// A device that already minted certificates loads them at boot (D15 review):
// loading must not take the store's lock around loadCertificate, which takes
// it itself, or the HTTPS server never starts.
func TestReloadStoreWithCertificates(t *testing.T) {
	signer, dir := newTestSigner(t)
	if _, err := signer.GetCertificate(&tls.ClientHelloInfo{ServerName: "kvm.local"}); err != nil {
		t.Fatal(err)
	}

	done := make(chan *CertStore, 1)
	go func() {
		store := NewCertStore(dir, &defaultLogger)
		store.LoadCertificates()
		done <- store
	}()
	select {
	case store := <-done:
		if store.GetCertificate("kvm.local") == nil || store.GetCertificate(selfSignerCAMagicName) == nil {
			t.Fatal("reloaded store lacks the minted certificates")
		}
	case <-time.After(5 * time.Second):
		t.Fatal("LoadCertificates did not return: deadlock")
	}
}

// Junk names fill the cap; the device's own names and addresses are still
// minted (D15 review).
func TestSelfSignerCapSparesLocalNames(t *testing.T) {
	signer, _ := newTestSigner(t)
	signer.LocalNames = func() []string { return []string{"kvm-office", "kvm-office.fritz.box"} }
	for i := 0; i < maxSelfSignedHosts+5; i++ {
		signer.GetCertificate(&tls.ClientHelloInfo{ServerName: fmt.Sprintf("junk-%d.example", i)})
	}
	for _, name := range []string{"kvm-office.fritz.box", "KVM-Office"} {
		cert, _ := signer.GetCertificate(&tls.ClientHelloInfo{ServerName: name})
		if names := leafNames(t, cert); len(names) != 1 || !strings.EqualFold(names[0], name) {
			t.Fatalf("%s past the cap gets %v", name, names)
		}
	}
	// An address as SNI is the client's choice too: capped.
	cert, _ := signer.GetCertificate(&tls.ClientHelloInfo{ServerName: "10.9.8.7"})
	if names := leafNames(t, cert); len(names) != 1 || names[0] != "jetkvm.local" {
		t.Fatalf("an address sent as SNI past the cap gets %v", names)
	}
}

type localAddrConn struct {
	net.Conn
	local net.Addr
}

func (c localAddrConn) LocalAddr() net.Addr  { return c.local }
func (c localAddrConn) RemoteAddr() net.Addr { return c.local }

func TestCertificateWithoutServerNameCoversTheLocalAddress(t *testing.T) {
	logger := zerolog.Nop()
	signer := NewSelfSigner(NewCertStore(t.TempDir(), &logger), &logger, "jetkvm.local", "JetKVM", "Test", "JetKVM Test CA")

	for _, address := range []net.TCPAddr{
		{IP: net.ParseIP("192.168.1.50"), Port: 5900},
		{IP: net.ParseIP("fd00::1234"), Port: 5900},
		{IP: net.ParseIP("fe80::1"), Port: 443, Zone: "eth0"},
	} {
		cert, err := signer.GetCertificate(&tls.ClientHelloInfo{Conn: localAddrConn{local: &address}})
		if err != nil || cert == nil {
			t.Fatalf("no certificate for %v: %v", &address, err)
		}
		leaf, err := x509.ParseCertificate(cert.Certificate[0])
		if err != nil {
			t.Fatal(err)
		}
		if len(leaf.IPAddresses) != 1 || !leaf.IPAddresses[0].Equal(address.IP) {
			t.Errorf("certificate for %v has IP addresses %v", &address, leaf.IPAddresses)
		}
	}
}

func TestCertificateFromAClockBehindTheBuildIsValidFromTheBuild(t *testing.T) {
	logger := zerolog.Nop()
	signer := NewSelfSigner(NewCertStore(t.TempDir(), &logger), &logger, "jetkvm.local", "JetKVM", "Test", "JetKVM Test CA")
	built := time.Now().AddDate(20, 0, 0).UTC().Truncate(time.Second)
	signer.EarliestIssue = built

	served, err := signer.GetCertificate(&tls.ClientHelloInfo{ServerName: "kvm.example.lan"})
	if err != nil || served == nil {
		t.Fatalf("no certificate: %v", err)
	}
	roots := x509.NewCertPool()
	ca, err := x509.ParseCertificate(served.Certificate[1])
	if err != nil {
		t.Fatal(err)
	}
	roots.AddCert(ca)
	leaf, err := x509.ParseCertificate(served.Certificate[0])
	if err != nil {
		t.Fatal(err)
	}
	for _, day := range []int{0, 300} {
		if _, err := leaf.Verify(x509.VerifyOptions{Roots: roots, DNSName: "kvm.example.lan", CurrentTime: built.AddDate(0, 0, day)}); err != nil {
			t.Errorf("%d days after the build: %v", day, err)
		}
	}
}

func TestExpiredCertificateIsReplacedAndTheCAStays(t *testing.T) {
	logger := zerolog.Nop()
	storePath := t.TempDir()
	hello := &tls.ClientHelloInfo{ServerName: "kvm.example.lan"}
	serve := func(caName string) *tls.Certificate {
		t.Helper()
		store := NewCertStore(storePath, &logger)
		store.LoadCertificates()
		cert, err := NewSelfSigner(store, &logger, "jetkvm.local", "JetKVM", "Test", caName).GetCertificate(hello)
		if err != nil || cert == nil {
			t.Fatalf("no certificate: %v", err)
		}
		return cert
	}

	first := serve("JetKVM Test CA")
	if !bytes.Equal(serve("JetKVM Test CA").Certificate[0], first.Certificate[0]) {
		t.Fatal("a valid certificate was replaced")
	}

	ca, err := x509.ParseCertificate(first.Certificate[1])
	if err != nil {
		t.Fatal(err)
	}
	store := NewCertStore(storePath, &logger)
	store.LoadCertificates()
	caKey := store.GetCertificate(selfSignerCAMagicName).PrivateKey
	old := &x509.Certificate{
		SerialNumber: big.NewInt(1),
		DNSNames:     []string{hello.ServerName},
		NotBefore:    time.Now().AddDate(-2, 0, 0),
		NotAfter:     time.Now().AddDate(-1, 0, 0),
	}
	key := first.PrivateKey.(*ecdsa.PrivateKey)
	der, err := x509.CreateCertificate(rand.Reader, old, ca, &key.PublicKey, caKey)
	if err != nil {
		t.Fatal(err)
	}
	store.certificates[hello.ServerName] = &tls.Certificate{Certificate: [][]byte{der, first.Certificate[1]}, PrivateKey: key}
	store.certLock.Lock()
	store.saveCertificateLocked(hello.ServerName)
	store.certLock.Unlock()

	if !bytes.Equal(serve("Another CA").Certificate[0], der) {
		t.Error("a certificate from another issuer was replaced")
	}
	renewed := serve("JetKVM Test CA")
	leaf, err := x509.ParseCertificate(renewed.Certificate[0])
	if err != nil {
		t.Fatal(err)
	}
	if time.Now().After(leaf.NotAfter) {
		t.Errorf("the expired certificate is still served, valid until %v", leaf.NotAfter)
	}
	if !bytes.Equal(renewed.Certificate[1], first.Certificate[1]) {
		t.Error("the CA changed")
	}
}

func TestSimultaneousConnectionsGetTheSameCertificate(t *testing.T) {
	logger := zerolog.Nop()
	signer := NewSelfSigner(NewCertStore(t.TempDir(), &logger), &logger, "jetkvm.local", "JetKVM", "Test", "JetKVM Test CA")
	for name := range 100 {
		hello := &tls.ClientHelloInfo{ServerName: fmt.Sprintf("kvm%d.example.lan", name)}
		served := make(chan *tls.Certificate)
		for range 8 {
			go func() {
				cert, _ := signer.GetCertificate(hello)
				served <- cert
			}()
		}
		first := <-served
		if first == nil {
			t.Fatal("no certificate")
		}
		for range 7 {
			if cert := <-served; cert == nil || !bytes.Equal(cert.Certificate[0], first.Certificate[0]) {
				t.Fatal("two connections got different certificates")
			}
		}
	}
}

func TestExpiredCAStays(t *testing.T) {
	logger := zerolog.Nop()
	store := NewCertStore(t.TempDir(), &logger)
	signer := NewSelfSigner(store, &logger, "jetkvm.local", "JetKVM", "Test", "JetKVM Test CA")
	key := signer.createSelfSignedCert(selfSignerCAMagicName, false).PrivateKey.(*ecdsa.PrivateKey)
	old := &x509.Certificate{
		SerialNumber:          big.NewInt(1),
		Subject:               signer.caInfo,
		NotBefore:             time.Now().AddDate(-11, 0, 0),
		NotAfter:              time.Now().AddDate(-1, 0, 0),
		IsCA:                  true,
		BasicConstraintsValid: true,
	}
	der, err := x509.CreateCertificate(rand.Reader, old, old, &key.PublicKey, key)
	if err != nil {
		t.Fatal(err)
	}
	store.certificates[selfSignerCAMagicName] = &tls.Certificate{Certificate: [][]byte{der}, PrivateKey: key}

	cert, err := signer.GetCertificate(&tls.ClientHelloInfo{ServerName: "kvm.example.lan"})
	if err != nil || cert == nil {
		t.Fatalf("no certificate: %v", err)
	}
	if !bytes.Equal(cert.Certificate[1], der) {
		t.Error("the CA was replaced")
	}
}

// Renewing a name the store already holds adds none, so the cap on names must
// not turn it into the default domain's certificate (D15).
func TestExpiredCertificateIsRenewedPastTheCap(t *testing.T) {
	logger := zerolog.Nop()
	store := NewCertStore(t.TempDir(), &logger)
	signer := NewSelfSigner(store, &logger, "jetkvm.local", "JetKVM", "Test", "JetKVM Test CA")
	hello := func(n int) *tls.ClientHelloInfo {
		return &tls.ClientHelloInfo{ServerName: fmt.Sprintf("kvm%d.example.lan", n)}
	}
	for n := range maxSelfSignedHosts {
		if cert, _ := signer.GetCertificate(hello(n)); cert == nil {
			t.Fatal("no certificate")
		}
	}

	ca := store.GetCertificate(selfSignerCAMagicName)
	parent, err := x509.ParseCertificate(ca.Certificate[0])
	if err != nil {
		t.Fatal(err)
	}
	name := hello(0).ServerName
	key := store.GetCertificate(name).PrivateKey.(*ecdsa.PrivateKey)
	der, err := x509.CreateCertificate(rand.Reader, &x509.Certificate{
		SerialNumber: big.NewInt(1),
		DNSNames:     []string{name},
		NotBefore:    time.Now().AddDate(-2, 0, 0),
		NotAfter:     time.Now().AddDate(-1, 0, 0),
	}, parent, &key.PublicKey, ca.PrivateKey)
	if err != nil {
		t.Fatal(err)
	}
	store.certificates[name] = &tls.Certificate{Certificate: [][]byte{der, ca.Certificate[0]}, PrivateKey: key}

	renewed, err := signer.GetCertificate(hello(0))
	if err != nil || renewed == nil {
		t.Fatalf("no certificate: %v", err)
	}
	leaf, err := x509.ParseCertificate(renewed.Certificate[0])
	if err != nil {
		t.Fatal(err)
	}
	if err := leaf.VerifyHostname(name); err != nil {
		t.Errorf("the renewed certificate is for another name: %v", err)
	}
	if time.Now().After(leaf.NotAfter) {
		t.Error("the expired certificate is still served")
	}
}
