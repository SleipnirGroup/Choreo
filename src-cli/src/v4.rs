use std::{
    collections::HashSet,
    path::{Path, PathBuf},
    process::Command,
};

use choreo_core::{
    codegen::v4_java::{self, CodegenConfig, Declaration, PathInput},
    file_management::{v4, variables},
    generation::v4::check_output,
    spec,
};
use serde_json::{Value, json};

use crate::document_service::DocumentService;

fn native_executable(override_variable: &str, name: &str) -> Result<PathBuf, String> {
    if let Some(path) = std::env::var_os(override_variable) {
        let path = PathBuf::from(path);
        return path
            .is_file()
            .then_some(path.clone())
            .ok_or_else(|| format!("{override_variable} is not a file: {}", path.display()));
    }
    let executable = std::env::current_exe()
        .map_err(|error| format!("Cannot locate the CLI executable: {error}"))?;
    let directory = executable
        .parent()
        .ok_or("Cannot locate the CLI executable directory")?;
    let filename = format!("{name}{}", std::env::consts::EXE_SUFFIX);
    let mut candidates = vec![
        directory.join("native").join(&filename),
        directory.join(&filename),
        directory
            .join("..")
            .join("Resources")
            .join("native")
            .join(&filename),
        directory.join("..").join("choreo-native").join(&filename),
        directory
            .join("..")
            .join("..")
            .join("choreo-native")
            .join(&filename),
    ];
    if cfg!(target_os = "linux") {
        candidates.push(
            directory
                .join("..")
                .join("lib")
                .join("Choreo")
                .join("native")
                .join(&filename),
        );
    }
    candidates
        .iter()
        .find(|path| path.is_file())
        .cloned()
        .ok_or_else(|| {
            format!(
                "Native executable {filename} not found; searched {}",
                candidates
                    .iter()
                    .map(|path| path.display().to_string())
                    .collect::<Vec<_>>()
                    .join(", ")
            )
        })
}

fn evaluate(
    service: &mut DocumentService,
    project: &Value,
    trajectory: &Value,
) -> Result<(Value, Value), String> {
    let result = service.request(
        "choreo/evaluateGeneration",
        json!({ "trajectory": trajectory }),
    )?;
    let config = result
        .get("config")
        .filter(|value| !value.is_null())
        .ok_or("Document service did not return a robot configuration")?;
    let evaluated = result
        .get("trajectory")
        .cloned()
        .ok_or("Document service did not return an evaluated trajectory")?;
    let mut evaluated_project = project.clone();
    evaluated_project["config"] = config.clone();
    spec::v4::validate_project(&evaluated_project).map_err(|error| error.to_string())?;
    spec::v4::validate_trajectory(&evaluated).map_err(|error| error.to_string())?;
    let mut restored = evaluated.clone();
    let mut paths = vec!["/params/targetDt/val".to_owned()];
    let points = trajectory["params"]["waypoints"]
        .as_array()
        .ok_or("Invalid waypoint list")?;
    for index in 0..points.len() {
        paths.push(format!("/params/waypoints/{index}/pose/val"));
    }
    let constraints = trajectory["params"]["constraints"]
        .as_array()
        .ok_or("Invalid constraint list")?;
    for (index, constraint) in constraints.iter().enumerate() {
        if constraint["enabled"] != true {
            continue;
        }
        let fields: &[&str] = match constraint["data"]["type"].as_str() {
            Some("PointAt") => &["target", "heading", "tolerance"],
            Some("Heading") => &["heading", "tolerance"],
            Some("StopPoint") => &[],
            Some(_) => &["max"],
            None => return Err("Invalid constraint type".into()),
        };
        for field in fields {
            paths.push(format!("/params/constraints/{index}/data/{field}/val"));
        }
    }
    let events = trajectory["events"]
        .as_array()
        .ok_or("Invalid event list")?;
    for (index, event) in events.iter().enumerate() {
        if event["enabled"] == true {
            paths.push(format!("/events/{index}/from/offset/val"));
        }
    }
    for path in paths {
        let original = trajectory
            .pointer(&path)
            .ok_or_else(|| format!("Missing expression cache at {path}"))?;
        let value = restored
            .pointer_mut(&path)
            .ok_or_else(|| format!("Document service omitted expression cache at {path}"))?;
        *value = original.clone();
    }
    if restored != *trajectory {
        return Err("Document service changed non-evaluated trajectory data".into());
    }
    Ok((evaluated_project, evaluated))
}

