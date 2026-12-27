use std::{path::PathBuf, sync::Arc};

use tokio::sync::Mutex;

use crate::{ChoreoError, ChoreoResult};

mod atomic;
mod diagnostics;

pub mod formatter;
pub mod v4;
pub mod variables;

pub use diagnostics::{create_v4_diagnostic_file, get_log_lines};

#[derive(Clone, Default)]
pub struct WritingResources {
    pub root: Arc<Mutex<PathBuf>>,
}

impl WritingResources {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    pub async fn get_deploy_path(&self) -> ChoreoResult<PathBuf> {
        let val = self.root.lock().await;
        if val.as_os_str().is_empty() {
            Err(ChoreoError::NoDeployPath)
        } else {
            Ok(val.clone())
        }
    }
}

pub async fn set_deploy_path(resources: &WritingResources, path: PathBuf) {
    tracing::debug!("Setting deploy path to {:?}", path);
    *resources.root.lock().await = path;
}
