use std::collections::{BTreeMap, HashMap};

use serde::{Deserialize, Serialize};
use serde_json::Value;

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct CodegenConfig {
    pub root: String,
    pub language: String,
    pub namespace: Option<String>,
    pub gen_vars: bool,
    pub gen_traj_data: bool,
    #[serde(default)]
    pub use_choreo_lib: bool,
}

#[derive(Debug, Deserialize)]
pub struct PathInput {
    pub document: Value,
    pub fresh: Option<bool>,
}

#[derive(Debug, Deserialize)]
#[serde(tag = "kind", rename_all = "lowercase")]
pub enum Declaration {
    Namespace {
        path: String,
    },
    Variable {
        name: String,
        namespace: String,
        preview: Value,
    },
}

#[derive(Debug, Serialize)]
pub struct JavaFiles {
    pub files: BTreeMap<String, String>,
    pub warnings: Vec<String>,
}

const KEYWORDS: &str = "abstract assert boolean break byte case catch char class const continue default do double else enum extends final finally float for goto if implements import instanceof int interface long native new package private protected public return short static strictfp super switch synchronized this throw throws transient try void volatile while true false null _ var yield record sealed permits non-sealed";
const RESERVED: &[&str] = &[
    "Units",
    "List",
    "Distance",
    "LinearVelocity",
    "LinearAcceleration",
    "Angle",
    "AngularVelocity",
    "AngularAcceleration",
    "Time",
    "Mass",
    "Torque",
    "MomentOfInertia",
    "Current",
    "Translation2d",
    "Rotation2d",
    "Pose2d",
    "Transform2d",
    "Rectangle2d",
    "Ellipse2d",
];

fn identifier(value: &str) -> String {
    let mut name: String = value
        .encode_utf16()
        .map(|code| {
            if code <= 127 && ((code as u8).is_ascii_alphanumeric() || code == 95 || code == 36) {
                char::from(code as u8)
            } else {
                '_'
            }
        })
        .collect();
    if name
        .as_bytes()
        .first()
        .is_none_or(|first| !first.is_ascii_alphabetic() && *first != b'_' && *first != b'$')
    {
        name.insert(0, '_');
    }
    if KEYWORDS.split_whitespace().any(|keyword| keyword == name) {
        name.push('_');
    }
    name
}

fn package(config: &CodegenConfig) -> Result<String, String> {
    let root = config.root.as_str();
    if root.trim().is_empty()
        || root.trim() != root
        || root.starts_with(['/', '\\'])
        || (root.as_bytes().first().is_some_and(u8::is_ascii_alphabetic)
            && root.as_bytes().get(1) == Some(&b':'))
    {
        return Err("The Java output root must be a nonempty relative path.".into());
    }
    let mut parts: Vec<&str> = Vec::new();
    for part in root.split(['/', '\\']) {
        if part.is_empty() || part == "." {
            continue;
        }
        if part == ".." && parts.last().is_some_and(|last| *last != "..") {
            parts.pop();
        } else {
            parts.push(part);
        }
    }
    let package = match &config.namespace {
        Some(namespace) => namespace.clone(),
        None => parts
            .iter()
            .rposition(|part| *part == "java")
            .map_or_else(String::new, |index| parts[index + 1..].join(".")),
    };
    if package.is_empty() || package.split('.').any(|part| identifier(part) != part) {
        return Err(
            "Specify a valid Java package or choose a root beneath a java directory.".into(),
        );
    }
    Ok(package)
}

fn field<'a>(object: &'a Value, name: &str) -> Result<&'a Value, String> {
    object.get(name).ok_or_else(|| format!("Missing {name}"))
}

fn string<'a>(object: &'a Value, name: &str) -> Result<&'a str, String> {
    field(object, name)?
        .as_str()
        .ok_or_else(|| format!("Invalid {name}"))
}

