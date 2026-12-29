//! The saved login of one realm, as files in the app's folder.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fs::{self, File, OpenOptions};
use std::io::{self, ErrorKind, Read, Write};
use std::path::{Path, PathBuf};

use sha2::{Digest, Sha256};
use xplay_core::abi::{PRINCIPAL_INVITED, PRINCIPAL_OWNER, Reason, SIGN_IN_INVITE, SIGN_IN_LINK_CODE};
use xplay_core::login::{LoginStore, SavedLogin, Secret, Slot};

use crate::Realm;

/// magic, principal u8, method u8, account length u8, account, device key, SHA-256 of all before it
const MAGIC: &[u8; 8] = b"XPLOGIN1";
const KEY: usize = 32;
const SUM: usize = 32;
const HEAD: usize = MAGIC.len() + 3;
const MAX_ACCOUNT: usize = 31;
const MAX_FILE: usize = HEAD + MAX_ACCOUNT + KEY + SUM;

/// On unix the folder and the files must be this user's and closed to all others, else nothing is saved or read. On Windows the
/// folder in the user's profile has to do: nobody but the user and the administrators can open it.
pub struct FileStore {
    folder: PathBuf,
    name: String,
}

fn encode(login: &SavedLogin) -> Option<Secret> {
    let account = login.account.as_bytes();
    let key = login.device_key.expose();
    if account.len() > MAX_ACCOUNT || key.len() != KEY {
        return None;
    }
    let mut out = Vec::with_capacity(MAX_FILE);
    out.extend_from_slice(MAGIC);
    out.extend_from_slice(&[u8::try_from(login.principal).ok()?, u8::try_from(login.method).ok()?, account.len() as u8]);
    out.extend_from_slice(account);
    out.extend_from_slice(key);
    let sum = Sha256::digest(&out);
    out.extend_from_slice(&sum);
    Some(Secret::new(out))
}

fn decode(file: &[u8]) -> Option<SavedLogin> {
    let (body, sum) = file.split_at_checked(file.len().checked_sub(SUM)?)?;
    if Sha256::digest(body).as_slice() != sum {
        return None;
    }
    let (&[principal, method, length], rest) = body.strip_prefix(MAGIC)?.split_first_chunk()?;
    let (account, key) = rest.split_at_checked(usize::from(length))?;
    let known = matches!(u32::from(principal), PRINCIPAL_OWNER | PRINCIPAL_INVITED)
        && matches!(u32::from(method), SIGN_IN_INVITE | SIGN_IN_LINK_CODE);
    if !known || account.len() > MAX_ACCOUNT || key.len() != KEY {
        return None;
    }
    Some(SavedLogin {
        account: std::str::from_utf8(account).ok()?.to_owned(),
        principal: principal.into(),
        method: method.into(),
        device_key: Secret::new(key.to_vec()),
    })
}

#[cfg(unix)]
mod system {
    use std::os::unix::fs::{MetadataExt, OpenOptionsExt};

    use super::*;

    fn private(meta: &fs::Metadata) -> io::Result<()> {
        if meta.uid() != rustix::process::geteuid().as_raw() || meta.mode() & 0o077 != 0 {
            return Err(ErrorKind::PermissionDenied.into());
        }
        Ok(())
    }

    fn no_links(options: &mut OpenOptions) -> &mut OpenOptions {
        options.custom_flags(rustix::fs::OFlags::NOFOLLOW.bits() as i32)
    }

    pub fn check_folder(folder: &Path) -> io::Result<()> {
        private(&fs::metadata(folder)?)
    }

    pub fn open(path: &Path) -> io::Result<File> {
        let file = no_links(OpenOptions::new().read(true)).open(path)?;
        private(&file.metadata()?)?;
        Ok(file)
    }

    pub fn create(path: &Path) -> io::Result<File> {
        no_links(OpenOptions::new().write(true).create_new(true)).mode(0o600).open(path)
    }

    pub fn sync_folder(folder: &Path) -> io::Result<()> {
        File::open(folder)?.sync_all()
    }
}

#[cfg(not(unix))]
mod system {
    use super::*;

    pub fn check_folder(folder: &Path) -> io::Result<()> {
        fs::metadata(folder).map(drop)
    }

    pub fn open(path: &Path) -> io::Result<File> {
        File::open(path)
    }

    pub fn create(path: &Path) -> io::Result<File> {
        OpenOptions::new().write(true).create_new(true).open(path)
    }

    /// Windows has no such call; the rename itself is journalled.
    pub fn sync_folder(_: &Path) -> io::Result<()> {
        Ok(())
    }
}

impl FileStore {
    pub fn new(folder: &Path, realm: &Realm) -> Self {
        Self { folder: folder.to_owned(), name: format!("realm-{}", realm.id()) }
    }

    fn path(&self, slot: Slot) -> PathBuf {
        let end = match slot {
            Slot::Current => "login",
            Slot::Pending => "pending",
        };
        self.folder.join(format!("{}.{end}", self.name))
    }

