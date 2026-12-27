use std::{
    ffi::OsString,
    fs,
    io::{BufWriter, Write},
    iter::repeat_with,
    path::PathBuf,
};

use zip;

use crate::{
    ChoreoError, ChoreoResult,
    spec::{project::ProjectFile, trajectory::TrajectoryFile},
};

fn tmpname(prefix: &str, suffix: &str, rand_len: usize) -> OsString {
    let capacity = prefix
        .len()
        .saturating_add(suffix.len())
        .saturating_add(rand_len);
    let mut buf = OsString::with_capacity(capacity);
    buf.push(prefix);
    let mut char_buf = [0u8; 4];
    for c in repeat_with(fastrand::alphanumeric).take(rand_len) {
        buf.push(c.encode_utf8(&mut char_buf));
    }
    buf.push(suffix);
    buf
}

pub fn create_diagnostic_file(
    project: ProjectFile,
    trajectory_files: Vec<TrajectoryFile>,
    logs: Vec<String>,
) -> ChoreoResult<PathBuf> {
    let dir = std::env::temp_dir().join("choreo-diagnostics");
    fs::create_dir_all(&dir)?;
    let temp_path = dir.join(tmpname("choreo-diagnostics-", ".zip", 8));
    let writer = BufWriter::new(fs::File::create(&temp_path)?);
    let mut zip = zip::ZipWriter::new(writer);

    let options = zip::write::SimpleFileOptions::default()
        .compression_method(zip::CompressionMethod::Stored)
        .unix_permissions(0o755);

    zip.start_file("project.chor", options)?;
    serde_json::to_writer(&mut zip, &project)?;

    for trajectory_file in trajectory_files {
        let trajectory_file_name = format!("{}.traj", trajectory_file.name);
        zip.start_file(trajectory_file_name, options)?;
        serde_json::to_writer(&mut zip, &trajectory_file)?;
    }

    zip.start_file("log.txt", options)?;
    for log in logs {
        zip.write_all(log.as_bytes())?;
    }

    zip.finish()?;
    Ok(temp_path)
}

pub fn create_v4_diagnostic_file(
    project: serde_json::Value,
    trajectory_files: Vec<serde_json::Value>,
    variables: String,
    logs: Vec<String>,
) -> ChoreoResult<PathBuf> {
    let dir = std::env::temp_dir().join("choreo-diagnostics");
    fs::create_dir_all(&dir)?;
    let temp_path = dir.join(tmpname("choreo-diagnostics-", ".zip", 8));
    let writer = BufWriter::new(fs::File::create(&temp_path)?);
    let mut zip = zip::ZipWriter::new(writer);
    let options = zip::write::SimpleFileOptions::default()
        .compression_method(zip::CompressionMethod::Stored)
        .unix_permissions(0o644);
    zip.start_file("project.chor", options)?;
    serde_json::to_writer(&mut zip, &project)?;
    for (index, trajectory) in trajectory_files.iter().enumerate() {
        zip.start_file(format!("trajectory-{index}.traj"), options)?;
        serde_json::to_writer(&mut zip, trajectory)?;
    }
    zip.start_file("variables.txt", options)?;
    zip.write_all(variables.as_bytes())?;
    zip.start_file("log.txt", options)?;
    for log in logs {
        zip.write_all(log.as_bytes())?;
    }
    zip.finish()?;
    Ok(temp_path)
}

pub fn get_log_lines(log_dir: Option<PathBuf>) -> Vec<String> {
    if let Some(dir) = log_dir {
        tracing::debug!("Looking for log files in {:}", dir.display());
        match std::fs::read_dir(dir) {
            Ok(dir_content) => {
                let mut log_files = dir_content
                    .filter_map(|entry| entry.ok())
                    .filter(|entry| entry.file_type().map(|ft| ft.is_file()).unwrap_or(false))
                    .filter(|entry| entry.file_name().to_string_lossy().ends_with(".log"))
                    .collect::<Vec<_>>();
                log_files.sort_by_key(|entry| {
                    entry
                        .metadata()
                        .map(|m| m.modified().unwrap_or(std::time::SystemTime::UNIX_EPOCH))
                        .unwrap_or(std::time::SystemTime::UNIX_EPOCH)
                });
                let log_file = log_files.last().ok_or(ChoreoError::FileNotFound(None));
                match log_file {
                    Ok(log_file) => std::fs::read_to_string(log_file.path())
                        .unwrap_or_else(|e| {
                            tracing::error!("{e}");
                            String::new()
                        })
                        .lines()
                        .map(|line| format!("{line}\n"))
                        .collect::<Vec<String>>(),
                    Err(e) => {
                        tracing::error!("{e}");
                        Vec::new()
                    }
                }
            }
            Err(e) => {
                tracing::error!("{e}");
                Vec::new()
            }
        }
    } else {
        Vec::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Read;

    #[test]
    fn v4_diagnostic_contains_current_document_and_variables() {
        let project = serde_json::json!({"version": 4, "name": "Project"});
        let trajectory = serde_json::json!({"version": 4, "name": "Path"});
        let file = create_v4_diagnostic_file(
            project.clone(),
            vec![trajectory.clone()],
            "mass = 5 kg".into(),
            vec!["log line\n".into()],
        )
        .unwrap();
        let mut archive = zip::ZipArchive::new(fs::File::open(&file).unwrap()).unwrap();
        let saved_project: serde_json::Value =
            serde_json::from_reader(archive.by_name("project.chor").unwrap()).unwrap();
        let saved_trajectory: serde_json::Value =
            serde_json::from_reader(archive.by_name("trajectory-0.traj").unwrap()).unwrap();
        let mut variables = String::new();
        archive
            .by_name("variables.txt")
            .unwrap()
            .read_to_string(&mut variables)
            .unwrap();
        let mut logs = String::new();
        archive
            .by_name("log.txt")
            .unwrap()
            .read_to_string(&mut logs)
            .unwrap();
        assert_eq!(saved_project, project);
        assert_eq!(saved_trajectory, trajectory);
        assert_eq!(variables, "mass = 5 kg");
        assert_eq!(logs, "log line\n");
        drop(archive);
        fs::remove_file(file).unwrap();
    }
}