fn number(value: &Value) -> Result<String, String> {
    let value = value
        .as_f64()
        .filter(|value| value.is_finite())
        .ok_or("Code generation requires finite numeric values")?;
    if value == 0.0 {
        return Ok("0".into());
    }
    if !(1e-6..1e21).contains(&value.abs()) {
        let scientific = format!("{value:e}");
        let (mantissa, exponent) = scientific.split_once('e').ok_or("Invalid number")?;
        return Ok(format!(
            "{mantissa}e{}{exponent}",
            if exponent.starts_with('-') { "" } else { "+" }
        ));
    }
    Ok(value.to_string())
}

fn translation(value: &Value) -> Result<String, String> {
    Ok(format!(
        "new Translation2d({}, {})",
        number(field(value, "x")?)?,
        number(field(value, "y")?)?
    ))
}

fn rotation(value: &Value) -> Result<String, String> {
    Ok(format!(
        "Rotation2d.fromRadians({})",
        number(field(value, "radians")?)?
    ))
}

fn pose(value: &Value) -> Result<String, String> {
    Ok(format!(
        "new Pose2d({}, {})",
        translation(field(value, "translation")?)?,
        rotation(field(value, "rotation")?)?
    ))
}

fn value_code(
    name: &str,
    preview: &Value,
    warnings: &mut Vec<String>,
) -> Result<(String, String), String> {
    let value = field(preview, "value")?;
    let (kind, expression) = match string(preview, "type")? {
        "Quantity" => {
            let mut dimension: Vec<_> = preview
                .get("dimension")
                .and_then(Value::as_object)
                .into_iter()
                .flat_map(|map| map.iter())
                .filter(|(_, exponent)| exponent.as_i64() != Some(0))
                .map(|(name, exponent)| format!("{name}:{exponent}"))
                .collect();
            dimension.sort();
            let unit = match dimension.join(",").as_str() {
                "meter:1" => Some(("Distance", "Meters")),
                "meter:1,second:-1" => Some(("LinearVelocity", "MetersPerSecond")),
                "meter:1,second:-2" => Some(("LinearAcceleration", "MetersPerSecondPerSecond")),
                "radian:1" => Some(("Angle", "Radians")),
                "radian:1,second:-1" => Some(("AngularVelocity", "RadiansPerSecond")),
                "radian:1,second:-2" => Some(("AngularAcceleration", "RadiansPerSecondPerSecond")),
                "second:1" => Some(("Time", "Seconds")),
                "kilogram:1" => Some(("Mass", "Kilograms")),
                "kilogram:1,meter:2,second:-2" => Some(("Torque", "NewtonMeters")),
                "kilogram:1,meter:2" => Some(("MomentOfInertia", "KilogramSquareMeters")),
                "ampere:1" => Some(("Current", "Amps")),
                _ => None,
            };
            if let Some((kind, unit)) = unit {
                (
                    kind.to_owned(),
                    format!("Units.{unit}.of({})", number(value)?),
                )
            } else {
                if !dimension.is_empty() {
                    warnings.push(format!(
                        "{name}: no Java unit type; emitted as an SI double."
                    ));
                }
                ("double".into(), number(value)?)
            }
        }
        "Translation" => ("Translation2d".into(), translation(value)?),
        "Rotation" => ("Rotation2d".into(), rotation(value)?),
        "Pose" => ("Pose2d".into(), pose(value)?),
        "Transform" => (
            "Transform2d".into(),
            format!(
                "new Transform2d({}, {})",
                translation(field(value, "translation")?)?,
                rotation(field(value, "rotation")?)?
            ),
        ),
        "Polygon" => {
            let vertices = field(value, "vertices")?
                .as_array()
                .ok_or_else(|| format!("Invalid polygon: {name}"))?;
            let entries = vertices
                .iter()
                .map(translation)
                .collect::<Result<Vec<_>, _>>()?;
            (
                "List<Translation2d>".into(),
                format!("List.of({})", entries.join(", ")),
            )
        }
        "Rectangle" => (
            "Rectangle2d".into(),
            format!(
                "new Rectangle2d({}, {}, {})",
                pose(field(value, "center")?)?,
                number(field(value, "xWidth")?)?,
                number(field(value, "yWidth")?)?
            ),
        ),
        "Ellipse" => (
            "Ellipse2d".into(),
            format!(
                "new Ellipse2d({}, {}, {})",
                pose(field(value, "center")?)?,
                number(field(value, "xSemiAxis")?)?,
                number(field(value, "ySemiAxis")?)?
            ),
        ),
        other => return Err(format!("Unsupported expression type for {name}: {other}")),
    };
    Ok((kind, expression))
}

