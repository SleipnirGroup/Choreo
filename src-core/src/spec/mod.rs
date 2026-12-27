use serde::{Deserialize, Serialize};

pub mod v4;

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct OpenFilePayload {
    pub dir: String,
    pub name: String,
}
