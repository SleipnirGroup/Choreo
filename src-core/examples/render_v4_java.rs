use std::io::{self, Read};

use choreo_core::codegen::v4_java::{CodegenConfig, Declaration, PathInput, generate};
use serde::Deserialize;
use serde_json::json;

#[derive(Deserialize)]
struct Input {
    config: CodegenConfig,
    paths: Vec<PathInput>,
    declarations: Vec<Declaration>,
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut input = String::new();
    io::stdin().read_to_string(&mut input)?;
    let input: Input = serde_json::from_str(&input)?;
    let result = match generate(&input.config, &input.paths, &input.declarations) {
        Ok(result) => json!({ "result": result }),
        Err(error) => json!({ "error": error }),
    };
    println!("{result}");
    Ok(())
}
