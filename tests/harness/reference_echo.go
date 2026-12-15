package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"strings"
)

func main() {
	reader := bufio.NewReaderSize(os.Stdin, 1<<20)
	for {
		line, err := reader.ReadString('\n')
		if len(line) > 0 {
			trimmed := strings.TrimSpace(line)
			if trimmed != "" {
				var request map[string]interface{}
				var response map[string]interface{}
				if jsonErr := json.Unmarshal([]byte(trimmed), &request); jsonErr != nil {
					response = map[string]interface{}{
						"jsonrpc": "2.0",
						"id":      nil,
						"error":   map[string]interface{}{"code": -32700, "message": jsonErr.Error()},
					}
				} else {
					method, _ := request["method"].(string)
					id := request["id"]
					switch method {
					case "system.ping":
						response = map[string]interface{}{"jsonrpc": "2.0", "id": id, "result": map[string]interface{}{"ok": 1, "protocol": "1.0"}}
					case "echo":
						params := request["params"]
						if params == nil {
							params = map[string]interface{}{}
						}
						response = map[string]interface{}{"jsonrpc": "2.0", "id": id, "result": params}
					case "system.shutdown":
						encoded, _ := json.Marshal(map[string]interface{}{"jsonrpc": "2.0", "id": id, "result": map[string]interface{}{"shutdown": 1}})
						fmt.Fprintln(os.Stdout, string(encoded))
						return
					default:
						response = map[string]interface{}{"jsonrpc": "2.0", "id": id, "error": map[string]interface{}{"code": -32601, "message": "method_not_found"}}
					}
				}
				encoded, _ := json.Marshal(response)
				fmt.Fprintln(os.Stdout, string(encoded))
			}
		}
		if err != nil {
			if err == io.EOF {
				return
			}
			return
		}
	}
}
