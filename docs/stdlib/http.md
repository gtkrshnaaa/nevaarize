# Standard Library: `http`

The `http` module provides a threaded HTTP/1.1 server with chunked request decoding, binary-safe request and response bodies, configurable header and body limits, route dispatching, and outbound GET/POST helpers. All server creation, route registration, listen, and outbound requests require capability bit `4` (network). `NEVAARIZE_HTTP_MAX_HEADER_BYTES` and `NEVAARIZE_HTTP_MAX_BODY_BYTES` configure optional request limits (`0` means unlimited); rejected requests receive `431` or `413`.

```nva
import stdlib http as http
```

## Function Reference

- `http.Server()`: Instantiates and initializes an HTTP server instance handle.
- `http.Route(serverHandle, method, path, handlerFunc)`: Registers endpoint route matching specified HTTP method (`"GET"`, `"POST"`, `"PUT"`, `"DELETE"`) and URL path.
- `http.Listen(serverHandle, port)`: Binds server socket to specified TCP port and starts processing incoming client connections.
- `http.Get(url)`: Executes an HTTP GET request to specified remote URL and returns response map containing status code and response body string.
- `http.Post(url, payloadJson)`: Sends an HTTP POST request carrying JSON payload and returns response map.

### Web Server Example

```nva
import stdlib http as http

server = http.Server()

func handleRoot() {
    return "Nevaarize Microservice Running"
}

http.Route(server, "GET", "/", handleRoot)
print("Listening on http://localhost:8080")
http.Listen(server, 8080)
```
