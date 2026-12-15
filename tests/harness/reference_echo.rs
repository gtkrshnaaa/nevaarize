use std::io::{self, BufRead, Write};

fn extract_string(line: &str, key: &str) -> Option<String> {
    let needle = format!("\"{}\":\"", key);
    let start = line.find(&needle)? + needle.len();
    let rest = &line[start..];
    let end = rest.find('"')?;
    Some(rest[..end].to_string())
}

fn extract_number(line: &str, key: &str) -> Option<i64> {
    let needle = format!("\"{}\":", key);
    let start = line.find(&needle)? + needle.len();
    let rest = line[start..].trim_start();
    let end = rest.find(|c: char| !c.is_ascii_digit() && c != '-').unwrap_or(rest.len());
    rest[..end].parse::<i64>().ok()
}

fn extract_object(line: &str, key: &str) -> Option<String> {
    let needle = format!("\"{}\":{{", key);
    let start = line.find(&needle)? + needle.len() - 1;
    let bytes = line.as_bytes();
    let mut depth = 0i32;
    let mut in_string = false;
    let mut escape = false;
    for i in start..bytes.len() {
        let c = bytes[i] as char;
        if in_string {
            if escape {
                escape = false;
            } else if c == '\\' {
                escape = true;
            } else if c == '"' {
                in_string = false;
            }
            continue;
        }
        if c == '"' {
            in_string = true;
        } else if c == '{' {
            depth += 1;
        } else if c == '}' {
            depth -= 1;
            if depth == 0 {
                return Some(line[start..=i].to_string());
            }
        }
    }
    None
}

fn main() {
    let stdin = io::stdin();
    let stdout = io::stdout();
    let mut out = io::BufWriter::new(stdout.lock());
    for line in stdin.lock().lines() {
        let line = match line {
            Ok(value) => value,
            Err(_) => break,
        };
        let trimmed = line.trim();
        if trimmed.is_empty() {
            continue;
        }
        let id = extract_number(trimmed, "id").unwrap_or(0);
        let method = extract_string(trimmed, "method").unwrap_or_default();
        let response = match method.as_str() {
            "system.ping" => format!("{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"ok\":1,\"protocol\":\"1.0\"}}}}", id),
            "echo" => {
                let params = extract_object(trimmed, "params").unwrap_or_else(|| "{}".to_string());
                format!("{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{}}}", id, params)
            }
            "system.shutdown" => {
                let _ = writeln!(out, "{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"shutdown\":1}}}}", id);
                let _ = out.flush();
                break;
            }
            _ => format!("{{\"jsonrpc\":\"2.0\",\"id\":{},\"error\":{{\"code\":-32601,\"message\":\"method_not_found\"}}}}", id),
        };
        let _ = writeln!(out, "{}", response);
        let _ = out.flush();
    }
}
