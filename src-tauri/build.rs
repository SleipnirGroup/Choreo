fn main() {
    built::write_built_file().expect("Failed to acquire build-time information");
    std::fs::create_dir_all("../target/choreo-native")
        .expect("Failed to prepare the native resource directory");
    println!("cargo:rerun-if-changed=../target/choreo-native");
    unsafe {
        std::env::set_var(
            "TAURI_CONFIG",
            "{ \"bundle\": { \"externalBin\": null, \"macOS\": { \"frameworks\": null } } }",
        );
    }
    tauri_build::build();
    unsafe {
        std::env::set_var("TAURI_CONFIG", "{}");
    }
}