fn solve(project: &Value, trajectory: &Value, worker: &Path) -> Result<Value, String> {
    let temp = tempfile::Builder::new()
        .prefix("choreo-cli-generator-")
        .tempdir()
        .map_err(|error| format!("Cannot create generator working directory: {error}"))?;
    let project_path = temp.path().join("input.chor");
    let trajectory_path = temp.path().join("input.traj");
    let output_path = temp.path().join("output.traj");
    std::fs::write(
        &project_path,
        serde_json::to_vec(project).map_err(|error| error.to_string())?,
    )
    .map_err(|error| error.to_string())?;
    std::fs::write(
        &trajectory_path,
        serde_json::to_vec(trajectory).map_err(|error| error.to_string())?,
    )
    .map_err(|error| error.to_string())?;
    let output = Command::new(worker)
        .arg("--chor")
        .arg(&project_path)
        .arg("--trajectory")
        .arg(&trajectory_path)
        .arg("--output")
        .arg(&output_path)
        .output()
        .map_err(|error| format!("Could not start generator {}: {error}", worker.display()))?;
    if !output.status.success() {
        return Err(format!(
            "Generator failed ({}): {}{}",
            output.status,
            String::from_utf8_lossy(&output.stderr),
            String::from_utf8_lossy(&output.stdout)
        ));
    }
    let metadata = std::fs::metadata(&output_path)
        .map_err(|error| format!("Generator did not produce output: {error}"))?;
    if metadata.len() > 64 * 1024 * 1024 {
        return Err("Generator output exceeds the size limit".into());
    }
    let bytes = std::fs::read(&output_path)
        .map_err(|error| format!("Cannot read generator output: {error}"))?;
    let generated: Value = serde_json::from_slice(&bytes)
        .map_err(|error| format!("Invalid generator output: {error}"))?;
    check_output(project, trajectory, &generated)?;
    Ok(generated)
}

fn merge(original: &Value, evaluated: &Value, generated: &Value) -> Result<Value, String> {
    let mut result = evaluated.clone();
    result["events"] = original["events"].clone();
    result["config"] = generated["config"].clone();
    result["snapshot"] = generated["snapshot"].clone();
    result["output"] = generated["output"].clone();
    let original_events = result["events"]
        .as_array_mut()
        .ok_or("Invalid trajectory events")?;
    let generated_events = generated["events"]
        .as_array()
        .ok_or("Invalid generated events")?;
    if original_events.len() != generated_events.len() {
        return Err("Generator changed the number of events".into());
    }
    for (event, generated_event) in original_events.iter_mut().zip(generated_events) {
        event["from"]["targetTime"] = generated_event["from"]["targetTime"].clone();
    }
    spec::v4::validate_trajectory(&result).map_err(|error| error.to_string())?;
    Ok(result)
}

fn codegen_declarations(service: &mut DocumentService) -> Result<Vec<Declaration>, String> {
    let response = service.request("choreo/codegenDeclarations", json!({}))?;
    let mut declarations = response
        .as_array()
        .cloned()
        .ok_or("Document service returned invalid declarations")?;
    for declaration in &mut declarations {
        if declaration["kind"] != "variable" {
            continue;
        }
        let name = declaration["name"].as_str().ok_or("Variable has no name")?;
        let namespace = declaration["namespace"]
            .as_str()
            .ok_or("Variable has no namespace")?;
        let qualified = if namespace.is_empty() {
            name.to_owned()
        } else {
            format!("{namespace}.{name}")
        };
        let analysis = service.request("expression/analyze", json!({"expression": qualified}))?;
        if analysis["status"] != "valid" {
            return Err(format!(
                "Cannot evaluate {qualified}: {}",
                analysis["diagnostic"]
            ));
        }
        declaration["preview"] = analysis
            .get("preview")
            .cloned()
            .ok_or_else(|| format!("Cannot evaluate {qualified}: no preview"))?;
    }
    serde_json::from_value(Value::Array(declarations))
        .map_err(|error| format!("Invalid code generation declarations: {error}"))
}

