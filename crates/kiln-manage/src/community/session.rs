//! The launcher's Kiln session: the key the relay gave at sign-in and the account it belongs to. It is the only key the
//! launcher holds for the Discord features; it is never a Discord token.
//!
//! It lives in the system's keyring when there is one (Linux: the Secret Service through `secret-tool`, attributes
//! `application=kiln-launcher service=kiln-community`; Windows: Credential Manager, `Kiln Launcher/kiln-community`),
//! else in `community-session.json` in the data folder, readable by the user only. `KILN_NO_KEYRING=1` uses the file.
//! A key kept for another relay host is not used (and is not sent anywhere).

use super::Account;
use crate::paths::DataDirs;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// Where a key is kept.
pub trait Vault: Send + Sync {
    fn get(&self) -> Result<Option<String>>;
    fn set(&self, secret: &str) -> Result<()>;
    fn clear(&self) -> Result<()>;
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Stored {
    pub format: u32,
    /// The relay host the key belongs to.
    pub relay: String,
    pub session: String,
    /// The account as last read (so the page can say who is signed in while offline).
    pub account: Account,
}

impl Stored {
    fn parse(text: &str) -> Option<Stored> {
        if text.len() > 8 * 1024 {
            return None;
        }
        let s: Stored = serde_json::from_str(text).ok()?;
        (s.format == 1 && super::relay::check_session(&s.session).is_ok() && s.account.validate().is_ok()).then_some(s)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Place {
    Keyring,
    File,
}

pub struct SessionStore {
    file: PathBuf,
    vault: Option<Box<dyn Vault>>,
}

impl SessionStore {
    pub fn new(dirs: &DataDirs) -> SessionStore {
        let off = std::env::var("KILN_NO_KEYRING").is_ok_and(|v| !v.is_empty() && v != "0");
        SessionStore { file: dirs.root.join("community-session.json"), vault: if off { None } else { platform_vault() } }
    }

    pub fn with_vault(dirs: &DataDirs, vault: Option<Box<dyn Vault>>) -> SessionStore {
        SessionStore { file: dirs.root.join("community-session.json"), vault }
    }

    pub fn file_path(&self) -> &Path {
        &self.file
    }

    /// The kept session for `relay_host`, if any. A keyring that can't be read counts as no session.
    pub fn load(&self, relay_host: &str) -> Option<Stored> {
        let from_vault = self.vault.as_ref().and_then(|v| v.get().ok().flatten()).and_then(|t| Stored::parse(&t));
        let s = from_vault.or_else(|| std::fs::read_to_string(&self.file).ok().and_then(|t| Stored::parse(&t)))?;
        (s.relay == relay_host).then_some(s)
    }

    /// Keeps the session: the keyring first, the file when there is none (or it refuses).
    pub fn save(&self, s: &Stored) -> Result<Place> {
        let text = serde_json::to_string(s)?;
        if let Some(v) = &self.vault
            && v.set(&text).is_ok()
        {
            let _ = std::fs::remove_file(&self.file);
            return Ok(Place::Keyring);
        }
        write_private(&self.file, text.as_bytes())?;
        Ok(Place::File)
    }

    /// Forgets the session in both places.
    pub fn clear(&self) -> Result<()> {
        let ring = self.vault.as_ref().map(|v| v.clear()).unwrap_or(Ok(()));
        match std::fs::remove_file(&self.file) {
            Ok(()) => {}
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
            Err(e) => return Err(crate::util::io_at(&self.file, "removing")(e)),
        }
        ring
    }
}

/// Signs out: `remote` asks the relay to end the session (or, for "Sign out and forget me", to delete what it keeps),
/// then the key goes from this PC whatever the relay said. A plain sign-out is done once the key is gone here; a
/// "forget" must reach frostdev.io, so its failure is the answer.
pub fn sign_out(store: &SessionStore, forget: bool, remote: impl FnOnce() -> Result<()>) -> Result<()> {
    let r = remote();
    store.clear()?;
    if forget { r } else { Ok(()) }
}

/// Writes a file only the user can read (0600 on Unix, a protected user DACL on Windows), atomically. Also the
/// launcher's MCP endpoint file (its port and token: launcher/src-tauri/src/mcp/endpoint.rs).
pub fn write_private(path: &Path, bytes: &[u8]) -> Result<()> {
    use std::io::Write;
    let dir = path.parent().ok_or_else(|| Error::invalid("no folder"))?;
    std::fs::create_dir_all(dir).map_err(crate::util::io_at(dir, "creating"))?;
    let tmp = dir.join(format!(".community-{}.tmp", crate::hash::hex(&crate::util::random_bytes::<8>()?)));
    let mut o = std::fs::OpenOptions::new();
    o.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        o.mode(0o600);
    }
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        use windows_sys::Win32::Foundation::GENERIC_WRITE;
        use windows_sys::Win32::Storage::FileSystem::WRITE_DAC;
        // SetSecurityInfo needs WRITE_DAC on the open handle, not just permission to write the file's bytes.
        o.access_mode(GENERIC_WRITE | WRITE_DAC);
    }
    let r = (|| {
        let mut f = o.open(&tmp).map_err(crate::util::io_at(&tmp, "writing"))?;
        #[cfg(windows)]
        if let Err(e) = windows_permissions::restrict_to_user(&f) {
            // Even an unavailable log sink must not prevent saving the file.
            let _ = writeln!(std::io::stderr(), "warning: cannot set owner-only permissions on {}: {e}; continuing to save", path.display());
        }
        f.write_all(bytes)?;
        f.sync_all()?;
        drop(f);
        // The temp file is in the same folder/volume; renaming keeps its security descriptor.
        crate::util::rename_replace(&tmp, path)
    })();
    if r.is_err() {
        let _ = std::fs::remove_file(&tmp);
    }
    r
}

#[cfg(windows)]
mod windows_permissions {
    use std::fs::File;
    use std::io;
    use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
    use windows_sys::Win32::Foundation::{ERROR_INSUFFICIENT_BUFFER, GetLastError};
    use windows_sys::Win32::Security::Authorization::{SE_FILE_OBJECT, SetSecurityInfo};
    use windows_sys::Win32::Security::{
        ACCESS_ALLOWED_ACE, ACL, ACL_REVISION, AddAccessAllowedAce, DACL_SECURITY_INFORMATION, GetLengthSid,
        GetTokenInformation, InitializeAcl, PROTECTED_DACL_SECURITY_INFORMATION, TOKEN_QUERY, TOKEN_USER, TokenUser,
    };
    use windows_sys::Win32::Storage::FileSystem::FILE_ALL_ACCESS;
    use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};

