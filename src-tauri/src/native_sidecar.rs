use std::path::{Path, PathBuf};

use tauri::Manager;

pub fn executable(
    app: &tauri::AppHandle,
    override_variable: &str,
    name: &str,
) -> Result<PathBuf, String> {
    if let Some(path) = std::env::var_os(override_variable) {
        return Ok(path.into());
    }

    let stage = tauri::is_dev().then(|| {
        Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("..")
            .join("target")
            .join("choreo-native")
    });
    if let Some(stage) = &stage {
        if let Some(path) = development_executable(stage, name) {
            return Ok(path);
        }
    }

    let executable = std::env::current_exe()
        .map_err(|error| format!("Cannot locate the desktop executable: {error}"))?;
    let directory = executable
        .parent()
        .ok_or_else(|| format!("Cannot locate the directory of {}", executable.display()))?;
    let filename = format!("{name}{}", std::env::consts::EXE_SUFFIX);
    let standalone = directory.join("native").join(&filename);
    if standalone.is_file() {
        return Ok(standalone);
    }
    let resources = match app.path().resource_dir() {
        Ok(resources) => resources,
        Err(error) => {
            let adjacent = directory.join(&filename);
            if adjacent.is_file() {
                return Ok(adjacent);
            }
            return Err(format!("Cannot locate application resources: {error}"));
        }
    };
    find_executable(directory, &resources, name).map_err(|error| match stage {
        Some(stage) => format!(
            "{error}; development stage {} (run node build-native.cjs)",
            stage.display()
        ),
        None => error,
    })
}

fn development_executable(stage: &Path, name: &str) -> Option<PathBuf> {
    let path = stage.join(format!("{name}{}", std::env::consts::EXE_SUFFIX));
    path.is_file().then_some(path)
}

fn find_executable(directory: &Path, resources: &Path, name: &str) -> Result<PathBuf, String> {
    let name = format!("{name}{}", std::env::consts::EXE_SUFFIX);
    let candidates = [
        directory.join("native").join(&name),
        directory.join(&name),
        resources.join("native").join(&name),
    ];
    candidates
        .iter()
        .find(|path| path.is_file())
        .cloned()
        .ok_or_else(|| {
            format!(
                "Native executable {name} not found; searched {}",
                candidates
                    .iter()
                    .map(|path| path.display().to_string())
                    .collect::<Vec<_>>()
                    .join(", ")
            )
        })
}

#[cfg(test)]
mod tests {
    use super::{development_executable, find_executable};

    #[test]
    fn finds_staged_development_executable() {
        let root = tempfile::tempdir().unwrap();
        let stage = root.path().join("choreo-native");
        std::fs::create_dir(&stage).unwrap();
        let executable = stage.join(format!("worker{}", std::env::consts::EXE_SUFFIX));
        assert_eq!(development_executable(&stage, "worker"), None);
        std::fs::write(&executable, []).unwrap();
        assert_eq!(development_executable(&stage, "worker"), Some(executable));
    }

    #[test]
    fn finds_standalone_bundle_and_legacy_locations() {
        let root = tempfile::tempdir().unwrap();
        let standalone = root.path().join("standalone");
        let resources = root.path().join("resources");
        std::fs::create_dir_all(standalone.join("native")).unwrap();
        std::fs::create_dir_all(resources.join("native")).unwrap();
        let name = format!("worker{}", std::env::consts::EXE_SUFFIX);
        let bundled = resources.join("native").join(&name);
        let local = standalone.join("native").join(&name);
        let legacy = standalone.join(&name);

        assert!(find_executable(&standalone, &resources, "worker").is_err());
        std::fs::write(&legacy, []).unwrap();
        assert_eq!(
            find_executable(&standalone, &resources, "worker").unwrap(),
            legacy
        );
        std::fs::write(&bundled, []).unwrap();
        assert_eq!(
            find_executable(&standalone, &resources, "worker").unwrap(),
            legacy
        );
        std::fs::remove_file(&legacy).unwrap();
        assert_eq!(
            find_executable(&standalone, &resources, "worker").unwrap(),
            bundled
        );
        std::fs::write(&local, []).unwrap();
        assert_eq!(
            find_executable(&standalone, &resources, "worker").unwrap(),
            local
        );
    }
}
