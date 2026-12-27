#![allow(clippy::needless_pass_by_value)]

use std::{
    num::NonZero,
    path::{Path, PathBuf},
};

use crate::tauri::TauriResult;
use choreo_core::{
    ChoreoError,
    codegen::v4_java,
    file_management::{self, WritingResources, create_v4_diagnostic_file, get_log_lines},
};
use tauri::Manager;

macro_rules! debug_result (
    ($result:expr) => {
        #[cfg(debug_assertions)]
        {
            match $result {
                Ok(val) => {
                    return Ok(val);
                }
                Err(e) => {
                    tracing::debug!("{e}");
                    return Err(e.into());
                }
            }
        }
        #[cfg(not(debug_assertions))]
        {
            return $result.map_err(Into::into);
        }
    };
);

#[tauri::command]
pub fn render_v4_java(
    config: v4_java::CodegenConfig,
    paths: Vec<v4_java::PathInput>,
    declarations: Vec<v4_java::Declaration>,
) -> Result<v4_java::JavaFiles, String> {
    v4_java::generate(&config, &paths, &declarations)
}

#[tauri::command]
pub async fn open_in_explorer(path: String) -> TauriResult<()> {
    debug_result!(open::that(path).map_err(ChoreoError::from));
}

#[tauri::command]
pub async fn read_v4_project(
    app_handle: tauri::AppHandle,
    file_name: String,
) -> TauriResult<serde_json::Value> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::read_project(&root, &file_name).await);
}

#[tauri::command]
pub async fn write_v4_project(
    app_handle: tauri::AppHandle,
    file_name: String,
    document: serde_json::Value,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::write_project(&root, &file_name, &document).await);
}

#[tauri::command]
pub async fn read_all_v4_trajectories(
    app_handle: tauri::AppHandle,
) -> TauriResult<Vec<file_management::v4::NamedTrajectory>> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::read_all_trajectories(&root).await);
}

#[tauri::command]
pub async fn write_v4_trajectory(
    app_handle: tauri::AppHandle,
    file_name: String,
    document: serde_json::Value,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::write_trajectory(&root, &file_name, &document).await);
}

#[tauri::command]
pub async fn write_java_codegen(
    app_handle: tauri::AppHandle,
    output_root: String,
    files: std::collections::BTreeMap<String, String>,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::write_java_files(&root, &output_root, &files).await);
}

#[tauri::command]
pub async fn delete_java_codegen(
    app_handle: tauri::AppHandle,
    output_root: String,
    names: Vec<String>,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::delete_java_files(&root, &output_root, &names).await);
}

#[tauri::command]
pub async fn rename_v4_trajectory(
    app_handle: tauri::AppHandle,
    from: String,
    to: String,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::rename_trajectory(&root, &from, &to).await);
}

#[tauri::command]
pub async fn delete_v4_trajectory(
    app_handle: tauri::AppHandle,
    file_name: String,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::v4::delete_trajectory(&root, &file_name).await);
}

#[tauri::command]
pub async fn read_variables(
    app_handle: tauri::AppHandle,
    relative_path: String,
) -> TauriResult<String> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::variables::read(&root, Path::new(&relative_path)).await);
}

#[tauri::command]
pub async fn write_variables(
    app_handle: tauri::AppHandle,
    relative_path: String,
    source: String,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(
        file_management::variables::write(&root, Path::new(&relative_path), &source).await
    );
}

#[tauri::command]
pub async fn create_variables(
    app_handle: tauri::AppHandle,
    relative_path: String,
    source: String,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(
        file_management::variables::create(&root, Path::new(&relative_path), &source).await
    );
}

#[tauri::command]
pub async fn create_default_variables(
    app_handle: tauri::AppHandle,
    source: String,
) -> TauriResult<()> {
    let resources = app_handle.state::<WritingResources>();
    let root = resources.root.lock().await;
    if root.as_os_str().is_empty() {
        return Err(ChoreoError::NoDeployPath.into());
    }
    debug_result!(file_management::variables::create_default(&root, &source).await);
}

#[tauri::command]
pub async fn set_deploy_root(app_handle: tauri::AppHandle, dir: String) {
    let resources = app_handle.state::<WritingResources>();
    file_management::set_deploy_path(&resources, PathBuf::from(dir)).await;
}

#[tauri::command]
pub async fn get_deploy_root(app_handle: tauri::AppHandle) -> TauriResult<String> {
    let resources = app_handle.state::<WritingResources>();
    match resources.get_deploy_path().await {
        Ok(path) => Ok(path.to_string_lossy().to_string()),
        Err(ChoreoError::NoDeployPath) => Ok(String::new()),
        Err(e) => {
            tracing::error!("{e}");
            Err(e.into())
        }
    }
}

#[tauri::command]
pub fn open_v4_diagnostic_file(
    project: serde_json::Value,
    trajectories: Vec<serde_json::Value>,
    variables: String,
) -> TauriResult<()> {
    let logs = get_log_lines(dirs::data_local_dir().map(|d| d.join("choreo/log")));
    let file = create_v4_diagnostic_file(project, trajectories, variables, logs)?;
    let dir = file.parent().ok_or(ChoreoError::FileNotFound(None))?;
    debug_result!(open::that(dir).map_err(ChoreoError::from));
}

#[tauri::command]
pub fn get_worker_count() -> TauriResult<NonZero<usize>> {
    std::thread::available_parallelism().or(Ok(NonZero::new(4).unwrap()))
}
