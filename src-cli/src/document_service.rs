use std::{
    io::{BufRead, BufReader, Read, Write},
    path::Path,
    process::{Child, ChildStdin, ChildStdout, Command, Stdio},
};

use serde_json::{Value, json};

const MAX_MESSAGE_BYTES: usize = 1024 * 1024;
const MAX_HEADER_BYTES: usize = 8192;

pub struct DocumentService {
    child: Child,
    input: ChildStdin,
    output: BufReader<ChildStdout>,
    next_id: u64,
}

impl DocumentService {
    pub fn start(executable: &Path, variables: &str) -> Result<Self, String> {
        let mut child = Command::new(executable)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::inherit())
            .spawn()
            .map_err(|error| {
                format!(
                    "Could not start document service {}: {error}",
                    executable.display()
                )
            })?;
        let input = child.stdin.take().ok_or("Document service has no stdin")?;
        let output = child
            .stdout
            .take()
            .ok_or("Document service has no stdout")?;
        let mut service = Self {
            child,
            input,
            output: BufReader::new(output),
            next_id: 0,
        };
        service.request("initialize", json!({"capabilities": {}}))?;
        let publication = service.request(
            "expression/setVariableDocument",
            json!({"source": variables}),
        )?;
        let diagnostics = publication["diagnostics"]
            .as_array()
            .ok_or("Document service returned invalid variable diagnostics")?;
        if !diagnostics.is_empty() {
            let messages = diagnostics
                .iter()
                .map(|diagnostic| {
                    diagnostic["message"]
                        .as_str()
                        .unwrap_or("Invalid variables document")
                })
                .collect::<Vec<_>>()
                .join("; ");
            return Err(format!("Invalid variables document: {messages}"));
        }
        Ok(service)
    }

    pub fn request(&mut self, method: &str, params: Value) -> Result<Value, String> {
        self.next_id += 1;
        let id = self.next_id;
        let message = serde_json::to_vec(&json!({
            "jsonrpc": "2.0", "id": id, "method": method, "params": params
        }))
        .map_err(|error| error.to_string())?;
        if message.len() > MAX_MESSAGE_BYTES {
            return Err("Document service request exceeds the size limit".into());
        }
        write!(self.input, "Content-Length: {}\r\n\r\n", message.len())
            .and_then(|()| self.input.write_all(&message))
            .and_then(|()| self.input.flush())
            .map_err(|error| format!("Could not send document service request: {error}"))?;

        loop {
            let mut size = None;
            let mut header_bytes = 0usize;
            loop {
                let mut line = Vec::new();
                let read = self
                    .output
                    .read_until(b'\n', &mut line)
                    .map_err(|error| format!("Could not read document service header: {error}"))?;
                if read == 0 {
                    return Err("Document service closed before responding".into());
                }
                header_bytes += read;
                if header_bytes > MAX_HEADER_BYTES {
                    return Err("Document service header exceeds the size limit".into());
                }
                let line = std::str::from_utf8(&line)
                    .map_err(|error| format!("Invalid document service header: {error}"))?
                    .trim_end_matches(['\r', '\n']);
                if line.is_empty() {
                    break;
                }
                let (name, value) = line
                    .split_once(':')
                    .ok_or("Invalid document service header")?;
                if name.eq_ignore_ascii_case("content-length") {
                    if size.is_some() {
                        return Err("Duplicate document service content length".into());
                    }
                    let length = value
                        .trim()
                        .parse::<usize>()
                        .map_err(|error| format!("Invalid document service length: {error}"))?;
                    if length > MAX_MESSAGE_BYTES {
                        return Err("Document service response exceeds the size limit".into());
                    }
                    size = Some(length);
                }
            }
            let mut body = vec![0; size.ok_or("Missing document service content length")?];
            self.output
                .read_exact(&mut body)
                .map_err(|error| format!("Could not read document service response: {error}"))?;
            let response: Value = serde_json::from_slice(&body)
                .map_err(|error| format!("Invalid document service response: {error}"))?;
            if response.get("id").is_none() {
                continue;
            }
            if response["id"].as_u64() != Some(id) {
                return Err("Document service returned an unexpected response ID".into());
            }
            if let Some(error) = response.get("error") {
                return Err(format!("Document service {method} failed: {error}"));
            }
            return response
                .get("result")
                .cloned()
                .ok_or_else(|| format!("Document service {method} returned no result"));
        }
    }
}

impl Drop for DocumentService {
    fn drop(&mut self) {
        if let Err(error) = self.child.kill() {
            match self.child.try_wait() {
                Ok(Some(_)) => {}
                Ok(None) | Err(_) => tracing::warn!("Could not stop document service: {error}"),
            }
        }
        if let Err(error) = self.child.wait() {
            tracing::warn!("Could not wait for document service: {error}");
        }
    }
}
