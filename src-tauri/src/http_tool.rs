//! 本地 HTTP 调试器。只接受结构化请求，不执行 cURL 或其他 shell 命令。
use reqwest::{header, Method, Url};
use serde::{Deserialize, Serialize};
use std::{
    collections::HashMap,
    sync::Mutex,
    time::{Duration, Instant},
};
use tokio::sync::oneshot;

const MAX_BODY: usize = 4 * 1024 * 1024;

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Pair {
    pub name: String,
    pub value: String,
    pub enabled: bool,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct Auth {
    pub kind: String,
    pub username: String,
    pub password: String,
    pub token: String,
}

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct HttpRequest {
    pub method: String,
    pub url: String,
    pub headers: Vec<Pair>,
    pub body_type: String,
    pub body: String,
    pub form: Vec<Pair>,
    pub auth: Auth,
    pub timeout_ms: u64,
    pub follow_redirects: bool,
    pub insecure: bool,
}

#[derive(Deserialize)]
pub struct SendRequest {
    pub id: String,
    pub request: HttpRequest,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct HttpResponse {
    pub status: u16,
    pub status_text: String,
    pub url: String,
    pub duration_ms: u128,
    /// 实际读取的解压后字节数；截断时不是完整响应长度。
    pub size: usize,
    pub headers: Vec<Pair>,
    pub body: String,
    pub is_binary: bool,
    pub truncated: bool,
}

struct Active {
    id: String,
    cancel: oneshot::Sender<()>,
}

#[derive(Default)]
struct Requests {
    active: HashMap<String, Active>,
    // IPC 调度可能使取消早于发送到达，保留短期取消记录，不能漏掉这次取消。
    cancelled: HashMap<(String, String), Instant>,
}

#[derive(Default)]
pub struct HttpState(Mutex<Requests>);

impl HttpState {
    pub fn cancel(&self, plugin: &str, id: &str) -> Result<(), String> {
        valid_id(id)?;
        let mut requests = self.0.lock().map_err(|_| "HTTP 状态锁不可用")?;
        if requests
            .active
            .get(plugin)
            .is_some_and(|active| active.id == id)
        {
            if let Some(active) = requests.active.remove(plugin) {
                let _ = active.cancel.send(());
            }
        } else {
            requests
                .cancelled
                .retain(|_, time| time.elapsed() < Duration::from_secs(60));
            if requests.cancelled.len() >= 64 {
                requests.cancelled.clear();
            }
            requests
                .cancelled
                .insert((plugin.into(), id.into()), Instant::now());
        }
        Ok(())
    }

    pub async fn send(&self, plugin: &str, input: SendRequest) -> Result<HttpResponse, String> {
        valid_id(&input.id)?;
        let receiver = {
            let mut requests = self.0.lock().map_err(|_| "HTTP 状态锁不可用")?;
            if requests
                .cancelled
                .remove(&(plugin.into(), input.id.clone()))
                .is_some()
            {
                return Err("请求已取消".into());
            }
            if requests.active.contains_key(plugin) {
                return Err("已有请求正在发送，请先取消".into());
            }
            let (cancel, receiver) = oneshot::channel();
            requests.active.insert(
                plugin.into(),
                Active {
                    id: input.id.clone(),
                    cancel,
                },
            );
            receiver
        };
        let result = tokio::select! {
            biased;
            _ = receiver => Err("请求已取消".into()),
            result = execute(input.request) => result,
        };
        if let Ok(mut requests) = self.0.lock() {
            // 上一请求取消后，新请求可能已开始，不能删除新请求的取消句柄。
            if requests
                .active
                .get(plugin)
                .is_some_and(|active| active.id == input.id)
            {
                requests.active.remove(plugin);
            }
        }
        result
    }
}

fn valid_id(id: &str) -> Result<(), String> {
    if id.is_empty() || id.len() > 80 {
        Err("请求 id 无效".into())
    } else {
        Ok(())
    }
}

fn build(request: HttpRequest) -> Result<reqwest::RequestBuilder, String> {
    let url = Url::parse(request.url.trim())
        .map_err(|_| "URL 无效，请输入完整的 http:// 或 https:// 地址")?;
    if !matches!(url.scheme(), "http" | "https") || url.host_str().is_none() {
        return Err("仅支持 HTTP / HTTPS 地址".into());
    }
    if !url.username().is_empty() || url.password().is_some() {
        return Err("请在认证页填写用户名和密码，不要放入 URL".into());
    }
    if !(100..=300_000).contains(&request.timeout_ms) {
        return Err("超时须为 0.1–300 秒".into());
    }
    if request.body.len() > MAX_BODY || request.headers.len() > 256 || request.form.len() > 1024 {
        return Err("请求过大：正文上限 4 MB，请求头上限 256 条，表单上限 1024 条".into());
    }
    let method = Method::from_bytes(request.method.as_bytes()).map_err(|_| "HTTP 方法无效")?;
    if method == Method::CONNECT || method == Method::TRACE {
        return Err("暂不支持 CONNECT / TRACE".into());
    }
    let client = reqwest::Client::builder()
        .no_proxy()
        .timeout(Duration::from_millis(request.timeout_ms))
        .connect_timeout(Duration::from_millis(request.timeout_ms.min(15_000)))
        .redirect(if request.follow_redirects {
            reqwest::redirect::Policy::limited(10)
        } else {
            reqwest::redirect::Policy::none()
        })
        .tls_danger_accept_invalid_certs(request.insecure)
        .build()
        .map_err(|err| format!("初始化 HTTP 客户端失败: {err}"))?;
    let mut headers = header::HeaderMap::new();
    for pair in request
        .headers
        .iter()
        .filter(|pair| pair.enabled && !pair.name.trim().is_empty())
    {
        let name = header::HeaderName::from_bytes(pair.name.trim().as_bytes())
            .map_err(|_| format!("请求头名称无效: {}", pair.name))?;
        // 长度和分块编码由客户端根据实际正文生成，避免导入旧值造成请求挂起。
        if name == header::CONTENT_LENGTH || name == header::TRANSFER_ENCODING {
            continue;
        }
        let value = header::HeaderValue::from_str(&pair.value)
            .map_err(|_| format!("请求头值无效: {}", pair.name))?;
        headers.append(name, value);
    }
    if request.auth.kind != "none" && headers.contains_key(header::AUTHORIZATION) {
        return Err("Headers 已有 Authorization，请选择「无认证」或删除该请求头".into());
    }
    let mut outgoing = client.request(method, url).headers(headers);
    outgoing = match request.auth.kind.as_str() {
        "none" => outgoing,
        "basic" => outgoing.basic_auth(request.auth.username, Some(request.auth.password)),
        "bearer" => outgoing.bearer_auth(request.auth.token),
        _ => return Err("不支持的认证方式".into()),
    };
    match request.body_type.as_str() {
        "none" => {}
        "raw" => outgoing = outgoing.body(request.body),
        "form" => {
            let pairs: Vec<_> = request
                .form
                .iter()
                .filter(|pair| pair.enabled && !pair.name.is_empty())
                .map(|pair| (&pair.name, &pair.value))
                .collect();
            if pairs
                .iter()
                .map(|(name, value)| name.len() + value.len())
                .sum::<usize>()
                > MAX_BODY
            {
                return Err("表单超过 4 MB".into());
            }
            outgoing = outgoing.form(&pairs);
        }
        _ => return Err("不支持的请求体类型".into()),
    }
    Ok(outgoing)
}

async fn execute(request: HttpRequest) -> Result<HttpResponse, String> {
    let outgoing = build(request)?;
    let start = Instant::now();
    let mut response = outgoing.send().await.map_err(network_error)?;
    let status = response.status();
    let url = response.url().to_string();
    let headers = response
        .headers()
        .iter()
        .map(|(name, value)| Pair {
            name: name.to_string(),
            value: String::from_utf8_lossy(value.as_bytes()).into_owned(),
            enabled: true,
        })
        .collect();
    let content_type = response
        .headers()
        .get(header::CONTENT_TYPE)
        .and_then(|value| value.to_str().ok())
        .unwrap_or("")
        .to_string();
    let mut bytes = Vec::new();
    let mut truncated = false;
    while let Some(chunk) = response.chunk().await.map_err(network_error)? {
        let remaining = MAX_BODY - bytes.len();
        bytes.extend_from_slice(&chunk[..chunk.len().min(remaining)]);
        if chunk.len() > remaining {
            truncated = true;
            break;
        }
    }
    let is_binary = content_type.starts_with("image/")
        || content_type.starts_with("audio/")
        || content_type.starts_with("video/")
        || bytes.contains(&0);
    let encoding = content_type
        .split(';')
        .find_map(|part| {
            let (key, value) = part.trim().split_once('=')?;
            key.eq_ignore_ascii_case("charset")
                .then(|| encoding_rs::Encoding::for_label(value.trim_matches('"').as_bytes()))
                .flatten()
        })
        .unwrap_or(encoding_rs::UTF_8);
    let body = if is_binary {
        String::new()
    } else {
        encoding.decode(&bytes).0.into_owned()
    };
    Ok(HttpResponse {
        status: status.as_u16(),
        status_text: status.canonical_reason().unwrap_or("").into(),
        url,
        duration_ms: start.elapsed().as_millis(),
        size: bytes.len(),
        headers,
        body,
        is_binary,
        truncated,
    })
}

fn network_error(error: reqwest::Error) -> String {
    // URL 可能包含密钥，错误信息不回显请求 URL，也不写日志。
    if error.is_timeout() {
        "请求超时，请检查服务或增大超时时间".into()
    } else if error.is_connect() {
        "连接失败，请检查地址、服务是否启动及 HTTPS 证书".into()
    } else if error.is_redirect() {
        "重定向次数超过 10 次".into()
    } else {
        format!("请求失败: {}", error.without_url())
    }
}

#[cfg(test)]
mod tests;
