//! Local loopback `d2-server-classic` spawner for desktop single-player sessions.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::Instant;

use xplay_core::abi::Reason;
use xplay_core::rows::RowTables;
use xplay_core::translate::{ModChannel, ServerMessage};
use xplay_net::{Ended, Game, GameReader, GameWriter, Login, SignIn, Stop};

use crate::client::{self, Account, Features};
use crate::line::{Dial, Line};
use crate::log::Log;
use crate::play::{self, FromServer, ToServer};
use crate::translate::Translate;

#[derive(Clone, Debug)]
pub struct LocalGameSpec {
    pub data_dir: PathBuf,
    pub mod_mpq_dir: Option<PathBuf>,
    pub mods_dir: Option<PathBuf>,
    pub save_dir: PathBuf,
    pub character: String,
    pub char_class: u8,
    pub difficulty: u8,
    pub expansion: bool,
    pub hardcore: bool,
    pub ladder: bool,
    pub seed: Option<u32>,
}

#[cfg(target_os = "android")]
pub fn discover_server_bin() -> Option<PathBuf> {
    None
}

#[cfg(not(target_os = "android"))]
pub fn discover_server_bin() -> Option<PathBuf> {
    if let Some(env_bin) = std::env::var_os("D2_SP_SERVER_BIN")
        && !env_bin.is_empty()
    {
        let path = PathBuf::from(env_bin);
        if path.is_file() {
            return Some(path);
        }
    }
    let exe = std::env::current_exe().ok()?;
    let dir = exe.parent()?;
    #[cfg(windows)]
    const NAME: &str = "d2-server-classic.exe";
    #[cfg(not(windows))]
    const NAME: &str = "d2-server-classic";
    let candidate = dir.join(NAME);
    candidate.is_file().then_some(candidate)
}

pub fn server_available() -> bool {
    discover_server_bin().is_some()
}

/// Rejects virtual Win32 drive paths (`C:\...`) on Unix hosts while keeping native Windows paths intact.
pub fn is_valid_host_dir(path: &str) -> bool {
    #[cfg(unix)]
    {
        let bytes = path.as_bytes();
        if bytes.len() >= 2 && bytes.first().is_some_and(u8::is_ascii_alphabetic) && bytes.get(1) == Some(&b':') {
            return false;
        }
    }
    !path.is_empty()
}

#[cfg(not(target_os = "android"))]
fn discover_mods_dir_in(
    explicit: Option<&Path>,
    env_dir: Option<&std::ffi::OsStr>,
    mod_mpq_dir: Option<&Path>,
    exe_dir: Option<&Path>,
) -> Option<PathBuf> {
    if let Some(path) = explicit
        && path.is_dir()
    {
        return Some(path.to_path_buf());
    }
    if let Some(env_dir) = env_dir
        && !env_dir.is_empty()
    {
        let path = PathBuf::from(env_dir);
        if path.is_dir() {
            return Some(path);
        }
    }
    // Prefer sp-mods over mods across both roots so a launcher install's sp-mods wins over MPQ mods/.
    for subdir in ["sp-mods", "mods"] {
        for base in [mod_mpq_dir, exe_dir].into_iter().flatten() {
            let candidate = base.join(subdir);
            if candidate.is_dir() {
                return Some(candidate);
            }
        }
    }
    None
}

#[cfg(not(target_os = "android"))]
fn discover_mods_dir(explicit: Option<&Path>, mod_mpq_dir: Option<&Path>) -> Option<PathBuf> {
    let env_dir = std::env::var_os("D2_SP_MODS_DIR");
    let exe_path = std::env::current_exe().ok();
    let exe_dir = exe_path.as_deref().and_then(Path::parent);
    discover_mods_dir_in(explicit, env_dir.as_deref(), mod_mpq_dir, exe_dir)
}

#[cfg(windows)]
mod win_job {
    use std::ffi::c_void;
    use std::os::windows::io::AsRawHandle;
    use std::process::Child;

    const JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS: u32 = 9;
    const JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE: u32 = 0x2000;

    #[repr(C)]
    struct BasicLimitInfo {
        per_process_user_time_limit: i64,
        per_job_user_time_limit: i64,
        limit_flags: u32,
        minimum_working_set_size: usize,
        maximum_working_set_size: usize,
        active_process_limit: u32,
        affinity: usize,
        priority_class: u32,
        scheduling_class: u32,
    }

