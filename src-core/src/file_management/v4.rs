//! File operations for v4 documents. The frontend owns the document state.

use std::collections::BTreeMap;
use std::path::Path;

use serde::Serialize;
use serde_json::Value;
use tokio::fs;

use crate::{ChoreoError, ChoreoResult, spec::v4};

use super::{atomic, formatter};

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct NamedTrajectory {
    pub file_name: String,
    pub document: Value,
}

async fn read_path(path: &Path, validate: fn(&Value) -> ChoreoResult<()>) -> ChoreoResult<Value> {
    let bytes = fs::read(path).await?;
    let document: Value = serde_json::from_slice(&bytes)
        .map_err(|error| ChoreoError::Json(format!("{}: {error}", path.display())))?;
    validate(&document)
        .map_err(|error| ChoreoError::Json(format!("{}: {error}", path.display())))?;
    Ok(document)
}

async fn write(
    path: std::path::PathBuf,
    document: &Value,
    validate: fn(&Value) -> ChoreoResult<()>,
) -> ChoreoResult<()> {
    validate(document)?;
    let contents = formatter::to_string_pretty(document)?;
    atomic::replace(path, contents.into_bytes(), false).await
}

/// Read a project using its exact filename, without upgrading or rewriting it.
pub async fn read_project(root: &Path, file_name: &str) -> ChoreoResult<Value> {
    let path = document_path(root, file_name, "chor")?;
    read_path(&path, v4::validate_project).await
}

/// Write a schema-valid project, preserving all supported JSON fields.
pub async fn write_project(root: &Path, file_name: &str, document: &Value) -> ChoreoResult<()> {
    let path = document_path(root, file_name, "chor")?;
    write(path, document, v4::validate_project).await
}

fn document_path(
    root: &Path,
    file_name: &str,
    extension: &str,
) -> ChoreoResult<std::path::PathBuf> {
    let path = atomic::file_path(root, file_name)?;
    if path
        .extension()
        .is_none_or(|actual| !actual.eq_ignore_ascii_case(extension))
    {
        return Err(ChoreoError::Io(format!(
            "Document file must have a .{extension} extension: {file_name:?}"
        )));
    }
    Ok(path)
}

/// Read a trajectory using its exact filename, without upgrading or rewriting
/// it.
pub async fn read_trajectory(root: &Path, file_name: &str) -> ChoreoResult<Value> {
    let path = document_path(root, file_name, "traj")?;
    read_path(&path, v4::validate_trajectory).await
}

/// Write a schema-valid trajectory, including invalid expression drafts.
pub async fn write_trajectory(root: &Path, file_name: &str, document: &Value) -> ChoreoResult<()> {
    let path = document_path(root, file_name, "traj")?;
    write(path, document, v4::validate_trajectory).await
}

/// Write generated Java files under a project-relative output directory.
pub async fn write_java_files(
    root: &Path,
    output_root: &str,
    files: &BTreeMap<String, String>,
) -> ChoreoResult<()> {
    let directory = java_directory(root, output_root)?;
    if files.keys().any(|name| !is_generated_java_name(name)) {
        return Err(ChoreoError::Io("Invalid generated Java filename".into()));
    }
    if files.is_empty() {
        return Ok(());
    }
    fs::create_dir_all(&directory).await?;
    for (name, contents) in files {
        atomic::replace(directory.join(name), contents.as_bytes().to_vec(), false).await?;
    }
    Ok(())
}

fn java_directory(root: &Path, output_root: &str) -> ChoreoResult<std::path::PathBuf> {
    let relative = Path::new(output_root);
    if output_root.trim().is_empty()
        || relative.is_absolute()
        || output_root.contains(':')
        || relative.components().any(|component| {
            matches!(
                component,
                std::path::Component::Prefix(_) | std::path::Component::RootDir
            )
        })
    {
        return Err(ChoreoError::Io(
            "Code generation root must be a relative path".into(),
        ));
    }
    Ok(root.join(relative))
}

fn is_generated_java_name(name: &str) -> bool {
    name == "ChoreoVars.java" || name == "ChoreoTraj.java"
}

