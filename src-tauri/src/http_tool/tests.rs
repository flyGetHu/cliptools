use super::*;
use std::{
    io::{Read, Write},
    net::{TcpListener, TcpStream},
    sync::{mpsc, Arc},
    thread,
};

fn request(url: &str) -> HttpRequest {
    HttpRequest {
        method: "GET".into(),
        url: url.into(),
        headers: vec![],
        body_type: "none".into(),
        body: String::new(),
        form: vec![],
        auth: Auth {
            kind: "none".into(),
            username: String::new(),
            password: String::new(),
            token: String::new(),
        },
        timeout_ms: 2000,
        follow_redirects: true,
        insecure: false,
    }
}
fn pair(name: &str, value: &str) -> Pair {
    Pair {
        name: name.into(),
        value: value.into(),
        enabled: true,
    }
}
fn read_request(stream: &mut TcpStream) -> String {
    stream
        .set_read_timeout(Some(Duration::from_secs(3)))
        .unwrap();
    let mut data = Vec::new();
    let mut buffer = [0; 4096];
    loop {
        let len = stream.read(&mut buffer).unwrap();
        if len == 0 {
            break;
        }
        data.extend_from_slice(&buffer[..len]);
        let text = String::from_utf8_lossy(&data);
        if let Some(end) = text.find("\r\n\r\n") {
            let length = text[..end]
                .lines()
                .find_map(|line| {
                    let (name, value) = line.split_once(':')?;
                    name.eq_ignore_ascii_case("content-length")
                        .then(|| value.trim().parse::<usize>().unwrap())
                })
                .unwrap_or(0);
            if data.len() >= end + 4 + length {
                break;
            }
        }
    }
    String::from_utf8(data).unwrap()
}
fn server(response: Vec<u8>, delay: Duration) -> (String, mpsc::Receiver<String>) {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let url = format!("http://{}/echo", listener.local_addr().unwrap());
    let (send, receive) = mpsc::channel();
    thread::spawn(move || {
        let (mut stream, _) = listener.accept().unwrap();
        let text = read_request(&mut stream);
        let _ = send.send(text);
        thread::sleep(delay);
        let _ = stream.write_all(&response);
    });
    (url, receive)
}
fn response(status: &str, headers: &str, body: &[u8]) -> Vec<u8> {
    let mut response = format!(
        "HTTP/1.1 {status}\r\nConnection: close\r\nContent-Length: {}\r\n{headers}\r\n",
        body.len()
    )
    .into_bytes();
    response.extend_from_slice(body);
    response
}

#[tokio::test]
async fn sends_exact_body_duplicate_headers_auth_and_keeps_error_responses() {
    let body = r#"{"id":123456789012345678901234567890,"name":"中文 & ="}"#;
    let (url, captured) = server(
        response(
            "422 Unprocessable Entity",
            "Content-Type: application/json\r\nX-Reply: first\r\nX-Reply: second\r\n",
            body.as_bytes(),
        ),
        Duration::ZERO,
    );
    let mut input = request(&url);
    input.method = "POST".into();
    input.body_type = "raw".into();
    input.body = body.into();
    input.headers = vec![
        pair("Content-Type", "application/json"),
        pair("X-Test", "one"),
        pair("X-Test", "two"),
        pair("Content-Length", "999999"),
    ];
    input.auth.kind = "basic".into();
    input.auth.username = "test".into();
    input.auth.password = "pass".into();
    let result = execute(input).await.unwrap();
    assert_eq!(result.status, 422);
    assert_eq!(result.body, body);
    assert!(!result.truncated);
    assert_eq!(
        result
            .headers
            .iter()
            .filter(|pair| pair.name == "x-reply")
            .count(),
        2
    );
    let sent = captured.recv().unwrap();
    assert!(sent.starts_with("POST /echo HTTP/1.1"));
    assert!(sent.ends_with(body));
    assert!(sent.to_lowercase().contains("x-test: one\r\nx-test: two"));
    assert!(sent.contains("Basic dGVzdDpwYXNz"));
    assert!(!sent.contains("999999"));
}

#[tokio::test]
async fn encodes_form_and_omits_disabled_rows() {
    let (url, captured) = server(response("200 OK", "", b"ok"), Duration::ZERO);
    let mut input = request(&url);
    input.method = "POST".into();
    input.body_type = "form".into();
    input.form = vec![
        pair("q", "a b&="),
        pair("q", "中文"),
        Pair {
            enabled: false,
            ..pair("skip", "no")
        },
    ];
    execute(input).await.unwrap();
    let sent = captured.recv().unwrap();
    assert!(sent.ends_with("q=a+b%26%3D&q=%E4%B8%AD%E6%96%87"));
    assert!(sent.contains("application/x-www-form-urlencoded"));
}

