// SPDX-License-Identifier: MIT
//! (0.2.0-dev.32.17) Windows: a server start that loads the dinput8.dll next to enshrouded_server.exe, whoever started
//! the launcher.
//!
//! Windows' image-load rule "prefer system images" (PreferSystem32Images) makes the loader take a DLL from System32
//! before the one in the exe's folder. A process that has the rule passes it on to every process it starts, and those
//! to theirs, and a process cannot turn it off for its child (a creation attribute "prefer system32: always off" is
//! ignored then; win1, lane win-deploy). A launcher that inherited it (from an installer, which had it from the program
//! that started that) passes it to every server it starts: the server loads System32's dinput8.dll instead of Kiln's
//! proxy, runs without Kiln and writes no kiln\logs\proxy.log. This mechanism was reproduced with a stand-in server;
//! it is consistent with a player's failure after updating the launcher, not a measured policy from that PC.
//!
//! [`spawn`] with a `parent` starts the server as a child of that process (PROC_THREAD_ATTRIBUTE_PARENT_PROCESS: the
//! rule, the token and the job come from it): run.rs passes the desktop's shell (Explorer, [`shell_process`]) when this
//! process has the rule and the shell has not, so the server starts as one started from Explorer would. Every other
//! start stays std's `Command`.

use std::ffi::{OsStr, OsString};
use std::io;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::os::windows::process::ExitStatusExt;
use std::path::Path;
use std::process::ExitStatus;
use windows_sys::Win32::Foundation::{
    CloseHandle, DuplicateHandle, GetLastError, DUPLICATE_CLOSE_SOURCE, DUPLICATE_SAME_ACCESS, HANDLE, INVALID_HANDLE_VALUE,
    WAIT_OBJECT_0, WAIT_TIMEOUT,
};
use windows_sys::Win32::Security::SECURITY_ATTRIBUTES;
use windows_sys::Win32::Storage::FileSystem::{
    CreateFileW, FILE_GENERIC_READ, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING,
};
use windows_sys::Win32::System::Threading::{
    CreateProcessW, DeleteProcThreadAttributeList, GetCurrentProcess, GetExitCodeProcess, GetProcessMitigationPolicy,
    InitializeProcThreadAttributeList, OpenProcess, ProcessImageLoadPolicy, UpdateProcThreadAttribute, WaitForSingleObject,
    CREATE_UNICODE_ENVIRONMENT, EXTENDED_STARTUPINFO_PRESENT, PROCESS_CREATE_PROCESS, PROCESS_DUP_HANDLE, PROCESS_INFORMATION,
    PROCESS_QUERY_INFORMATION, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, STARTF_USESTDHANDLES,
    STARTUPINFOEXW,
};
use windows_sys::Win32::UI::WindowsAndMessaging::{GetShellWindow, GetWindowThreadProcessId};

/// PROCESS_MITIGATION_IMAGE_LOAD_POLICY: PreferSystem32Images (bit 2).
const PREFER_SYSTEM32_IMAGES: u32 = 0x4;

/// Whether the process `handle` has "prefer system images" (None: Windows did not say).
pub fn process_prefers_system32(handle: HANDLE) -> Option<bool> {
    let mut flags: u32 = 0;
    // SAFETY: a 4-byte PROCESS_MITIGATION_IMAGE_LOAD_POLICY into a u32 of this frame.
    let ok = unsafe { GetProcessMitigationPolicy(handle, ProcessImageLoadPolicy, (&mut flags as *mut u32).cast(), 4) };
    (ok != 0).then_some(flags & PREFER_SYSTEM32_IMAGES != 0)
}

/// Whether this process has "prefer system images": what a process it starts inherits.
pub fn prefers_system32() -> Option<bool> {
    // SAFETY: the pseudo handle of this process.
    process_prefers_system32(unsafe { GetCurrentProcess() })
}

/// Whether the process `pid` has "prefer system images" (None: it cannot be opened or Windows did not say).
pub fn pid_prefers_system32(pid: u32) -> Option<bool> {
    // SAFETY: OpenProcess returns a new handle or null.
    let h = unsafe { OpenProcess(PROCESS_QUERY_INFORMATION, 0, pid) };
    if h.is_null() {
        return None;
    }
    // SAFETY: a handle OpenProcess just returned, owned (closed) here.
    let h = unsafe { OwnedHandle::from_raw_handle(h as _) };
    process_prefers_system32(h.as_raw_handle() as HANDLE)
}

