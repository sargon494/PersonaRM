//! How the last game run failed, written by the watcher (`--run`) and shown by the launcher as a dialog.

use serde::{Deserialize, Serialize};
use std::path::PathBuf;

pub const ISSUES_URL: &str = "https://github.com/sargon494/PersonaRM/issues";
pub const ANTIVIRUS_URL: &str = "https://github.com/sargon494/PersonaRM/blob/main/docs/RELEASES.md#my-antivirus-flagged-it";

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
pub enum Kind {
    /// It ran and exited with an error or crashed.
    Crash,
    /// The program is not there (often an antivirus quarantine).
    Missing,
    /// Windows or an antivirus refused to start it.
    Blocked,
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Failure {
    pub kind: Kind,
    /// Exit code as shown to the player ("1", "0xC0000005"), or the start error.
    pub code: String,
    pub exe: String,
    pub log: PathBuf,
    pub tail: Vec<String>,
}

pub fn last_exit_json() -> PathBuf { crate::model::log_dir().join("last_exit.json") }

/// Why a program could not be started: missing, blocked (access denied; Windows 225 virus found, 226 virus deleted), or other.
pub fn start_kind(e: &std::io::Error) -> Kind {
    match (e.kind(), e.raw_os_error()) {
        (std::io::ErrorKind::NotFound, _) => Kind::Missing,
        (std::io::ErrorKind::PermissionDenied, _) | (_, Some(225 | 226)) => Kind::Blocked,
        _ => Kind::Crash,
    }
}

/// Windows crash codes are NTSTATUS values: shown in hex like every crash report does.
pub fn code_text(code: Option<i32>) -> String {
    match code {
        None => "signal".into(),
        Some(c) if c < 0 => format!("0x{:08X}", c as u32),
        Some(c) => c.to_string(),
    }
}

/// The last `n` non-empty lines of a log.
pub fn tail(text: &str, n: usize) -> Vec<String> {
    let mut v: Vec<String> = text.lines().rev().filter(|l| !l.trim().is_empty()).take(n).map(String::from).collect();
    v.reverse();
    v
}

impl Failure {
    /// PLAY found no program to start.
    pub fn missing(exe: &str) -> Failure {
        Failure { kind: Kind::Missing, code: String::new(), exe: exe.into(), log: crate::model::log_dir(), tail: Vec::new() }
    }

    pub fn title(&self) -> &'static str {
        match self.kind {
            Kind::Crash => "The game stopped with an error",
            Kind::Missing => "The game program is missing",
            Kind::Blocked => "The game program was blocked",
        }
    }

    pub fn explain(&self) -> String {
        let name = std::path::Path::new(&self.exe).file_name().map_or(self.exe.clone(), |n| n.to_string_lossy().into_owned());
        match self.kind {
            Kind::Crash => format!("{name} exited with code {}. The last lines of its log are below.", self.code),
            Kind::Missing => format!("{name} was not found where PersonaRM expects it. Antivirus programs sometimes quarantine new, unsigned programs \
                like this one by mistake: restore it from the antivirus quarantine and allow it, or extract the release again."),
            Kind::Blocked => format!("Windows or an antivirus program refused to start {name} ({}). This is usually a false positive on a new, \
                unsigned program: allow it in the antivirus, or restore it from quarantine.", self.code),
        }
    }

    /// Text for a bug report: version, system, what happened, the log's end.
    pub fn details(&self) -> String {
        format!("PersonaRM {} on {} {}\n{}: {}\n\nLast log lines:\n{}\n", crate::update::VERSION, std::env::consts::OS, std::env::consts::ARCH,
            self.title(), self.explain(), self.tail.join("\n"))
    }

    pub fn save(&self) -> std::io::Result<()> {
        std::fs::create_dir_all(crate::model::log_dir())?;
        std::fs::write(last_exit_json(), serde_json::to_vec_pretty(self)?)
    }

    /// The last failure, once: the file is removed as it is read.
    pub fn take() -> Option<Failure> {
        let f = serde_json::from_slice(&std::fs::read(last_exit_json()).ok()?).ok();
        let _ = std::fs::remove_file(last_exit_json());
        f
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn kinds_codes_tail() {
        assert_eq!(start_kind(&std::io::Error::from(std::io::ErrorKind::NotFound)), Kind::Missing);
        assert_eq!(start_kind(&std::io::Error::from_raw_os_error(225)), Kind::Blocked);
        assert_eq!(start_kind(&std::io::Error::from(std::io::ErrorKind::PermissionDenied)), Kind::Blocked);
        assert_eq!(code_text(Some(-1073741819)), "0xC0000005");
        assert_eq!(code_text(Some(1)), "1");
        assert_eq!(tail("a\nb\n\nc\n\n", 2), ["b", "c"]);
        let f = Failure { kind: Kind::Crash, code: "1".into(), exe: "C:/x/personarm_sdl.exe".into(), log: PathBuf::new(), tail: vec!["boom".into()] };
        assert!(f.explain().starts_with("personarm_sdl.exe exited with code 1"));
        assert!(f.details().contains("boom"));
    }
}