#[tokio::test]
async fn redirect_policy_is_respected() {
    let (destination, received) = server(response("200 OK", "", b"done"), Duration::ZERO);
    let (url, _) = server(
        response("302 Found", &format!("Location: {destination}\r\n"), b""),
        Duration::ZERO,
    );
    let result = execute(request(&url)).await.unwrap();
    assert_eq!(result.status, 200);
    assert_eq!(result.url, destination);
    received.recv().unwrap();
    let (url, _) = server(
        response("302 Found", "Location: http://127.0.0.1:1/\r\n", b""),
        Duration::ZERO,
    );
    let mut input = request(&url);
    input.follow_redirects = false;
    assert_eq!(execute(input).await.unwrap().status, 302);
}

#[tokio::test]
async fn timeout_and_cancellation_do_not_stall_later_requests() {
    let (url, _) = server(response("200 OK", "", b"late"), Duration::from_millis(300));
    let mut input = request(&url);
    input.timeout_ms = 100;
    assert!(execute(input).await.unwrap_err().contains("超时"));
    let (url, accepted) = server(response("200 OK", "", b"late"), Duration::from_millis(300));
    let state = Arc::new(HttpState::default());
    let task_state = state.clone();
    let task = tokio::spawn(async move {
        task_state
            .send(
                "http",
                SendRequest {
                    id: "first".into(),
                    request: request(&url),
                },
            )
            .await
    });
    tokio::task::spawn_blocking(move || accepted.recv().unwrap())
        .await
        .unwrap();
    state.cancel("http", "first").unwrap();
    assert_eq!(task.await.unwrap().unwrap_err(), "请求已取消");
    assert!(state.0.lock().unwrap().active.is_empty());
    // 取消先到也生效；插件 B 的取消不能影响插件 A。
    state.cancel("other", "second").unwrap();
    let (url, _) = server(response("204 No Content", "", b""), Duration::ZERO);
    assert_eq!(
        state
            .send(
                "http",
                SendRequest {
                    id: "second".into(),
                    request: request(&url)
                }
            )
            .await
            .unwrap()
            .status,
        204
    );
    state.cancel("http", "early").unwrap();
    assert_eq!(
        state
            .send(
                "http",
                SendRequest {
                    id: "early".into(),
                    request: request("http://127.0.0.1:1")
                }
            )
            .await
            .unwrap_err(),
        "请求已取消"
    );
}

#[tokio::test]
async fn bounds_large_bodies_and_decodes_declared_charset() {
    let (url, _) = server(
        response(
            "200 OK",
            "Content-Type: text/plain\r\n",
            &vec![b'x'; MAX_BODY + 16],
        ),
        Duration::ZERO,
    );
    let result = execute(request(&url)).await.unwrap();
    assert!(result.truncated);
    assert_eq!(result.size, MAX_BODY);
    let (url, _) = server(
        response(
            "200 OK",
            "Content-Type: text/plain; charset=gbk\r\n",
            &[0xd6, 0xd0, 0xce, 0xc4],
        ),
        Duration::ZERO,
    );
    assert_eq!(execute(request(&url)).await.unwrap().body, "中文");
    let (url, _) = server(
        response("200 OK", "Content-Type: image/png\r\n", &[0, 1, 2]),
        Duration::ZERO,
    );
    assert!(execute(request(&url)).await.unwrap().is_binary);
}

#[tokio::test]
async fn invalid_input_is_rejected_before_network_access() {
    assert!(build(request("file:///C:/secret")).is_err());
    assert!(build(request("http://name:pass@localhost")).is_err());
    let mut input = request("http://localhost");
    input.timeout_ms = 0;
    assert!(build(input).is_err());
    let mut input = request("http://localhost");
    input.headers = vec![pair("X-Test", "injected\r\nvalue")];
    assert!(build(input).is_err());
    let mut input = request("http://localhost");
    input.body = "x".repeat(MAX_BODY + 1);
    assert!(build(input).is_err());
    let mut input = request("http://localhost");
    input.auth.kind = "bearer".into();
    input.headers = vec![pair("Authorization", "Basic test")];
    assert!(build(input).is_err());
}
