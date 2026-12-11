// The game's code runs on the main thread, whose stack is 1 MiB on Windows unless the program asks for more;
// TinyCC's code (src/ctr/prepare.cpp) keeps every local on the stack, so ask for plenty (only reserved).
// Adapted from smt4-recomp (MIT).
use std::env::var;

fn main() {
    if var("CARGO_CFG_TARGET_FAMILY").unwrap_or_default() == "windows" {
        let stack = 64 << 20;
        if var("CARGO_CFG_TARGET_ENV").unwrap_or_default() == "msvc" {
            println!("cargo:rustc-link-arg-bins=/STACK:{stack}");
        } else {
            println!("cargo:rustc-link-arg-bins=-Wl,--stack,{stack}");
        }
    }
}