    #[repr(C)]
    struct IoCounters {
        read_operation_count: u64,
        write_operation_count: u64,
        other_operation_count: u64,
        read_transfer_count: u64,
        write_transfer_count: u64,
        other_transfer_count: u64,
    }

    #[repr(C)]
    struct ExtendedLimitInfo {
        basic: BasicLimitInfo,
        io: IoCounters,
        process_memory_limit: usize,
        job_memory_limit: usize,
        peak_process_memory_used: usize,
        peak_job_memory_used: usize,
    }

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn CreateJobObjectW(attrs: *const c_void, name: *const u16) -> *mut c_void;
        fn SetInformationJobObject(job: *mut c_void, class: u32, info: *const c_void, len: u32) -> i32;
        fn AssignProcessToJobObject(job: *mut c_void, process: *mut c_void) -> i32;
        fn CloseHandle(handle: *mut c_void) -> i32;
    }

    pub struct WinJob(*mut c_void);

    // SAFETY: Win32 job handles are process-global kernel handles safe to send across threads.
    unsafe impl Send for WinJob {}

    impl WinJob {
        pub fn attach(child: &Child) -> Option<Self> {
            // SAFETY: Valid Win32 Job Object API calls with zeroed/sized structs.
            unsafe {
                let job = CreateJobObjectW(std::ptr::null(), std::ptr::null());
                if job.is_null() {
                    return None;
                }
                let mut info: ExtendedLimitInfo = std::mem::zeroed();
                info.basic.limit_flags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                let ok = SetInformationJobObject(
                    job,
                    JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS,
                    (&raw const info).cast(),
                    size_of::<ExtendedLimitInfo>() as u32,
                );
                if ok == 0 || AssignProcessToJobObject(job, child.as_raw_handle()) == 0 {
                    CloseHandle(job);
                    return None;
                }
                Some(Self(job))
            }
        }
    }

    impl Drop for WinJob {
        fn drop(&mut self) {
            if !self.0.is_null() {
                // SAFETY: Owned valid handle from CreateJobObjectW.
                unsafe {
                    CloseHandle(self.0);
                }
            }
        }
    }
}

#[cfg(not(target_os = "android"))]
mod desktop {
    use std::io::{self, BufRead, BufReader, Write};
    use std::net::SocketAddr;
    use std::process::{Child, ChildStdin, Command, Stdio};
    use std::sync::mpsc;
    use std::thread;
    use std::time::{Duration, Instant};

    use xplay_core::abi::Reason;
    use xplay_net::{Ended, Stop};

    use super::{LocalGameSpec, discover_mods_dir, discover_server_bin};
    use crate::log::Log;

    const STARTUP_TIMEOUT: Duration = Duration::from_secs(15);
    pub const EXIT_WAIT: Duration = Duration::from_secs(5);

    pub struct LocalChild {
        child: Child,
        stdin: Option<ChildStdin>,
        #[cfg(windows)]
        _job: Option<super::win_job::WinJob>,
    }

    impl LocalChild {
        pub fn wait_and_reap(&mut self, timeout: Duration) {
            // Drop stdin first so the child gets EOF if it has not already begun exiting.
            self.stdin = None;
            let deadline = Instant::now() + timeout;
            loop {
                match self.child.try_wait() {
                    Ok(Some(_)) => return,
                    Ok(None) if Instant::now() < deadline => thread::sleep(Duration::from_millis(20)),
                    _ => break,
                }
            }
            let _ = self.child.kill();
            let _ = self.child.wait();
        }
    }

    impl Drop for LocalChild {
        fn drop(&mut self) {
            self.wait_and_reap(EXIT_WAIT);
        }
    }

    fn hex_encode(bytes: &[u8]) -> String {
        const HEX: &[u8; 16] = b"0123456789abcdef";
        let mut out = String::with_capacity(bytes.len() * 2);
        for &b in bytes {
            if let Some(&hi) = HEX.get(usize::from(b >> 4)) {
                out.push(char::from(hi));
            }
            if let Some(&lo) = HEX.get(usize::from(b & 0x0f)) {
                out.push(char::from(lo));
            }
        }
        out
    }

    fn json_escape(input: &str) -> String {
        let mut out = String::with_capacity(input.len());
        for ch in input.chars() {
            match ch {
                '"' => out.push_str("\\\""),
                '\\' => out.push_str("\\\\"),
                '\n' => out.push_str("\\n"),
                '\r' => out.push_str("\\r"),
                '\t' => out.push_str("\\t"),
                c if c.is_control() => out.push_str(&format!("\\u{:04x}", u32::from(c))),
                c => out.push(c),
            }
        }
        out
    }

