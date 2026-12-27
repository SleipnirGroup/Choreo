mod document_service;
mod v4;

use std::{path::PathBuf, process::ExitCode};

use clap::Parser;

#[derive(Parser)]
#[command(version, author = "Choreo Contributors", about = "Choreo CLI")]
struct Cli {
    #[arg(long, value_name = "PROJECT.chor")]
    chor: PathBuf,

    #[arg(
        long,
        value_name = "trajectoryName1,trajectoryName2",
        value_delimiter = ',',
        conflicts_with = "all_trajectory",
        help = "Adds trajectories to be used by cli actions (names not paths)"
    )]
    trajectory: Vec<String>,

    #[arg(
        long,
        conflicts_with = "trajectory",
        help = "The same as doing --trajectory for all trajectories in the project"
    )]
    all_trajectory: bool,

    #[arg(
        long,
        short,
        required = true,
        help = "Generate the provided trajectories for the project"
    )]
    generate: bool,
}

fn main() -> ExitCode {
    tracing_subscriber::fmt()
        .with_max_level(tracing::Level::INFO)
        .init();
    let cli = Cli::parse();
    if cli.trajectory.is_empty() && !cli.all_trajectory {
        eprintln!("Specify --trajectory or --all-trajectory");
        return ExitCode::FAILURE;
    }
    let project = match std::fs::canonicalize(&cli.chor) {
        Ok(path) => path,
        Err(error) => {
            eprintln!("Cannot open {}: {error}", cli.chor.display());
            return ExitCode::FAILURE;
        }
    };
    let runtime = match choreo_core::tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
    {
        Ok(runtime) => runtime,
        Err(error) => {
            eprintln!("Cannot start CLI runtime: {error}");
            return ExitCode::FAILURE;
        }
    };
    match runtime.block_on(v4::generate_trajectories(project, cli.trajectory)) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("{error}");
            ExitCode::FAILURE
        }
    }
}