struct Scope {
    fields: Vec<String>,
    children: Vec<(String, Scope)>,
    names: HashMap<String, String>,
    enclosing: Vec<String>,
}

impl Scope {
    fn new(enclosing: Vec<String>) -> Self {
        let names = RESERVED
            .iter()
            .map(|name| ((*name).to_owned(), (*name).to_owned()))
            .chain(enclosing.iter().map(|name| (name.clone(), name.clone())))
            .collect();
        Self {
            fields: Vec::new(),
            children: Vec::new(),
            names,
            enclosing,
        }
    }

    fn claim(&mut self, original: &str) -> Result<String, String> {
        let name = identifier(original);
        if let Some(previous) = self.names.get(&name) {
            return Err(format!(
                "Java identifier collision: \"{previous}\" and \"{original}\" both become \"{name}\"."
            ));
        }
        self.names.insert(name.clone(), original.into());
        Ok(name)
    }

    fn namespace(&mut self, path: &str) -> Result<&mut Self, String> {
        let mut current = self;
        for part in path.split('.').filter(|part| !part.is_empty()) {
            let name = identifier(part);
            let index = if let Some(index) = current
                .children
                .iter()
                .position(|(existing, _)| *existing == name)
            {
                if current
                    .names
                    .get(&name)
                    .is_none_or(|original| original != part)
                {
                    return Err(format!("Java namespace collision: {part}"));
                }
                index
            } else {
                current.claim(part)?;
                let mut enclosing = current.enclosing.clone();
                enclosing.push(name.clone());
                current.children.push((name, Scope::new(enclosing)));
                current.children.len() - 1
            };
            current = &mut current.children[index].1;
        }
        Ok(current)
    }

    fn render(&self, indent: &str) -> String {
        let mut lines: Vec<String> = self
            .fields
            .iter()
            .map(|field| format!("{indent}{field}"))
            .collect();
        for (name, child) in &self.children {
            lines.push(format!(
                "{indent}public static final class {name} {{\n{}\n{indent}}}",
                child.render(&format!("{indent}  "))
            ));
        }
        lines.join("\n")
    }
}

fn variables_file(
    package: &str,
    declarations: &[Declaration],
    warnings: &mut Vec<String>,
) -> Result<String, String> {
    let mut root = Scope::new(vec!["ChoreoVars".into()]);
    for declaration in declarations {
        match declaration {
            Declaration::Namespace { path } => {
                root.namespace(path)?;
            }
            Declaration::Variable {
                name,
                namespace,
                preview,
            } => {
                let scope = root.namespace(namespace)?;
                let field = scope.claim(name)?;
                let qualified = if namespace.is_empty() {
                    name.clone()
                } else {
                    format!("{namespace}.{name}")
                };
                let (kind, value) = value_code(&qualified, preview, warnings)?;
                scope
                    .fields
                    .push(format!("public static final {kind} {field} = {value};"));
            }
        }
    }
    Ok(format!(
        "// Generated by Choreo. Do not edit.\npackage {package};\n\nimport java.util.List;\nimport org.wpilib.math.geometry.*;\nimport org.wpilib.math.shape.*;\nimport org.wpilib.units.Units;\nimport org.wpilib.units.measure.*;\n\npublic final class ChoreoVars {{\n{}\n}}\n",
        root.render("  ")
    ))
}

fn java_string(value: &str) -> String {
    let mut result = String::from("\"");
    for character in value.chars() {
        match character {
            '"' => result.push_str("\\\""),
            '\\' => result.push_str("\\\\"),
            '\u{08}' => result.push_str("\\b"),
            '\t' => result.push_str("\\t"),
            '\n' => result.push_str("\\n"),
            '\u{0c}' => result.push_str("\\f"),
            '\r' => result.push_str("\\r"),
            character if character <= '\u{1f}' => {
                result.push_str(&format!("\\{:03o}", character as u32));
            }
            character => result.push(character),
        }
    }
    result.push('"');
    result
}