/// Delete only known generated Java files under a project-relative directory.
pub async fn delete_java_files(
    root: &Path,
    output_root: &str,
    names: &[String],
) -> ChoreoResult<()> {
    let directory = java_directory(root, output_root)?;
    if names.iter().any(|name| !is_generated_java_name(name)) {
        return Err(ChoreoError::Io("Invalid generated Java filename".into()));
    }
    for name in names {
        match fs::remove_file(directory.join(name)).await {
            Ok(()) => {}
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
            Err(error) => return Err(error.into()),
        }
    }
    Ok(())
}

/// Rename a trajectory without replacing a distinct destination.
pub async fn rename_trajectory(root: &Path, from: &str, to: &str) -> ChoreoResult<()> {
    let source = document_path(root, from, "traj")?;
    let destination = document_path(root, to, "traj")?;
    if from == to {
        return Ok(());
    }
    let root = root.to_path_buf();
    tokio::task::spawn_blocking(move || {
        let directory = tempfile::Builder::new()
            .prefix(".choreo-rename-")
            .tempdir_in(root)?;
        let temporary = directory.path().join("trajectory");
        std::fs::rename(&source, &temporary)?;
        if let Err(error) = std::fs::hard_link(&temporary, &destination) {
            if let Err(restore_error) = std::fs::rename(&temporary, &source) {
                let recovery = directory.keep();
                return Err(ChoreoError::Io(format!(
                    "Could not rename trajectory: {error}; could not restore it: {restore_error}. Recover it from {}",
                    recovery.join("trajectory").display()
                )));
            }
            return Err(error.into());
        }
        if let Err(error) = std::fs::remove_file(&temporary) {
            let remove_result = std::fs::remove_file(&destination);
            let restore_result = std::fs::rename(&temporary, &source);
            if remove_result.is_err() || restore_result.is_err() {
                let recovery = directory.keep();
                return Err(ChoreoError::Io(format!(
                    "Could not finish trajectory rename: {error}; rollback failed (remove destination: {remove_result:?}, restore source: {restore_result:?}). Check {} and {}",
                    destination.display(),
                    recovery.join("trajectory").display()
                )));
            }
            return Err(error.into());
        }
        Ok(())
    })
    .await
    .map_err(|error| ChoreoError::Io(format!("File rename task failed: {error}")))?
}

/// Delete a trajectory by its exact filename.
pub async fn delete_trajectory(root: &Path, file_name: &str) -> ChoreoResult<()> {
    let path = document_path(root, file_name, "traj")?;
    fs::remove_file(path).await?;
    Ok(())
}