    /// Where a file is written before it takes its place. There is one client per process, and the number keeps two processes apart.
    fn draft(&self) -> PathBuf {
        self.folder.join(format!("{}.draft-{}", self.name, std::process::id()))
    }

    fn read(&self, slot: Slot) -> io::Result<Option<Secret>> {
        system::check_folder(&self.folder)?;
        let mut file = match system::open(&self.path(slot)) {
            Err(error) if error.kind() == ErrorKind::NotFound => return Ok(None),
            file => file?,
        };
        if !file.metadata()?.is_file() {
            return Err(ErrorKind::InvalidData.into());
        }
        // One byte more than the longest, so that a longer file shows; in one piece, so that no copy stays behind.
        let mut bytes = vec![0; MAX_FILE + 1];
        let mut length = 0;
        while let Some(room) = bytes.get_mut(length..).filter(|room| !room.is_empty()) {
            match file.read(room) {
                Ok(0) => break,
                Ok(count) => length += count,
                Err(error) if error.kind() == ErrorKind::Interrupted => {}
                Err(error) => {
                    drop(Secret::new(bytes));
                    return Err(error);
                }
            }
        }
        bytes.truncate(length);
        Ok(Some(Secret::new(bytes)))
    }

    fn write(&self, slot: Slot, bytes: &[u8]) -> io::Result<()> {
        system::check_folder(&self.folder)?;
        let draft = self.draft();
        remove(&draft)?;
        let written = system::create(&draft).and_then(|mut file| {
            file.write_all(bytes)?;
            file.sync_all()
        });
        let placed = written.and_then(|()| fs::rename(&draft, self.path(slot)));
        if let Err(error) = placed {
            // The first error is the one that counts.
            let _ = remove(&draft);
            return Err(error);
        }
        system::sync_folder(&self.folder)
    }

    fn erase(&self, slot: Slot) -> io::Result<()> {
        system::check_folder(&self.folder)?;
        remove(&self.path(slot))?;
        // What a crash between writing and renaming left behind holds a key too.
        let drafts = format!("{}.draft-", self.name);
        for entry in fs::read_dir(&self.folder)? {
            let entry = entry?;
            if entry.file_name().to_string_lossy().starts_with(&drafts) {
                remove(&entry.path())?;
            }
        }
        system::sync_folder(&self.folder)
    }
}

fn remove(path: &Path) -> io::Result<()> {
    match fs::remove_file(path) {
        Err(error) if error.kind() == ErrorKind::NotFound => Ok(()),
        removed => removed,
    }
}

impl LoginStore for FileStore {
    fn load(&self, slot: Slot) -> Result<Option<SavedLogin>, Reason> {
        let Some(file) = self.read(slot).map_err(|_| Reason::Storage)? else { return Ok(None) };
        decode(file.expose()).map(Some).ok_or(Reason::Storage)
    }

    fn save(&self, slot: Slot, login: &SavedLogin) -> Result<(), Reason> {
        let file = encode(login).ok_or(Reason::Internal)?;
        self.write(slot, file.expose()).map_err(|_| Reason::Storage)
    }

    fn forget(&self, slot: Slot) -> Result<(), Reason> {
        self.erase(slot).map_err(|_| Reason::Storage)
    }
}

#[cfg(test)]
mod tests {
    use std::os::unix::fs::{PermissionsExt, symlink};

    use super::*;
    use crate::Trust;
    use crate::testing::Folder;

    fn login(account: &str, key: u8) -> SavedLogin {
        SavedLogin {
            account: account.into(),
            principal: PRINCIPAL_INVITED,
            method: SIGN_IN_INVITE,
            device_key: Secret::new(vec![key; 32]),
        }
    }

    fn store(folder: &Folder, pin: u8) -> FileStore {
        FileStore::new(folder.path(), &Realm::new("realm.test", None, Trust::Fingerprint([pin; 32])).unwrap())
    }

    fn mode(path: &Path, mode: u32) {
        fs::set_permissions(path, fs::Permissions::from_mode(mode)).unwrap();
    }

    #[test]
    fn slots_and_realms_are_apart() {
        let folder = Folder::new();
        let (one, two) = (store(&folder, 1), store(&folder, 2));
        assert_eq!(one.load(Slot::Current), Ok(None));
        assert_eq!(one.forget(Slot::Current), Ok(()));
        one.save(Slot::Current, &login("first", 1)).unwrap();
        one.save(Slot::Pending, &login("", 2)).unwrap();
        two.save(Slot::Current, &login("second", 3)).unwrap();
        one.save(Slot::Current, &login("again", 4)).unwrap();
        assert_eq!(one.load(Slot::Current), Ok(Some(login("again", 4))));
        assert_eq!(one.load(Slot::Pending), Ok(Some(login("", 2))));
        one.forget(Slot::Current).unwrap();
        assert_eq!(one.load(Slot::Current), Ok(None));
        assert_eq!(one.load(Slot::Pending), Ok(Some(login("", 2))));
        assert_eq!(two.load(Slot::Current), Ok(Some(login("second", 3))));
        assert_eq!(folder.names().len(), 2);
    }

