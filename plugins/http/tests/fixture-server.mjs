// 手动桌面联调：node plugins/http/tests/fixture-server.mjs
// 仅监听回环地址，不访问外网，不保存请求内容。
import http from "node:http";
const server = http.createServer(async (request, response) => {
  const chunks = [];
  for await (const chunk of request) chunks.push(chunk);
  if (request.url === "/slow") await new Promise(resolve => setTimeout(resolve, 10_000));
  if (request.url === "/redirect") { response.writeHead(302, { location: "/echo" }); response.end(); return; }
  response.writeHead(request.url === "/error" ? 422 : 200, { "content-type": "application/json; charset=utf-8", "x-cliptools-test": "local-only" });
  response.end(JSON.stringify({ method: request.method, url: request.url, headers: request.headers, body: Buffer.concat(chunks).toString("utf8"), message: "本地接口调试成功", id: "123456789012345678901234567890" }));
});
server.listen(18765, "127.0.0.1", () => console.log("HTTP fixture ready: http://127.0.0.1:18765/echo"));