/// Read every trajectory or report the first filesystem or document error.
pub async fn read_all_trajectories(root: &Path) -> ChoreoResult<Vec<NamedTrajectory>> {
    let mut entries = fs::read_dir(root).await?;
    let mut names = Vec::new();
    while let Some(entry) = entries.next_entry().await? {
        let path = entry.path();
        if path
            .extension()
            .is_some_and(|ext| ext.eq_ignore_ascii_case("traj"))
        {
            let file_name = path
                .file_name()
                .and_then(|name| name.to_str())
                .ok_or_else(|| ChoreoError::FileRead(path.clone()))?;
            names.push((file_name.to_owned(), path));
        }
    }
    names.sort();
    let mut documents = Vec::with_capacity(names.len());
    for (file_name, path) in names {
        let document = read_path(&path, v4::validate_trajectory).await?;
        documents.push(NamedTrajectory {
            file_name,
            document,
        });
    }
    Ok(documents)
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::{
        delete_java_files, delete_trajectory, read_all_trajectories, read_project, read_trajectory,
        rename_trajectory, write_java_files, write_project, write_trajectory,
    };

    fn project() -> serde_json::Value {
        json!({
            "uuid": "00000000-0000-4000-8000-000000000001",
            "name": "Example",
            "version": 4,
            "fieldId": "2026",
            "variablesFile": "variables.chex",
            "config": null,
            "codegen": {
                "root": "../generated",
                "language": "C++",
                "genVars": true,
                "genTrajData": false
            }
        })
    }

    fn trajectory() -> serde_json::Value {
        json!({
            "uuid": "00000000-0000-4000-8000-000000000002",
            "name": "Path",
            "version": 4,
            "config": null,
            "snapshot": null,
            "params": {
                "waypoints": [{
                    "uuid": "00000000-0000-4000-8000-000000000003",
                    "pose": { "exp": "incomplete(", "val": null },
                    "intervals": 40,
                    "split": false,
                    "fixTranslation": true,
                    "fixHeading": true,
                    "overrideIntervals": false
                }],
                "constraints": [],
                "targetDt": { "exp": "0.05 s", "val": 0.05 }
            },
            "output": null,
            "events": []
        })
    }

    #[tokio::test]
    async fn documents_round_trip_and_invalid_saves_preserve_previous_files() {
        let root = tempfile::tempdir().unwrap();
        let project = project();
        let trajectory = trajectory();
        write_project(root.path(), "Example.CHOR", &project)
            .await
            .unwrap();
        write_trajectory(root.path(), "Path.with.dots.traj", &trajectory)
            .await
            .unwrap();
        assert_eq!(
            read_project(root.path(), "Example.CHOR").await.unwrap(),
            project
        );
        assert_eq!(
            read_trajectory(root.path(), "Path.with.dots.traj")
                .await
                .unwrap(),
            trajectory
        );

        let mut invalid = project.clone();
        invalid["version"] = 3.into();
        assert!(
            write_project(root.path(), "Example.CHOR", &invalid)
                .await
                .is_err()
        );
        assert_eq!(
            read_project(root.path(), "Example.CHOR").await.unwrap(),
            project
        );
        tokio::fs::rename(
            root.path().join("Path.with.dots.traj"),
            root.path().join("Path.with.dots.TRAJ"),
        )
        .await
        .unwrap();
        let all = read_all_trajectories(root.path()).await.unwrap();
        assert_eq!(all.len(), 1);
        assert_eq!(all[0].file_name, "Path.with.dots.TRAJ");
        assert_eq!(all[0].document, trajectory);
        write_trajectory(root.path(), &all[0].file_name, &trajectory)
            .await
            .unwrap();
        assert_eq!(read_all_trajectories(root.path()).await.unwrap().len(), 1);
    }

    #[tokio::test]
    async fn rejects_invalid_names_and_does_not_skip_unreadable_trajectories() {
        let root = tempfile::tempdir().unwrap();
        for name in [
            "",
            ".",
            "..",
            "../outside.chor",
            "..\\outside.chor",
            "C:outside.chor",
        ] {
            assert!(
                write_project(root.path(), name, &project()).await.is_err(),
                "{name}"
            );
        }
        assert!(
            write_trajectory(root.path(), "missing-extension", &trajectory())
                .await
                .is_err()
        );
        tokio::fs::write(root.path().join("broken.traj"), "{")
            .await
            .unwrap();
        let error = read_all_trajectories(root.path()).await.unwrap_err();
        assert!(error.to_string().contains("broken.traj"));
    }

    #[tokio::test]
    async fn deletes_only_the_requested_trajectory_and_reports_failures() {
        let root = tempfile::tempdir().unwrap();
        write_trajectory(root.path(), "Path.traj", &trajectory())
            .await
            .unwrap();
        tokio::fs::write(root.path().join("Other.chor"), "keep")
            .await
            .unwrap();
        assert!(
            delete_trajectory(root.path(), "../Other.chor")
                .await
                .is_err()
        );
        assert!(delete_trajectory(root.path(), "Other.chor").await.is_err());
        delete_trajectory(root.path(), "Path.traj").await.unwrap();
        assert!(delete_trajectory(root.path(), "Path.traj").await.is_err());
        assert_eq!(
            tokio::fs::read(root.path().join("Other.chor"))
                .await
                .unwrap(),
            b"keep"
        );
    }

    #[tokio::test]
    async fn trajectory_rename_handles_case_and_preserves_a_distinct_destination() {
        let root = tempfile::tempdir().unwrap();
        write_trajectory(root.path(), "Path.traj", &trajectory())
            .await
            .unwrap();
        rename_trajectory(root.path(), "Path.traj", "path.traj")
            .await
            .unwrap();
        let all = read_all_trajectories(root.path()).await.unwrap();
        assert_eq!(all.len(), 1);
        assert_eq!(all[0].file_name, "path.traj");
        assert_eq!(all[0].document, trajectory());
        tokio::fs::write(root.path().join("Other.traj"), b"keep")
            .await
            .unwrap();
        assert!(
            rename_trajectory(root.path(), "path.traj", "Other.traj")
                .await
                .is_err()
        );
        assert_eq!(
            tokio::fs::read(root.path().join("Other.traj"))
                .await
                .unwrap(),
            b"keep"
        );
        assert_eq!(
            read_trajectory(root.path(), "path.traj").await.unwrap(),
            trajectory()
        );
        assert!(
            rename_trajectory(root.path(), "path.traj", "../outside.traj")
                .await
                .is_err()
        );
    }

    #[tokio::test]
    async fn java_codegen_requires_relative_roots_and_known_filenames() {
        let root = tempfile::tempdir().unwrap();
        let files = std::collections::BTreeMap::from([(
            "ChoreoVars.java".to_owned(),
            "generated".to_owned(),
        )]);
        write_java_files(root.path(), "generated/java", &files)
            .await
            .unwrap();
        assert_eq!(
            tokio::fs::read_to_string(root.path().join("generated/java/ChoreoVars.java"))
                .await
                .unwrap(),
            "generated"
        );
        assert!(
            write_java_files(root.path(), root.path().to_str().unwrap(), &files)
                .await
                .is_err()
        );
        let invalid = std::collections::BTreeMap::from([
            ("ChoreoVars.java".to_owned(), "replace".to_owned()),
            ("../other.java".to_owned(), "bad".to_owned()),
        ]);
        assert!(
            write_java_files(root.path(), "generated/java", &invalid)
                .await
                .is_err()
        );
        assert_eq!(
            tokio::fs::read_to_string(root.path().join("generated/java/ChoreoVars.java"))
                .await
                .unwrap(),
            "generated"
        );
        assert!(
            delete_java_files(
                root.path(),
                "generated/java",
                &["ChoreoVars.java".into(), "../other.java".into()]
            )
            .await
            .is_err()
        );
        assert!(root.path().join("generated/java/ChoreoVars.java").exists());
        delete_java_files(
            root.path(),
            "generated/java",
            &["ChoreoVars.java".into(), "ChoreoTraj.java".into()],
        )
        .await
        .unwrap();
        assert!(!root.path().join("generated/java/ChoreoVars.java").exists());
    }

    #[tokio::test]
    async fn rejects_v3_files_without_migrating_or_rewriting_them() {
        let root = tempfile::tempdir().unwrap();
        let mut old_project = project();
        old_project["version"] = 3.into();
        let mut old_trajectory = trajectory();
        old_trajectory["version"] = 3.into();
        let project_bytes = serde_json::to_vec(&old_project).unwrap();
        let trajectory_bytes = serde_json::to_vec(&old_trajectory).unwrap();
        tokio::fs::write(root.path().join("Old.chor"), &project_bytes)
            .await
            .unwrap();
        tokio::fs::write(root.path().join("Old.traj"), &trajectory_bytes)
            .await
            .unwrap();

        assert!(
            read_project(root.path(), "Old.chor")
                .await
                .unwrap_err()
                .to_string()
                .contains("only version 4")
        );
        assert!(
            read_trajectory(root.path(), "Old.traj")
                .await
                .unwrap_err()
                .to_string()
                .contains("only version 4")
        );
        assert!(read_all_trajectories(root.path()).await.is_err());
        assert_eq!(
            tokio::fs::read(root.path().join("Old.chor")).await.unwrap(),
            project_bytes
        );
        assert_eq!(
            tokio::fs::read(root.path().join("Old.traj")).await.unwrap(),
            trajectory_bytes
        );
    }
}
