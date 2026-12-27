//! Validation of v4 files against the bundled document schemas.

use std::sync::OnceLock;

use jsonschema::{Registry, Validator};
use serde_json::Value;

use crate::{ChoreoError, ChoreoResult};

const SCHEMAS: [(&str, &str); 7] = [
    (
        "project.schema.json",
        include_str!("../../../document/project.schema.json"),
    ),
    (
        "trajectory.schema.json",
        include_str!("../../../document/trajectory.schema.json"),
    ),
    (
        "shared.schema.json",
        include_str!("../../../document/shared.schema.json"),
    ),
    (
        "constraints.schema.json",
        include_str!("../../../document/constraints.schema.json"),
    ),
    (
        "wpi.schema.json",
        include_str!("../../../document/wpi.schema.json"),
    ),
    (
        "progress.schema.json",
        include_str!("../../../document/progress.schema.json"),
    ),
    ("schema.json", include_str!("../../../document/schema.json")),
];

struct Validators {
    project: Validator,
    trajectory: Validator,
    progress: Validator,
}

fn build_validators() -> Result<Validators, String> {
    let mut builder = Registry::new();
    for (name, source) in SCHEMAS {
        let schema: Value = serde_json::from_str(source).map_err(|error| error.to_string())?;
        builder = builder
            .add(format!("https://choreo.autos/schemas/{name}"), schema)
            .map_err(|error| error.to_string())?;
    }
    let registry = builder.prepare().map_err(|error| error.to_string())?;
    let options = jsonschema::options().with_registry(&registry);
    let project = options
        .build_at("https://choreo.autos/schemas/project.schema.json", "")
        .map_err(|error| error.to_string())?;
    let trajectory = options
        .build_at("https://choreo.autos/schemas/trajectory.schema.json", "")
        .map_err(|error| error.to_string())?;
    let progress = options
        .build_at("https://choreo.autos/schemas/progress.schema.json", "")
        .map_err(|error| error.to_string())?;
    Ok(Validators {
        project,
        trajectory,
        progress,
    })
}

fn validators() -> ChoreoResult<&'static Validators> {
    static VALIDATORS: OnceLock<Result<Validators, String>> = OnceLock::new();
    VALIDATORS
        .get_or_init(build_validators)
        .as_ref()
        .map_err(|error| ChoreoError::Json(format!("Failed to load v4 schemas: {error}")))
}

fn validate(value: &Value, kind: &str, validator: &Validator) -> ChoreoResult<()> {
    match value.get("version").and_then(Value::as_u64) {
        Some(4) => {}
        Some(version) => {
            return Err(ChoreoError::Json(format!(
                "Unsupported {kind} version {version}; only version 4 is supported"
            )));
        }
        None => {
            return Err(ChoreoError::Json(format!(
                "Missing or invalid {kind} version; only version 4 is supported"
            )));
        }
    }
    validator.validate(value).map_err(|error| {
        ChoreoError::Json(format!(
            "Invalid v4 {kind} at {}: {error}",
            error.instance_path()
        ))
    })
}

/// Validate a v4 project without discarding optional or unsupported settings.
pub fn validate_project(value: &Value) -> ChoreoResult<()> {
    validate(value, "project", &validators()?.project)
}

/// Validate a v4 trajectory, including nullable caches and generated output.
pub fn validate_trajectory(value: &Value) -> ChoreoResult<()> {
    validate(value, "trajectory", &validators()?.trajectory)
}

/// Validate a native generator progress message.
pub fn validate_progress(value: &Value) -> ChoreoResult<()> {
    validators()?.progress.validate(value).map_err(|error| {
        ChoreoError::Json(format!(
            "Invalid generator progress at {}: {error}",
            error.instance_path()
        ))
    })
}

#[cfg(test)]
mod tests {
    use serde_json::{Value, json};

    use super::{validate_progress, validate_project, validate_trajectory};

    #[test]
    fn validates_generator_progress_messages() {
        let valid = json!({
            "version": 1,
            "event": "diagnostic",
            "payload": { "text": "generating" }
        });
        assert!(validate_progress(&valid).is_ok());
        let mut invalid = valid;
        invalid["version"] = json!(2);
        assert!(validate_progress(&invalid).is_err());
    }

    fn project() -> Value {
        json!({
            "uuid": "00000000-0000-4000-8000-000000000001",
            "name": "Example",
            "version": 4,
            "fieldId": "2026",
            "variablesFile": "variables.chex",
            "config": null,
            "codegen": {
                "root": "../generated",
                "language": "Python",
                "genVars": true,
                "genTrajData": false,
                "namespace": "Robot"
            }
        })
    }

    fn trajectory() -> Value {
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

    #[test]
    fn validates_v4_documents_without_losing_drafts_or_optional_settings() {
        for value in [project(), trajectory()] {
            let round_trip: Value =
                serde_json::from_str(&serde_json::to_string(&value).unwrap()).unwrap();
            assert_eq!(round_trip, value);
        }
        validate_project(&project()).unwrap();
        validate_trajectory(&trajectory()).unwrap();
    }

    #[test]
    fn rejects_other_versions_and_schema_invalid_documents() {
        for version in [2, 3, 5] {
            let mut value = project();
            value["version"] = version.into();
            assert!(
                validate_project(&value)
                    .unwrap_err()
                    .to_string()
                    .contains("only version 4")
            );
            let mut value = trajectory();
            value["version"] = version.into();
            assert!(
                validate_trajectory(&value)
                    .unwrap_err()
                    .to_string()
                    .contains("only version 4")
            );
        }

        let mut value = project();
        value["variablesFile"] = "../invalid.txt".into();
        assert!(validate_project(&value).is_err());
        let mut value = trajectory();
        value["params"]["waypoints"][0]["pose"]["val"] = "not a pose".into();
        assert!(validate_trajectory(&value).is_err());
        value = trajectory();
        value["params"]["waypoints"][0]
            .as_object_mut()
            .unwrap()
            .remove("uuid");
        assert!(validate_trajectory(&value).is_err());
    }
}
