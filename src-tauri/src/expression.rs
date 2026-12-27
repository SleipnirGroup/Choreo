use std::{
    error::Error,
    io::{self, ErrorKind},
    path::{Path, PathBuf},
    process::Stdio,
    sync::Arc,
    time::Duration,
};

use futures_util::{SinkExt, StreamExt};
use tokio::{
    io::{AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader},
    net::{TcpListener, TcpStream},
    process::Command,
    sync::{Mutex, Semaphore},
    task::{JoinHandle, JoinSet},
};
use tokio_tungstenite::{
    accept_hdr_async_with_config,
    tungstenite::{
        Message,
        handshake::server::{ErrorResponse, Request, Response},
        http::StatusCode,
        protocol::WebSocketConfig,
    },
};

const MAX_MESSAGE_BYTES: usize = 1024 * 1024;
const MAX_HEADER_BYTES: usize = 8192;
type BridgeResult<T> = Result<T, Box<dyn Error + Send + Sync>>;

struct Host {
    url: String,
    task: JoinHandle<()>,
}

#[derive(Default)]
pub struct ExpressionBridge {
    host: Mutex<Option<Host>>,
}

impl ExpressionBridge {
    pub async fn reset(&self) {
        if let Some(mut host) = self.host.lock().await.take() {
            host.task.abort();
            let _ = (&mut host.task).await;
        }
    }

    pub async fn endpoint(&self, app: &tauri::AppHandle) -> BridgeResult<String> {
        let mut host = self.host.lock().await;
        if let Some(existing) = host.as_ref()
            && !existing.task.is_finished()
        {
            return Ok(existing.url.clone());
        }

        let executable = crate::native_sidecar::executable(
            app,
            "CHOREO_EXPRESSION_SERVER",
            "choreo_document_server",
        )?;
        if !executable.is_file() {
            return Err(format!("Expression service not found: {}", executable.display()).into());
        }
        let listener = TcpListener::bind(("127.0.0.1", 0)).await?;
        let address = listener.local_addr()?;
        let token = uuid::Uuid::new_v4().to_string();
        let url = format!("ws://{address}/{token}");
        let task = tokio::spawn(run_host(listener, token, executable));
        *host = Some(Host {
            url: url.clone(),
            task,
        });
        Ok(url)
    }
}

impl Drop for Host {
    fn drop(&mut self) {
        self.task.abort();
    }
}

async fn run_host(listener: TcpListener, token: String, executable: PathBuf) {
    let connections = Arc::new(Semaphore::new(1));
    let mut tasks = JoinSet::new();
    loop {
        let accepted = tokio::select! {
            accepted = listener.accept() => accepted,
            Some(result) = tasks.join_next(), if !tasks.is_empty() => {
                if let Err(error) = result {
                    tracing::error!("Expression service connection task failed: {error}");
                }
                continue;
            }
        };
        let (stream, _) = match accepted {
            Ok(connection) => connection,
            Err(error) => {
                tracing::error!("Expression service listener failed: {error}");
                return;
            }
        };
        let Ok(permit) = connections.clone().try_acquire_owned() else {
            tracing::warn!("Rejected an extra expression service connection");
            continue;
        };
        let token = token.clone();
        let executable = executable.clone();
        tasks.spawn(async move {
            let _permit = permit;
            if let Err(error) = bridge_connection(stream, &token, &executable).await {
                tracing::error!("Expression service connection failed: {error}");
            }
        });
    }
}

fn allow_origin(origin: &str) -> bool {
    matches!(
        origin,
        "http://localhost:1420"
            | "http://127.0.0.1:1420"
            | "http://tauri.localhost"
            | "https://tauri.localhost"
            | "tauri://localhost"
    )
}

