use std::{
    path::{Path, PathBuf},
    sync::RwLock,
};

use tauri::Manager;

#[derive(Default)]
pub struct NativeSidecars {
    development: RwLock<Option<PathBuf>>,
}

fn versions_directory() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("..")
        .join("target")
        .join("choreo-native-versions")
}

fn version_directory(root: &Path, version: &str) -> Result<PathBuf, String> {
    if version.len() != 36
        || !version
            .bytes()
            .all(|byte| byte.is_ascii_hexdigit() || byte == b'-')
    {
        return Err("Invalid native build version".into());
    }
    let root = root
        .canonicalize()
        .map_err(|error| format!("Cannot locate native builds: {error}"))?;
    let directory = root
        .join(version)
        .canonicalize()
        .map_err(|error| format!("Cannot locate native build {version}: {error}"))?;
    if directory.parent() != Some(root.as_path()) {
        return Err("Native build is outside the build directory".into());
    }
    for name in ["choreo_generator", "choreo_document_server"] {
        if development_executable(&directory, name).is_none() {
            return Err(format!("Native build {version} is missing {name}"));
        }
    }
    Ok(directory)
}

fn set_active_version(root: &Path, version: &str) -> Result<(), String> {
    let temporary = root.join(format!("active-{version}"));
    std::fs::write(&temporary, version)
        .map_err(|error| format!("Cannot record native build: {error}"))?;
    std::fs::rename(&temporary, root.join("active"))
        .map_err(|error| format!("Cannot activate native build: {error}"))
}

impl NativeSidecars {
    pub fn new() -> Result<Self, String> {
        if !tauri::is_dev() {
            return Ok(Self::default());
        }
        let root = versions_directory();
        let version = match std::fs::read_to_string(root.join("active")) {
            Ok(version) => version,
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
                return Ok(Self::default());
            }
            Err(error) => return Err(format!("Cannot read active native build: {error}")),
        };
        Ok(Self {
            development: RwLock::new(Some(version_directory(&root, version.trim())?)),
        })
    }
}

#[tauri::command]
pub async fn activate_native_build(
    version: String,
    sidecars: tauri::State<'_, NativeSidecars>,
    bridge: tauri::State<'_, crate::expression::ExpressionBridge>,
) -> Result<(), String> {
    if !tauri::is_dev() {
        return Err("Native rebuilds are only available in development".into());
    }
    if std::env::var_os("CHOREO_GENERATOR").is_some()
        || std::env::var_os("CHOREO_EXPRESSION_SERVER").is_some()
    {
        return Err("Unset native executable overrides before activating a rebuild".into());
    }
    let root = versions_directory();
    let directory = version_directory(&root, &version)?;
    set_active_version(&root, &version)?;
    bridge.reset().await;
    *sidecars
        .development
        .write()
        .map_err(|error| format!("Cannot activate native build: {error}"))? = Some(directory);
    Ok(())
}

pub fn executable(
    app: &tauri::AppHandle,
    override_variable: &str,
    name: &str,
) -> Result<PathBuf, String> {
    if let Some(path) = std::env::var_os(override_variable) {
        return Ok(path.into());
    }

    if tauri::is_dev()
        && let Some(sidecars) = app.try_state::<NativeSidecars>()
        && let Some(directory) = sidecars
            .development
            .read()
            .map_err(|error| format!("Cannot access native build: {error}"))?
            .as_ref()
    {
        return development_executable(directory, name).ok_or_else(|| {
            format!(
                "Native executable {name} not found in {}",
                directory.display()
            )
        });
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
    use super::{development_executable, find_executable, set_active_version, version_directory};

    #[test]
    fn validates_versioned_native_builds() {
        let root = tempfile::tempdir().unwrap();
        let version = "12345678-1234-1234-1234-123456789abc";
        assert!(version_directory(root.path(), "../outside").is_err());
        assert!(version_directory(root.path(), version).is_err());
        let build = root.path().join(version);
        std::fs::create_dir(&build).unwrap();
        for name in ["choreo_generator", "choreo_document_server"] {
            std::fs::write(
                build.join(format!("{name}{}", std::env::consts::EXE_SUFFIX)),
                [],
            )
            .unwrap();
        }
        assert_eq!(
            version_directory(root.path(), version).unwrap(),
            build.canonicalize().unwrap()
        );
        set_active_version(root.path(), version).unwrap();
        set_active_version(root.path(), version).unwrap();
        assert_eq!(
            std::fs::read_to_string(root.path().join("active")).unwrap(),
            version
        );
    }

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
