//! Any closed lid counts. A lid that cannot be read is only logged.

use std::{
    fs::{self, File},
    io::{self, BufRead, BufReader, Read},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};

pub fn closed(log: impl FnMut(&str)) -> bool {
    probe(Path::new("/proc/acpi/button/lid"), log)
}

fn probe(root: &Path, mut log: impl FnMut(&str)) -> bool {
    let entries = match fs::read_dir(root) {
        Ok(entries) => entries,
        Err(e) => {
            if e.kind() != io::ErrorKind::NotFound {
                log(&format!(
                    "Failed to enumerate lid states at {}: {e}",
                    root.display()
                ));
            }
            return false;
        }
    };
    let mut closed = false;
    for entry in entries {
        let entry = match entry {
            Ok(entry) => entry,
            Err(e) => {
                log(&format!(
                    "Failed to enumerate lid states at {}: {e}",
                    root.display()
                ));
                continue;
            }
        };
        let path = entry.path().join("state");
        let state = File::options()
            .read(true)
            .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW | libc::O_NOCTTY)
            .open(&path)
            .and_then(first_line_closed);
        match state {
            Ok(value) => closed |= value,
            Err(e)
                if matches!(
                    e.kind(),
                    io::ErrorKind::NotFound | io::ErrorKind::NotADirectory
                ) => {}
            Err(e) => log(&format!(
                "Failed to read lid state file {}: {e}",
                path.as_os_str().as_encoded_bytes().escape_ascii()
            )),
        }
    }
    closed
}

fn first_line_closed(file: File) -> io::Result<bool> {
    const LIMIT: u64 = 4096;
    let mut line = Vec::new();
    let n = BufReader::new(file.take(LIMIT + 1)).read_until(b'\n', &mut line)?;
    if n == 0 || n as u64 > LIMIT {
        return Err(io::ErrorKind::InvalidData.into());
    }
    Ok(line.windows(6).any(|word| word == b"closed"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn states() {
        // Desktops have no lid; that is not worth a log line.
        assert!(!probe(Path::new("/nonexistent"), |s| panic!("{s}")));
        // A directory that cannot be listed is logged, and is no reason to skip the camera.
        let file = tempfile::NamedTempFile::new().unwrap();
        let mut errors = 0;
        assert!(!probe(file.path(), |_| errors += 1));
        assert_eq!(errors, 1);
        let oversized = "x".repeat(4097);
        for (states, expected, errors) in [
            (vec![oversized.as_str()], false, 1),
            (vec![], false, 0),
            (vec!["open\nclosed", "unknown", "\nclosed"], false, 0),
            // Both orders: the directory may list either lid first.
            (vec!["open", "state: closed"], true, 0),
            (vec!["state: closed", "open"], true, 0),
            (vec![""], false, 1),
            (vec!["open", "unreadable"], false, 1),
            (vec!["unreadable", "closed"], true, 1),
            (vec!["closed", "unreadable"], true, 1),
        ] {
            let root = tempfile::tempdir().unwrap();
            let mut messages = Vec::new();
            for (i, state) in states.iter().enumerate() {
                let lid = root.path().join(format!("lid\n{i}"));
                fs::create_dir(&lid).unwrap();
                let path = lid.join("state");
                if *state == "unreadable" {
                    fs::create_dir(path).unwrap();
                } else {
                    fs::write(path, state.as_bytes()).unwrap();
                }
            }
            assert_eq!(
                probe(root.path(), |s| messages.push(s.to_owned())),
                expected
            );
            assert_eq!(messages.len(), errors);
            for message in messages {
                assert!(message.contains("lid\\n") && message.contains("/state"));
                assert!(!message.contains('\n'));
            }
        }
    }
}