    #[test]
    fn a_file_is_for_this_user_only() {
        let folder = Folder::new();
        let store = store(&folder, 1);
        store.save(Slot::Current, &login("a", 1)).unwrap();
        let path = store.path(Slot::Current);
        assert_eq!(fs::metadata(&path).unwrap().permissions().mode() & 0o777, 0o600);
        mode(&path, 0o640);
        assert_eq!(store.load(Slot::Current), Err(Reason::Storage));
    }

    #[test]
    fn an_open_folder_is_not_used() {
        let folder = Folder::new();
        let store = store(&folder, 1);
        store.save(Slot::Current, &login("a", 1)).unwrap();
        for open in [0o701, 0o710, 0o750, 0o777] {
            mode(folder.path(), open);
            assert_eq!(store.load(Slot::Current), Err(Reason::Storage), "{open:o}");
            assert_eq!(store.save(Slot::Current, &login("b", 2)), Err(Reason::Storage), "{open:o}");
            assert_eq!(store.forget(Slot::Current), Err(Reason::Storage), "{open:o}");
        }
        mode(folder.path(), 0o700);
        assert_eq!(store.load(Slot::Current), Ok(Some(login("a", 1))));
        assert_eq!(FileStore { folder: folder.path().join("none"), name: "x".into() }.load(Slot::Current), Err(Reason::Storage));
    }

    #[test]
    fn a_broken_file_stays() {
        let folder = Folder::new();
        let store = store(&folder, 1);
        store.save(Slot::Current, &login("account", 7)).unwrap();
        let path = store.path(Slot::Current);
        let good = fs::read(&path).unwrap();
        let mut broken: Vec<Vec<u8>> = (0..good.len()).map(|length| good[..length].to_vec()).collect();
        broken.push([&good[..], &[0]].concat());
        broken.push(vec![0; 100_000]);
        broken.extend((0..good.len()).map(|at| {
            let mut file = good.clone();
            file[at] ^= 1;
            file
        }));
        for file in broken {
            fs::write(&path, &file).unwrap();
            assert_eq!(store.load(Slot::Current), Err(Reason::Storage));
            assert_eq!(fs::read(&path).unwrap(), file);
        }
    }

    #[test]
    fn values_that_make_no_sense_are_broken_although_the_sum_is_right() {
        let sealed = |body: &[u8]| [body, Sha256::digest(body).as_slice()].concat();
        let body = |principal: u8, method: u8, length: u8, account: &[u8], key: usize| {
            sealed(&[&MAGIC[..], &[principal, method, length], account, &vec![7; key]].concat())
        };
        assert!(decode(&body(2, 2, 1, b"a", 32)).is_some());
        for bad in [
            body(0, 2, 1, b"a", 32),
            body(3, 2, 1, b"a", 32),
            body(2, 1, 1, b"a", 32),
            body(2, 4, 1, b"a", 32),
            body(2, 2, 1, b"a", 31),
            body(2, 2, 1, b"a", 33),
            body(2, 2, 200, b"a", 32),
            body(2, 2, 32, &[b'a'; 32], 32),
            body(2, 2, 1, &[0xff], 32),
            sealed(b""),
        ] {
            assert!(decode(&bad).is_none());
        }
    }

    #[test]
    fn links_are_not_followed() {
        let (folder, other) = (Folder::new(), Folder::new());
        let store = store(&folder, 1);
        let target = other.path().join("target");
        symlink(&target, store.draft()).unwrap();
        store.save(Slot::Current, &login("a", 1)).unwrap();
        assert!(!target.exists());
        fs::copy(store.path(Slot::Current), &target).unwrap();
        mode(&target, 0o600);
        store.forget(Slot::Current).unwrap();
        symlink(&target, store.path(Slot::Current)).unwrap();
        assert_eq!(store.load(Slot::Current), Err(Reason::Storage));
    }

    #[test]
    fn a_failed_save_leaves_the_old_login_and_no_draft() {
        let folder = Folder::new();
        let store = store(&folder, 1);
        store.save(Slot::Pending, &login("old", 1)).unwrap();
        // A folder in the way of the rename.
        fs::create_dir(store.path(Slot::Current)).unwrap();
        assert_eq!(store.save(Slot::Current, &login("new", 2)), Err(Reason::Storage));
        assert_eq!(store.load(Slot::Pending), Ok(Some(login("old", 1))));
        assert_eq!(folder.names().len(), 2);
        assert_eq!(store.save(Slot::Pending, &login(&"a".repeat(32), 2)), Err(Reason::Internal));
        assert_eq!(store.load(Slot::Pending), Ok(Some(login("old", 1))));
    }

    #[test]
    fn forgetting_takes_drafts_of_a_crash_along() {
        let folder = Folder::new();
        let (one, two) = (store(&folder, 1), store(&folder, 2));
        fs::write(folder.path().join(format!("{}.draft-1", one.name)), "key").unwrap();
        two.save(Slot::Current, &login("b", 2)).unwrap();
        one.forget(Slot::Current).unwrap();
        assert_eq!(folder.names(), [format!("{}.login", two.name)]);
    }
}