/// The process `pid`, opened to be a parent of a new process ([`spawn`]) and asked about its image-load rule.
pub fn open_parent(pid: u32) -> io::Result<OwnedHandle> {
    // SAFETY: OpenProcess returns a new handle or null.
    let h = unsafe { OpenProcess(PROCESS_CREATE_PROCESS | PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION, 0, pid) };
    if h.is_null() {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: a handle OpenProcess just returned.
    Ok(unsafe { OwnedHandle::from_raw_handle(h as _) })
}

/// The desktop's shell (Explorer, the owner of the shell window) when it can be a parent and has no "prefer system
/// images" rule: None without a desktop (a service, an SSH session), when it cannot be opened, or when it has the rule.
pub fn shell_process() -> Option<OwnedHandle> {
    // SAFETY: plain queries; the pid is checked below.
    let pid = unsafe {
        let w = GetShellWindow();
        if w.is_null() {
            return None;
        }
        let mut pid = 0u32;
        GetWindowThreadProcessId(w, &mut pid);
        pid
    };
    if pid == 0 {
        return None;
    }
    let h = open_parent(pid).ok()?;
    (process_prefers_system32(h.as_raw_handle() as HANDLE) == Some(false)).then_some(h)
}

/// Whether a proposed parent has this process's user, session and integrity level. Reparenting inherits its token,
/// not just its DLL search policy: an elevated launcher must not silently start an unelevated server (or pass its
/// writable capture handle to another user's/session's shell). Unknown identity is an error, before any handle copy.
fn same_identity(parent: HANDLE) -> io::Result<bool> {
    use windows_sys::Win32::Security::{
        EqualSid, GetTokenInformation, TokenIntegrityLevel, TokenSessionId, TokenUser, TOKEN_INFORMATION_CLASS,
        TOKEN_MANDATORY_LABEL, TOKEN_QUERY, TOKEN_USER,
    };
    use windows_sys::Win32::System::Threading::OpenProcessToken;
    fn token(process: HANDLE) -> io::Result<OwnedHandle> {
        let mut h = std::ptr::null_mut();
        // SAFETY: process is a live borrowed process handle; the returned token is owned here.
        if unsafe { OpenProcessToken(process, TOKEN_QUERY, &mut h) } == 0 { return Err(io::Error::last_os_error()); }
        Ok(unsafe { OwnedHandle::from_raw_handle(h as _) })
    }
    fn info(token: &OwnedHandle, class: TOKEN_INFORMATION_CLASS) -> io::Result<Vec<usize>> {
        let h = token.as_raw_handle() as HANDLE;
        let mut size = 0u32;
        // SAFETY: the first call asks only for the required buffer length.
        unsafe { GetTokenInformation(h, class, std::ptr::null_mut(), 0, &mut size) };
        if size == 0 { return Err(io::Error::last_os_error()); }
        let mut buf = vec![0usize; (size as usize).div_ceil(std::mem::size_of::<usize>())];
        // SAFETY: an aligned writable buffer of at least size bytes; token keeps its returned SIDs alive in buf.
        if unsafe { GetTokenInformation(h, class, buf.as_mut_ptr().cast(), size, &mut size) } == 0 { return Err(io::Error::last_os_error()); }
        Ok(buf)
    }
    let ours = token(unsafe { GetCurrentProcess() })?;
    let theirs = token(parent)?;
    let a_user = info(&ours, TokenUser)?;
    let b_user = info(&theirs, TokenUser)?;
    let a_il = info(&ours, TokenIntegrityLevel)?;
    let b_il = info(&theirs, TokenIntegrityLevel)?;
    let a_session = info(&ours, TokenSessionId)?;
    let b_session = info(&theirs, TokenSessionId)?;
    // SAFETY: GetTokenInformation filled these aligned buffers with the requested structures; embedded SID pointers
    // remain valid until the buffers are dropped, after these comparisons.
    Ok(unsafe {
        EqualSid((*(a_user.as_ptr().cast::<TOKEN_USER>())).User.Sid, (*(b_user.as_ptr().cast::<TOKEN_USER>())).User.Sid) != 0
            && EqualSid((*(a_il.as_ptr().cast::<TOKEN_MANDATORY_LABEL>())).Label.Sid, (*(b_il.as_ptr().cast::<TOKEN_MANDATORY_LABEL>())).Label.Sid) != 0
            && *a_session.as_ptr().cast::<u32>() == *b_session.as_ptr().cast::<u32>()
    })
}

/// A process [`spawn`] started: its pid and its handle (closed on drop; the process runs on).
pub struct Spawned {
    pid: u32,
    process: OwnedHandle,
}

impl Spawned {
    pub fn id(&self) -> u32 {
        self.pid
    }

    pub fn handle(&self) -> HANDLE {
        self.process.as_raw_handle() as HANDLE
    }

    /// Its exit status once it ended, without waiting.
    pub fn try_wait(&mut self) -> io::Result<Option<ExitStatus>> {
        // SAFETY: the process handle this value owns.
        unsafe {
            match WaitForSingleObject(self.handle(), 0) {
                WAIT_OBJECT_0 => {}
                WAIT_TIMEOUT => return Ok(None),
                _ => return Err(io::Error::last_os_error()),
            }
            let mut code = 0u32;
            if GetExitCodeProcess(self.handle(), &mut code) == 0 {
                return Err(io::Error::last_os_error());
            }
            Ok(Some(ExitStatus::from_raw(code)))
        }
    }
}

fn wide(s: &OsStr) -> Vec<u16> {
    s.encode_wide().chain(std::iter::once(0)).collect()
}

/// One argument quoted as CommandLineToArgvW and the C runtime read it back (std's rules).
pub fn quote_arg(arg: &OsStr, out: &mut Vec<u16>) {
    let a: Vec<u16> = arg.encode_wide().collect();
    let needs = a.is_empty() || a.iter().any(|&c| c == b' ' as u16 || c == b'\t' as u16 || c == b'"' as u16);
    if !needs {
        out.extend_from_slice(&a);
        return;
    }
    out.push(b'"' as u16);
    let mut backslashes = 0usize;
    for &c in &a {
        if c == b'\\' as u16 {
            backslashes += 1;
        } else {
            if c == b'"' as u16 {
                // the backslashes before a quote are doubled, and the quote escaped
                out.extend(std::iter::repeat_n(b'\\' as u16, backslashes + 1));
            }
            backslashes = 0;
        }
        out.push(c);
    }
    // backslashes before the closing quote are doubled
    out.extend(std::iter::repeat_n(b'\\' as u16, backslashes));
    out.push(b'"' as u16);
}

/// The command line: the program, then each argument (all quoted as needed), NUL-terminated.
pub fn command_line(program: &OsStr, args: &[String]) -> Vec<u16> {
    let mut line = Vec::new();
    quote_arg(program, &mut line);
    for a in args {
        line.push(b' ' as u16);
        quote_arg(OsStr::new(a), &mut line);
    }
    line.push(0);
    line
}

/// This process's environment with `changes` (Some: set, None: removed; names compared as Windows does, without
/// case), sorted by name as Windows keeps it, as a CREATE_UNICODE_ENVIRONMENT block.
pub fn environment_block<I>(vars: I, changes: &[(OsString, Option<OsString>)]) -> Vec<u16>
where
    I: IntoIterator<Item = (OsString, OsString)>,
{
    let upper = |s: &OsStr| s.to_string_lossy().to_uppercase();
    let mut all: Vec<(OsString, OsString)> = vars.into_iter().collect();
    for (name, value) in changes {
        all.retain(|(k, _)| upper(k) != upper(name));
        if let Some(v) = value {
            all.push((name.clone(), v.clone()));
        }
    }
    all.sort_by_key(|(k, _)| upper(k));
    let mut block = Vec::new();
    for (k, v) in &all {
        block.extend(k.encode_wide());
        block.push(b'=' as u16);
        block.extend(v.encode_wide());
        block.push(0);
    }
    if all.is_empty() {
        block.push(0);
    }
    block.push(0);
    block
}

/// An inheritable copy of `h` (closed on drop).
fn inheritable(h: HANDLE) -> io::Result<OwnedHandle> {
    let mut out: HANDLE = std::ptr::null_mut();
    // SAFETY: duplicates a handle of this process into this process; `out` is owned from here on.
    unsafe {
        let me = GetCurrentProcess();
        if DuplicateHandle(me, h, me, &mut out, 0, 1, DUPLICATE_SAME_ACCESS) == 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(OwnedHandle::from_raw_handle(out as _))
    }
}

/// An inheritable read handle of NUL (the server's stdin, as std's `Stdio::null`).
fn null_input() -> io::Result<OwnedHandle> {
    let name = wide(OsStr::new("NUL"));
    let sa = SECURITY_ATTRIBUTES { nLength: std::mem::size_of::<SECURITY_ATTRIBUTES>() as u32, lpSecurityDescriptor: std::ptr::null_mut(), bInheritHandle: 1 };
    // SAFETY: a NUL-terminated name and attributes of this frame.
    let h = unsafe { CreateFileW(name.as_ptr(), FILE_GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, std::ptr::null_mut()) };
    if h == INVALID_HANDLE_VALUE {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: a handle CreateFileW just opened.
    Ok(unsafe { OwnedHandle::from_raw_handle(h as _) })
}

/// The attribute list (a buffer that InitializeProcThreadAttributeList set up; deleted on drop).
struct AttributeList {
    buf: Vec<usize>,
}

impl AttributeList {
    fn new(count: u32) -> io::Result<AttributeList> {
        let mut size = 0usize;
        // SAFETY: the first call only asks for the size (it fails with ERROR_INSUFFICIENT_BUFFER).
        unsafe { InitializeProcThreadAttributeList(std::ptr::null_mut(), count, 0, &mut size) };
        if size == 0 {
            return Err(io::Error::last_os_error());
        }
        let mut buf = vec![0usize; size.div_ceil(std::mem::size_of::<usize>())];
        // SAFETY: a buffer of at least `size` bytes, pointer-aligned.
        if unsafe { InitializeProcThreadAttributeList(buf.as_mut_ptr().cast(), count, 0, &mut size) } == 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(AttributeList { buf })
    }

    fn ptr(&mut self) -> *mut core::ffi::c_void {
        self.buf.as_mut_ptr().cast()
    }

    /// SAFETY: `value` stays valid and unmoved until the process is created.
    unsafe fn set(&mut self, attribute: u32, value: *const core::ffi::c_void, size: usize) -> io::Result<()> {
        // SAFETY: an initialized list; the caller keeps `value` alive.
        if unsafe { UpdateProcThreadAttribute(self.ptr(), 0, attribute as usize, value, size, std::ptr::null_mut(), std::ptr::null()) } == 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(())
    }
}

impl Drop for AttributeList {
    fn drop(&mut self) {
        // SAFETY: an initialized list, deleted once.
        unsafe { DeleteProcThreadAttributeList(self.ptr()) };
    }
}

/// A handle of this process copied into `into` as an inheritable handle there (closed there by [`Remote`]'s drop).
struct Remote {
    process: HANDLE,
    handle: HANDLE,
}

impl Drop for Remote {
    fn drop(&mut self) {
        // SAFETY: closes the copy in the other process (DUPLICATE_CLOSE_SOURCE, no target).
        unsafe { DuplicateHandle(self.process, self.handle, std::ptr::null_mut(), std::ptr::null_mut(), 0, 0, DUPLICATE_CLOSE_SOURCE) };
    }
}

fn copy_into(into: HANDLE, h: HANDLE) -> io::Result<Remote> {
    let mut out: HANDLE = std::ptr::null_mut();
    // SAFETY: duplicates a handle of this process into `into`, inheritable there.
    if unsafe { DuplicateHandle(GetCurrentProcess(), h, into, &mut out, 0, 1, DUPLICATE_SAME_ACCESS) } == 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(Remote { process: into, handle: out })
}

/// Starts `exe` in `dir` with `args`, this process's environment with `env` (set or removed), stdin NUL, stdout and
/// stderr into `output`, and the creation `flags`. Only the two std handles are inherited
/// (PROC_THREAD_ATTRIBUTE_HANDLE_LIST): no other handle of the launcher reaches the server. With `parent`, the new
/// process is that process's child (PROC_THREAD_ATTRIBUTE_PARENT_PROCESS): its image-load rule, token and job come from
/// there, and the std handles are copied into it for the start (and closed there after).
pub fn spawn(exe: &Path, dir: &Path, args: &[String], env: &[(OsString, Option<OsString>)], output: &std::fs::File, flags: u32,
             parent: Option<&OwnedHandle>) -> io::Result<Spawned> {
    if let Some(parent) = parent {
        if !same_identity(parent.as_raw_handle() as HANDLE)? {
            return Err(io::Error::new(io::ErrorKind::PermissionDenied, "the desktop parent must have the same user, session and integrity as the launcher"));
        }
    }
    let stdin = null_input()?;
    let out = inheritable(output.as_raw_handle() as HANDLE)?;
    let parent_handle: HANDLE = parent.map(|p| p.as_raw_handle() as HANDLE).unwrap_or(std::ptr::null_mut());
    // the handles the child inherits are the parent's: copies there when another process is the parent
    let remote = match parent {
        Some(_) => Some((copy_into(parent_handle, stdin.as_raw_handle() as HANDLE)?, copy_into(parent_handle, out.as_raw_handle() as HANDLE)?)),
        None => None,
    };
    let handles: [HANDLE; 2] = match &remote {
        Some((i, o)) => [i.handle, o.handle],
        None => [stdin.as_raw_handle() as HANDLE, out.as_raw_handle() as HANDLE],
    };
    let mut list = AttributeList::new(if parent.is_some() { 2 } else { 1 })?;
    // SAFETY: `handles` and `parent_handle` live on this frame until CreateProcessW returned.
    unsafe {
        list.set(PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.as_ptr().cast(), std::mem::size_of_val(&handles))?;
        if parent.is_some() {
            list.set(PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, (&parent_handle as *const HANDLE).cast(), std::mem::size_of::<HANDLE>())?;
        }
    }
    // SAFETY: zeroed plain-data structs, filled below.
    let mut si: STARTUPINFOEXW = unsafe { std::mem::zeroed() };
    si.StartupInfo.cb = std::mem::size_of::<STARTUPINFOEXW>() as u32;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = handles[0];
    si.StartupInfo.hStdOutput = handles[1];
    si.StartupInfo.hStdError = handles[1];
    si.lpAttributeList = list.ptr();
    let app = wide(exe.as_os_str());
    let mut line = command_line(exe.as_os_str(), args);
    let mut block = environment_block(std::env::vars_os(), env);
    let cwd = wide(dir.as_os_str());
    // SAFETY: zeroed plain data the call fills.
    let mut pi: PROCESS_INFORMATION = unsafe { std::mem::zeroed() };
    // SAFETY: every pointer is a NUL-terminated buffer or struct of this frame; bInheritHandles with a handle list
    // passes only the listed (inheritable) handles.
    let ok = unsafe {
        CreateProcessW(app.as_ptr(), line.as_mut_ptr(), std::ptr::null(), std::ptr::null(), 1,
                       flags | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, block.as_mut_ptr().cast(),
                       cwd.as_ptr(), &si.StartupInfo, &mut pi)
    };
    if ok == 0 {
        // SAFETY: reads this thread's last error.
        let e = unsafe { GetLastError() };
        return Err(io::Error::from_raw_os_error(e as i32));
    }
    drop(remote);
    // SAFETY: the handles CreateProcessW returned: the thread's is not needed, the process's is owned from here on.
    unsafe {
        CloseHandle(pi.hThread);
        Ok(Spawned { pid: pi.dwProcessId, process: OwnedHandle::from_raw_handle(pi.hProcess as _) })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_wait_failure_is_an_error_not_a_running_process() {
        // This handle may query the current process but cannot wait on it (no SYNCHRONIZE access).
        let h = unsafe { OpenProcess(PROCESS_QUERY_INFORMATION, 0, std::process::id()) };
        assert!(!h.is_null());
        let mut child = Spawned { pid: std::process::id(), process: unsafe { OwnedHandle::from_raw_handle(h as _) } };
        assert!(child.try_wait().is_err(), "WAIT_FAILED must not mean still running");
    }

    #[test]
    fn a_lower_integrity_parent_is_rejected_before_copying_handles() {
        let dir = std::env::temp_dir().join(format!("kiln-parent-{}", crate::util::uuid_v4().unwrap()));
        std::fs::create_dir(&dir).unwrap();
        let ready = dir.join("ready");
        let mut holder = std::process::Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "server::run::spawn_windows::tests::low_integrity_helper", "--ignored", "--nocapture"])
            .env("KILN_LOW_READY", &ready).stdin(std::process::Stdio::piped()).stdout(std::process::Stdio::null()).spawn().unwrap();
        let until = std::time::Instant::now();
        while std::fs::metadata(&ready).map(|m| m.len()).unwrap_or(0) == 0 && until.elapsed().as_secs() < 10 {
            std::thread::sleep(std::time::Duration::from_millis(10));
        }
        let parent = open_parent(holder.id()).unwrap();
        let output = std::fs::File::create(dir.join("output")).unwrap();
        let args = vec!["--exact".into(), "server::run::spawn_windows::tests::low_integrity_helper".into(), "--ignored".into()];
        let result = spawn(&std::env::current_exe().unwrap(), &dir, &args, &[], &output, crate::server::run::WINDOWS_START_FLAGS, Some(&parent));
        if let Ok(child) = &result {
            // The unfixed code may have started one: end only that exact scratch helper, before asserting.
            unsafe { windows_sys::Win32::System::Threading::TerminateProcess(child.handle(), 1); WaitForSingleObject(child.handle(), 5000); }
        }
        // Close stdin: the helper exits normally. Always reap our process before the assertions.
        drop(holder.stdin.take());
        holder.wait().unwrap();
        let ready_bytes = std::fs::read(&ready).unwrap();
        drop(output);
        let _ = std::fs::remove_dir_all(&dir);
        assert_eq!(ready_bytes, b"low");
        assert!(matches!(&result, Err(e) if e.kind() == io::ErrorKind::PermissionDenied && e.to_string().contains("same user, session and integrity")),
                "never silently drop an elevated server to Explorer's integrity: {:?}", result.as_ref().map(|c| c.id()));
    }

    #[test]
    #[ignore]
    fn low_integrity_helper() {
        use std::io::{Read, Write};
        use windows_sys::Win32::Security::{SetTokenInformation, TokenIntegrityLevel, TOKEN_ADJUST_DEFAULT, TOKEN_MANDATORY_LABEL};
        let Some(ready) = std::env::var_os("KILN_LOW_READY") else { return };
        let mut ready = std::fs::File::create(ready).unwrap();
        unsafe {
            let mut token = std::ptr::null_mut();
            assert_ne!(windows_sys::Win32::System::Threading::OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_DEFAULT, &mut token), 0);
            let token = OwnedHandle::from_raw_handle(token as _);
            // SID S-1-16-4096: mandatory low integrity; changes only this isolated helper's token.
            let mut sid = [0x0000_0101u32, 0x1000_0000, 0x1000];
            let label = TOKEN_MANDATORY_LABEL { Label: windows_sys::Win32::Security::SID_AND_ATTRIBUTES { Sid: sid.as_mut_ptr().cast(), Attributes: 0x20 /* SE_GROUP_INTEGRITY */ } };
            assert_ne!(SetTokenInformation(token.as_raw_handle() as HANDLE, TokenIntegrityLevel, (&label as *const TOKEN_MANDATORY_LABEL).cast(), std::mem::size_of_val(&label) as u32), 0);
        }
        ready.write_all(b"low").unwrap();
        drop(ready);
        let _ = std::io::stdin().read(&mut [0u8]);
    }

    #[test]
    fn reparenting_keeps_argv_environment_cwd_capture_and_closes_remote_handles() {
        let dir = std::env::temp_dir().join(format!("kiln spawn ü {}", crate::util::uuid_v4().unwrap()));
        std::fs::create_dir(&dir).unwrap();
        let mut holder = std::process::Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "server::run::spawn_windows::tests::spawn_contract_holder", "--ignored", "--nocapture"])
            .env("KILN_CONTRACT_HOLDER", "1").stdin(std::process::Stdio::piped()).stdout(std::process::Stdio::piped()).spawn().unwrap();
        // Wait until the holder finished starting and is idle: PING opens many startup handles asynchronously,
        // which is not a useful baseline for a leak check.
        use std::io::BufRead;
        let mut lines = std::io::BufReader::new(holder.stdout.take().unwrap());
        loop {
            let mut line = String::new();
            assert!(lines.read_line(&mut line).unwrap() != 0, "holder exited before ready");
            if line.contains("holder ready") { break; }
        }
        let parent = open_parent(holder.id()).unwrap();
        let count = || {
            let mut n = 0;
            assert_ne!(unsafe { windows_sys::Win32::System::Threading::GetProcessHandleCount(parent.as_raw_handle() as HANDLE, &mut n) }, 0);
            n
        };
        let before = count();
        let capture = dir.join("capture");
        let output = std::fs::File::create(&capture).unwrap();
        let env = vec![("KILN_CONTRACT".into(), Some("1".into())), ("KILN_RUN_ID".into(), Some("review".into())),
            ("KILN_DISABLE".into(), None), ("KILN_EXPECTED_CWD".into(), Some(dir.as_os_str().to_owned()))];
        let args: Vec<String> = ["--exact", "server::run::spawn_windows::tests::spawn_contract_helper", "--ignored", "--nocapture",
            "--skip", "two words", "--skip", r#"say "hi""#, "--skip", r"a b\\"].into_iter().map(str::to_string).collect();
        let mut child = spawn(&std::env::current_exe().unwrap(), &dir, &args, &env, &output,
            crate::server::run::WINDOWS_START_FLAGS, Some(&parent)).unwrap();
        let after_success = count();
        let failed = spawn(&dir.join("missing.exe"), &dir, &[], &env, &output, crate::server::run::WINDOWS_START_FLAGS, Some(&parent)).is_err();
        let after_failure = count();
        // It is still controllable through its process handle and pid, although no longer our child.
        holder.kill().unwrap(); holder.wait().unwrap();
        assert!(crate::proc::alive(child.id()));
        let began = std::time::Instant::now();
        let status = loop {
            if let Some(st) = child.try_wait().unwrap() { break st; }
            assert!(began.elapsed().as_secs() < 10);
            std::thread::sleep(std::time::Duration::from_millis(10));
        };
        drop(output);
        let text = std::fs::read_to_string(&capture).unwrap();
        std::fs::remove_dir_all(dir).unwrap();
        assert!(status.success(), "{text}");
        assert!(text.contains("contract stdout") && text.contains("contract stderr"), "{text}");
        assert!(failed);
        assert_eq!((before, before), (after_success, after_failure), "remote handle copies must close on success and failure");
    }

    #[test]
    #[ignore]
    fn spawn_contract_holder() {
        if std::env::var_os("KILN_CONTRACT_HOLDER").is_none() { return; }
        use std::io::{Read, Write};
        let mut input = std::io::stdin().lock();
        println!("holder ready");
        std::io::stdout().flush().unwrap();
        let _ = input.read(&mut [0u8]);
    }

    #[test]
    #[ignore]
    fn spawn_contract_helper() {
        if std::env::var_os("KILN_CONTRACT").is_none() { return; }
        assert_eq!(std::env::var("KILN_RUN_ID").unwrap(), "review");
        assert!(std::env::var_os("KILN_DISABLE").is_none());
        assert_eq!(std::env::current_dir().unwrap(), std::path::PathBuf::from(std::env::var_os("KILN_EXPECTED_CWD").unwrap()));
        let args: Vec<_> = std::env::args().collect();
        for arg in ["two words", r#"say "hi""#, r"a b\\"] { assert!(args.iter().any(|a| a == arg), "{args:?}"); }
        println!("contract stdout");
        eprintln!("contract stderr");
        std::thread::sleep(std::time::Duration::from_millis(500));
    }

    fn line(program: &str, args: &[&str]) -> String {
        let args: Vec<String> = args.iter().map(|s| s.to_string()).collect();
        let w = command_line(OsStr::new(program), &args);
        String::from_utf16(&w[..w.len() - 1]).unwrap()
    }

    #[test]
    fn command_line_quotes_as_argv_reads_it() {
        assert_eq!(line(r"C:\Program Files (x86)\Steam\steamapps\common\EnshroudedServer\enshrouded_server.exe", &[]),
                   r#""C:\Program Files (x86)\Steam\steamapps\common\EnshroudedServer\enshrouded_server.exe""#);
        assert_eq!(line(r"C:\s\a.exe", &["plain", "two words", "", r#"say "hi""#, r"ends\", r"ends space\ "]),
                   r#"C:\s\a.exe plain "two words" "" "say \"hi\"" ends\ "ends space\ ""#);
        assert_eq!(line(r"C:\s\a.exe", &[r#"back\"quote"#, r"a b\\"]), r#"C:\s\a.exe "back\\\"quote" "a b\\\\""#);
        assert_eq!(line(r"C:\Windows\explorer.exe", &["steam://rungameid/1203620"]), r"C:\Windows\explorer.exe steam://rungameid/1203620");
        assert_eq!(
            line(r"C:\Program Files\Win\explorer.exe", &["steam://run/1203620//--kiln-unverified-start=0123abcd/"]),
            r#""C:\Program Files\Win\explorer.exe" steam://run/1203620//--kiln-unverified-start=0123abcd/"#
        );
    }

    #[test]
    fn environment_block_applies_changes_without_case() {
        let vars = vec![("Path".into(), r"C:\w".into()), ("KILN_RUN_ID".into(), "old".into()), ("b".into(), "1".into())];
        let changes = vec![("kiln_run_id".into(), Some("new".into())), ("B".into(), None), ("A".into(), Some("x".into()))];
        let block = environment_block(vars, &changes);
        let text = String::from_utf16(&block).unwrap();
        assert_eq!(text, "A=x\0kiln_run_id=new\0Path=C:\\w\0\0");
        assert_eq!(environment_block(Vec::<(OsString, OsString)>::new(), &[]), vec![0, 0]);
    }

    #[test]
    fn this_process_answers_the_question() {
        // a test process started by cargo: Windows answers (the value itself depends on what started it)
        assert!(prefers_system32().is_some());
    }

    /// The helper below, in a process of its own (the rule it sets stays with its process and its children).
    #[test]
    fn a_launcher_with_prefer_system32_starts_its_server_without_it() {
        let exe = std::env::current_exe().unwrap();
        let o = std::process::Command::new(exe)
            .args(["--exact", "server::run::spawn_windows::tests::prefer_system32_helper", "--ignored", "--nocapture", "--test-threads=1"])
            .env("KILN_SPAWN_HELPER", "1")
            .output()
            .unwrap();
        let out = String::from_utf8_lossy(&o.stdout);
        assert!(o.status.success(), "{out}\n{}", String::from_utf8_lossy(&o.stderr));
        // before 0.2.0-dev.32.17 (std's Command): the server inherits the rule and loads System32's dinput8.dll
        assert!(out.contains("std start: child prefers System32 Some(true)"), "{out}");
        // now: started from a process without the rule, the server has none
        assert!(out.contains("launcher start (Own): child prefers System32 Some(false)"), "{out}");
        assert!(out.contains("notes: [\"this launcher has Windows' \\\"prefer system images\\\" rule"), "{out}");
        // no clean parent: the usual start, and the note says Kiln may not load
        assert!(out.contains("no parent start (Std): child prefers System32 Some(true)"), "{out}");
        assert!(out.contains("start it again from the Start menu"), "{out}");
    }

    /// Run only by the test above (KILN_SPAWN_HELPER): a process with "prefer system images" (as a launcher an installer
    /// started) starts a child each way and says whether the child has the rule.
    #[test]
    #[ignore]
    fn prefer_system32_helper() {
        if std::env::var_os("KILN_SPAWN_HELPER").is_none() {
            return;
        }
        let ping = std::path::PathBuf::from(std::env::var("SystemRoot").unwrap_or_else(|_| r"C:\Windows".into())).join(r"System32\PING.EXE");
        let dir = std::env::temp_dir();
        // the desktop shell's stand-in: started before this process takes the rule
        let mut holder = std::process::Command::new(&ping).args(["-n", "30", "127.0.0.1"]).stdout(std::process::Stdio::null()).spawn().unwrap();
        let flags: u32 = PREFER_SYSTEM32_IMAGES;
        // SAFETY: a 4-byte PROCESS_MITIGATION_IMAGE_LOAD_POLICY of this frame.
        let set = unsafe { windows_sys::Win32::System::Threading::SetProcessMitigationPolicy(ProcessImageLoadPolicy, (&flags as *const u32).cast(), 4) };
        assert!(set != 0 && prefers_system32() == Some(true));
        let args: Vec<String> = ["-n", "3", "127.0.0.1"].iter().map(|s| s.to_string()).collect();
        let out = || std::fs::File::create(dir.join(format!("kiln-spawn-helper-{}.txt", std::process::id()))).unwrap();
        let mut std_child = std::process::Command::new(&ping).args(&args).stdout(std::process::Stdio::null()).spawn().unwrap();
        println!("std start: child prefers System32 {:?}", process_prefers_system32(std_child.as_raw_handle() as HANDLE));
        let hpid = holder.id();
        let parent = move || open_parent(hpid).ok();
        for (label, with_parent) in [("launcher start", true), ("no parent start", false)] {
            let mut notes = Vec::new();
            let none = || None;
            let finder: &dyn Fn() -> Option<OwnedHandle> = if with_parent { &parent } else { &none };
            let mut c = crate::server::run::spawn_windowless_with(&ping, &dir, &args, out(), &mut notes, true, finder).unwrap();
            let (kind, prefers) = match &c {
                crate::server::run::WindowsChild::Own(s) => ("Own", process_prefers_system32(s.handle())),
                crate::server::run::WindowsChild::Std(s) => ("Std", process_prefers_system32(s.as_raw_handle() as HANDLE)),
            };
            println!("{label} ({kind}): child prefers System32 {prefers:?}");
            println!("notes: {notes:?}");
            while c.try_wait().unwrap().is_none() { std::thread::sleep(std::time::Duration::from_millis(10)); }
        }
        std_child.wait().unwrap();
        let _ = holder.kill();
        let _ = holder.wait();
        let _ = std::fs::remove_file(dir.join(format!("kiln-spawn-helper-{}.txt", std::process::id())));
    }
}