    pub(super) fn restrict_to_user(file: &File) -> io::Result<()> {
        // Only a child test process sets this: exercise unsupported filesystems without requiring a FAT volume.
        #[cfg(test)]
        if std::env::var_os("KILN_TEST_PRIVATE_FILE_ACL_FAILURE").is_some() {
            return Err(io::Error::from_raw_os_error(windows_sys::Win32::Foundation::ERROR_NOT_SUPPORTED as i32));
        }
        // SAFETY: the token handle is owned and closed on every exit. The token and ACL buffers are aligned for
        // their structs and sized using the API's lengths. The SID stays in the live token buffer throughout;
        // SetSecurityInfo copies the ACL and does not keep the pointers. The file stays open during the call.
        unsafe {
            let mut token = std::ptr::null_mut();
            if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) == 0 {
                return Err(io::Error::last_os_error());
            }
            let token = OwnedHandle::from_raw_handle(token);
            let mut needed = 0;
            if GetTokenInformation(token.as_raw_handle(), TokenUser, std::ptr::null_mut(), 0, &mut needed) == 0
                && GetLastError() != ERROR_INSUFFICIENT_BUFFER
            {
                return Err(io::Error::last_os_error());
            }
            let mut user = vec![0usize; (needed as usize).div_ceil(std::mem::size_of::<usize>())];
            if GetTokenInformation(token.as_raw_handle(), TokenUser, user.as_mut_ptr().cast(), needed, &mut needed) == 0 {
                return Err(io::Error::last_os_error());
            }
            let sid = (*(user.as_ptr() as *const TOKEN_USER)).User.Sid;
            // ACCESS_ALLOWED_ACE ends with the SID's first DWORD; replace it with the full SID's length.
            let acl_len = (std::mem::size_of::<ACL>() + std::mem::size_of::<ACCESS_ALLOWED_ACE>()
                - std::mem::size_of::<u32>()) as u32 + GetLengthSid(sid);
            let mut acl = vec![0u32; (acl_len as usize).div_ceil(std::mem::size_of::<u32>())];
            let acl = acl.as_mut_ptr().cast::<ACL>();
            if InitializeAcl(acl, acl_len, ACL_REVISION) == 0
                || AddAccessAllowedAce(acl, ACL_REVISION, FILE_ALL_ACCESS, sid) == 0
            {
                return Err(io::Error::last_os_error());
            }
            let status = SetSecurityInfo(file.as_raw_handle(), SE_FILE_OBJECT,
                DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                std::ptr::null_mut(), std::ptr::null_mut(), acl, std::ptr::null_mut());
            if status != 0 {
                return Err(io::Error::from_raw_os_error(status as i32));
            }
            Ok(())
        }
    }
}

