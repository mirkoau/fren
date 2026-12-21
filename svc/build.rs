fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    // /Brepro: the same sources give the same bytes, hence the same hash in fren.exe.
    for arg in ["/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT", "/Brepro"] {
        println!("cargo:rustc-link-arg-bins={arg}");
    }
    // RUSTFLAGS in the environment replaces .cargo/config.toml's flags, and with them the
    // static CRT and control-flow guard. Refuse instead of shipping a weaker SYSTEM binary.
    let features = std::env::var("CARGO_CFG_TARGET_FEATURE").unwrap_or_default();
    let flags = std::env::var("CARGO_ENCODED_RUSTFLAGS").unwrap_or_default();
    assert!(
        features.split(',').any(|f| f == "crt-static") && flags.contains("control-flow-guard"),
        "build fren_svc from svc/ with RUSTFLAGS unset (see svc/.cargo/config.toml)"
    );
}