fn waypoint_index(points: &[Value], target: &Value) -> Option<usize> {
    match target.as_str() {
        Some("first") if !points.is_empty() => Some(0),
        Some("last") if !points.is_empty() => Some(points.len() - 1),
        _ => {
            let uuid = target["uuid"].as_str()?;
            points.iter().position(|point| point["uuid"] == uuid)
        }
    }
}

fn constraint_scope(constraint: &Value, points: &[Value]) -> Option<Vec<usize>> {
    let from = waypoint_index(points, &constraint["from"])?;
    match constraint.get("to") {
        None => Some(vec![from]),
        Some(to) => {
            let to = waypoint_index(points, to)?;
            Some(vec![from.min(to), from.max(to)])
        }
    }
}

fn same_parameters(left: &Value, right: &Value) -> bool {
    let (Some(left_points), Some(right_points)) =
        (left["waypoints"].as_array(), right["waypoints"].as_array())
    else {
        return false;
    };
    if left_points.len() != right_points.len() {
        return false;
    }
    let mut automatic_intervals = false;
    for (index, (a, b)) in left_points.iter().zip(right_points).enumerate() {
        let outgoing = index + 1 < left_points.len();
        if a["uuid"] != b["uuid"]
            || a["pose"]["val"].is_null()
            || a["pose"]["val"] != b["pose"]["val"]
            || a["fixTranslation"] != b["fixTranslation"]
            || a["fixHeading"] != b["fixHeading"]
            || (index > 0 && outgoing && a["split"] != b["split"])
            || (outgoing
                && (a["overrideIntervals"] != b["overrideIntervals"]
                    || (a["overrideIntervals"] == true && a["intervals"] != b["intervals"])))
        {
            return false;
        }
        automatic_intervals |= outgoing && a["overrideIntervals"] == false;
    }
    if automatic_intervals
        && (left["targetDt"]["val"].is_null()
            || left["targetDt"]["val"] != right["targetDt"]["val"])
    {
        return false;
    }
    let (Some(left_constraints), Some(right_constraints)) = (
        left["constraints"].as_array(),
        right["constraints"].as_array(),
    ) else {
        return false;
    };
    let enabled = |constraint: &&Value| constraint["enabled"] == true;
    let left_constraints: Vec<_> = left_constraints.iter().filter(enabled).collect();
    let right_constraints: Vec<_> = right_constraints.iter().filter(enabled).collect();
    left_constraints.len() == right_constraints.len()
        && left_constraints
            .iter()
            .zip(right_constraints)
            .all(|(a, b)| {
                let scope = constraint_scope(a, left_points);
                if scope.is_none() || scope != constraint_scope(b, left_points) {
                    return false;
                }
                let a = &a["data"];
                let b = &b["data"];
                if a["type"] != b["type"] {
                    return false;
                }
                let fields: &[&str] = match a["type"].as_str() {
                    Some("StopPoint") => &[],
                    Some("PointAt") => &["target", "heading", "tolerance"],
                    Some("Heading") => &["heading", "tolerance"],
                    Some(_) => &["max"],
                    None => return false,
                };
                fields.iter().all(|field| {
                    !a[*field]["val"].is_null() && a[*field]["val"] == b[*field]["val"]
                })
            })
}

