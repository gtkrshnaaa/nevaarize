#!/usr/bin/env python3
"""Reference Python echo harness for benchmark comparison."""

import json
import sys


def main():
    for line in sys.stdin:
        if not line:
            break
        try:
            request = json.loads(line)
        except json.JSONDecodeError as exc:
            response = {"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": str(exc)}}
        else:
            method = request.get("method")
            req_id = request.get("id")
            params = request.get("params", {})
            if method == "echo":
                response = {"jsonrpc": "2.0", "id": req_id, "result": params}
            elif method == "system.ping":
                response = {"jsonrpc": "2.0", "id": req_id, "result": {"ok": 1, "protocol": "1.0"}}
            elif method == "system.shutdown":
                sys.stdout.write(json.dumps(response_envelope(req_id, {"shutdown": 1}), separators=(",", ":")) + "\n")
                sys.stdout.flush()
                break
            else:
                response = {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32601, "message": "method_not_found"}}
        sys.stdout.write(json.dumps(response, separators=(",", ":")) + "\n")
        sys.stdout.flush()


def response_envelope(req_id, result):
    return {"jsonrpc": "2.0", "id": req_id, "result": result}


if __name__ == "__main__":
    main()