fn trajectory_file(
    package: &str,
    config: &CodegenConfig,
    paths: &[PathInput],
    warnings: &mut Vec<String>,
) -> Result<String, String> {
    let mut names: HashMap<String, String> = [
        "ALL_TRAJECTORIES",
        "name",
        "segment",
        "totalTimeSecs",
        "initialPoseBlue",
        "endPoseBlue",
        "Map",
        "OptionalInt",
        "Pose2d",
        "Rotation2d",
        "Translation2d",
        "IllegalArgumentException",
    ]
    .into_iter()
    .map(|name| (name.into(), name.into()))
    .collect();
    let mut definitions = Vec::new();
    let mut mappings = Vec::new();
    for path in paths {
        let name = string(&path.document, "name")?;
        let Some(output) = path
            .document
            .get("output")
            .filter(|output| !output.is_null())
        else {
            warnings.push(format!(
                "{name}: no generated output; omitted from Java metadata."
            ));
            continue;
        };
        let samples = field(field(output, "trajectory")?, "samples")?
            .as_array()
            .ok_or("Invalid trajectory samples")?;
        if samples.is_empty() {
            warnings.push(format!(
                "{name}: no generated output; omitted from Java metadata."
            ));
            continue;
        }
        if path.fresh != Some(true) {
            warnings.push(format!("{name}: generated output may be stale."));
        }
        let stored = field(output, "splits")?
            .as_array()
            .ok_or("Invalid split indices")?;
        let mut splits: Vec<usize> = stored
            .iter()
            .map(|value| {
                value
                    .as_u64()
                    .and_then(|value| usize::try_from(value).ok())
                    .ok_or_else(|| format!("Invalid split indices in {name}."))
            })
            .collect::<Result<_, _>>()?;
        if splits.first() != Some(&0) {
            splits.insert(0, 0);
        }
        if splits.iter().enumerate().any(|(index, start)| {
            *start >= samples.len() - 1 || (index > 0 && *start <= splits[index - 1])
        }) {
            return Err(format!("Invalid split indices in {name}."));
        }
        let mut add = |display: String,
                       segment: Option<usize>,
                       first: &Value,
                       last: &Value|
         -> Result<(), String> {
            let id = identifier(&display);
            if let Some(previous) = names.insert(id.clone(), display.clone()) {
                return Err(format!(
                    "Java trajectory identifier collision: \"{previous}\" and \"{display}\"."
                ));
            }
            let duration = field(last, "time")?.as_f64().ok_or("Invalid sample time")?
                - field(first, "time")?
                    .as_f64()
                    .ok_or("Invalid sample time")?;
            let duration = number(&Value::from(duration))?;
            let segment = segment.map_or_else(
                || "OptionalInt.empty()".into(),
                |index| format!("OptionalInt.of({index})"),
            );
            definitions.push(format!(
                "  public static final ChoreoTraj {id} = new ChoreoTraj({}, {segment}, {duration}, {}, {});",
                java_string(name), pose(field(first, "pose")?)?, pose(field(last, "pose")?)?
            ));
            mappings.push(format!("Map.entry({}, {id})", java_string(&display)));
            Ok(())
        };
        add(
            name.to_owned(),
            None,
            &samples[0],
            &samples[samples.len() - 1],
        )?;
        if splits.len() > 1 {
            for (index, start) in splits.iter().enumerate() {
                let end = splits.get(index + 1).copied().unwrap_or(samples.len() - 1);
                add(
                    format!("{name}${index}"),
                    Some(index),
                    &samples[*start],
                    &samples[end],
                )?;
            }
        }
    }
    let helpers = if config.use_choreo_lib {
        "  public choreo.auto.AutoTrajectory asAutoTraj(choreo.auto.AutoRoutine routine) {\n    return segment.isPresent() ? routine.trajectory(name, segment.getAsInt()) : routine.trajectory(name);\n  }\n"
    } else {
        ""
    };
    Ok(format!(
        "// Generated by Choreo. Do not edit.\npackage {package};\n\nimport java.util.Map;\nimport java.util.OptionalInt;\nimport org.wpilib.math.geometry.*;\n\npublic record ChoreoTraj(String name, OptionalInt segment, double totalTimeSecs, Pose2d initialPoseBlue, Pose2d endPoseBlue) {{\n{}\n  public static final Map<String, ChoreoTraj> ALL_TRAJECTORIES = Map.ofEntries({});\n  public ChoreoTraj segment(int index) {{\n    ChoreoTraj result = ALL_TRAJECTORIES.get(name + \"$\" + index);\n    if (result == null) throw new IllegalArgumentException(\"No such segment: \" + name + \"$\" + index);\n    return result;\n  }}\n{helpers}}}\n",
        definitions.join("\n"),
        mappings.join(", ")
    ))
}

