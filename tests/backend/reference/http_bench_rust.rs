use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::thread;

fn find_header_end(data: &[u8]) -> Option<usize> {
    data.windows(4).position(|window| window == b"\r\n\r\n")
}

fn find_content_length(headers: &str) -> usize {
    for line in headers.split("\r\n") {
        let mut parts = line.splitn(2, ':');
        let name = parts.next().unwrap_or("");
        let value = parts.next().unwrap_or("");
        if name.eq_ignore_ascii_case("content-length") {
            return value.trim().parse::<usize>().unwrap_or(0);
        }
    }
    0
}

fn handle_connection(mut stream: TcpStream) {
    let _ = stream.set_nodelay(true);
    let mut buffer: Vec<u8> = Vec::with_capacity(4096);
    let mut scratch = [0u8; 8192];
    loop {
        let header_end = loop {
            if let Some(pos) = find_header_end(&buffer) {
                break pos;
            }
            match stream.read(&mut scratch) {
                Ok(0) => return,
                Ok(n) => buffer.extend_from_slice(&scratch[..n]),
                Err(_) => return,
            }
        };
        let headers = match std::str::from_utf8(&buffer[..header_end]) {
            Ok(text) => text.to_string(),
            Err(_) => return,
        };
        let content_length = find_content_length(&headers);
        let total = header_end + 4 + content_length;
        while buffer.len() < total {
            match stream.read(&mut scratch) {
                Ok(0) => return,
                Ok(n) => buffer.extend_from_slice(&scratch[..n]),
                Err(_) => return,
            }
        }
        let request_line = headers.split("\r\n").next().unwrap_or("");
        let mut parts = request_line.split_whitespace();
        let method = parts.next().unwrap_or("");
        let path = parts.next().unwrap_or("");
        let body_length = total.saturating_sub(header_end + 4);
        let (content_type, body) = if method == "GET" && path == "/health" {
            ("text/plain", "ok".to_string())
        } else if method == "POST" && path == "/echo" {
            ("application/json", format!("{{\"ok\": true, \"size\": {}}}", body_length))
        } else {
            ("text/plain", "not found".to_string())
        };
        let status = if (method == "GET" && path == "/health") ||
                        (method == "POST" && path == "/echo") { "200 OK" } else { "404 Not Found" };
        let response = format!(
            "HTTP/1.1 {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nConnection: keep-alive\r\n\r\n{}",
            status, content_type, body.len(), body
        );
        if stream.write_all(response.as_bytes()).is_err() {
            return;
        }
        buffer.drain(..total);
    }
}

fn main() {
    let port: u16 = std::env::args().nth(1).and_then(|s| s.parse().ok()).unwrap_or(8080);
    let listener = TcpListener::bind(("127.0.0.1", port)).expect("bind");
    for incoming in listener.incoming() {
        if let Ok(stream) = incoming {
            thread::spawn(move || handle_connection(stream));
        }
    }
}
