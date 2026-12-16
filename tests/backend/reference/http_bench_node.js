const http = require('http');
const port = Number(process.argv[2] || 8080);
const server = http.createServer((req, res) => {
    if (req.url === '/health' && req.method === 'GET') {
        res.writeHead(200, {'Content-Type': 'text/plain'});
        res.end('ok');
        return;
    }
    if (req.url === '/echo' && req.method === 'POST') {
        const chunks = [];
        req.on('data', chunk => chunks.push(chunk));
        req.on('end', () => {
            const size = Buffer.concat(chunks).length;
            const body = `{"ok": true, "size": ${size}}`;
            res.writeHead(200, {'Content-Type': 'application/json'});
            res.end(body);
        });
        return;
    }
    res.writeHead(404);
    res.end();
});
server.keepAliveTimeout = 10000;
server.listen(port, '127.0.0.1');
