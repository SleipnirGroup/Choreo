//! Filesystem access for a project's variables document.

use std::path::{Component, Path, PathBuf};

use tokio::fs;

use crate::{ChoreoError, ChoreoResult};

use super::atomic;

fn validate_relative_path(relative_path: &Path) -> ChoreoResult<()> {
    if relative_path
        .components()
        .any(|part| matches!(part, Component::Prefix(_) | Component::RootDir))
        || relative_path
            .extension()
            .is_none_or(|extension| extension != "chex")
    {
        return Err(ChoreoError::Io(
            "Variables file must be a relative .chex path".to_string(),
        ));
    }

    Ok(())
}

async fn existing_variables_path(root: &Path, relative_path: &Path) -> ChoreoResult<PathBuf> {
    validate_relative_path(relative_path)?;
    let root = fs::canonicalize(root).await?;
    let path = fs::canonicalize(root.join(relative_path)).await?;
    if !path.starts_with(&root) {
        return Err(ChoreoError::Io(
            "Variables file must be inside the project directory".to_string(),
        ));
    }
    Ok(path)
}

/// Create a variables document without replacing an existing file.
pub async fn create(root: &Path, relative_path: &Path, source: &str) -> ChoreoResult<()> {
    validate_relative_path(relative_path)?;
    let name = relative_path
        .file_name()
        .ok_or_else(|| ChoreoError::Io("Variables file must have a filename".to_string()))?;
    let root = fs::canonicalize(root).await?;
    let parent =
        fs::canonicalize(root.join(relative_path.parent().unwrap_or(Path::new("")))).await?;
    if !parent.starts_with(&root) {
        return Err(ChoreoError::Io(
            "Variables file must be inside the project directory".to_string(),
        ));
    }
    atomic::create_new(parent.join(name), source.as_bytes().to_vec()).await
}

/// Read the existing variables document without interpreting its contents.
pub async fn read(root: &Path, relative_path: &Path) -> ChoreoResult<String> {
    let path = existing_variables_path(root, relative_path).await?;
    Ok(fs::read_to_string(path).await?)
}

/// Replace an existing variables document, including invalid drafts.
pub async fn write(root: &Path, relative_path: &Path, source: &str) -> ChoreoResult<()> {
    let path = existing_variables_path(root, relative_path).await?;
    atomic::replace(path, source.as_bytes().to_vec(), true).await
}

/// Create the default variables document when creating a new project.
pub async fn create_default(root: &Path, source: &str) -> ChoreoResult<()> {
    create(root, Path::new("variables.chex"), source).await
}

#[cfg(test)]
mod tests {
    use std::path::Path;

    use super::{create, create_default, read, write};

    #[tokio::test]
    async fn creates_contained_custom_path_without_overwriting() {
        let project = tempfile::tempdir().unwrap();
        tokio::fs::create_dir(project.path().join("config"))
            .await
            .unwrap();
        let path = Path::new("config/robot.chex");
        create(project.path(), path, "first").await.unwrap();
        assert!(create(project.path(), path, "second").await.is_err());
        assert_eq!(read(project.path(), path).await.unwrap(), "first");
        assert!(
            create(project.path(), Path::new("../outside.chex"), "bad")
                .await
                .is_err()
        );
        assert!(
            create(project.path(), Path::new("config/invalid.txt"), "bad")
                .await
                .is_err()
        );
    }

    #[tokio::test]
    async fn invalid_drafts_round_trip_without_recreating_missing_files() {
        let project = tempfile::tempdir().unwrap();
        let path = Path::new("variables.chex");

        assert!(read(project.path(), path).await.is_err());
        assert!(write(project.path(), path, "invalid").await.is_err());
        create_default(project.path(), "valid: Length = 1 m;")
            .await
            .unwrap();
        write(project.path(), path, "invalid:").await.unwrap();
        assert_eq!(read(project.path(), path).await.unwrap(), "invalid:");
        assert!(create_default(project.path(), "replacement").await.is_err());
        assert_eq!(read(project.path(), path).await.unwrap(), "invalid:");
    }

    #[tokio::test]
    async fn concurrent_default_creation_never_replaces_the_winner() {
        let project = tempfile::tempdir().unwrap();
        let first = "a".repeat(1024 * 1024);
        let second = "b".repeat(1024 * 1024);
        let (first_result, second_result) = tokio::join!(
            create_default(project.path(), &first),
            create_default(project.path(), &second)
        );
        assert_ne!(first_result.is_ok(), second_result.is_ok());
        let actual = read(project.path(), Path::new("variables.chex"))
            .await
            .unwrap();
        assert_eq!(actual, if first_result.is_ok() { first } else { second });
        assert_eq!(std::fs::read_dir(project.path()).unwrap().count(), 1);
    }

    #[tokio::test]
    async fn rejects_paths_outside_project_or_without_chex_extension() {
        let parent = tempfile::tempdir().unwrap();
        let project = parent.path().join("project");
        tokio::fs::create_dir(&project).await.unwrap();
        tokio::fs::write(parent.path().join("outside.chex"), "outside")
            .await
            .unwrap();
        tokio::fs::write(project.join("variables.txt"), "wrong extension")
            .await
            .unwrap();

        assert!(read(&project, Path::new("../outside.chex")).await.is_err());
        assert!(
            write(&project, Path::new("../outside.chex"), "changed")
                .await
                .is_err()
        );
        assert!(
            read(&project, &parent.path().join("outside.chex"))
                .await
                .is_err()
        );
        assert!(read(&project, Path::new("variables.txt")).await.is_err());
        assert_eq!(
            tokio::fs::read_to_string(parent.path().join("outside.chex"))
                .await
                .unwrap(),
            "outside"
        );
    }

    #[cfg(unix)]
    #[tokio::test]
    async fn rejects_symlinks_outside_project() {
        let parent = tempfile::tempdir().unwrap();
        let project = parent.path().join("project");
        tokio::fs::create_dir(&project).await.unwrap();
        let outside = parent.path().join("outside.chex");
        tokio::fs::write(&outside, "outside").await.unwrap();
        std::os::unix::fs::symlink(&outside, project.join("variables.chex")).unwrap();

        assert!(read(&project, Path::new("variables.chex")).await.is_err());
        assert!(
            write(&project, Path::new("variables.chex"), "changed")
                .await
                .is_err()
        );
        std::os::unix::fs::symlink(parent.path(), project.join("external")).unwrap();
        assert!(
            create(&project, Path::new("external/new.chex"), "bad")
                .await
                .is_err()
        );
        assert!(!parent.path().join("new.chex").exists());
    }
}