async fn bridge_connection(stream: TcpStream, token: &str, executable: &Path) -> BridgeResult<()> {
    let expected_path = format!("/{token}");
    let callback = |request: &Request, response: Response| -> Result<Response, ErrorResponse> {
        let origin = request
            .headers()
            .get("origin")
            .and_then(|value| value.to_str().ok());
        if request.uri().path() != expected_path || !origin.is_some_and(allow_origin) {
            return Err(Response::builder()
                .status(StatusCode::FORBIDDEN)
                .body(Some("Forbidden".to_string()))
                .expect("valid forbidden response"));
        }
        Ok(response)
    };
    let config = WebSocketConfig::default()
        .max_message_size(Some(MAX_MESSAGE_BYTES))
        .max_frame_size(Some(MAX_MESSAGE_BYTES));
    let socket = tokio::time::timeout(
        Duration::from_secs(5),
        accept_hdr_async_with_config(stream, callback, Some(config)),
    )
    .await??;
    let mut child = Command::new(executable)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::inherit())
        .kill_on_drop(true)
        .spawn()?;
    let mut stdin = child
        .stdin
        .take()
        .ok_or("Expression service has no stdin")?;
    let stdout = child
        .stdout
        .take()
        .ok_or("Expression service has no stdout")?;
    let mut stdout = BufReader::new(stdout);
    let (mut sink, mut stream) = socket.split();

    let incoming = async {
        while let Some(message) = stream.next().await {
            match message? {
                Message::Text(text) => {
                    let bytes = text.as_bytes();
                    stdin
                        .write_all(format!("Content-Length: {}\r\n\r\n", bytes.len()).as_bytes())
                        .await?;
                    stdin.write_all(bytes).await?;
                    stdin.flush().await?;
                }
                Message::Close(_) => return Ok::<(), Box<dyn Error + Send + Sync>>(()),
                Message::Binary(_) => {
                    return Err("Expression service requires text messages".into());
                }
                _ => {}
            }
        }
        Ok(())
    };
    let outgoing = async {
        loop {
            let message = read_frame(&mut stdout).await?;
            sink.send(Message::Text(message.into())).await?;
        }
        #[allow(unreachable_code)]
        Ok::<(), Box<dyn Error + Send + Sync>>(())
    };
    let result = tokio::select! {
        result = incoming => result,
        result = outgoing => result,
    };
    child.kill().await?;
    child.wait().await?;
    result
}

async fn read_frame<R: tokio::io::AsyncBufRead + Unpin>(reader: &mut R) -> BridgeResult<String> {
    let mut header = Vec::new();
    (&mut *reader)
        .take((MAX_HEADER_BYTES + 1) as u64)
        .read_until(b'\n', &mut header)
        .await?;
    if header.len() > MAX_HEADER_BYTES {
        return Err("Expression service header is too large".into());
    }
    let line = std::str::from_utf8(&header)?.trim_end_matches("\r\n");
    let length: usize = line
        .strip_prefix("Content-Length: ")
        .ok_or("Invalid expression service header")?
        .parse()?;
    if length > MAX_MESSAGE_BYTES {
        return Err("Expression service message is too large".into());
    }
    let mut separator = [0; 2];
    reader.read_exact(&mut separator).await?;
    if separator != *b"\r\n" {
        return Err(io::Error::new(ErrorKind::InvalidData, "Invalid header separator").into());
    }
    let mut body = vec![0; length];
    reader.read_exact(&mut body).await?;
    Ok(String::from_utf8(body)?)
}

#[tauri::command]
pub async fn expression_service_url(
    app: tauri::AppHandle,
    bridge: tauri::State<'_, ExpressionBridge>,
) -> Result<String, String> {
    bridge
        .endpoint(&app)
        .await
        .map_err(|error| error.to_string())
}

#[cfg(test)]
mod tests {
    use std::{path::PathBuf, time::Duration};

    use super::{ExpressionBridge, Host, MAX_MESSAGE_BYTES, allow_origin, read_frame, run_host};
    use futures_util::{SinkExt, StreamExt};
    use tokio::io::BufReader;
    use tokio_tungstenite::tungstenite::{Message, client::IntoClientRequest};

