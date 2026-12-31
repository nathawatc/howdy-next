use super::*;
use rustix::net::{self, socket_with};
use std::{io::Read, os::unix::net::UnixStream, time::Duration};

fn deadline() -> Instant {
    Instant::now() + Duration::from_secs(1)
}

#[test]
fn helper_rejects_non_channels_before_runtime_access() {
    let (reader, writer) = UnixStream::pair().unwrap();
    assert!(HelperChannel::adopt(reader.into()).is_err());
    drop(writer);
    for kind in [SocketType::DGRAM, SocketType::SEQPACKET] {
        let fd = socket_with(AddressFamily::UNIX, kind, SocketFlags::CLOEXEC, None).unwrap();
        assert!(HelperChannel::adopt(fd).is_err());
    }
    let (_receiver, peer) = Receiver::pair().unwrap();
    HelperChannel::adopt(peer.try_clone().unwrap()).unwrap();
    rustix::io::fcntl_setfd(&peer, FdFlags::empty()).unwrap();
    assert!(HelperChannel::adopt(peer).is_err());
}

#[test]
fn only_one_exact_packet_and_clean_eof_are_accepted() {
    for (payload, count, valid) in [
        (b"DR".as_slice(), 2, true),
        (b"DM", 1, true),
        (b"DI", 1, true),
        (b"DR", 1, false),
        (b"DM", 2, false),
        (b"DI", 2, false),
        (b"DU", 1, false),
        (b"DX", 1, false),
        (b"XR", 2, false),
        (b"D", 1, false),
        (b"DRx", 2, false),
        (b"", 1, false),
    ] {
        let (rx, tx) = Receiver::pair().unwrap();
        let (file, mut observer) = UnixStream::pair().unwrap();
        send(&tx, payload, &[file.as_fd(); 2][..count]).unwrap();
        drop((tx, file));
        let packet = rx.packet(deadline());
        if valid {
            let (state, descriptors) = packet.unwrap().unwrap();
            assert_eq!(state, payload[1]);
            assert_eq!(descriptors.len(), count);
            for fd in descriptors {
                assert!(fcntl_getfd(fd).unwrap().contains(FdFlags::CLOEXEC));
            }
        } else {
            assert_eq!(packet.unwrap_err().kind(), io::ErrorKind::InvalidData);
        }
        observer.set_nonblocking(true).unwrap();
        assert_eq!(observer.read(&mut [0]).unwrap(), 0, "leaked {payload:?}");
        assert!(rx.packet(deadline()).unwrap().is_none());
    }
}

#[test]
fn ancillary_truncation_closes_every_installed_descriptor() {
    let (rx, tx) = Receiver::pair().unwrap();
    let (file, mut observer) = UnixStream::pair().unwrap();
    let mut space = [MaybeUninit::uninit(); rustix::cmsg_space!(ScmRights(16))];
    let rights = [file.as_fd(); 16];
    let mut control = SendAncillaryBuffer::new(&mut space);
    assert!(control.push(SendAncillaryMessage::ScmRights(&rights)));
    sendmsg(
        &tx,
        &[IoSlice::new(b"DR")],
        &mut control,
        SendFlags::NOSIGNAL,
    )
    .unwrap();
    drop((tx, file));
    assert_eq!(
        rx.packet(deadline()).unwrap_err().kind(),
        io::ErrorKind::InvalidData
    );
    observer.set_nonblocking(true).unwrap();
    assert_eq!(observer.read(&mut [0]).unwrap(), 0);
}

#[test]
fn zero_length_packets_are_not_eof_and_bare_bytes_are_not_rights() {
    for bytes in [b"".as_slice(), b"DM", b"DR"] {
        let (rx, tx) = Receiver::pair().unwrap();
        net::send(&tx, bytes, SendFlags::NOSIGNAL).unwrap();
        drop(tx);
        assert_eq!(
            rx.packet(deadline()).unwrap_err().kind(),
            io::ErrorKind::InvalidData
        );
    }
}

#[test]
fn a_deadline_applies_even_to_already_queued_data() {
    let (rx, tx) = Receiver::pair().unwrap();
    send(&tx, b"DM", &[tx.as_fd()]).unwrap();
    drop(tx);
    assert_eq!(
        rx.receive(Instant::now()).unwrap_err().kind(),
        io::ErrorKind::TimedOut
    );
    let (rx, _tx) = Receiver::pair().unwrap();
    assert_eq!(
        rx.receive(Instant::now() + Duration::from_millis(5))
            .unwrap_err()
            .kind(),
        io::ErrorKind::TimedOut
    );
}

