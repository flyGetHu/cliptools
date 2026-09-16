export interface Pair { name: string; value: string; enabled: boolean }
export interface HttpRequest {
  method: string; url: string; headers: Pair[];
  bodyType: "none" | "raw" | "form"; body: string; form: Pair[];
  auth: { kind: "none" | "basic" | "bearer"; username: string; password: string; token: string };
  timeoutMs: number; followRedirects: boolean; insecure: boolean;
}
export interface HttpResponse {
  status: number; statusText: string; url: string; durationMs: number; size: number;
  headers: Pair[]; body: string; isBinary: boolean; truncated: boolean;
}
export interface SavedRequest { id: string; name: string; request: HttpRequest; time: number; status?: number }
export interface Workspace { version: 1; draft: HttpRequest; history: SavedRequest[]; favorites: SavedRequest[] }
export const pair = (name = "", value = ""): Pair => ({ name, value, enabled: true });
export const newRequest = (): HttpRequest => ({
  method: "GET", url: "", headers: [], bodyType: "none", body: "", form: [],
  auth: { kind: "none", username: "", password: "", token: "" },
  timeoutMs: 30_000, followRedirects: true, insecure: false,
});
export const cloneRequest = (request: HttpRequest): HttpRequest => JSON.parse(JSON.stringify(request));
export const requestUrl = (url: string): string => {
  const value = url.trim();
  return value && !/^[a-z][\w+.-]*:\/\//i.test(value) ? `http://${value}` : value;
};
export function queryPairs(url: string): Pair[] {
  const start = url.indexOf("?");
  if (start < 0) return [];
  return [...new URLSearchParams(url.slice(start + 1).split("#")[0])].map(([name, value]) => pair(name, value));
}
export function withQuery(url: string, rows: Pair[]): string {
  const [base, fragment] = url.split("#", 2);
  const params = new URLSearchParams();
  rows.filter(row => row.enabled && row.name).forEach(row => params.append(row.name, row.value));
  return base.split("?")[0] + (params.size ? `?${params}` : "") + (fragment !== undefined ? `#${fragment}` : "");
}