pub fn generate(
    config: &CodegenConfig,
    paths: &[PathInput],
    declarations: &[Declaration],
) -> Result<JavaFiles, String> {
    if config.language != "Java" {
        return Err(format!(
            "{} code generation is not supported.",
            config.language
        ));
    }
    let package = package(config)?;
    let mut result = JavaFiles {
        files: BTreeMap::new(),
        warnings: Vec::new(),
    };
    if config.gen_vars {
        result.files.insert(
            "ChoreoVars.java".into(),
            variables_file(&package, declarations, &mut result.warnings)?,
        );
    }
    if config.gen_traj_data {
        result.files.insert(
            "ChoreoTraj.java".into(),
            trajectory_file(&package, config, paths, &mut result.warnings)?,
        );
    }
    Ok(result)
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::{CodegenConfig, Declaration, PathInput, generate, java_string, number};

    fn config() -> CodegenConfig {
        serde_json::from_value(json!({
            "root": "../robot/src/main/java/frc/robot/generated",
            "language": "Java",
            "genVars": true,
            "genTrajData": true,
            "useChoreoLib": true
        }))
        .unwrap()
    }

    #[test]
    fn generates_variables_and_split_metadata() {
        let declarations: Vec<Declaration> = serde_json::from_value(json!([
            {"kind": "namespace", "path": "config"},
            {"kind": "variable", "name": "radius", "namespace": "config",
             "preview": {"type": "Quantity", "value": 0.05, "dimension": {"meter": 1}}},
            {"kind": "variable", "name": "gain", "namespace": "config",
             "preview": {"type": "Quantity", "value": 2, "dimension": {"kilogram": 1, "ampere": -1}}}
        ])).unwrap();
        let point = |x| json!({"translation": {"x": x, "y": 0}, "rotation": {"radians": 0}});
        let paths = vec![PathInput {
            document: json!({"name": "First Path", "output": {
                "splits": [0, 1],
                "trajectory": {"samples": [
                    {"time": 0, "pose": point(0)},
                    {"time": 1, "pose": point(1)},
                    {"time": 2, "pose": point(2)}
                ]}
            }}),
            fresh: Some(true),
        }];
        let result = generate(&config(), &paths, &declarations).unwrap();
        assert!(
            result.files["ChoreoVars.java"].contains("Distance radius = Units.Meters.of(0.05)")
        );
        assert!(result.files["ChoreoVars.java"].contains("public static final double gain = 2;"));
        assert!(result.files["ChoreoTraj.java"].contains("ChoreoTraj First_Path$0"));
        assert!(result.files["ChoreoTraj.java"].contains("ChoreoTraj First_Path$1"));
        assert!(
            result.files["ChoreoTraj.java"]
                .contains("routine.trajectory(name, segment.getAsInt())")
        );
        assert_eq!(
            result.warnings,
            ["config.gain: no Java unit type; emitted as an SI double."]
        );
    }

    #[test]
    fn rejects_colliding_variables_and_invalid_splits() {
        let declarations: Vec<Declaration> = serde_json::from_value(json!([
            {"kind": "variable", "name": "Map", "namespace": "",
             "preview": {"type": "Quantity", "value": 1}},
            {"kind": "variable", "name": "Map", "namespace": "",
             "preview": {"type": "Quantity", "value": 2}}
        ]))
        .unwrap();
        assert!(
            generate(&config(), &[], &declarations)
                .unwrap_err()
                .contains("collision")
        );
        let mut settings = config();
        settings.gen_vars = false;
        let paths = vec![PathInput {
            document: json!({"name": "Path", "output": {
                "splits": [0, 4], "trajectory": {"samples": [{"time": 0}, {"time": 1}]}
            }}),
            fresh: None,
        }];
        assert!(
            generate(&settings, &paths, &[])
                .unwrap_err()
                .contains("Invalid split")
        );
    }

    #[test]
    fn escapes_java_strings_without_corrupting_literal_unicode_escapes() {
        assert_eq!(
            java_string("a\\u000a\"\n\u{0}"),
            "\"a\\\\u000a\\\"\\n\\000\""
        );
    }

    #[test]
    fn formats_exponents_like_javascript() {
        assert_eq!(number(&json!(1e-7)).unwrap(), "1e-7");
        assert_eq!(number(&json!(1e-6)).unwrap(), "0.000001");
        assert_eq!(number(&json!(1e21)).unwrap(), "1e+21");
        assert_eq!(number(&json!(-0.0)).unwrap(), "0");
    }

    #[test]
    fn renders_geometry_warnings_and_optional_helpers() {
        let point = json!({
            "translation": {"x": 1, "y": 2},
            "rotation": {"radians": 0}
        });
        let declarations: Vec<Declaration> = serde_json::from_value(json!([
            {"kind": "namespace", "path": "empty"},
            {"kind": "variable", "name": "start", "namespace": "",
             "preview": {"type": "Pose", "value": point}},
            {"kind": "variable", "name": "shift", "namespace": "",
             "preview": {"type": "Transform", "value": point}},
            {"kind": "variable", "name": "bumper", "namespace": "",
             "preview": {"type": "Polygon", "value": {"vertices": [{"x": 1, "y": 2}]}}},
            {"kind": "variable", "name": "box", "namespace": "",
             "preview": {"type": "Rectangle", "value": {"center": point, "xWidth": 2, "yWidth": 3}}},
            {"kind": "variable", "name": "ellipse", "namespace": "",
             "preview": {"type": "Ellipse", "value": {"center": point, "xSemiAxis": 2, "ySemiAxis": 3}}}
        ])).unwrap();
        let mut settings = config();
        settings.use_choreo_lib = false;
        let paths = vec![PathInput {
            document: json!({"name": "Empty", "output": null}),
            fresh: None,
        }];
        let result = generate(&settings, &paths, &declarations).unwrap();
        let vars = &result.files["ChoreoVars.java"];
        for expected in [
            "class empty",
            "Pose2d start = new Pose2d(",
            "Transform2d shift = new Transform2d(",
            "List<Translation2d> bumper = List.of(",
            "Rectangle2d box = new Rectangle2d(",
            "Ellipse2d ellipse = new Ellipse2d(",
        ] {
            assert!(vars.contains(expected), "{expected}");
        }
        assert!(!result.files["ChoreoTraj.java"].contains("asAutoTraj"));
        assert_eq!(
            result.warnings,
            ["Empty: no generated output; omitted from Java metadata."]
        );
    }

    #[test]
    fn rejects_reserved_identifiers_and_invalid_package() {
        let mut settings = config();
        settings.root = "../generated".into();
        assert!(
            generate(&settings, &[], &[])
                .unwrap_err()
                .contains("valid Java package")
        );
        settings = config();
        let declarations: Vec<Declaration> = serde_json::from_value(json!([
            {"kind": "namespace", "path": "config"},
            {"kind": "variable", "name": "Units", "namespace": "config",
             "preview": {"type": "Quantity", "value": 1}}
        ]))
        .unwrap();
        assert!(
            generate(&settings, &[], &declarations)
                .unwrap_err()
                .contains("collision")
        );
    }
}
