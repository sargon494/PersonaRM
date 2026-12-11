// Links the game's recompiled code: librecomp.a, written by `3dsrecomp port` into the folder
// personarm_ctr prepare names in SMT4_CODE_DIR. Adapted from smt4-recomp (MIT).
use std::env::var;

fn main() {
    let code = var("SMT4_CODE_DIR").expect("SMT4_CODE_DIR is not set: build this with personarm_ctr prepare");
    println!("cargo:rerun-if-env-changed=SMT4_CODE_DIR");
    println!("cargo:rerun-if-changed={code}/librecomp.a");
    println!("cargo:rustc-link-search=native={code}");
    println!("cargo:rustc-link-lib=static=recomp");
    let family = var("CARGO_CFG_TARGET_FAMILY").unwrap_or_default();
    if family == "unix" {
        println!("cargo:rustc-link-lib=m");
    }
    // the game's code runs on the main thread, whose stack is 1 MiB on Windows unless it asks for more
    if family == "windows" {
        println!("cargo:rustc-link-arg-bins=-Wl,--stack,{}", 8 << 20);
    }
}
