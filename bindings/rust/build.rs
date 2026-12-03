//! Link the target-specific installed C SDK. Cargo never downloads native sources.
use std::env;
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

fn run(command: &mut Command) {
    let status = command.status().expect("could not run CMake");
    assert!(
        status.success(),
        "failed to build the XLink Rust adapter: {command:?}"
    );
}

fn definition(name: &str, value: &std::ffi::OsStr) -> OsString {
    let mut arg = OsString::from(format!("-D{name}="));
    arg.push(value);
    arg
}

fn main() {
    for name in [
        "XLINK_SDK_DIR",
        "XLINK_CMAKE_TOOLCHAIN_FILE",
        "CMAKE_GENERATOR",
        "CC",
        "CFLAGS",
    ] {
        println!("cargo:rerun-if-env-changed={name}");
    }
    for item in ["CMakeLists.txt", "compact_ffi.c", "build.rs"] {
        println!("cargo:rerun-if-changed={item}");
    }
    let sdk = PathBuf::from(
        env::var_os("XLINK_SDK_DIR")
            .expect("set XLINK_SDK_DIR to the installed target XLink SDK prefix"),
    )
    .canonicalize()
    .expect("XLINK_SDK_DIR does not exist");
    let toolchain = env::var_os("XLINK_CMAKE_TOOLCHAIN_FILE").map(|path| {
        PathBuf::from(path)
            .canonicalize()
            .expect("XLINK_CMAKE_TOOLCHAIN_FILE does not exist")
    });
    if env::var_os("HOST") != env::var_os("TARGET") {
        assert!(
            toolchain.is_some(),
            "cross builds require XLINK_CMAKE_TOOLCHAIN_FILE"
        );
    }
    let dir = PathBuf::from(env::var_os("OUT_DIR").unwrap()).join("native");
    let profile = if env::var("PROFILE").as_deref() == Ok("debug") {
        "Debug"
    } else {
        "Release"
    };
    // Reconfiguration must also support replacing the SDK or toolchain in this Cargo profile.
    if dir.exists() {
        fs::remove_dir_all(&dir).expect("could not renew the Cargo-owned CMake directory");
    }
    let mut configure = Command::new("cmake");
    configure
        .arg("-S")
        .arg(env::var_os("CARGO_MANIFEST_DIR").unwrap())
        .arg("-B")
        .arg(&dir)
        .arg(definition("XLINK_SDK_DIR", sdk.as_os_str()))
        .arg(format!("-DCMAKE_BUILD_TYPE={profile}"))
        .arg(definition(
            "XLINK_RUST_POINTER_BITS",
            &env::var_os("CARGO_CFG_TARGET_POINTER_WIDTH").unwrap(),
        ))
        .arg(definition(
            "XLINK_RUST_ENDIAN",
            &env::var_os("CARGO_CFG_TARGET_ENDIAN").unwrap(),
        ));
    if let Some(path) = toolchain {
        println!("cargo:rerun-if-changed={}", path.display());
        configure.arg(definition("CMAKE_TOOLCHAIN_FILE", path.as_os_str()));
    }
    run(&mut configure);
    run(Command::new("cmake")
        .arg("--build")
        .arg(&dir)
        .args(["--config", profile]));
    let archives = fs::read_to_string(dir.join(format!("archives-{profile}.txt")))
        .expect("missing CMake target archive paths");
    let mut paths = archives.lines();
    let shim = Path::new(paths.next().expect("missing adapter library"));
    let core = Path::new(paths.next().expect("missing target SDK library"));
    for (name, archive) in [("xlink_rust_codec", shim), ("xlink_codec", core)] {
        assert!(archive.is_file(), "missing library {}", archive.display());
        println!(
            "cargo:rustc-link-search=native={}",
            archive.parent().unwrap().display()
        );
        println!("cargo:rustc-link-lib=static={name}");
    }
    println!("cargo:rerun-if-changed={}", core.display());
    println!(
        "cargo:rerun-if-changed={}",
        paths.next().expect("missing installed package config")
    );
    for include in paths {
        for header in ["xlink/codec/compact.h", "xlink/base/status.h"] {
            println!(
                "cargo:rerun-if-changed={}",
                Path::new(include).join(header).display()
            );
        }
    }
}