#[cfg(not(any(target_os = "linux", windows)))]
fn platform_vault() -> Option<Box<dyn Vault>> {
    None
}

// ---------------------------------------------------------------- Linux: secret-tool

#[cfg(target_os = "linux")]
fn platform_vault() -> Option<Box<dyn Vault>> {
    crate::util::which("secret-tool").map(|exe| Box::new(SecretTool { exe }) as Box<dyn Vault>)
}

#[cfg(target_os = "linux")]
struct SecretTool {
    exe: PathBuf,
}

#[cfg(target_os = "linux")]
const ATTRS: [&str; 4] = ["application", "kiln-launcher", "service", "kiln-community"];

#[cfg(target_os = "linux")]
impl SecretTool {
    /// secret-tool with a 5 s limit: a keyring waiting for an unlock nobody answers must not hang the launcher.
    fn run(&self, args: &[&str], stdin: Option<&str>) -> Result<(bool, String)> {
        use std::io::{Read, Write};
        use std::process::Stdio;
        let mut child = crate::hostenv::command(&self.exe)
            .args(args)
            .args(ATTRS)
            .stdin(if stdin.is_some() { Stdio::piped() } else { Stdio::null() })
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| Error::new(ErrorCode::Unsupported, format!("secret-tool: {e}")))?;
        if let Some(s) = stdin
            && let Some(mut i) = child.stdin.take()
        {
            let _ = i.write_all(s.as_bytes());
        }
        let deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
        loop {
            if let Some(st) = child.try_wait()? {
                let mut out = String::new();
                if let Some(mut o) = child.stdout.take() {
                    let _ = o.read_to_string(&mut out);
                }
                return Ok((st.success(), out));
            }
            if std::time::Instant::now() > deadline {
                let _ = child.kill();
                let _ = child.wait();
                return Err(Error::new(ErrorCode::Timeout, "the keyring did not answer"));
            }
            std::thread::sleep(std::time::Duration::from_millis(30));
        }
    }
}

#[cfg(target_os = "linux")]
impl Vault for SecretTool {
    fn get(&self) -> Result<Option<String>> {
        let (ok, out) = self.run(&["lookup"], None)?;
        Ok(ok.then(|| out.trim().to_string()).filter(|s| !s.is_empty()))
    }
    fn set(&self, secret: &str) -> Result<()> {
        let (ok, _) = self.run(&["store", "--label=Kiln Launcher: Kiln Discord sign-in"], Some(secret))?;
        if ok { Ok(()) } else { Err(Error::new(ErrorCode::Unsupported, "the keyring refused the sign-in")) }
    }
    fn clear(&self) -> Result<()> {
        let (ok, _) = self.run(&["clear"], None)?;
        if ok || self.get()?.is_none() { Ok(()) } else { Err(Error::new(ErrorCode::Io, "The keyring could not remove the Kiln Discord sign-in.")) }
    }
}

