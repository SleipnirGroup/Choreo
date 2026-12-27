use std::{
    io::{ErrorKind, Write},
    path::{Path, PathBuf},
};

use crate::{ChoreoError, ChoreoResult};

pub(super) async fn replace(
    path: PathBuf,
    contents: Vec<u8>,
    must_exist: bool,
) -> ChoreoResult<()> {
    tokio::task::spawn_blocking(move || {
        let parent = path
            .parent()
            .ok_or_else(|| ChoreoError::FileWrite(path.clone()))?;
        let permissions = match std::fs::metadata(&path) {
            Ok(metadata) => Some(metadata.permissions()),
            Err(error) if error.kind() == ErrorKind::NotFound && !must_exist => None,
            Err(error) => return Err(error.into()),
        };
        let mut temporary = tempfile::NamedTempFile::new_in(parent)?;
        temporary.write_all(&contents)?;
        temporary.flush()?;
        if let Some(permissions) = permissions {
            temporary.as_file().set_permissions(permissions)?;
        }
        temporary.persist(&path).map_err(|error| error.error)?;
        Ok(())
    })
    .await
    .map_err(|error| ChoreoError::Io(format!("File writer task failed: {error}")))?
}

pub(super) async fn create_new(path: PathBuf, contents: Vec<u8>) -> ChoreoResult<()> {
    tokio::task::spawn_blocking(move || {
        let parent = path
            .parent()
            .ok_or_else(|| ChoreoError::FileWrite(path.clone()))?;
        let mut temporary = tempfile::NamedTempFile::new_in(parent)?;
        temporary.write_all(&contents)?;
        temporary.flush()?;
        temporary
            .persist_noclobber(&path)
            .map_err(|error| error.error)?;
        Ok(())
    })
    .await
    .map_err(|error| ChoreoError::Io(format!("File writer task failed: {error}")))?
}

pub(super) fn file_path(root: &Path, name: &str) -> ChoreoResult<PathBuf> {
    if name.is_empty()
        || name == "."
        || name == ".."
        || name.chars().any(|character| {
            character.is_control()
                || matches!(
                    character,
                    '/' | '\\' | ':' | '*' | '?' | '"' | '<' | '>' | '|'
                )
        })
    {
        return Err(ChoreoError::Io(format!(
            "Invalid document file name: {name:?}"
        )));
    }
    Ok(root.join(name))
}
