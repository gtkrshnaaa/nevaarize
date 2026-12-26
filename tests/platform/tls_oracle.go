package main

import (
    "bufio"
    "crypto/ecdsa"
    "crypto/elliptic"
    "crypto/rand"
    "crypto/tls"
    "crypto/x509"
    "crypto/x509/pkix"
    "encoding/pem"
    "fmt"
    "math/big"
    "net"
    "net/http"
    "os"
    "time"
)

func must(err error) {
    if err != nil {
        fmt.Fprintln(os.Stderr, "error:", err)
        os.Exit(1)
    }
}

func writePem(path, typ string, der []byte) {
    must(os.WriteFile(path, pem.EncodeToMemory(&pem.Block{Type: typ, Bytes: der}), 0600))
}

func generate(dir string) {
    caKey, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
    must(err)
    now := time.Now()
    caTpl := &x509.Certificate{
        SerialNumber: big.NewInt(1),
        Subject: pkix.Name{CommonName: "Nevaarize Test CA"},
        NotBefore: now.Add(-time.Hour),
        NotAfter: now.Add(24 * time.Hour),
        IsCA: true,
        BasicConstraintsValid: true,
        KeyUsage: x509.KeyUsageCertSign | x509.KeyUsageDigitalSignature,
    }
    caDer, err := x509.CreateCertificate(rand.Reader, caTpl, caTpl, &caKey.PublicKey, caKey)
    must(err)
    serverKey, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
    must(err)
    serverTpl := &x509.Certificate{
        SerialNumber: big.NewInt(2),
        Subject: pkix.Name{CommonName: "localhost"},
        DNSNames: []string{"localhost"},
        IPAddresses: []net.IP{net.ParseIP("127.0.0.1")},
        NotBefore: now.Add(-time.Hour),
        NotAfter: now.Add(24 * time.Hour),
        KeyUsage: x509.KeyUsageDigitalSignature,
        ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth, x509.ExtKeyUsageClientAuth},
    }
    serverDer, err := x509.CreateCertificate(rand.Reader, serverTpl, caTpl, &serverKey.PublicKey, caKey)
    must(err)
    serverKeyDer, err := x509.MarshalPKCS8PrivateKey(serverKey)
    must(err)
    writePem(dir+"/ca.pem", "CERTIFICATE", caDer)
    writePem(dir+"/server.pem", "CERTIFICATE", serverDer)
    writePem(dir+"/server.key", "PRIVATE KEY", serverKeyDer)
    fmt.Println("generated")
}

func tlsConfig(certFile, keyFile, caFile string) *tls.Config {
    cert, err := tls.LoadX509KeyPair(certFile, keyFile)
    must(err)
    cfg := &tls.Config{
        Certificates: []tls.Certificate{cert},
        MinVersion: tls.VersionTLS13,
        MaxVersion: tls.VersionTLS13,
    }
    if caFile != "" {
        caData, err := os.ReadFile(caFile)
        must(err)
        pool := x509.NewCertPool()
        if !pool.AppendCertsFromPEM(caData) {
            must(fmt.Errorf("invalid CA pem"))
        }
        cfg.ClientCAs = pool
        cfg.RootCAs = pool
    }
    return cfg
}

func tlsServer(portFile, certFile, keyFile string) {
    ln, err := net.Listen("tcp", "127.0.0.1:0")
    must(err)
    cfg := tlsConfig(certFile, keyFile, "")
    tlsLn := tls.NewListener(ln, cfg)
    must(os.WriteFile(portFile, []byte(fmt.Sprintf("%d", ln.Addr().(*net.TCPAddr).Port)), 0600))
    for {
        conn, err := tlsLn.Accept()
        if err != nil {
            return
        }
        go func(c net.Conn) {
            defer c.Close()
            reader := bufio.NewReader(c)
            line, err := reader.ReadString('\n')
            if err != nil {
                fmt.Fprintln(os.Stderr, "go tls server read error:", err)
                return
            }
            if len(line) > 0 {
                fmt.Fprintf(c, "ECHO:%s", line)
            }
        }(conn)
    }
}

func tlsClient(addr, caFile, serverName, message string) {
    caData, err := os.ReadFile(caFile)
    must(err)
    pool := x509.NewCertPool()
    if !pool.AppendCertsFromPEM(caData) {
        must(fmt.Errorf("invalid CA pem"))
    }
    cfg := &tls.Config{RootCAs: pool, ServerName: serverName, MinVersion: tls.VersionTLS13, MaxVersion: tls.VersionTLS13}
    conn, err := tls.Dial("tcp", addr, cfg)
    must(err)
    defer conn.Close()
    state := conn.ConnectionState()
    _, err = conn.Write([]byte(message))
    must(err)
    line, err := bufio.NewReader(conn).ReadString('\n')
    must(err)
    fmt.Printf("version=%x alpn=%s reply=%s", state.Version, state.NegotiatedProtocol, line)
}

func h2Client(url, caFile string) {
    caData, err := os.ReadFile(caFile)
    must(err)
    pool := x509.NewCertPool()
    if !pool.AppendCertsFromPEM(caData) {
        must(fmt.Errorf("invalid CA pem"))
    }
    tr := &http.Transport{
        ForceAttemptHTTP2: true,
        TLSClientConfig: &tls.Config{RootCAs: pool, MinVersion: tls.VersionTLS13, MaxVersion: tls.VersionTLS13},
    }
    client := &http.Client{Transport: tr, Timeout: 10 * time.Second}
    resp, err := client.Get(url)
    must(err)
    defer resp.Body.Close()
    buf := make([]byte, 4096)
    n, _ := resp.Body.Read(buf)
    fmt.Printf("proto=%s status=%d body=%s\n", resp.Proto, resp.StatusCode, string(buf[:n]))
}

func h2Server(portFile, certFile, keyFile string) {
    ln, err := net.Listen("tcp", "127.0.0.1:0")
    must(err)
    must(os.WriteFile(portFile, []byte(fmt.Sprintf("%d", ln.Addr().(*net.TCPAddr).Port)), 0600))
    mux := http.NewServeMux()
    mux.HandleFunc("/echo", func(w http.ResponseWriter, r *http.Request) {
        w.Header().Set("Content-Type", "text/plain")
        fmt.Fprintf(w, "hello-h2:%s", r.URL.Query().Get("n"))
    })
    server := &http.Server{Handler: mux, TLSConfig: &tls.Config{MinVersion: tls.VersionTLS13}}
    must(server.ServeTLS(ln, certFile, keyFile))
}

func main() {
    if len(os.Args) < 2 {
        fmt.Fprintln(os.Stderr, "usage: tls_oracle <mode> ...")
        os.Exit(2)
    }
    switch os.Args[1] {
    case "gen":
        generate(os.Args[2])
    case "tls-server":
        tlsServer(os.Args[2], os.Args[3], os.Args[4])
    case "tls-client":
        tlsClient(os.Args[2], os.Args[3], os.Args[4], os.Args[5])
    case "h2-client":
        h2Client(os.Args[2], os.Args[3])
    case "h2-server":
        h2Server(os.Args[2], os.Args[3], os.Args[4])
    default:
        must(fmt.Errorf("unknown mode"))
    }
}
