//! Choreo (_Constraint-Honoring Omnidirectional Route Editor and Optimizer_,
//! pronounced like choreography) is a graphical tool for planning
//! time-optimized trajectories for autonomous mobile robots in the FIRST
//! Robotics Competition.

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod api;
mod built;
mod expression;
mod logging;
mod native_sidecar;
mod tauri;
mod v4_generation;

use std::fs;

fn main() {
    let args = std::env::args().collect::<Vec<_>>();
    if args.len() > 2 {
        panic!("Unsupoorted arguments: {args:?}");
    }

    if let Some(arg) = args.get(1) {
        match fs::canonicalize(arg) {
            Ok(path) => {
                tauri::run_tauri(Some(path));
            }
            Err(e) => {
                panic!("Failed to canonicalize {arg} : {e:?}");
            }
        }
    } else {
        tauri::run_tauri(None);
    }
}