async fn generate_java(
    root: &Path,
    project_file: &str,
    project: &Value,
    variables: &str,
    trajectories: &[v4::NamedTrajectory],
    generated: &HashSet<String>,
    service: &mut DocumentService,
) -> Result<(), String> {
    let Some(settings) = project.get("codegen").filter(|value| !value.is_null()) else {
        return Ok(());
    };
    let config: CodegenConfig = serde_json::from_value(settings.clone())
        .map_err(|error| format!("Invalid code generation settings: {error}"))?;
    if config.language != "Java" {
        return Err(format!(
            "{} code generation is not supported",
            config.language
        ));
    }
    let mut paths = Vec::new();
    for entry in trajectories {
        let trajectory = &entry.document;
        let fresh = if generated.contains(&entry.file_name) {
            Some(true)
        } else if config.gen_traj_data
            && !trajectory["output"].is_null()
            && !trajectory["snapshot"].is_null()
            && !trajectory["config"].is_null()
        {
            let mut motion = trajectory.clone();
            motion["events"] = json!([]);
            match evaluate(service, project, &motion) {
                Ok((evaluated_project, evaluated)) => Some(
                    trajectory["config"] == evaluated_project["config"]
                        && same_parameters(&trajectory["snapshot"], &evaluated["params"]),
                ),
                Err(error) => {
                    tracing::warn!("Could not check freshness of {}: {error}", entry.file_name);
                    None
                }
            }
        } else {
            None
        };
        paths.push(PathInput {
            document: trajectory.clone(),
            fresh,
        });
    }
    let mut failures = Vec::new();
    for vars_file in [true, false] {
        if (vars_file && !config.gen_vars) || (!vars_file && !config.gen_traj_data) {
            continue;
        }
        let result = (|| {
            let mut selected: CodegenConfig =
                serde_json::from_value(settings.clone()).map_err(|error| error.to_string())?;
            selected.gen_vars = vars_file;
            selected.gen_traj_data = !vars_file;
            let declarations = if vars_file {
                codegen_declarations(service)?
            } else {
                Vec::new()
            };
            v4_java::generate(&selected, &paths, &declarations)
        })();
        match result {
            Ok(output) => {
                for warning in output.warnings {
                    tracing::warn!("{warning}");
                }
                let current_project = v4::read_project(root, project_file)
                    .await
                    .map_err(|error| error.to_string())?;
                let current_variables = variables::read(
                    root,
                    Path::new(
                        project["variablesFile"]
                            .as_str()
                            .ok_or("Project has no variables file")?,
                    ),
                )
                .await
                .map_err(|error| error.to_string())?;
                let current_trajectories = v4::read_all_trajectories(root)
                    .await
                    .map_err(|error| error.to_string())?;
                if current_project != *project
                    || current_variables != variables
                    || current_trajectories.len() != trajectories.len()
                    || current_trajectories
                        .iter()
                        .zip(trajectories)
                        .any(|(current, expected)| {
                            current.file_name != expected.file_name
                                || current.document != expected.document
                        })
                {
                    return Err(
                        "Project changed during Java code generation; output was not saved".into(),
                    );
                }
                if let Err(error) = v4::write_java_files(root, &config.root, &output.files).await {
                    failures.push(error.to_string());
                }
            }
            Err(error) => failures.push(error),
        }
    }
    if failures.is_empty() {
        Ok(())
    } else {
        Err(format!(
            "Java code generation failed: {}",
            failures.join("; ")
        ))
    }
}

