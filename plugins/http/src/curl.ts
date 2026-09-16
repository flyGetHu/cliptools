// cURL short-option expansion adapted from Yaak's importer-curl (MIT).
// See THIRD_PARTY_NOTICES.md. The request model and strict import/export below are cliptools-specific.
import { newRequest, pair, requestUrl, type HttpRequest } from "./model.ts";

/** Parse text only. Shell variables, redirections, pipelines and file reads are never executed. */
function tokenize(source: string): string[] {
  const cmd = /^\s*curl\.exe\b/i.test(source) || /\^\r?\n/.test(source);
  const input = source.replace(cmd ? /\^[ \t]*\r?\n/g : /\\[ \t]*\r?\n/g, " ").trim();
  const tokens: string[] = [];
  let token = "", quote = "", started = false;
  for (let i = 0; i < input.length; i++) {
    const c = input[i];
    if (cmd && c === "^") {
      if (i + 1 === input.length) throw new Error("cURL 末尾的 ^ 缺少后续字符");
      token += input[++i]; started = true; continue;
    }
    if (quote === "'") {
      if (c === "'") quote = ""; else token += c;
      continue;
    }
    if (!cmd && c === "$" && input[i + 1] === "'" && !quote) {
      quote = "ansi"; i++; started = true; continue;
    }
    if (quote === "ansi") {
      if (c === "'") { quote = ""; continue; }
      if (c === "\\") {
        const next = input[++i];
        const escapes: Record<string, string> = { n: "\n", r: "\r", t: "\t", b: "\b", f: "\f", "\\": "\\", "'": "'", '"': '"' };
        if (!(next in escapes)) throw new Error("暂不支持该 ANSI-C 转义，请使用普通引号的 cURL");
        token += escapes[next];
      } else token += c;
      continue;
    }
    if (c === "`" || (!cmd && c === "$" && /[\w({]/.test(input[i + 1] ?? ""))) {
      throw new Error("cURL 含 shell 变量或命令替换，请先替换为实际值");
    }
    if (c === "\\" && (!cmd || input[i + 1] === '"')) {
      const next = input[i + 1];
      if (next === undefined) throw new Error("cURL 末尾的反斜杠缺少后续字符");
      if (!quote || ['"', "\\", "$", "`"].includes(next)) { token += next; i++; }
      else token += c;
      started = true; continue;
    }
    if (quote === '"') {
      if (c === '"') quote = ""; else token += c;
      continue;
    }
    if (c === '"' || (!cmd && c === "'")) { quote = c; started = true; continue; }
    if (/[;&|<>]/.test(c)) throw new Error("一次只能导入一个 cURL 请求；URL 中的特殊字符请放在引号内");
    if (/\s/.test(c)) {
      if (started) { tokens.push(token); token = ""; started = false; }
    } else { token += c; started = true; }
  }
  if (quote) throw new Error("cURL 引号未闭合，请检查复制的内容是否完整");
  if (started) tokens.push(token);
  return tokens;
}

const valueFlags: Record<string, string> = {
  X: "request", H: "header", d: "data", b: "cookie", u: "user", A: "user-agent", e: "referer", m: "max-time",
  request: "request", header: "header", data: "data", "data-raw": "data-raw", "data-binary": "data-binary",
  "data-ascii": "data", "data-urlencode": "data-urlencode", json: "json", url: "url", cookie: "cookie", user: "user",
  "user-agent": "user-agent", referer: "referer", "max-time": "max-time", "url-query": "url-query",
};
const boolFlags: Record<string, string> = {
  I: "head", G: "get", L: "location", k: "insecure", s: "silent", S: "show-error", v: "verbose", i: "include", f: "fail",
  head: "head", get: "get", location: "location", insecure: "insecure", compressed: "compressed",
  silent: "silent", "show-error": "show-error", verbose: "verbose", include: "include", fail: "fail", "fail-with-body": "fail",
};
// Yaak's short-flag rule: a value-taking option consumes the rest of the cluster.
function expandShortFlags(token: string): string[] {
  if (!token.startsWith("-") || token.startsWith("--") || token.length <= 2) return [token];
  const expanded: string[] = [];
  for (let i = 1; i < token.length; i++) {
    const name = token[i];
    expanded.push(`-${name}`);
    if (name in valueFlags) {
      if (token.slice(i + 1)) expanded.push(token.slice(i + 1));
      break;
    }
  }
  return expanded;
}
const splitOnce = (text: string, separator: string): [string, string] => {
  const at = text.indexOf(separator);
  return at < 0 ? [text, ""] : [text.slice(0, at), text.slice(at + separator.length)];
};

export function importCurl(source: string): HttpRequest {
  if (source.length > 4 * 1024 * 1024) throw new Error("cURL 内容超过 4 MB");
  const tokens = tokenize(source);
  if (!/^curl(?:\.exe)?$/i.test(tokens.shift() ?? "")) throw new Error("请粘贴以 curl 开头的完整命令");
  const request = newRequest();
  request.followRedirects = false; // curl 默认不跟随重定向，只有 -L 开启。
  const data: string[] = [], extraQuery: string[] = [];
  let explicitMethod = "", get = false, head = false, contentType = "", hasData = false, json = false;
  for (let i = 0; i < tokens.length; i++) {
    let token = tokens[i];
    if (token.startsWith("-") && !token.startsWith("--") && token.length > 2) {
      const expanded = expandShortFlags(token);
      tokens.splice(i, 1, ...expanded); token = tokens[i];
    }
    if (!token.startsWith("-")) {
      if (request.url) throw new Error("检测到多个 URL 或多余参数，一次只能导入一个请求");
      request.url = token; continue;
    }
    const [flag, attached] = splitOnce(token.replace(/^-{1,2}/, ""), "=");
    const name = valueFlags[flag] ?? boolFlags[flag];
    if (!name) throw new Error(`暂不支持参数 ${token}，请移除或在界面中手动设置`);
    let value = "";
    if (flag in valueFlags) {
      value = token.includes("=") ? attached : tokens[++i];
      if (value === undefined) throw new Error(`参数 ${token} 缺少值`);
    } else if (token.includes("=")) throw new Error(`参数 ${token} 不接受值`);
    switch (name) {
      case "url": if (request.url) throw new Error("一次只能导入一个 URL"); request.url = value; break;
      case "request": explicitMethod = value.toUpperCase(); break;
      case "head": head = true; break;
      case "get": get = true; break;
      case "location": request.followRedirects = true; break;
      case "insecure": request.insecure = true; break;
      case "max-time": {
        const timeout = Number(value) * 1000;
        if (!Number.isFinite(timeout) || timeout < 100 || timeout > 300_000) throw new Error("超时须为 0.1–300 秒");
        request.timeoutMs = Math.round(timeout); break;
      }
      case "header": {
        if (value.startsWith("@")) throw new Error("暂不支持从文件读取请求头");
        const [name, text] = splitOnce(value, ":");
        if (!name.trim() || !value.includes(":")) throw new Error("请求头须为 Name: Value 格式");
        if (!/^(content-length|transfer-encoding)$/i.test(name.trim())) request.headers.push(pair(name.trim(), text.trim()));
        if (name.trim().toLowerCase() === "content-type") contentType = text.trim();
        break;
      }
      case "cookie":
        if (!value.includes("=")) throw new Error("暂不支持 Cookie 文件，请填写 Cookie 字符串");
        request.headers.push(pair("Cookie", value)); break;
      case "user": {
        const [username, password] = splitOnce(value, ":");
        request.auth = { kind: "basic", username, password, token: "" }; break;
      }
      case "user-agent": request.headers.push(pair("User-Agent", value)); break;
      case "referer": request.headers.push(pair("Referer", value)); break;
      case "url-query":
        if (!value.startsWith("+") && !value.includes("=") && value.includes("@")) throw new Error("暂不支持从文件读取 URL 参数");
        extraQuery.push(value.startsWith("+") ? value.slice(1) : encodeData(value)); break;
      case "data": case "data-raw": case "data-binary": case "data-urlencode": case "json":
        if (name !== "data-raw" && value.startsWith("@")) throw new Error("暂不支持 @文件 请求体，请将文件内容粘贴到 Body");
        if (name === "data-urlencode" && !value.includes("=") && value.includes("@")) throw new Error("暂不支持从文件读取表单值");
        hasData = true; json ||= name === "json";
        data.push(name === "data-urlencode" ? encodeData(value) : value); break;
    }
  }
  if (!request.url) throw new Error("cURL 缺少 URL");
  request.url = requestUrl(request.url);
  try { const url = new URL(request.url); if (!["http:", "https:"].includes(url.protocol)) throw new Error(); }
  catch { throw new Error("cURL 中的 URL 无效，仅支持 HTTP / HTTPS"); }
  request.method = explicitMethod || (head ? "HEAD" : hasData && !get ? "POST" : "GET");
  if (get) extraQuery.push(...data);
  else if (hasData) {
    request.bodyType = "raw";
    request.body = data.join(json ? "" : "&");
    if (!contentType) request.headers.push(pair("Content-Type", json ? "application/json" : "application/x-www-form-urlencoded"));
    if (json && !request.headers.some(h => h.name.toLowerCase() === "accept")) request.headers.push(pair("Accept", "application/json"));
  }
  if (extraQuery.length) {
    const [url, fragment] = request.url.split("#", 2);
    request.url = url + (url.includes("?") ? "&" : "?") + extraQuery.join("&") + (fragment ? `#${fragment}` : "");
  }
  return request;
}
function encodeData(value: string): string {
  if (!value.includes("=")) return encodeURIComponent(value);
  const [name, text] = splitOnce(value, "=");
  return (name ? `${name}=` : "") + encodeURIComponent(text);
}
const quote = (text: string): string => `'${text.replace(/'/g, `'\\''`)}'`;
export function exportCurl(request: HttpRequest): string {
  const parts = [`curl ${quote(requestUrl(request.url))}`, `--request ${quote(request.method)}`];
  if (request.followRedirects) parts.push("--location");
  if (request.insecure) parts.push("--insecure");
  parts.push(`--max-time ${request.timeoutMs / 1000}`);
  for (const row of request.headers.filter(row => row.enabled && row.name.trim())) {
    if (!/^(content-length|transfer-encoding)$/i.test(row.name.trim())) parts.push(`--header ${quote(`${row.name}: ${row.value}`)}`);
  }
  if (request.auth.kind === "basic") parts.push(`--user ${quote(`${request.auth.username}:${request.auth.password}`)}`);
  if (request.auth.kind === "bearer") parts.push(`--header ${quote(`Authorization: Bearer ${request.auth.token}`)}`);
  if (request.bodyType === "raw") parts.push(`--data-raw ${quote(request.body)}`);
  if (request.bodyType === "form") {
    // Export the same application/x-www-form-urlencoded bytes as reqwest::form.
    const form = new URLSearchParams();
    request.form.filter(row => row.enabled && row.name).forEach(row => form.append(row.name, row.value));
    parts.push(`--data-raw ${quote(form.toString())}`);
    if (!request.headers.some(row => row.enabled && row.name.toLowerCase() === "content-type")) parts.push("--header 'Content-Type: application/x-www-form-urlencoded'");
  }
  return parts.join(" \\\n  ");
}
