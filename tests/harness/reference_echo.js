#!/usr/bin/env node
"use strict";

const readline = require("readline");

const rl = readline.createInterface({ input: process.stdin, crlfDelay: Infinity });

rl.on("line", (line) => {
    if (!line) return;
    let response;
    try {
        const request = JSON.parse(line);
        const method = request.method;
        const id = request.id;
        if (method === "system.ping") {
            response = { jsonrpc: "2.0", id, result: { ok: 1, protocol: "1.0" } };
        } else if (method === "echo") {
            response = { jsonrpc: "2.0", id, result: request.params || {} };
        } else if (method === "system.shutdown") {
            response = { jsonrpc: "2.0", id, result: { shutdown: 1 } };
            process.stdout.write(JSON.stringify(response) + "\n");
            process.exit(0);
        } else {
            response = { jsonrpc: "2.0", id, error: { code: -32601, message: "method_not_found" } };
        }
    } catch (err) {
        response = { jsonrpc: "2.0", id: null, error: { code: -32700, message: String(err) } };
    }
    process.stdout.write(JSON.stringify(response) + "\n");
});