    #[tokio::test]
    async fn reads_framed_utf8_and_rejects_bad_frames() {
        let mut valid = BufReader::new(&b"Content-Length: 4\r\n\r\n\xF0\x9F\x98\x80"[..]);
        assert_eq!(read_frame(&mut valid).await.unwrap(), "\u{1f600}");

        let mut bad = BufReader::new(&b"Content-Length: 2\r\n\r\nx"[..]);
        assert!(read_frame(&mut bad).await.is_err());
        let oversized = format!("Content-Length: {}\r\n\r\n", MAX_MESSAGE_BYTES + 1);
        assert!(
            read_frame(&mut BufReader::new(oversized.as_bytes()))
                .await
                .is_err()
        );
    }

    #[test]
    fn restricts_browser_origins() {
        assert!(allow_origin("http://tauri.localhost"));
        assert!(allow_origin("http://localhost:1420"));
        assert!(!allow_origin("https://example.com"));
        assert!(!allow_origin("http://localhost:1421"));
    }

    #[tokio::test]
    async fn reset_stops_the_host() {
        let task = tokio::spawn(std::future::pending());
        let abort = task.abort_handle();
        let bridge = ExpressionBridge::default();
        *bridge.host.lock().await = Some(Host {
            url: "ws://localhost".into(),
            task,
        });
        bridge.reset().await;
        assert!(abort.is_finished());
        assert!(bridge.host.lock().await.is_none());
    }

    #[tokio::test]
    #[ignore = "requires CHOREO_EXPRESSION_SERVER to name a built native service"]
    async fn forwards_requests_to_native_service() {
        let executable = PathBuf::from(
            std::env::var_os("CHOREO_EXPRESSION_SERVER")
                .expect("CHOREO_EXPRESSION_SERVER must name the native service"),
        );
        let listener = tokio::net::TcpListener::bind(("127.0.0.1", 0))
            .await
            .unwrap();
        let address = listener.local_addr().unwrap();
        let host = tokio::spawn(run_host(listener, "test-token".to_string(), executable));
        let mut request = format!("ws://{address}/test-token")
            .into_client_request()
            .unwrap();
        request
            .headers_mut()
            .insert("origin", "http://localhost:1420".parse().unwrap());
        let (mut socket, _) = tokio_tungstenite::connect_async(request).await.unwrap();

        for (id, method, params) in [
            (1, "initialize", serde_json::json!({})),
            (
                2,
                "expression/analyze",
                serde_json::json!({"expression": "2 m"}),
            ),
            (
                3,
                "expression/setVariableDocument",
                serde_json::json!({"source": "length: Length = 2 m;"}),
            ),
        ] {
            let message = serde_json::json!({
                "jsonrpc": "2.0", "id": id, "method": method, "params": params
            });
            socket
                .send(Message::Text(message.to_string().into()))
                .await
                .unwrap();
            let response = tokio::time::timeout(Duration::from_secs(30), socket.next())
                .await
                .unwrap()
                .unwrap()
                .unwrap()
                .into_text()
                .unwrap();
            let response: serde_json::Value = serde_json::from_str(&response).unwrap();
            assert_eq!(response["id"], id);
            assert!(response.get("error").is_none(), "{response}");
        }

        socket
            .send(Message::Text(
                serde_json::json!({
                    "jsonrpc": "2.0", "id": 4,
                    "method": "choreo/evaluateConfig", "params": {}
                })
                .to_string()
                .into(),
            ))
            .await
            .unwrap();
        let response = tokio::time::timeout(Duration::from_secs(30), socket.next())
            .await
            .unwrap()
            .unwrap()
            .unwrap()
            .into_text()
            .unwrap();
        let response: serde_json::Value = serde_json::from_str(&response).unwrap();
        assert_eq!(response["id"], 4);
        assert!(
            response["error"]["message"]
                .as_str()
                .is_some_and(|message| message.contains("config.mass")),
            "{response}"
        );
        socket.close(None).await.unwrap();
        host.abort();
    }
}