// ---------------------------------------------------------------- Windows: Credential Manager

#[cfg(windows)]
fn platform_vault() -> Option<Box<dyn Vault>> {
    Some(Box::new(WinCred))
}

#[cfg(windows)]
struct WinCred;

#[cfg(windows)]
fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

#[cfg(windows)]
const TARGET: &str = "Kiln Launcher/kiln-community";

#[cfg(windows)]
impl Vault for WinCred {
    fn get(&self) -> Result<Option<String>> {
        use windows_sys::Win32::Security::Credentials::{CRED_TYPE_GENERIC, CREDENTIALW, CredFree, CredReadW};
        let target = wide(TARGET);
        let mut p: *mut CREDENTIALW = std::ptr::null_mut();
        // SAFETY: target is NUL-terminated; on success p points to a CREDENTIALW the API allocated, freed below.
        unsafe {
            if CredReadW(target.as_ptr(), CRED_TYPE_GENERIC, 0, &mut p) == 0 {
                let code = windows_sys::Win32::Foundation::GetLastError();
                return if code == windows_sys::Win32::Foundation::ERROR_NOT_FOUND { Ok(None) } else { Err(Error::new(ErrorCode::Io, "Credential Manager could not read the Kiln Discord sign-in.")) };
            }
            if p.is_null() {
                return Ok(None);
            }
            let c = &*p;
            let blob = if c.CredentialBlobSize == 0 { &[][..] } else { std::slice::from_raw_parts(c.CredentialBlob, c.CredentialBlobSize as usize) };
            let s = String::from_utf8_lossy(blob).into_owned();
            CredFree(p as *const core::ffi::c_void);
            Ok(Some(s))
        }
    }
    fn set(&self, secret: &str) -> Result<()> {
        use windows_sys::Win32::Security::Credentials::{CRED_PERSIST_LOCAL_MACHINE, CRED_TYPE_GENERIC, CREDENTIALW, CredWriteW};
        let target = wide(TARGET);
        let user = wide("kiln");
        let mut blob = secret.as_bytes().to_vec();
        // SAFETY: every pointer in the struct outlives the call; CredWriteW copies what it keeps.
        let ok = unsafe {
            let mut c: CREDENTIALW = std::mem::zeroed();
            c.Type = CRED_TYPE_GENERIC;
            c.TargetName = target.as_ptr() as *mut u16;
            c.UserName = user.as_ptr() as *mut u16;
            c.CredentialBlobSize = blob.len() as u32;
            c.CredentialBlob = blob.as_mut_ptr();
            c.Persist = CRED_PERSIST_LOCAL_MACHINE;
            CredWriteW(&c, 0)
        };
        if ok != 0 { Ok(()) } else { Err(Error::new(ErrorCode::Unsupported, "Credential Manager refused the sign-in")) }
    }
    fn clear(&self) -> Result<()> {
        use windows_sys::Win32::Security::Credentials::{CRED_TYPE_GENERIC, CredDeleteW};
        let target = wide(TARGET);
        // SAFETY: NUL-terminated target.
        let ok = unsafe { CredDeleteW(target.as_ptr(), CRED_TYPE_GENERIC, 0) };
        if ok != 0 || unsafe { windows_sys::Win32::Foundation::GetLastError() } == windows_sys::Win32::Foundation::ERROR_NOT_FOUND {
            Ok(())
        } else {
            Err(Error::new(ErrorCode::Io, "Credential Manager could not remove the Kiln Discord sign-in."))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::{Arc, Mutex};

    #[derive(Default, Clone)]
    struct Ring(Arc<Mutex<Option<String>>>, Arc<Mutex<bool>>);
    impl Vault for Ring {
        fn get(&self) -> Result<Option<String>> {
            Ok(self.0.lock().unwrap().clone())
        }
        fn set(&self, s: &str) -> Result<()> {
            if *self.1.lock().unwrap() {
                return Err(Error::new(ErrorCode::Unsupported, "locked"));
            }
            *self.0.lock().unwrap() = Some(s.to_string());
            Ok(())
        }
        fn clear(&self) -> Result<()> {
            *self.0.lock().unwrap() = None;
            Ok(())
        }
    }

    fn stored(relay: &str) -> Stored {
        Stored { format: 1, relay: relay.into(), session: "kiln_s_0123456789abcdefghijklmnop".into(),
            account: Account { id: "731204485922648124".into(), name: "emberfox".into(), member: true, tester: false } }
    }

    #[test]
    fn the_keyring_holds_the_session_and_no_file_is_left() {
        let t = super::super::testing::tmp("session-ring");
        let d = DataDirs::at(t.path());
        let ring = Ring::default();
        let s = SessionStore::with_vault(&d, Some(Box::new(ring.clone())));
        assert_eq!(s.save(&stored("frostdev.io")).unwrap(), Place::Keyring);
        assert!(!s.file_path().exists());
        assert_eq!(s.load("frostdev.io").unwrap().account.name, "emberfox");
        s.clear().unwrap();
        assert!(ring.0.lock().unwrap().is_none());
        assert!(s.load("frostdev.io").is_none());
    }

    #[test]
    fn without_a_keyring_the_file_is_owner_only() {
        let t = super::super::testing::tmp("session-file");
        let d = DataDirs::at(t.path());
        let ring = Ring::default();
        *ring.1.lock().unwrap() = true; // refuses
        let s = SessionStore::with_vault(&d, Some(Box::new(ring)));
        assert_eq!(s.save(&stored("frostdev.io")).unwrap(), Place::File);
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(std::fs::metadata(s.file_path()).unwrap().permissions().mode() & 0o777, 0o600);
        }
        assert!(s.load("frostdev.io").is_some());
        s.clear().unwrap();
        assert!(!s.file_path().exists());
    }

    #[cfg(windows)]
    #[test]
    fn private_file_permission_failure_warns_and_saves_even_when_stderr_cannot_be_written() {
        const FAILURE: &str = "KILN_TEST_PRIVATE_FILE_ACL_FAILURE";
        const BROKEN_STDERR: &str = "KILN_TEST_PRIVATE_FILE_BROKEN_STDERR";
        const SECRET: &[u8] = b"private test key that must not appear in the warning";
        if std::env::var_os(FAILURE).is_some() {
            use std::os::windows::io::AsRawHandle;
            use windows_sys::Win32::Foundation::HANDLE;
            use windows_sys::Win32::System::Console::{GetStdHandle, SetStdHandle, STD_ERROR_HANDLE};

            struct RestoreStderr(HANDLE);
            impl Drop for RestoreStderr {
                fn drop(&mut self) {
                    // SAFETY: restore the unchanged original handle before the child test finishes or unwinds.
                    unsafe { SetStdHandle(STD_ERROR_HANDLE, self.0); }
                }
            }

            let t = super::super::testing::tmp("session-acl-failure");
            let path = t.path().join("warning-key.json");
            let stderr_path = t.path().join("read-only-stderr");
            std::fs::write(&stderr_path, b"").unwrap();
            let read_only = std::fs::File::open(&stderr_path).unwrap();
            let _restore = std::env::var_os(BROKEN_STDERR).map(|_| {
                // SAFETY: this exact-test child has no other tests running. The read-only file and original handle
                // remain alive until stderr is restored, and only the child's stderr handle is changed.
                unsafe {
                    let original = GetStdHandle(STD_ERROR_HANDLE);
                    assert_ne!(SetStdHandle(STD_ERROR_HANDLE, read_only.as_raw_handle()), 0);
                    RestoreStderr(original)
                }
            });
            write_private(&path, SECRET).unwrap();
            assert_eq!(std::fs::read(&path).unwrap(), SECRET);
            return;
        }
        // Isolate the process-wide stderr handle and the simulated ACL failure from every other test.
        for broken in [false, true] {
            let mut child = std::process::Command::new(std::env::current_exe().unwrap());
            child.args(["--exact", "community::session::tests::private_file_permission_failure_warns_and_saves_even_when_stderr_cannot_be_written", "--nocapture"])
                .env(FAILURE, "1").env_remove(BROKEN_STDERR);
            if broken { child.env(BROKEN_STDERR, "1"); }
            let out = child.output().unwrap();
            assert!(out.status.success(), "ACL failure must not prevent saving (broken stderr: {broken}):\n{}\n{}",
                String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
            if !broken {
                let warning = String::from_utf8(out.stderr).unwrap();
                assert_eq!(warning.lines().count(), 1);
                assert!(warning.starts_with("warning: cannot set owner-only permissions on "));
                assert!(warning.contains("warning-key.json"));
                assert!(!warning.contains(std::str::from_utf8(SECRET).unwrap()));
            }
        }
    }

    #[cfg(windows)]
    #[test]
    fn private_file_has_a_protected_dacl_for_the_process_user() {
        use std::os::windows::ffi::OsStrExt;
        use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
        use windows_sys::Win32::Foundation::LocalFree;
        use windows_sys::Win32::Security::Authorization::{GetNamedSecurityInfoW, SE_FILE_OBJECT, SetNamedSecurityInfoW};
        use windows_sys::Win32::Security::{
            ACCESS_ALLOWED_ACE, ACE_HEADER, DACL_SECURITY_INFORMATION, EqualSid, GetAce, GetSecurityDescriptorControl,
            GetTokenInformation, PSECURITY_DESCRIPTOR, SE_DACL_PROTECTED, TOKEN_QUERY, TOKEN_USER, TokenUser,
        };
        use windows_sys::Win32::Storage::FileSystem::FILE_ALL_ACCESS;
        use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};

        struct Descriptor(PSECURITY_DESCRIPTOR);
        impl Drop for Descriptor {
            fn drop(&mut self) {
                // SAFETY: GetNamedSecurityInfoW allocated this descriptor; it is freed exactly once.
                unsafe { LocalFree(self.0); }
            }
        }

        let t = super::super::testing::tmp("session-acl");
        let path = t.path().join("private.json");
        let name: Vec<u16> = path.as_os_str().encode_wide().chain(Some(0)).collect();
        // SAFETY: the owned token remains open during the queries. The aligned buffer is sized by Windows and
        // stays alive while its SID is read. Each descriptor owns the ACL and ACE pointers until the loop ends.
        unsafe {
            let mut token = std::ptr::null_mut();
            assert_ne!(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token), 0);
            let token = OwnedHandle::from_raw_handle(token);
            let mut needed = 0;
            GetTokenInformation(token.as_raw_handle(), TokenUser, std::ptr::null_mut(), 0, &mut needed);
            assert!(needed as usize >= std::mem::size_of::<TOKEN_USER>());
            let mut user = vec![0usize; (needed as usize).div_ceil(std::mem::size_of::<usize>())];
            assert_ne!(GetTokenInformation(token.as_raw_handle(), TokenUser, user.as_mut_ptr().cast(), needed, &mut needed), 0);
            let sid = (*(user.as_ptr() as *const TOKEN_USER)).User.Sid;

            // Check the first rename, then replacement of a legacy file that allows everyone.
            for bytes in [b"first".as_slice(), b"replacement".as_slice()] {
                if path.exists() {
                    assert_eq!(SetNamedSecurityInfoW(name.as_ptr(), SE_FILE_OBJECT,
                        DACL_SECURITY_INFORMATION | windows_sys::Win32::Security::PROTECTED_DACL_SECURITY_INFORMATION,
                        std::ptr::null_mut(), std::ptr::null_mut(), std::ptr::null(), std::ptr::null()), 0);
                    let (mut loose_dacl, mut loose_descriptor) = (std::ptr::null_mut(), std::ptr::null_mut());
                    assert_eq!(GetNamedSecurityInfoW(name.as_ptr(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                        std::ptr::null_mut(), std::ptr::null_mut(), &mut loose_dacl, std::ptr::null_mut(), &mut loose_descriptor), 0);
                    let _loose_descriptor = Descriptor(loose_descriptor);
                    assert!(loose_dacl.is_null(), "the destination must allow everyone before replacement");
                }
                write_private(&path, bytes).unwrap();
                assert_eq!(std::fs::read(&path).unwrap(), bytes);
                let (mut dacl, mut descriptor) = (std::ptr::null_mut(), std::ptr::null_mut());
                assert_eq!(GetNamedSecurityInfoW(name.as_ptr(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                    std::ptr::null_mut(), std::ptr::null_mut(), &mut dacl, std::ptr::null_mut(), &mut descriptor), 0);
                let descriptor = Descriptor(descriptor);
                let (mut control, mut revision) = (0, 0);
                assert_ne!(GetSecurityDescriptorControl(descriptor.0, &mut control, &mut revision), 0);
                assert_ne!(control & SE_DACL_PROTECTED, 0, "the private file's DACL must not inherit folder permissions");
                assert!(!dacl.is_null(), "a NULL DACL would allow everyone");
                assert_eq!((*dacl).AceCount, 1);
                let mut ace = std::ptr::null_mut();
                assert_ne!(GetAce(dacl, 0, &mut ace), 0);
                assert_eq!((*(ace as *const ACE_HEADER)).AceType, 0, "ACCESS_ALLOWED_ACE_TYPE");
                let ace = &*(ace as *const ACCESS_ALLOWED_ACE);
                assert_eq!(ace.Mask, FILE_ALL_ACCESS);
                assert_ne!(EqualSid((&ace.SidStart as *const u32).cast_mut().cast(), sid), 0,
                    "the only ACE must grant access to the process user, not the token's default owner");
            }
        }
    }

    #[test]
    fn a_key_for_another_relay_is_not_used() {
        let t = super::super::testing::tmp("session-host");
        let d = DataDirs::at(t.path());
        let s = SessionStore::with_vault(&d, None);
        s.save(&stored("staging.frostdev.io")).unwrap();
        assert!(s.load("frostdev.io").is_none());
        assert!(s.load("staging.frostdev.io").is_some());
    }

    #[test]
    fn signing_out_always_removes_the_key_and_forget_reports_a_relay_that_did_not_hear_it() {
        let t = super::super::testing::tmp("session-signout");
        let d = DataDirs::at(t.path());
        let s = SessionStore::with_vault(&d, None);
        let down = || Err(crate::community::relay::offline());
        s.save(&stored("frostdev.io")).unwrap();
        assert!(sign_out(&s, false, down).is_ok(), "a sign-out while offline still signs out here");
        assert!(s.load("frostdev.io").is_none());
        s.save(&stored("frostdev.io")).unwrap();
        let e = sign_out(&s, true, down).unwrap_err();
        assert_eq!(crate::community::relay::kind_of(&e), Some("offline"));
        assert!(s.load("frostdev.io").is_none(), "forget's key is gone too");
    }

    #[test]
    fn a_broken_entry_is_no_session() {
        let t = super::super::testing::tmp("session-broken");
        let d = DataDirs::at(t.path());
        let s = SessionStore::with_vault(&d, None);
        std::fs::write(s.file_path(), b"{\"format\":1,\"relay\":\"frostdev.io\",\"session\":\"x\"}").unwrap();
        assert!(s.load("frostdev.io").is_none());
    }
}
