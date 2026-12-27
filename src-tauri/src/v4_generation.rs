use std::{
    collections::HashMap,
    path::Path,
    process::Stdio,
    sync::{
        Arc, Mutex,
        atomic::{AtomicBool, Ordering},
    },
    time::Duration,
};

use choreo_core::spec::v4;
use futures_util::StreamExt;
use serde_json::Value;
use tauri::{Emitter, Manager};
use tokio::{
    io::{AsyncRead, AsyncReadExt},
    net::TcpListener,
    process::Command,
    sync::oneshot,
    task::JoinHandle,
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

const MAX_OUTPUT_BYTES: u64 = 64 * 1024 * 1024;
const MAX_LOG_BYTES: usize = 64 * 1024;
const MAX_PROGRESS_BYTES: usize = 64 * 1024 * 1024;

type CancelMap = Arc<Mutex<HashMap<i64, Option<oneshot::Sender<()>>>>>;

#[derive(Default)]
pub struct V4Generators {
    running: CancelMap,
}

struct Registration {
    running: CancelMap,
    handle: i64,
}

impl Drop for Registration {
    fn drop(&mut self) {
        match self.running.lock() {
            Ok(mut running) => {
                running.remove(&self.handle);
            }
            Err(error) => tracing::error!("Generator registry poisoned: {error}"),
        }
    }
}

struct ProgressTask(JoinHandle<()>);

impl Drop for ProgressTask {
    fn drop(&mut self) {
        self.0.abort();
    }
}

impl V4Generators {
    fn register(&self, handle: i64) -> Result<(Registration, oneshot::Receiver<()>), String> {
        let mut running = self.running.lock().map_err(|error| error.to_string())?;
        if running.contains_key(&handle) {
            return Err(format!("Generator handle {handle} is already in use"));
        }
        let (sender, receiver) = oneshot::channel();
        running.insert(handle, Some(sender));
        Ok((
            Registration {
                running: self.running.clone(),
                handle,
            },
            receiver,
        ))
    }

    fn cancel(&self, handle: i64) -> Result<(), String> {
        let mut running = self.running.lock().map_err(|error| error.to_string())?;
        let sender = running
            .get_mut(&handle)
            .ok_or_else(|| format!("Generator handle {handle} was not found"))?
            .take()
            .ok_or_else(|| format!("Generator handle {handle} is already cancelling"))?;
        sender
            .send(())
            .map_err(|_| format!("Generator handle {handle} has already stopped"))
    }

    fn cancel_all(&self) -> Result<(), String> {
        let mut running = self.running.lock().map_err(|error| error.to_string())?;
        for (handle, sender) in running.iter_mut() {
            if let Some(sender) = sender.take()
                && sender.send(()).is_err()
            {
                tracing::warn!("Generator handle {handle} has already stopped");
            }
        }
        Ok(())
    }
}

async fn collect_log(mut stream: impl AsyncRead + Unpin) -> std::io::Result<String> {
    let mut buffer = [0; 4096];
    let mut output = Vec::new();
    loop {
        let count = stream.read(&mut buffer).await?;
        if count == 0 {
            break;
        }
        let remaining = MAX_LOG_BYTES.saturating_sub(output.len());
        output.extend_from_slice(&buffer[..count.min(remaining)]);
    }
    Ok(String::from_utf8_lossy(&output).into_owned())
}

async fn receive_progress(
    listener: TcpListener,
    token: String,
    connected: Arc<AtomicBool>,
    emit: impl Fn(Value) + Send + 'static,
) {
    loop {
        let (stream, _) = match listener.accept().await {
            Ok(connection) => connection,
            Err(error) => {
                tracing::error!("Generator progress listener failed: {error}");
                return;
            }
        };
        let expected = format!("/{token}");
        let callback = |request: &Request, response: Response| -> Result<Response, ErrorResponse> {
            if request.uri().path() != expected || request.headers().contains_key("origin") {
                return Err(Response::builder()
                    .status(StatusCode::FORBIDDEN)
                    .body(Some("Forbidden".to_string()))
                    .expect("valid forbidden response"));
            }
            Ok(response)
        };
        let config = WebSocketConfig::default()
            .max_message_size(Some(MAX_PROGRESS_BYTES))
            .max_frame_size(Some(MAX_PROGRESS_BYTES));
        let socket = tokio::time::timeout(
            Duration::from_secs(5),
            accept_hdr_async_with_config(stream, callback, Some(config)),
        )
        .await;
        let mut socket = match socket {
            Ok(Ok(socket)) => socket,
            Ok(Err(error)) => {
                tracing::warn!("Rejected generator progress connection: {error}");
                continue;
            }
            Err(_) => {
                tracing::warn!("Generator progress handshake timed out");
                continue;
            }
        };
        connected.store(true, Ordering::SeqCst);
        while let Some(message) = socket.next().await {
            match message {
                Ok(Message::Text(text)) => match serde_json::from_str::<Value>(&text) {
                    Ok(value) => match v4::validate_progress(&value) {
                        Ok(()) => emit(value),
                        Err(error) => tracing::error!("Invalid generator progress: {error}"),
                    },
                    Err(error) => tracing::error!("Invalid generator progress JSON: {error}"),
                },
                Ok(Message::Close(_)) => return,
                Ok(_) => {}
                Err(error) => {
                    tracing::error!("Generator progress connection failed: {error}");
                    return;
                }
            }
        }
        return;
    }
}

fn check_output(project: &Value, input: &Value, output: &Value) -> Result<(), String> {
    v4::validate_trajectory(output).map_err(|error| error.to_string())?;
    for key in ["uuid", "name", "version", "params"] {
        if output.get(key) != input.get(key) {
            return Err(format!("Generator changed trajectory {key}"));
        }
    }
    if output.get("snapshot") != input.get("params")
        || output.get("config") != project.get("config")
        || output.get("output").is_none_or(Value::is_null)
    {
        return Err("Generator returned an inconsistent output snapshot".into());
    }
    let mut input_events = input["events"].clone();
    let mut output_events = output["events"].clone();
    for events in [&mut input_events, &mut output_events] {
        let events = events
            .as_array_mut()
            .ok_or("Generator returned invalid events")?;
        for event in events {
            event["from"]
                .as_object_mut()
                .ok_or("Generator returned an invalid event anchor")?
                .remove("targetTime");
        }
    }
    if input_events != output_events {
        return Err("Generator changed event inputs".into());
    }
    check_motion_output(project, input, output)?;
    Ok(())
}

fn check_motion_output(project: &Value, input: &Value, result: &Value) -> Result<(), String> {
    let points = input["params"]["waypoints"]
        .as_array()
        .ok_or("Invalid input waypoints")?;
    let motion = &result["output"];
    let times = motion["waypoints"]
        .as_array()
        .ok_or("Invalid output waypoint timestamps")?;
    let intervals = motion["intervals"]
        .as_array()
        .ok_or("Invalid output intervals")?;
    let samples = motion["trajectory"]["samples"]
        .as_array()
        .ok_or("Invalid output samples")?;
    let splits = motion["splits"].as_array().ok_or("Invalid output splits")?;
    if points.len() < 2 || times.len() != points.len() || intervals.len() + 1 != points.len() {
        return Err("Generator output does not match waypoint count".into());
    }
    let expected_type = match project["config"]["driveType"].as_str() {
        Some("Swerve") => "Holonomic",
        Some("Differential") => "Differential",
        _ => return Err("Unsupported generator drive type".into()),
    };
    if motion["sampleType"].as_str() != Some(expected_type) {
        return Err("Generator returned the wrong sample type".into());
    }
    let mut sample_index = 0usize;
    let mut expected_splits = vec![0usize];
    for (index, point) in points.iter().enumerate() {
        let time = times[index].as_f64().ok_or("Invalid waypoint timestamp")?;
        if samples
            .get(sample_index)
            .and_then(|sample| sample["time"].as_f64())
            != Some(time)
        {
            return Err("Generator waypoint timestamps do not match samples".into());
        }
        if index > 0 && index + 1 < points.len() && point["split"].as_bool() == Some(true) {
            expected_splits.push(sample_index);
        }
        if let Some(interval) = intervals.get(index) {
            let count = interval
                .as_u64()
                .and_then(|count| usize::try_from(count).ok())
                .filter(|count| *count > 0)
                .ok_or("Invalid generated interval count")?;
            if point["overrideIntervals"].as_bool() == Some(true)
                && point["intervals"].as_u64() != u64::try_from(count).ok()
            {
                return Err("Generator changed a manual interval count".into());
            }
            sample_index = sample_index
                .checked_add(count)
                .ok_or("Generated interval count overflow")?;
        }
    }
    if sample_index.checked_add(1) != Some(samples.len())
        || splits.len() != expected_splits.len()
        || splits
            .iter()
            .zip(expected_splits)
            .any(|(actual, expected)| actual.as_u64() != u64::try_from(expected).ok())
    {
        return Err("Generator output samples or splits do not match intervals".into());
    }
    let mut previous = 0.0;
    for (index, sample) in samples.iter().enumerate() {
        let time = sample["time"].as_f64().ok_or("Invalid sample timestamp")?;
        if (index == 0 && time != 0.0) || time < previous {
            return Err("Generator sample timestamps are not ordered from zero".into());
        }
        previous = time;
    }
    for event in result["events"].as_array().ok_or("Invalid output events")? {
        let target = &event["from"]["target"];
        let waypoint = match target.as_str() {
            Some("first") => Some(0),
            Some("last") => Some(points.len() - 1),
            Some(_) => None,
            None => target["uuid"].as_str().and_then(|uuid| {
                points
                    .iter()
                    .position(|point| point["uuid"].as_str() == Some(uuid))
            }),
        };
        let time = event["from"]["targetTime"].as_f64();
        if match waypoint {
            Some(index) => time != times[index].as_f64(),
            None => event["enabled"].as_bool() == Some(true) || time.is_some(),
        } {
            return Err("Generator returned an inconsistent event anchor time".into());
        }
    }
    Ok(())
}

async fn generate(
    generators: &V4Generators,
    executable: &Path,
    project: Value,
    trajectory: Value,
    handle: i64,
    ready: impl FnOnce() -> Result<(), String>,
    emit: impl Fn(Value) + Send + 'static,
) -> Result<Value, String> {
    v4::validate_project(&project).map_err(|error| error.to_string())?;
    v4::validate_trajectory(&trajectory).map_err(|error| error.to_string())?;
    if project.get("config").is_none_or(Value::is_null) {
        return Err("A valid evaluated robot configuration is required".into());
    }
    let (_registration, mut cancelled) = generators.register(handle)?;
    ready()?;
    let temp = tempfile::Builder::new()
        .prefix("choreo-generator-")
        .tempdir()
        .map_err(|error| error.to_string())?;
    let project_path = temp.path().join("input.chor");
    let trajectory_path = temp.path().join("input.traj");
    let output_path = temp.path().join("output.traj");
    tokio::fs::write(
        &project_path,
        serde_json::to_vec(&project).map_err(|e| e.to_string())?,
    )
    .await
    .map_err(|error| error.to_string())?;
    tokio::fs::write(
        &trajectory_path,
        serde_json::to_vec(&trajectory).map_err(|e| e.to_string())?,
    )
    .await
    .map_err(|error| error.to_string())?;
    let listener = TcpListener::bind(("127.0.0.1", 0))
        .await
        .map_err(|error| error.to_string())?;
    let address = listener.local_addr().map_err(|error| error.to_string())?;
    let token = uuid::Uuid::new_v4().to_string();
    let url = format!("ws://{address}/{token}");
    let connected = Arc::new(AtomicBool::new(false));
    let mut progress = ProgressTask(tokio::spawn(receive_progress(
        listener,
        token,
        connected.clone(),
        emit,
    )));
    match cancelled.try_recv() {
        Ok(()) | Err(oneshot::error::TryRecvError::Closed) => {
            return Err("Trajectory generation cancelled".into());
        }
        Err(oneshot::error::TryRecvError::Empty) => {}
    }
    let mut child = Command::new(executable)
        .arg("--chor")
        .arg(&project_path)
        .arg("--trajectory")
        .arg(&trajectory_path)
        .arg("--output")
        .arg(&output_path)
        .arg("--progress-url")
        .arg(url)
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .kill_on_drop(true)
        .spawn()
        .map_err(|error| format!("Failed to start native generator: {error}"))?;
    let stdout = child.stdout.take().ok_or("Generator stdout unavailable")?;
    let stderr = child.stderr.take().ok_or("Generator stderr unavailable")?;
    let stdout_task = tokio::spawn(collect_log(stdout));
    let stderr_task = tokio::spawn(collect_log(stderr));
    let status = tokio::select! {
        biased;
        _ = &mut cancelled => {
            child.kill().await.map_err(|error| format!("Failed to stop generator: {error}"))?;
            return Err("Trajectory generation cancelled".into());
        },
        status = child.wait() => status.map_err(|error| error.to_string())?,
    };
    if connected.load(Ordering::SeqCst) {
        match tokio::time::timeout(Duration::from_secs(1), &mut progress.0).await {
            Ok(Ok(())) => {}
            Ok(Err(error)) => tracing::error!("Generator progress task failed: {error}"),
            Err(_) => tracing::warn!("Generator progress connection did not close promptly"),
        }
    }
    let stdout = stdout_task
        .await
        .map_err(|error| error.to_string())?
        .map_err(|error| error.to_string())?;
    let stderr = stderr_task
        .await
        .map_err(|error| error.to_string())?
        .map_err(|error| error.to_string())?;
    if !status.success() {
        return Err(format!(
            "Native generator failed ({status}): {stderr}{stdout}"
        ));
    }
    if !connected.load(Ordering::SeqCst) {
        return Err(format!("Generator progress connection failed: {stderr}"));
    }
    if !stderr.is_empty() {
        tracing::warn!("Native generator diagnostics: {stderr}");
    }
    let metadata = tokio::fs::metadata(&output_path)
        .await
        .map_err(|error| format!("Generator did not produce output: {error}"))?;
    if metadata.len() > MAX_OUTPUT_BYTES {
        return Err("Generator output exceeds the size limit".into());
    }
    let bytes = tokio::fs::read(&output_path)
        .await
        .map_err(|error| error.to_string())?;
    let output = serde_json::from_slice(&bytes).map_err(|error| error.to_string())?;
    check_output(&project, &trajectory, &output)?;
    match cancelled.try_recv() {
        Ok(()) | Err(oneshot::error::TryRecvError::Closed) => {
            return Err("Trajectory generation cancelled".into());
        }
        Err(oneshot::error::TryRecvError::Empty) => {}
    }
    Ok(output)
}

#[tauri::command]
pub async fn generate_v4(
    app: tauri::AppHandle,
    project: Value,
    trajectory: Value,
    handle: i64,
) -> Result<Value, String> {
    let generators = app.state::<V4Generators>();
    let emitter = app.clone();
    let ready_emitter = app.clone();
    generate(
        &generators,
        &crate::native_sidecar::executable(&app, "CHOREO_GENERATOR", "choreo_generator")?,
        project,
        trajectory,
        handle,
        move || {
            ready_emitter
                .emit(&format!("v4-solver-ready-{handle}"), ())
                .map_err(|error| format!("Failed to emit generator readiness: {error}"))
        },
        move |update| {
            if let Err(error) = emitter.emit(&format!("v4-solver-status-{handle}"), update) {
                tracing::error!("Failed to emit generator progress: {error}");
            }
        },
    )
    .await
}

#[tauri::command]
pub fn cancel_v4_generator(
    generators: tauri::State<'_, V4Generators>,
    handle: i64,
) -> Result<(), String> {
    generators.cancel(handle)
}

#[tauri::command]
pub fn cancel_all_v4_generators(generators: tauri::State<'_, V4Generators>) -> Result<(), String> {
    generators.cancel_all()
}

#[cfg(test)]
mod tests {
    use std::{
        path::{Path, PathBuf},
        process::Command,
        sync::{
            Arc,
            atomic::{AtomicBool, Ordering},
        },
        time::Duration,
    };

    use base64::{Engine as _, engine::general_purpose::STANDARD};
    use futures_util::SinkExt;
    use serde_json::{Value, json};
    use tokio_tungstenite::tungstenite::Message;

    use super::{V4Generators, check_output, generate, receive_progress};

    #[tokio::test]
    async fn cancellation_and_duplicate_handles_are_explicit() {
        let generators = V4Generators::default();
        let (registration, receiver) = generators.register(42).unwrap();
        assert!(generators.register(42).is_err());
        generators.cancel(42).unwrap();
        assert!(receiver.await.is_ok());
        assert!(generators.cancel(42).is_err());
        drop(registration);
        assert!(generators.cancel(42).is_err());
        assert!(generators.register(42).is_ok());
    }

    #[tokio::test]
    async fn forwards_valid_sample_progress() {
        let listener = tokio::net::TcpListener::bind(("127.0.0.1", 0))
            .await
            .unwrap();
        let address = listener.local_addr().unwrap();
        let connected = Arc::new(AtomicBool::new(false));
        let (sender, mut receiver) = tokio::sync::mpsc::unbounded_channel();
        let task = tokio::spawn(receive_progress(
            listener,
            "token".to_string(),
            connected.clone(),
            move |value| sender.send(value).unwrap(),
        ));
        let (mut socket, _) = tokio_tungstenite::connect_async(format!("ws://{address}/token"))
            .await
            .unwrap();
        let bytes = [
            1.0_f64, 2.0, 3.0, 0.5, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0, 11.0,
        ]
        .into_iter()
        .flat_map(f64::to_le_bytes)
        .collect::<Vec<_>>();
        let progress = json!({
            "version": 1,
            "event": "incompleteTrajectory",
            "driveType": "Differential",
            "sampleCount": 1,
            "sampleStructType": "struct:DifferentialSample",
            "sampleStructSize": 96,
            "samplesBase64": STANDARD.encode(bytes)
        });
        socket
            .send(Message::Text(progress.to_string().into()))
            .await
            .unwrap();
        let received = tokio::time::timeout(Duration::from_secs(5), receiver.recv())
            .await
            .unwrap()
            .unwrap();
        assert_eq!(received, progress);
        assert!(connected.load(Ordering::SeqCst));
        socket.close(None).await.unwrap();
        task.await.unwrap();
    }

    fn fixture() -> (PathBuf, Value, Value) {
        let worker = PathBuf::from(std::env::var_os("CHOREO_GENERATOR").unwrap());
        let fixture = PathBuf::from(std::env::var_os("CHOREO_GENERATOR_FIXTURE").unwrap());
        let directory = tempfile::tempdir().unwrap();
        assert!(
            Command::new(fixture)
                .arg(directory.path())
                .status()
                .unwrap()
                .success()
        );
        let mut project: Value = serde_json::from_slice(
            &std::fs::read(directory.path().join("schema-project.json")).unwrap(),
        )
        .unwrap();
        let mut trajectory: Value = serde_json::from_slice(
            &std::fs::read(directory.path().join("schema-trajectory.json")).unwrap(),
        )
        .unwrap();
        project["config"]["driveType"] = json!("Differential");
        project["config"].as_object_mut().unwrap().remove("swerve");
        project["config"]["differential"] = json!({"trackwidth": 0.6});
        trajectory["params"]["waypoints"][0]["intervals"] = json!(10);
        trajectory["params"]["waypoints"][0]["overrideIntervals"] = json!(true);
        trajectory["params"]["waypoints"][1]["pose"]["val"]["translation"]["x"] = json!(1);
        (worker, project, trajectory)
    }

    #[tokio::test]
    #[ignore = "requires CHOREO_GENERATOR and CHOREO_GENERATOR_FIXTURE"]
    async fn generates_isolated_v4_output_with_progress() {
        let (worker, project, trajectory) = fixture();
        let (sender, mut progress) = tokio::sync::mpsc::unbounded_channel();
        let output = generate(
            &V4Generators::default(),
            &worker,
            project.clone(),
            trajectory.clone(),
            1,
            || Ok(()),
            move |value| {
                if sender.send(value).is_err() {
                    tracing::warn!("Test progress receiver closed");
                }
            },
        )
        .await
        .unwrap();
        assert_eq!(output["output"]["sampleType"], "Differential");
        assert_eq!(output["output"]["intervals"], json!([10]));
        assert_eq!(
            output["output"]["trajectory"]["samples"]
                .as_array()
                .unwrap()
                .len(),
            11
        );
        assert_eq!(
            output["output"]["waypoints"][1],
            output["output"]["trajectory"]["samples"][10]["time"]
        );
        let mut updates = Vec::new();
        while let Ok(update) = progress.try_recv() {
            updates.push(update);
        }
        assert!(!updates.is_empty(), "generator sent no progress");
        if let Some(samples) = updates
            .iter()
            .find(|update| update["event"] == "incompleteTrajectory")
        {
            assert_eq!(samples["sampleStructType"], "struct:DifferentialSample");
            assert_eq!(samples["sampleStructSize"], 96);
            assert_eq!(
                STANDARD
                    .decode(samples["samplesBase64"].as_str().unwrap())
                    .unwrap()
                    .len(),
                samples["sampleCount"].as_u64().unwrap() as usize * 96
            );
        }
        let mut invalid = output.clone();
        invalid["name"] = json!("changed");
        assert!(check_output(&project, &trajectory, &invalid).is_err());
        let mut invalid = output.clone();
        invalid["output"]["waypoints"][1] = json!(999);
        assert!(check_output(&project, &trajectory, &invalid).is_err());
        let mut invalid = output.clone();
        invalid["output"]["trajectory"]["samples"]
            .as_array_mut()
            .unwrap()
            .pop();
        assert!(check_output(&project, &trajectory, &invalid).is_err());
        let mut invalid = output.clone();
        let samples = invalid["output"]["trajectory"]["samples"]
            .as_array_mut()
            .unwrap();
        samples.push(samples.last().unwrap().clone());
        assert!(check_output(&project, &trajectory, &invalid).is_err());
        let mut invalid = output.clone();
        invalid["events"][0]["from"]["targetTime"] = json!(999);
        assert!(check_output(&project, &trajectory, &invalid).is_err());
        let mut swerve = project;
        swerve["config"]["driveType"] = json!("Swerve");
        swerve["config"]
            .as_object_mut()
            .unwrap()
            .remove("differential");
        swerve["config"]["swerve"] = json!({
            "positions": {
                "vertices": [
                    {"x": 1, "y": 1}, {"x": 1, "y": -1},
                    {"x": -1, "y": -1}, {"x": -1, "y": 1}
                ]
            }
        });
        let output = generate(
            &V4Generators::default(),
            &worker,
            swerve,
            trajectory,
            2,
            || Ok(()),
            |_| {},
        )
        .await
        .unwrap();
        assert_eq!(output["output"]["sampleType"], "Holonomic");
    }

    #[tokio::test]
    #[ignore = "requires CHOREO_GENERATOR and CHOREO_GENERATOR_FIXTURE"]
    async fn cancels_and_reaps_native_worker() {
        let (worker, project, mut trajectory) = fixture();
        trajectory["params"]["waypoints"][0]["intervals"] = json!(200);
        let generators = Arc::new(V4Generators::default());
        let callback_generators = generators.clone();
        let cancelled = Arc::new(AtomicBool::new(false));
        let callback_cancelled = cancelled.clone();
        let result = tokio::time::timeout(
            Duration::from_secs(30),
            generate(
                &generators,
                &worker,
                project,
                trajectory,
                7,
                || Ok(()),
                move |_| {
                    if !callback_cancelled.swap(true, Ordering::SeqCst) {
                        callback_generators.cancel(7).unwrap();
                    }
                },
            ),
        )
        .await
        .expect("worker cancellation timed out");
        assert!(cancelled.load(Ordering::SeqCst));
        assert_eq!(result.unwrap_err(), "Trajectory generation cancelled");
        assert!(generators.register(7).is_ok());
    }

    #[tokio::test]
    #[ignore = "requires CHOREO_GENERATOR and CHOREO_GENERATOR_FIXTURE"]
    async fn cancellation_at_readiness_prevents_worker_start() {
        let (_, project, trajectory) = fixture();
        let generators = V4Generators::default();
        let result = generate(
            &generators,
            Path::new("nonexistent-generator"),
            project,
            trajectory,
            11,
            || generators.cancel(11),
            |_| {},
        )
        .await;
        assert_eq!(result.unwrap_err(), "Trajectory generation cancelled");
        assert!(generators.register(11).is_ok());
    }
}