#[test]
fn clean_eof_alone_and_untrusted_descriptors_fail() {
    let (rx, tx) = Receiver::pair().unwrap();
    drop(tx);
    assert_eq!(
        rx.receive(deadline()).unwrap_err().kind(),
        io::ErrorKind::InvalidData
    );
    let (rx, tx) = Receiver::pair().unwrap();
    let (file, mut observer) = UnixStream::pair().unwrap();
    send(&tx, b"DR", &[file.as_fd(); 2]).unwrap();
    drop((file, tx));
    assert!(rx.receive(deadline()).is_err());
    observer.set_nonblocking(true).unwrap();
    assert_eq!(observer.read(&mut [0]).unwrap(), 0);
}

#[test]
fn failed_config_prevents_lookup_and_publication() {
    let user = "alice".parse().unwrap();
    for kind in [
        io::ErrorKind::NotFound,
        io::ErrorKind::PermissionDenied,
        io::ErrorKind::InvalidData,
    ] {
        let (rx, tx) = Receiver::pair().unwrap();
        let channel = HelperChannel::adopt(tx).unwrap();
        let opened = RuntimeFiles::open_with(Err(kind.into()), Some(&user), |_| {
            panic!("enrollment lookup")
        });
        let error = channel
            .publish(opened, |_| panic!("storage warning"))
            .unwrap_err();
        assert_eq!(error.kind(), kind);
        assert!(error.to_string().contains("config.toml"));
        assert!(rx.packet(deadline()).unwrap().is_none());
    }
}

#[test]
#[ignore = "isolated root fixture with installed config and ready, missing, empty, public and foreign accounts"]
fn installed_root_and_helper_agree() {
    let direct = RuntimeFiles::open(None).unwrap();
    assert!(matches!(direct.enrollment, Enrollment::InvalidUser));
    for (name, cause) in [
        ("ready", None),
        ("missing", None),
        ("empty", Some("empty enrollment")),
        ("public", Some("must be private")),
        ("foreign", Some("owner UID 0")),
    ] {
        let user = name.parse().unwrap();
        let direct = RuntimeFiles::open(Some(&user)).unwrap();
        let (rx, tx) = Receiver::pair().unwrap();
        let mut warning = None;
        HelperChannel::adopt(tx)
            .unwrap()
            .send_for(&user, |e| warning = Some(e.to_string()))
            .unwrap();
        let relayed = rx.receive(deadline()).unwrap();
        if let Some(cause) = cause {
            let Enrollment::InvalidStorage(error) = &direct.enrollment else {
                panic!("{name}")
            };
            let detail = error.to_string();
            assert!(
                detail.contains(&user.filename()) && detail.contains(cause),
                "{detail}"
            );
            assert_eq!(warning.as_ref(), Some(&detail));
            let Enrollment::InvalidStorage(remote) = relayed.enrollment else {
                panic!("{name}")
            };
            assert!(!remote.to_string().contains(&user.filename()));
            assert_eq!(relayed.config.read().unwrap(), b"[video]\n");
            continue;
        }
        assert!(warning.is_none());
        for files in [direct, relayed] {
            assert!(files.config.as_fd().as_raw_fd() > 2);
            assert_eq!(files.config.read().unwrap(), b"[video]\n");
            match (name, files.enrollment) {
                ("ready", Enrollment::Ready(file)) => {
                    assert!(file.as_fd().as_raw_fd() > 2);
                    assert_eq!(file.read().unwrap(), b"fixture");
                }
                ("missing", Enrollment::Missing) => (),
                other => panic!("unexpected enrollment state: {other:?}"),
            }
        }
    }
    let (rx, tx) = Receiver::pair().unwrap();
    drop(rx);
    let mut warned = false;
    let error = HelperChannel::adopt(tx)
        .unwrap()
        .send_for(&"empty".parse().unwrap(), |_| warned = true)
        .unwrap_err();
    assert!(warned && error.to_string().contains("send runtime descriptors"));
    for extra in [None, Some(b"".as_slice()), Some(b"DM")] {
        let (rx, tx) = Receiver::pair().unwrap();
        let config = ConfigFile::open().unwrap();
        send(&tx, b"DM", &[config.as_fd()]).unwrap();
        if let Some(bytes) = extra {
            send(&tx, bytes, &[config.as_fd()]).unwrap();
            drop(tx);
            assert_eq!(
                rx.receive(deadline()).unwrap_err().kind(),
                io::ErrorKind::InvalidData
            );
        } else {
            assert_eq!(
                rx.receive(Instant::now() + Duration::from_millis(10))
                    .unwrap_err()
                    .kind(),
                io::ErrorKind::TimedOut
            );
        }
    }
}
