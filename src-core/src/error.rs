use std::path::PathBuf;

use serde::{Deserialize, Serialize};
use thiserror::Error;

#[derive(Error, Debug, Serialize, Deserialize)]
#[allow(missing_docs)]
#[serde(tag = "type", content = "content")]
pub enum ChoreoError {
    #[error("IO error: {0}")]
    Io(String),
    #[error("Int Cast error: {0}")]
    IntCast(String),
    #[error("Utf8 Assertion error: {0}")]
    Utf8(String),
    #[error("Json error: {0}")]
    Json(String),
    #[error("Zip Error: {0}")]
    ZipError(String),
    #[error("File writing error: {0}")]
    FileWrite(PathBuf),
    #[error("File reading error: {0}")]
    FileRead(PathBuf),
    #[error("File not found error: {0:?}")]
    FileNotFound(Option<PathBuf>),
    #[error("No Deploy Path error")]
    NoDeployPath,
}

impl From<std::io::Error> for ChoreoError {
    fn from(e: std::io::Error) -> Self {
        Self::Io(e.to_string())
    }
}

impl From<std::num::TryFromIntError> for ChoreoError {
    fn from(e: std::num::TryFromIntError) -> Self {
        Self::IntCast(e.to_string())
    }
}

impl From<std::str::Utf8Error> for ChoreoError {
    fn from(e: std::str::Utf8Error) -> Self {
        Self::Utf8(e.to_string())
    }
}

impl From<serde_json::Error> for ChoreoError {
    fn from(e: serde_json::Error) -> Self {
        Self::Json(e.to_string())
    }
}

impl From<zip::result::ZipError> for ChoreoError {
    fn from(e: zip::result::ZipError) -> Self {
        Self::ZipError(e.to_string())
    }
}