    pub(crate) fn extract_json_string(line: &str, key: &str) -> Option<String> {
        let needle = format!("\"{key}\"");
        let mut rest = line;
        loop {
            let pos = rest.find(&needle)?;
            rest = rest.get(pos + needle.len()..)?;
            let trimmed = rest.trim_start();
            let Some(after_colon) = trimmed.strip_prefix(':') else { continue };
            let after_colon = after_colon.trim_start();
            let after_quote = after_colon.strip_prefix('"')?;
            let mut out = String::new();
            let mut chars = after_quote.chars();
            while let Some(ch) = chars.next() {
                match ch {
                    '"' => return Some(out),
                    '\\' => match chars.next()? {
                        '"' => out.push('"'),
                        '\\' => out.push('\\'),
                        '/' => out.push('/'),
                        'n' => out.push('\n'),
                        'r' => out.push('\r'),
                        't' => out.push('\t'),
                        other => out.push(other),
                    },
                    c => out.push(c),
                }
            }
            return None;
        }
    }

    pub(crate) fn format_stdin_line(token: &[u8; 32], spec: &LocalGameSpec) -> String {
        format!(
            "{{\"token\":\"{}\",\"character\":\"{}\",\"class\":{},\"difficulty\":{},\"expansion\":{},\"hardcore\":{},\"ladder\":{}}}\n",
            hex_encode(token),
            json_escape(&spec.character),
            spec.char_class,
            spec.difficulty,
            spec.expansion,
            spec.hardcore,
            spec.ladder,
        )
    }

    pub fn spawn_server(
        spec: &LocalGameSpec,
        stop: &Stop,
        until: Instant,
        log: &Log,
    ) -> Result<(SocketAddr, [u8; 32], LocalChild), Ended> {
        let bin = discover_server_bin()
            .ok_or_else(|| Ended::new(Reason::Unavailable, "d2-server-classic binary not found"))?;
        let mut token = [0u8; 32];
        getrandom::getrandom(&mut token)
            .map_err(|_| Ended::new(Reason::Internal, "failed to generate local SP token"))?;

        let mut cmd = Command::new(&bin);
        cmd.arg("classic-sp")
            .arg("--data-dir")
            .arg(&spec.data_dir);
        if let Some(mod_mpq_dir) = &spec.mod_mpq_dir {
            cmd.arg("--mod-mpq-dir").arg(mod_mpq_dir);
        }
        if let Some(mods_dir) = discover_mods_dir(spec.mods_dir.as_deref(), spec.mod_mpq_dir.as_deref()) {
            cmd.arg("--mods-dir").arg(mods_dir);
        }
        cmd.arg("--save-dir")
            .arg(&spec.save_dir)
            .arg("--difficulty")
            .arg(spec.difficulty.to_string());
        if spec.expansion {
            cmd.arg("--expansion");
        }
        if spec.hardcore {
            cmd.arg("--hardcore");
        }
        if spec.ladder {
            cmd.arg("--ladder");
        }
        if let Some(seed) = spec.seed {
            cmd.arg("--seed").arg(seed.to_string());
        }
        cmd.stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::inherit());

