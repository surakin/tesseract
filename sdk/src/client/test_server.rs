//! A minimal homeserver on loopback for tests.

use std::sync::Arc;

/// A loopback homeserver answering GETs with `get` and accepting
/// PUTs; returns its URL and every request received.
pub(crate) async fn serve(
    get: (u16, &'static str),
) -> (String, Arc<parking_lot::Mutex<Vec<String>>>) {
    serve_post(get, (200, "{}")).await
}

/// [`serve`] with the answer to every other request chosen too.
pub(crate) async fn serve_post(
    get: (u16, &'static str),
    post: (u16, &'static str),
) -> (String, Arc<parking_lot::Mutex<Vec<String>>>) {
    serve_with(move |request| {
        if request.starts_with("GET ") {
            get
        } else {
            post
        }
    })
    .await
}

/// A loopback homeserver answering each request as `answer` says.
pub(crate) async fn serve_with(
    answer: impl Fn(&str) -> (u16, &'static str) + Send + 'static,
) -> (String, Arc<parking_lot::Mutex<Vec<String>>>) {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
    let base = format!("http://{}", listener.local_addr().unwrap());
    let seen = Arc::new(parking_lot::Mutex::new(Vec::new()));
    let log = Arc::clone(&seen);
    tokio::spawn(async move {
        loop {
            let (mut sock, _) = listener.accept().await.unwrap();
            let mut buf = vec![0u8; 8192];
            let mut got = 0;
            loop {
                let n = sock.read(&mut buf[got..]).await.unwrap();
                if n == 0 {
                    break;
                }
                got += n;
                let text = String::from_utf8_lossy(&buf[..got]);
                if let Some(h) = text.find("\r\n\r\n") {
                    let len = text[..h]
                        .lines()
                        .find_map(|l| {
                            l.to_ascii_lowercase()
                                .strip_prefix("content-length:")
                                .and_then(|v| v.trim().parse::<usize>().ok())
                        })
                        .unwrap_or(0);
                    if got >= h + 4 + len {
                        break;
                    }
                }
            }
            let request = String::from_utf8_lossy(&buf[..got]).to_string();
            let (status, body) = answer(&request);
            log.lock().push(request);
            let resp = format!(
                "HTTP/1.1 {status} X\r\ncontent-type: application/json\r\n\
                 content-length: {}\r\nconnection: close\r\n\r\n{body}",
                body.len()
            );
            sock.write_all(resp.as_bytes()).await.unwrap();
            let _ = sock.shutdown().await;
        }
    });
    (base, seen)
}

pub(crate) async fn logged_in(base: &str) -> matrix_sdk::Client {
    let builder = matrix_sdk::Client::builder()
        .homeserver_url(base)
        .server_versions([matrix_sdk::ruma::api::MatrixVersion::V1_11]);
    restored(builder).await
}

/// [`logged_in`], but asking the server for its versions and unstable features.
pub(crate) async fn logged_in_asking_versions(base: &str) -> matrix_sdk::Client {
    restored(matrix_sdk::Client::builder().homeserver_url(base)).await
}

async fn restored(builder: matrix_sdk::ClientBuilder) -> matrix_sdk::Client {
    let client = builder.build().await.unwrap();
    client
        .restore_session(matrix_sdk::authentication::matrix::MatrixSession {
            meta: matrix_sdk::SessionMeta {
                user_id: matrix_sdk::ruma::user_id!("@me:example.org").to_owned(),
                device_id: matrix_sdk::ruma::device_id!("DEV").to_owned(),
            },
            tokens: matrix_sdk::SessionTokens {
                access_token: "token".to_owned(),
                refresh_token: None,
            },
        })
        .await
        .unwrap();
    client
}
