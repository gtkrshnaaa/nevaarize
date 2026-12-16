# Standard Library: `net`

The `net` module provides TCP, UDP, and Unix domain stream sockets over POSIX sockets.

```nva
import stdlib net as net
```

## TCP and Unix Streams

- `tcpListen(host, port)`: Binds and listens on a TCP socket. Returns a handle or `-1`. Use port `0` for an ephemeral port.
- `tcpConnect(host, port)`: Connects to a TCP endpoint and returns a handle or `-1`.
- `tcpAccept(listenerHandle)`: Accepts one connection and returns a client handle or `-1`.
- `unixListen(path)`, `unixConnect(path)`, `unixAccept(listenerHandle)`: Unix domain stream equivalents.
- `listen`, `connect`, and `accept` are aliases for the TCP operations.
- `send(handle, data)`: Writes all bytes and returns bytes written or `-1`.
- `recv(handle, maxBytes)`: Reads up to `maxBytes` bytes and returns a binary-safe string. Returns an empty string at EOF or on error.
- `close(handle)`: Closes a socket. Returns `1` if present, `0` otherwise.
- `localPort(handle)`: Returns the bound local port or `-1`.
- `setTimeout(handle, timeoutMs)`: Sets receive and send timeouts. Returns `1` or `0`.

## UDP

- `udpBind(host, port)`: Binds a UDP socket and returns a handle or `-1`.
- `udpSendTo(handle, host, port, data)`: Sends one datagram and returns bytes sent or `-1`.
- `udpRecvFrom(handle, maxBytes)`: Receives one datagram and returns a map with `data`, `host`, and `port`.

## Hostname Resolution

TCP, UDP, and HTTP client hostnames use Nevaarize's built-in dependency-free resolver rather than glibc NSS plugins. It handles numeric IPv4/IPv6 literals, `localhost`, entries from `/etc/hosts`, and UDP DNS A/AAAA lookups through nameservers in `/etc/resolv.conf` with bounded timeouts, including concurrent calls from async workers. Tests and deployments can override `NEVAARIZE_HOSTS_FILE`, `NEVAARIZE_RESOLV_CONF`, `NEVAARIZE_DNS_PORT`, and `NEVAARIZE_DNS_TIMEOUT_MS`. Invalid or unresolvable hostnames fail cleanly with `-1` or an error map rather than blocking indefinitely.

## Capabilities

All network creation, connection, accept, send, and receive operations require capability bit `4` (`CAP_NET`).

## Example

```nva
import stdlib net as net

listener = net.tcpListen("127.0.0.1", 0)
port = net.localPort(listener)
client = net.tcpConnect("127.0.0.1", port)
accepted = net.tcpAccept(listener)
net.send(client, "ping")
print(net.recv(accepted, 16))
net.close(accepted)
net.close(client)
net.close(listener)
```
