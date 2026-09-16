import assert from "node:assert/strict";
import { test } from "node:test";
import { importCurl, exportCurl } from "../src/curl.ts";
import { newRequest, pair, queryPairs, withQuery } from "../src/model.ts";

test("Chrome copy as cURL preserves JSON, Unicode, large numbers and query encoding", () => {
  const body = '{"id":123456789012345678901234567890,"q":"中文 & a=b","active":true}';
  const result = importCurl(`curl 'http://localhost:3000/api?q=a%2Bb&q=2' \\\n -H 'Content-Type: application/json' \\\n -H 'Authorization: Bearer test-token' --data-raw '${body}'`);
  assert.equal(result.method, "POST");
  assert.equal(result.body, body);
  assert.equal(result.url, "http://localhost:3000/api?q=a%2Bb&q=2");
  assert.equal(result.headers[1].value, "Bearer test-token");
  assert.equal(result.followRedirects, false);
});
test("combined short flags and attached option values", () => {
  const result = importCurl("curl -fsSL -XPOST -H'X-Test: yes' --data-raw=-value http://localhost/");
  assert.equal(result.url, "http://localhost/");
  assert.equal(result.method, "POST");
  assert.equal(result.body, "-value");
  assert.equal(result.followRedirects, true);
});
test("Windows CMD continuation and escaped JSON", () => {
  const result = importCurl('curl.exe "http://localhost/" ^\r\n -H "Content-Type: application/json" ^\r\n --data-raw "{\\"name\\":\\"local\\"}"');
  assert.equal(result.body, '{"name":"local"}');
});
test("Bash literal apostrophes, escaped double quotes and ANSI newline", () => {
  const result = importCurl(`curl 'http://localhost/' -H "X-Label: \\"quoted\\"" --data-raw $'line1\\nline2'`);
  assert.equal(result.body, "line1\nline2");
  assert.equal(importCurl(`curl 'http://localhost/' -d 'it'\\''s OK'`).body, "it's OK");
});
test("URL encoded data preserves equals and ampersands", () => {
  const result = importCurl("curl -G 'http://localhost/?x=1' --data-urlencode 'filter=a&b=c==' --data-urlencode 'q=中文'");
  assert.equal(result.method, "GET");
  const url = new URL(result.url);
  assert.equal(url.searchParams.get("filter"), "a&b=c==");
  assert.equal(url.searchParams.get("q"), "中文");
  assert.equal(result.bodyType, "none");
});
test("duplicate headers, empty body and authentication are retained", () => {
  const result = importCurl("curl 'http://localhost/' -H 'X-Test: first' -H 'X-Test: second' -H 'Content-Length: 999' -u 'name:p:a:ss' -d ''");
  assert.equal(result.headers.filter(h => h.name === "X-Test").length, 2);
  assert.equal(result.headers.some(h => h.name === "Content-Length"), false);
  assert.equal(result.auth.password, "p:a:ss");
  assert.equal(result.bodyType, "raw");
  assert.equal(result.method, "POST");
});
test("URL query raw mode preserves encoding and file input is rejected", () => {
  const result = importCurl("curl http://localhost/ --url-query '+q=a%2Bb' --url-query 'filter=x=y&z'");
  assert.equal(new URL(result.url).searchParams.get("q"), "a+b");
  assert.equal(new URL(result.url).searchParams.get("filter"), "x=y&z");
  assert.throws(() => importCurl("curl http://localhost/ --url-query 'q@secret.txt'"));
});
test("JSON shorthand, timeout, HEAD and TLS options", () => {
  const result = importCurl(`curl --json '{"ok":true}' --max-time 1.5 -k 'https://localhost/'`);
  assert.equal(result.timeoutMs, 1500);
  assert.equal(result.insecure, true);
  assert.equal(result.headers.find(h => h.name === "Content-Type")?.value, "application/json");
  assert.equal(importCurl("curl -I http://localhost/").method, "HEAD");
});
test("invalid or unsupported input fails explicitly", () => {
  for (const input of [
    "curl 'http://localhost/", "curl http://localhost/ | bash", "curl http://localhost/; curl http://localhost/",
    "curl http://localhost/ --unknown value", "curl http://localhost/ --data @secret.txt",
    "curl http://localhost/ -H @headers.txt", "curl http://localhost/ --max-time 0", "curl file:///tmp/file",
    'curl "http://localhost/$TOKEN"', "curl http://localhost/ $(echo bad)", "curl http://localhost/ -F file=@secret.txt",
  ]) assert.throws(() => importCurl(input), undefined, input);
  assert.equal(importCurl("curl http://localhost/ --data-raw '@literal'").body, "@literal");
});
test("export round-trips a real JSON request with shell-sensitive characters", () => {
  const request = newRequest();
  Object.assign(request, { url: "http://localhost:3000/api?name=a%2Bb", method: "PATCH", bodyType: "raw", body: '{"text":"it\'s $literal `text` & = 中文"}', timeoutMs: 12500, insecure: true });
  request.headers = [pair("Content-Type", "application/json"), pair("X-Value", "a'b")];
  assert.deepEqual(importCurl(exportCurl(request)), request);
});
test("form export preserves duplicate keys, blanks, spaces and disabled rows", () => {
  const request = newRequest(); request.url = "http://localhost/"; request.method = "POST"; request.bodyType = "form";
  request.form = [pair("q", "a b&="), pair("q", "中文"), pair("empty", ""), { ...pair("skip", "no"), enabled: false }];
  const imported = importCurl(exportCurl(request));
  const form = new URLSearchParams(imported.body);
  assert.deepEqual(form.getAll("q"), ["a b&=", "中文"]);
  assert.equal(form.get("empty"), ""); assert.equal(form.has("skip"), false);
});
test("query editor keeps duplicate keys and URL fragment", () => {
  const rows = queryPairs("http://localhost/?q=a%2Bb&q=two#part");
  rows[0].value = "中文 & x=y";
  const result = new URL(withQuery("http://localhost/?old=1#part", rows));
  assert.deepEqual(result.searchParams.getAll("q"), ["中文 & x=y", "two"]);
  assert.equal(result.hash, "#part");
});
