use serde_json::Value;

use crate::spec::v4;

pub fn check_output(project: &Value, input: &Value, output: &Value) -> Result<(), String> {
    v4::validate_trajectory(output).map_err(|error| error.to_string())?;
    for key in ["uuid", "name", "version", "params"] {
        if output.get(key) != input.get(key) {
            return Err(format!("Generator changed trajectory {key}"));
        }
    }
    if output.get("snapshot") != input.get("params")
        || output.get("config") != project.get("config")
        || output.get("output").is_none_or(Value::is_null)
    {
        return Err("Generator returned an inconsistent output snapshot".into());
    }
    let mut input_events = input["events"].clone();
    let mut output_events = output["events"].clone();
    for events in [&mut input_events, &mut output_events] {
        let events = events
            .as_array_mut()
            .ok_or("Generator returned invalid events")?;
        for event in events {
            event["from"]
                .as_object_mut()
                .ok_or("Generator returned an invalid event anchor")?
                .remove("targetTime");
        }
    }
    if input_events != output_events {
        return Err("Generator changed event inputs".into());
    }
    check_motion_output(project, input, output)?;
    Ok(())
}

fn check_motion_output(project: &Value, input: &Value, result: &Value) -> Result<(), String> {
    let points = input["params"]["waypoints"]
        .as_array()
        .ok_or("Invalid input waypoints")?;
    let motion = &result["output"];
    let times = motion["waypoints"]
        .as_array()
        .ok_or("Invalid output waypoint timestamps")?;
    let intervals = motion["intervals"]
        .as_array()
        .ok_or("Invalid output intervals")?;
    let samples = motion["trajectory"]["samples"]
        .as_array()
        .ok_or("Invalid output samples")?;
    let splits = motion["splits"].as_array().ok_or("Invalid output splits")?;
    if points.len() < 2 || times.len() != points.len() || intervals.len() + 1 != points.len() {
        return Err("Generator output does not match waypoint count".into());
    }
    let expected_type = match project["config"]["driveType"].as_str() {
        Some("Swerve") => "Holonomic",
        Some("Differential") => "Differential",
        _ => return Err("Unsupported generator drive type".into()),
    };
    if motion["sampleType"].as_str() != Some(expected_type) {
        return Err("Generator returned the wrong sample type".into());
    }
    let mut sample_index = 0usize;
    let mut expected_splits = vec![0usize];
    for (index, point) in points.iter().enumerate() {
        let time = times[index].as_f64().ok_or("Invalid waypoint timestamp")?;
        if samples
            .get(sample_index)
            .and_then(|sample| sample["time"].as_f64())
            != Some(time)
        {
            return Err("Generator waypoint timestamps do not match samples".into());
        }
        if index > 0 && index + 1 < points.len() && point["split"].as_bool() == Some(true) {
            expected_splits.push(sample_index);
        }
        if let Some(interval) = intervals.get(index) {
            let count = interval
                .as_u64()
                .and_then(|count| usize::try_from(count).ok())
                .filter(|count| *count > 0)
                .ok_or("Invalid generated interval count")?;
            if point["overrideIntervals"].as_bool() == Some(true)
                && point["intervals"].as_u64() != u64::try_from(count).ok()
            {
                return Err("Generator changed a manual interval count".into());
            }
            sample_index = sample_index
                .checked_add(count)
                .ok_or("Generated interval count overflow")?;
        }
    }
    if sample_index.checked_add(1) != Some(samples.len())
        || splits.len() != expected_splits.len()
        || splits
            .iter()
            .zip(expected_splits)
            .any(|(actual, expected)| actual.as_u64() != u64::try_from(expected).ok())
    {
        return Err("Generator output samples or splits do not match intervals".into());
    }
    let mut previous = 0.0;
    for (index, sample) in samples.iter().enumerate() {
        let time = sample["time"].as_f64().ok_or("Invalid sample timestamp")?;
        if (index == 0 && time != 0.0) || time < previous {
            return Err("Generator sample timestamps are not ordered from zero".into());
        }
        previous = time;
    }
    for event in result["events"].as_array().ok_or("Invalid output events")? {
        let target = &event["from"]["target"];
        let waypoint = match target.as_str() {
            Some("first") => Some(0),
            Some("last") => Some(points.len() - 1),
            Some(_) => None,
            None => target["uuid"].as_str().and_then(|uuid| {
                points
                    .iter()
                    .position(|point| point["uuid"].as_str() == Some(uuid))
            }),
        };
        let time = event["from"]["targetTime"].as_f64();
        if match waypoint {
            Some(index) => time != times[index].as_f64(),
            None => event["enabled"].as_bool() == Some(true) || time.is_some(),
        } {
            return Err("Generator returned an inconsistent event anchor time".into());
        }
    }
    Ok(())
}