pub async fn generate_trajectories(
    project_path: PathBuf,
    trajectory_names: Vec<String>,
) -> Result<(), String> {
    let root = project_path
        .parent()
        .ok_or("Project file has no parent directory")?;
    let file_name = project_path
        .file_name()
        .and_then(|name| name.to_str())
        .ok_or("Project filename is not valid UTF-8")?;
    let project = v4::read_project(root, file_name)
        .await
        .map_err(|error| format!("Could not open project: {error}"))?;
    let variables_path = project["variablesFile"]
        .as_str()
        .ok_or("Project has no variables file")?;
    let variables = variables::read(root, Path::new(variables_path))
        .await
        .map_err(|error| format!("Could not read variables: {error}"))?;
    let mut trajectories = v4::read_all_trajectories(root)
        .await
        .map_err(|error| format!("Could not open trajectories: {error}"))?;
    let mut identities = HashSet::new();
    let mut filenames = HashSet::new();
    for entry in &trajectories {
        let uuid = entry.document["uuid"]
            .as_str()
            .ok_or("Trajectory has no UUID")?;
        if !identities.insert(uuid) {
            return Err(format!("Duplicate trajectory UUID: {uuid}"));
        }
        if !filenames.insert(entry.file_name.to_lowercase()) {
            return Err(format!(
                "Duplicate trajectory filename: {}",
                entry.file_name
            ));
        }
    }

    let all = trajectory_names.is_empty();
    let mut remaining: HashSet<_> = trajectory_names.iter().map(String::as_str).collect();
    if remaining.len() != trajectory_names.len() {
        return Err("Trajectory names must not be repeated".into());
    }
    let mut selected = Vec::new();
    for (index, entry) in trajectories.iter().enumerate() {
        let name = Path::new(&entry.file_name)
            .file_stem()
            .and_then(|name| name.to_str())
            .ok_or("Trajectory filename is not valid UTF-8")?;
        if all || remaining.remove(name) {
            if entry.document["params"]["waypoints"]
                .as_array()
                .is_none_or(|points| points.len() < 2)
            {
                if !all {
                    return Err(format!("{name}: at least two waypoints are required"));
                }
                continue;
            }
            selected.push(index);
        }
    }
    if !remaining.is_empty() {
        let mut names: Vec<_> = remaining.into_iter().collect();
        names.sort_unstable();
        return Err(format!("Unknown trajectories: {}", names.join(", ")));
    }
    if selected.is_empty() {
        return Err("No trajectories are eligible for generation".into());
    }
    let document_server = native_executable("CHOREO_EXPRESSION_SERVER", "choreo_document_server")?;
    let worker = native_executable("CHOREO_GENERATOR", "choreo_generator")?;
    let mut service = DocumentService::start(&document_server, &variables)?;
    let mut failures = Vec::new();
    let mut generated_names = HashSet::new();
    for index in selected {
        let entry = &trajectories[index];
        tracing::info!("Generating trajectory {}", entry.document["name"]);
        let result = (|| {
            let (evaluated_project, evaluated) = evaluate(&mut service, &project, &entry.document)?;
            let generated = solve(&evaluated_project, &evaluated, &worker)?;
            merge(&entry.document, &evaluated, &generated)
        })();
        match result {
            Ok(result) => {
                let current_project = v4::read_project(root, file_name)
                    .await
                    .map_err(|error| error.to_string())?;
                let current_variables = variables::read(root, Path::new(variables_path))
                    .await
                    .map_err(|error| error.to_string())?;
                let current_trajectory = v4::read_trajectory(root, &entry.file_name)
                    .await
                    .map_err(|error| error.to_string())?;
                if current_project != project
                    || current_variables != variables
                    || current_trajectory != entry.document
                {
                    return Err("Project changed during generation; output was not saved".into());
                }
                v4::write_trajectory(root, &entry.file_name, &result)
                    .await
                    .map_err(|error| format!("Could not save {}: {error}", entry.file_name))?;
                generated_names.insert(entry.file_name.clone());
                trajectories[index].document = result;
            }
            Err(error) => {
                tracing::error!("{}: {error}", entry.file_name);
                failures.push(entry.file_name.clone());
            }
        }
    }
    if !generated_names.is_empty() {
        if let Err(error) = generate_java(
            root,
            file_name,
            &project,
            &variables,
            &trajectories,
            &generated_names,
            &mut service,
        )
        .await
        {
            failures.push(error);
        }
    }
    if failures.is_empty() {
        Ok(())
    } else {
        Err(format!("Generation failed: {}", failures.join(", ")))
    }
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::same_parameters;

    #[test]
    fn freshness_ignores_drafts_but_detects_motion_changes() {
        let parameters = json!({
            "targetDt": {"exp": "0.05 s", "val": 0.05},
            "waypoints": [
                {"uuid": "a", "pose": {"exp": "first", "val": {"x": 1}},
                 "fixTranslation": true, "fixHeading": true, "split": false,
                 "overrideIntervals": true, "intervals": 10},
                {"uuid": "b", "pose": {"exp": "last", "val": {"x": 2}},
                 "fixTranslation": true, "fixHeading": true, "split": false,
                 "overrideIntervals": false, "intervals": 10}
            ],
            "constraints": [
                {"enabled": true, "from": "first", "to": "last",
                 "data": {"type": "MaxLinearVelocity", "max": {"exp": "1 m/s", "val": 1}}},
                {"enabled": false, "from": "first", "data": {"type": "StopPoint"}}
            ]
        });
        let mut current = parameters.clone();
        current["targetDt"]["val"] = json!(0.1);
        current["waypoints"][0]["pose"]["exp"] = json!("another spelling");
        current["constraints"][0]["from"] = json!({"uuid": "b"});
        current["constraints"][0]["to"] = json!({"uuid": "a"});
        current["constraints"].as_array_mut().unwrap().pop();
        assert!(same_parameters(&parameters, &current));
        current["constraints"][0]["data"]["max"]["val"] = json!(2);
        assert!(!same_parameters(&parameters, &current));
        current = parameters.clone();
        current["waypoints"][0]["overrideIntervals"] = json!(false);
        let mut snapshot = parameters.clone();
        snapshot["waypoints"][0]["overrideIntervals"] = json!(false);
        current["targetDt"]["val"] = json!(0.1);
        assert!(!same_parameters(&snapshot, &current));
    }
}