        #[cfg(target_os = "linux")]
        {
            use std::os::unix::process::CommandExt;
            // SAFETY: prctl(PR_SET_PDEATHSIG, SIGTERM) is async-signal-safe between fork and exec.
            unsafe {
                cmd.pre_exec(|| {
                    if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM) != 0 {
                        return Err(io::Error::last_os_error());
                    }
                    Ok(())
                });
            }
        }

        let mut child = cmd
            .spawn()
            .map_err(|e| {
                log.line(&format!("failed to spawn {}: {e}", bin.display()));
                Ended::new(Reason::Unavailable, "failed to launch local single-player server")
            })?;

        #[cfg(windows)]
        let job = super::win_job::WinJob::attach(&child);

        let mut stdin = child
            .stdin
            .take()
            .ok_or_else(|| Ended::new(Reason::Internal, "local server stdin pipe missing"))?;
        let stdout = child
            .stdout
            .take()
            .ok_or_else(|| Ended::new(Reason::Internal, "local server stdout pipe missing"))?;

        let line = format_stdin_line(&token, spec);
        if let Err(e) = stdin.write_all(line.as_bytes()).and_then(|()| stdin.flush()) {
            log.line(&format!("failed to write local SP config: {e}"));
            let _ = child.kill();
            let _ = child.wait();
            return Err(Ended::new(Reason::Unavailable, "failed to configure local single-player server"));
        }

        let mut guard = LocalChild {
            child,
            stdin: Some(stdin),
            #[cfg(windows)]
            _job: job,
        };

        let (tx, rx) = mpsc::channel();
        let _ = thread::Builder::new().name("xplay-sp-ready".into()).spawn(move || {
            let mut reader = BufReader::new(stdout);
            let mut buf = String::new();
            let res = reader.read_line(&mut buf).map(|n| if n == 0 { None } else { Some(buf) });
            let _ = tx.send(res);
        });

        let deadline = until.min(Instant::now() + STARTUP_TIMEOUT);
        let ready_line = loop {
            stop.check()?;
            let left = deadline.saturating_duration_since(Instant::now());
            if left.is_zero() {
                guard.wait_and_reap(Duration::from_millis(200));
                return Err(Ended::new(Reason::NoAnswer, "local single-player server timed out starting"));
            }
            match rx.recv_timeout(left.min(Duration::from_millis(50))) {
                Ok(Ok(Some(text))) => break text,
                Ok(Ok(None)) => {
                    guard.wait_and_reap(Duration::from_millis(200));
                    return Err(Ended::new(Reason::Unavailable, "local single-player server exited before listening"));
                }
                Ok(Err(e)) => {
                    log.line(&format!("local SP stdout read error: {e}"));
                    guard.wait_and_reap(Duration::from_millis(200));
                    return Err(Ended::new(Reason::Unavailable, "local single-player server failed to report status"));
                }
                Err(mpsc::RecvTimeoutError::Timeout) => {}
                Err(mpsc::RecvTimeoutError::Disconnected) => {
                    guard.wait_and_reap(Duration::from_millis(200));
                    return Err(Ended::new(Reason::Unavailable, "local single-player server exited unexpectedly"));
                }
            }
        };

        let event = extract_json_string(&ready_line, "event");
        match event.as_deref() {
            Some("listening") => {
                let addr_str = extract_json_string(&ready_line, "addr")
                    .ok_or_else(|| Ended::new(Reason::Protocol, "local server listening event missing addr"))?;
                let addr: SocketAddr = addr_str
                    .parse()
                    .map_err(|_| Ended::new(Reason::Protocol, "local server listening addr is invalid"))?;
                if !addr.ip().is_loopback() {
                    guard.wait_and_reap(Duration::from_millis(200));
                    return Err(Ended::new(Reason::NotAllowed, "local server bound a non-loopback address"));
                }
                Ok((addr, token, guard))
            }
            Some("error") => {
                let msg = extract_json_string(&ready_line, "message").unwrap_or_else(|| "unknown error".into());
                log.line(&format!("local SP server error: {msg}"));
                guard.wait_and_reap(Duration::from_millis(200));
                Err(Ended::new(Reason::Unavailable, "local single-player server reported startup error"))
            }
            _ => {
                log.line(&format!("local SP unexpected stdout: {}", ready_line.trim()));
                guard.wait_and_reap(Duration::from_millis(200));
                Err(Ended::new(Reason::Protocol, "local single-player server returned unexpected output"))
            }
        }
    }
}

#[cfg(target_os = "android")]
mod desktop {
    use std::net::SocketAddr;
    use std::time::{Duration, Instant};

    use xplay_core::abi::Reason;
    use xplay_net::{Ended, Stop};

    use super::LocalGameSpec;
    use crate::log::Log;

    pub const EXIT_WAIT: Duration = Duration::from_secs(1);

    pub struct LocalChild;

    impl LocalChild {
        pub fn wait_and_reap(&mut self, _timeout: Duration) {}
    }

    pub fn spawn_server(
        _spec: &LocalGameSpec,
        _stop: &Stop,
        _until: Instant,
        _log: &Log,
    ) -> Result<(SocketAddr, [u8; 32], LocalChild), Ended> {
        Err(Ended::new(Reason::Unavailable, "local single-player server is not supported on Android"))
    }
}

use desktop::{EXIT_WAIT, LocalChild, spawn_server};

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

fn reap(slot: &Mutex<Option<LocalChild>>) {
    if let Some(mut child) = lock(slot).take() {
        child.wait_and_reap(EXIT_WAIT);
    }
}

struct LocalGameIn {
    reader: GameReader,
    log: Arc<Log>,
}

impl FromServer for LocalGameIn {
    fn next(&mut self, stop: &Stop, until: Instant) -> Result<Option<ServerMessage<'_>>, Ended> {
        self.reader.next(stop, until)
    }
}

impl Drop for LocalGameIn {
    fn drop(&mut self) {
        let count = self.reader.left_out();
        if count > 0 {
            self.log.line(&format!("left out {count} messages of mods that 1.14d doesn't have"));
        }
    }
}

struct LocalGameOut {
    writer: GameWriter,
    child: Arc<Mutex<Option<LocalChild>>>,
}

impl ToServer for LocalGameOut {
    fn send(&mut self, message: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.writer.send(message, stop, until)
    }

    fn send_mod(&mut self, channel: ModChannel, payload: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.writer.send_mod(channel, payload, stop, until)
    }

    fn send_stash_request(&mut self, frame: &[u8; 29], stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.writer.send_stash_request(frame, stop, until)
    }

    fn finish(&mut self, stop: &Stop, until: Instant) -> Result<(), Ended> {
        let result = self.writer.finish(stop, until);
        reap(&self.child);
        result
    }
}

impl Drop for LocalGameOut {
    fn drop(&mut self) {
        reap(&self.child);
    }
}

pub struct LocalSpRealm {
    spec: Mutex<Option<LocalGameSpec>>,
    child: Arc<Mutex<Option<LocalChild>>>,
    translate: Translate,
    log: Arc<Log>,
}

impl LocalSpRealm {
    pub fn new(spec: LocalGameSpec, translate: Translate, log: Arc<Log>) -> Self {
        Self { spec: Mutex::new(Some(spec)), child: Arc::default(), translate, log }
    }
}

impl client::Realm for LocalSpRealm {
    fn is_local_sp(&self) -> bool {
        true
    }

    fn sign_in(&self, _how: SignIn) -> Dial<(Account, Line)> {
        Box::new(|_, _| Err(Ended::new(Reason::NotAllowed, "sign-in is not available in local single-player")))
    }

    fn characters(&self) -> Dial<Line> {
        Box::new(|_, _| Err(Ended::new(Reason::NotAllowed, "realm channel is not available in local single-player")))
    }

    fn game(&self, tables: Arc<RowTables>) -> Dial<(Features, Line)> {
        let spec = lock(&self.spec).take();
        let child_slot = Arc::clone(&self.child);
        let (translate, log) = (self.translate, Arc::clone(&self.log));
        Box::new(move |stop, until| {
            let Some(spec) = spec else {
                return Err(Ended::new(Reason::NoEndpoint, "no local single-player game configured"));
            };
            let translator = translate(&tables, &log)?;
            let (addr, token, child) = spawn_server(&spec, stop, until, &log)?;
            *lock(&child_slot) = Some(child);

            let mut name = [0u8; 16];
            for (dst, src) in name.iter_mut().zip(spec.character.bytes().take(15)) {
                *dst = src;
            }
            let login = Login { token: 1, game_id: 1, class: spec.char_class, name };
            let game = match Game::open_local_tcp(addr, token, login, stop, until) {
                Ok(game) => game,
                Err(ended) => {
                    reap(&child_slot);
                    return Err(ended);
                }
            };
            let shared_stash = game.has_shared_stash();
            let Game { reader, writer, login, has_pages, mods } = game;
            let features = Features { pages: Arc::new(AtomicBool::new(has_pages)), mods, ..Features::default() };
            let from = Box::new(LocalGameIn { reader, log: Arc::clone(&log) });
            let to = Box::new(LocalGameOut { writer, child: child_slot });
            let line = play::line(from, to, translator(login), features.clone(), shared_stash, log);
            Ok((features, line))
        })
    }

    fn network_changed(&self) {}

    fn forget(&self) {
        lock(&self.spec).take();
        reap(&self.child);
    }
}

#[cfg(all(test, not(target_os = "android")))]
mod tests {
    use super::desktop::{extract_json_string, format_stdin_line};
    use super::*;

    #[test]
    fn formats_stdin_json_and_extracts_stdout_fields() {
        let spec = LocalGameSpec {
            data_dir: PathBuf::from("/tmp/d2"),
            mod_mpq_dir: None,
            mods_dir: None,
            save_dir: PathBuf::from("/tmp/save"),
            character: "Malakor".into(),
            char_class: 7,
            difficulty: 0,
            expansion: true,
            hardcore: false,
            ladder: false,
            seed: None,
        };
        let line = format_stdin_line(&[0x0f; 32], &spec);
        assert!(line.ends_with('\n'));
        assert_eq!(extract_json_string(&line, "character").as_deref(), Some("Malakor"));
        assert_eq!(extract_json_string(&line, "token").as_deref(), Some(&"0f".repeat(32)[..]));
        assert!(line.contains("\"class\":7"));
        assert!(line.contains("\"expansion\":true"));

        let listening = r#"{"event":"listening","addr":"127.0.0.1:41234"}"#;
        assert_eq!(extract_json_string(listening, "event").as_deref(), Some("listening"));
        assert_eq!(extract_json_string(listening, "addr").as_deref(), Some("127.0.0.1:41234"));

        let err = r#"{"event":"error","message":"missing \"mpq\""}"#;
        assert_eq!(extract_json_string(err, "event").as_deref(), Some("error"));
        assert_eq!(extract_json_string(err, "message").as_deref(), Some("missing \"mpq\""));
    }

    #[cfg(unix)]
    #[test]
    fn rejects_virtual_win32_drive_paths_on_unix() {
        assert!(!is_valid_host_dir(r"C:\d2work\Save\"));
        assert!(!is_valid_host_dir("c:/d2work/Save/"));
        assert!(is_valid_host_dir("/d2work/Save/"));
    }

    struct TempDirGuard(PathBuf);

    impl TempDirGuard {
        fn new(label: &str) -> std::io::Result<Self> {
            let path = std::env::temp_dir().join(format!(
                "d2_local_sp_{label}_{}",
                std::process::id()
            ));
            let _ = std::fs::remove_dir_all(&path);
            std::fs::create_dir_all(&path)?;
            Ok(Self(path))
        }
    }

    impl Drop for TempDirGuard {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn discover_mods_dir_prefers_sp_mods_in_mod_mpq_dir() -> std::io::Result<()> {
        let root = TempDirGuard::new("sp_mods_mod_dir")?;
        let mod_dir = root.0.join("mod_mpq");
        let exe_dir = root.0.join("exe");
        let mod_sp = mod_dir.join("sp-mods");
        let mod_legacy = mod_dir.join("mods");
        let exe_sp = exe_dir.join("sp-mods");
        let exe_legacy = exe_dir.join("mods");
        for d in [&mod_sp, &mod_legacy, &exe_sp, &exe_legacy] {
            std::fs::create_dir_all(d)?;
        }
        assert_eq!(
            discover_mods_dir_in(None, None, Some(&mod_dir), Some(&exe_dir)),
            Some(mod_sp)
        );
        Ok(())
    }

    #[test]
    fn discover_mods_dir_prefers_exe_sp_mods_over_any_mods() -> std::io::Result<()> {
        let root = TempDirGuard::new("sp_mods_exe_dir")?;
        let mod_dir = root.0.join("mod_mpq");
        let exe_dir = root.0.join("exe");
        let mod_legacy = mod_dir.join("mods");
        let exe_sp = exe_dir.join("sp-mods");
        let exe_legacy = exe_dir.join("mods");
        for d in [&mod_legacy, &exe_sp, &exe_legacy] {
            std::fs::create_dir_all(d)?;
        }
        assert_eq!(
            discover_mods_dir_in(None, None, Some(&mod_dir), Some(&exe_dir)),
            Some(exe_sp)
        );
        Ok(())
    }

    #[test]
    fn discover_mods_dir_falls_back_to_mods_when_sp_mods_absent() -> std::io::Result<()> {
        let root = TempDirGuard::new("mods_fallback")?;
        let mod_dir = root.0.join("mod_mpq");
        let exe_dir = root.0.join("exe");
        let mod_legacy = mod_dir.join("mods");
        let exe_legacy = exe_dir.join("mods");
        std::fs::create_dir_all(&mod_legacy)?;
        std::fs::create_dir_all(&exe_legacy)?;
        assert_eq!(
            discover_mods_dir_in(None, None, Some(&mod_dir), Some(&exe_dir)),
            Some(mod_legacy.clone())
        );
        std::fs::remove_dir_all(&mod_legacy)?;
        assert_eq!(
            discover_mods_dir_in(None, None, Some(&mod_dir), Some(&exe_dir)),
            Some(exe_legacy)
        );
        Ok(())
    }
}
