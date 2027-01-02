//! The standard library of Rust on SaeOS. This runs as init, and runs itself
//! again for the tests that need another process.

use std::cell::RefCell;
use std::collections::HashMap;
use std::ffi::{OsStr, c_int, c_void};
use std::fs::{self, File, FileTimes, OpenOptions};
use std::io::{
    self, BufRead, BufReader, ErrorKind, IoSlice, IoSliceMut, Read, Seek, SeekFrom, Write,
};
use std::mem::MaybeUninit;
use std::net::{Shutdown, TcpListener, TcpStream, UdpSocket};
use std::os::fd::AsRawFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{MetadataExt, PermissionsExt, symlink};
use std::os::unix::net::{UnixListener, UnixStream};
use std::os::unix::process::{CommandExt, ExitStatusExt};
use std::panic;
use std::path::Path;
use std::process::{Command, ExitCode, Stdio};
#[cfg(panic = "unwind")]
use std::sync::Arc;
use std::sync::atomic::{AtomicI32, AtomicUsize, Ordering};
use std::sync::{Barrier, Condvar, Mutex, Once, OnceLock, RwLock, mpsc};
use std::thread;
use std::time::{Duration, Instant, SystemTime};

const ME: &str = "/test/rust";

fn environment() {
    assert_eq!(std::env::consts::OS, "saeos");
    assert_eq!(std::env::consts::FAMILY, "unix");
    assert_eq!(std::env::current_exe().unwrap(), Path::new(ME));
    assert!(thread::available_parallelism().unwrap().get() >= 1);
    assert!(std::env::var_os("NOT_SET").is_none());
    // SAFETY: No other thread runs yet.
    unsafe { std::env::set_var("SET", "a value") };
    assert_eq!(std::env::var("SET").unwrap(), "a value");
    // Two maps have different keys, which come from the random device.
    let hash = || {
        use std::hash::{BuildHasher, RandomState};
        RandomState::new().hash_one(1)
    };
    assert_ne!(hash(), hash());
}

fn files() {
    fs::create_dir_all("/tmp/rust/a/b").unwrap();
    std::env::set_current_dir("/tmp/rust").unwrap();
    assert_eq!(std::env::current_dir().unwrap(), Path::new("/tmp/rust"));

    let mut file = OpenOptions::new()
        .read(true)
        .write(true)
        .create_new(true)
        .open("a/file")
        .unwrap();
    for line in 0..5000 {
        writeln!(file, "line {line}").unwrap();
    }
    file.sync_all().unwrap();
    file.seek(SeekFrom::Start(0)).unwrap();
    let lines: Vec<_> = BufReader::new(&file).lines().map(Result::unwrap).collect();
    assert_eq!((lines.len(), &*lines[4999]), (5000, "line 4999"));
    file.set_len(10).unwrap();
    assert_eq!(fs::read("a/file").unwrap(), b"line 0\nlin");

    let when = SystemTime::UNIX_EPOCH + Duration::new(1_000_000_000, 0);
    file.set_times(FileTimes::new().set_modified(when)).unwrap();
    let meta = fs::metadata("a/file").unwrap();
    assert_eq!(meta.modified().unwrap(), when);
    assert_eq!((meta.len(), meta.mode() & 0o170000), (10, 0o100000));
    fs::set_permissions("a/file", fs::Permissions::from_mode(0o640)).unwrap();
    assert_eq!(
        fs::metadata("a/file").unwrap().permissions().mode() & 0o777,
        0o640
    );

    symlink("a/file", "link").unwrap();
    assert_eq!(fs::read_link("link").unwrap(), Path::new("a/file"));
    assert!(
        fs::symlink_metadata("link")
            .unwrap()
            .file_type()
            .is_symlink()
    );
    assert_eq!(
        fs::canonicalize("link").unwrap(),
        Path::new("/tmp/rust/a/file")
    );
    assert_eq!(fs::copy("link", "copy").unwrap(), 10);
    fs::rename("copy", "a/b/moved").unwrap();

    // The kernel keeps names as UTF-8, unlike most Unixes.
    let odd = Path::new("a/n\u{e4}me with sp\u{e4}ces");
    fs::write(odd, "x").unwrap();
    let error = fs::write(OsStr::from_bytes(b"a/\xff"), "x").unwrap_err();
    assert_eq!(error.kind(), ErrorKind::InvalidInput);
    let mut names: Vec<_> = fs::read_dir("a")
        .unwrap()
        .map(|entry| entry.unwrap())
        .collect();
    names.sort_by_key(|entry| entry.file_name());
    assert_eq!(names.len(), 3);
    assert!(names[0].file_type().unwrap().is_dir());
    assert_eq!(names[2].path(), odd);

    let fails = |kind, result: io::Result<()>| assert_eq!(result.unwrap_err().kind(), kind);
    fails(ErrorKind::NotFound, File::open("none").map(drop));
    fails(ErrorKind::AlreadyExists, fs::create_dir("a"));
    fails(ErrorKind::DirectoryNotEmpty, fs::remove_dir("a"));
    fails(ErrorKind::IsADirectory, fs::write("a", "x"));
    fails(ErrorKind::NotADirectory, fs::read("a/file/x").map(drop));
    fs::remove_dir_all("/tmp/rust").unwrap();
    assert!(!fs::exists("/tmp/rust").unwrap());
    std::env::set_current_dir("/").unwrap();
}

fn threads() {
    let map = Mutex::new(HashMap::new());
    let sum = RwLock::new(0_u64);
    let barrier = Barrier::new(8);
    thread::scope(|scope| {
        for id in 0..8_u64 {
            let (map, sum, barrier) = (&map, &sum, &barrier);
            scope.spawn(move || {
                barrier.wait();
                for round in 0..5000 {
                    *map.lock().unwrap().entry(round % 7).or_insert(0_u64) += id;
                    *sum.write().unwrap() += 1;
                    assert!(*sum.read().unwrap() > 0);
                }
            });
        }
    });
    assert_eq!(*sum.read().unwrap(), 40_000);
    assert_eq!(map.lock().unwrap().values().sum::<u64>(), 28 * 5000);

    // A queue of one place makes both sides sleep and wake all the time.
    let (sender, receiver) = mpsc::sync_channel(1);
    let worker = thread::spawn(move || receiver.iter().sum::<u64>());
    (0..20_000).for_each(|number| sender.send(number).unwrap());
    drop(sender);
    assert_eq!(worker.join().unwrap(), 199_990_000);

    let (lock, condition) = (Mutex::new(()), Condvar::new());
    let start = Instant::now();
    let (_guard, result) = condition
        .wait_timeout_while(lock.lock().unwrap(), Duration::from_millis(50), |_| true)
        .unwrap();
    assert!(result.timed_out());
    let took = start.elapsed();
    assert!(
        took >= Duration::from_millis(50) && took < Duration::from_secs(5),
        "{took:?}"
    );
    let start = Instant::now();
    thread::park_timeout(Duration::from_millis(20));
    thread::sleep(Duration::from_millis(20));
    assert!(start.elapsed() >= Duration::from_millis(20));

    let parked = thread::spawn(thread::park);
    parked.thread().unpark();
    parked.join().unwrap();

    static ONCE: Once = Once::new();
    static CELL: OnceLock<usize> = OnceLock::new();
    static CALLS: AtomicUsize = AtomicUsize::new(0);
    thread::scope(|scope| {
        for _ in 0..8 {
            scope.spawn(|| {
                ONCE.call_once(|| {
                    thread::sleep(Duration::from_millis(5));
                    CALLS.fetch_add(1, Ordering::SeqCst);
                });
                assert_eq!(*CELL.get_or_init(|| CALLS.load(Ordering::SeqCst)), 1);
            });
        }
    });

    let named = thread::Builder::new()
        .name("a name".into())
        .stack_size(1 << 20)
        .spawn(|| thread::current().name().map(str::to_owned))
        .unwrap();
    assert_eq!(named.join().unwrap().as_deref(), Some("a name"));
}

/// Destructors run when a thread ends, and may use other thread locals.
fn thread_locals() {
    static DROPPED: AtomicUsize = AtomicUsize::new(0);
    struct Loud(Vec<u8>);
    impl Drop for Loud {
        fn drop(&mut self) {
            DROPPED.fetch_add(self.0.len(), Ordering::SeqCst);
            LAST.with(|last| last.borrow_mut().push(1));
        }
    }
    struct Last(Vec<u8>);
    impl Last {
        fn push(&mut self, byte: u8) {
            self.0.push(byte);
        }
    }
    impl Drop for Last {
        fn drop(&mut self) {
            DROPPED.fetch_add(100 * self.0.len(), Ordering::SeqCst);
        }
    }
    thread_local! {
        static LOUD: RefCell<Loud> = const { RefCell::new(Loud(Vec::new())) };
        static LAST: RefCell<Last> = const { RefCell::new(Last(Vec::new())) };
    }
    for _ in 0..100 {
        thread::spawn(|| LOUD.with(|loud| loud.borrow_mut().0.extend([0; 3])))
            .join()
            .unwrap();
    }
    assert_eq!(DROPPED.load(Ordering::SeqCst), 100 * (3 + 100));
}

#[inline(never)]
fn a_function_that_panics(depth: u32) -> u32 {
    if depth == 0 {
        panic!("this was wanted");
    }
    a_function_that_panics(depth - 1) + 1
}

#[cfg(panic = "abort")]
fn panics() {
    let output = Command::new(ME).arg("panic").output().unwrap();
    let text = String::from_utf8(output.stderr).unwrap();
    assert_eq!(output.status.signal(), Some(libc::SIGABRT), "{text}");
    assert!(text.contains("this was wanted"), "{text}");
}

#[cfg(panic = "unwind")]
fn panics() {
    panic::set_hook(Box::new(|_| {}));
    for _ in 0..100 {
        let error = panic::catch_unwind(|| a_function_that_panics(10)).unwrap_err();
        assert_eq!(*error.downcast::<&str>().unwrap(), "this was wanted");
    }
    let lock = Arc::new(Mutex::new(()));
    let inner = lock.clone();
    let result = thread::spawn(move || {
        let _guard = inner.lock().unwrap();
        a_function_that_panics(3)
    });
    assert!(result.join().is_err());
    assert!(lock.is_poisoned());
    let _ = panic::take_hook();

    let output = Command::new(ME)
        .arg("panic")
        .env("RUST_BACKTRACE", "1")
        .output()
        .unwrap();
    let text = String::from_utf8(output.stderr).unwrap();
    assert_eq!(output.status.code(), Some(101), "{text}");
    assert!(text.contains("this was wanted"), "{text}");
    assert!(text.contains("a_function_that_panics"), "{text}");
}

fn children() {
    let mut child = Command::new(ME)
        .args(["copy", "two words"])
        .env_clear()
        .env("ONLY", "this")
        .current_dir("/test")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .unwrap();
    let mut input = child.stdin.take().unwrap();
    // More than a pipe holds, in both directions.
    let writer = thread::spawn(move || input.write_all(&[b'x'; 300_000]).unwrap());
    let output = child.wait_with_output().unwrap();
    writer.join().unwrap();
    assert_eq!(output.status.code(), Some(7));
    assert_eq!(output.stdout.len(), 300_000);
    assert_eq!(output.stderr, b"/test two words ONLY=this");

    let error = Command::new("/test/none").spawn().unwrap_err();
    assert_eq!(error.kind(), ErrorKind::NotFound);

    let mut sleeper = Command::new(ME).arg("sleep").spawn().unwrap();
    assert!(sleeper.try_wait().unwrap().is_none());
    sleeper.kill().unwrap();
    assert_eq!(sleeper.wait().unwrap().signal(), Some(libc::SIGKILL));

    let mut command = Command::new(ME);
    // SAFETY: The closure only makes a system call.
    unsafe {
        command.arg("parent").process_group(0).pre_exec(|| {
            assert_eq!(libc::getpgid(0), libc::getpid());
            Ok(())
        })
    };
    assert!(command.status().unwrap().success());

    // Processes started beside threads that allocate all the time.
    thread::scope(|scope| {
        for _ in 0..4 {
            scope.spawn(|| {
                for _ in 0..25 {
                    let output = Command::new(ME).arg("echo").output().unwrap();
                    assert_eq!(output.stdout, b"echo\n");
                }
            });
        }
    });
}

fn directories() {
    // Removing what was just read must not hide what comes next.
    fs::create_dir("/tmp/many").unwrap();
    for index in 0..3000 {
        fs::write(format!("/tmp/many/{index}"), "").unwrap();
    }
    fs::remove_dir_all("/tmp/many").unwrap();

    // Every thread finds each directory, whoever made it.
    for _ in 0..50 {
        let workers = [(); 8].map(|()| {
            thread::spawn(|| fs::create_dir_all("/tmp/deep/a/b/c/d/e/f/g/h/i/j/k/l/m").unwrap())
        });
        for worker in workers {
            worker.join().unwrap();
        }
        fs::remove_dir_all("/tmp/deep").unwrap();
    }
}

static SEEN: AtomicI32 = AtomicI32::new(0);

extern "C" fn plain(signal: c_int) {
    SEEN.store(signal, Ordering::SeqCst);
}

extern "C" fn detailed(signal: c_int, info: *mut libc::siginfo_t, _context: *mut c_void) {
    // SAFETY: The kernel gives a valid pointer.
    SEEN.store(signal + unsafe { (*info).si_signo }, Ordering::SeqCst);
}

/// The `libc` crate beside the standard library.
fn signals() {
    // SAFETY: The structs start as zeros, and the handlers only store a number.
    unsafe {
        let mut action: libc::sigaction = std::mem::zeroed();
        action.sa_sigaction = plain as *const () as libc::sighandler_t;
        action.sa_flags = libc::SA_RESTART;
        libc::sigemptyset(&mut action.sa_mask);
        assert_eq!(
            libc::sigaction(libc::SIGUSR1, &action, std::ptr::null_mut()),
            0
        );
        libc::raise(libc::SIGUSR1);
        assert_eq!(SEEN.swap(0, Ordering::SeqCst), libc::SIGUSR1);

        let mut old = MaybeUninit::<libc::sigaction>::uninit();
        action.sa_sigaction = detailed as *const () as libc::sighandler_t;
        action.sa_flags = libc::SA_SIGINFO;
        assert_eq!(libc::sigaction(libc::SIGUSR1, &action, old.as_mut_ptr()), 0);
        let old = old.assume_init();
        assert_eq!(old.sa_sigaction, plain as *const () as libc::sighandler_t);
        assert_eq!(old.sa_flags & libc::SA_RESTART, libc::SA_RESTART);
        libc::raise(libc::SIGUSR1);
        assert_eq!(SEEN.swap(0, Ordering::SeqCst), 2 * libc::SIGUSR1);
        libc::signal(libc::SIGUSR1, libc::SIG_DFL);
    }
    // Rust ignores SIGPIPE, so a closed pipe is an error and not the end.
    let (reader, mut writer) = io::pipe().unwrap();
    drop(reader);
    assert_eq!(
        writer.write(b"x").unwrap_err().kind(),
        ErrorKind::BrokenPipe
    );
}

fn local_sockets() {
    let _ = fs::remove_file("/tmp/socket");
    let listener = UnixListener::bind("/tmp/socket").unwrap();
    let server = thread::spawn(move || {
        let (mut stream, _) = listener.accept().unwrap();
        let mut text = String::new();
        stream.read_to_string(&mut text).unwrap();
        stream.write_all(text.to_uppercase().as_bytes()).unwrap();
    });
    let mut stream = UnixStream::connect("/tmp/socket").unwrap();
    stream.write_all(b"hello").unwrap();
    stream.shutdown(Shutdown::Write).unwrap();
    let mut answer = String::new();
    stream.read_to_string(&mut answer).unwrap();
    assert_eq!(answer, "HELLO");
    server.join().unwrap();

    let (mut left, right) = UnixStream::pair().unwrap();
    left.set_nonblocking(true).unwrap();
    assert_eq!(
        left.read(&mut [0]).unwrap_err().kind(),
        ErrorKind::WouldBlock
    );
    assert!(right.as_raw_fd() > 2);

    left.set_nonblocking(false).unwrap();
    left.set_read_timeout(Some(Duration::from_millis(50)))
        .unwrap();
    let start = Instant::now();
    assert_eq!(
        left.read(&mut [0]).unwrap_err().kind(),
        ErrorKind::WouldBlock
    );
    assert!(start.elapsed() >= Duration::from_millis(50));
}

/// A server and its clients on this machine, without the adapter.
fn loopback() {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let address = listener.local_addr().unwrap();
    let server = thread::spawn(move || {
        for _ in 0..4 {
            let (mut stream, peer) = listener.accept().unwrap();
            assert!(peer.ip().is_loopback());
            thread::spawn(move || {
                let mut data = Vec::new();
                stream.read_to_end(&mut data).unwrap();
                data.reverse();
                stream.write_all(&data).unwrap();
            });
        }
    });
    let clients = [1_usize, 1000, 65_536, 300_000].map(|length| {
        thread::spawn(move || {
            let mut stream = TcpStream::connect(address).unwrap();
            let mut data: Vec<u8> = (0..length).map(|index| (index * 7) as u8).collect();
            stream.write_all(&data).unwrap();
            stream.shutdown(Shutdown::Write).unwrap();
            let mut answer = Vec::new();
            stream.read_to_end(&mut answer).unwrap();
            data.reverse();
            assert!(answer == data, "{length} bytes");
        })
    });
    for client in clients {
        client.join().unwrap();
    }
    server.join().unwrap();
    // Nobody listens any more.
    assert_eq!(
        TcpStream::connect(address).unwrap_err().kind(),
        ErrorKind::ConnectionRefused
    );

    // Two buffers, but only enough for the first: this must not wait.
    let listener = TcpListener::bind(("localhost", 0)).unwrap();
    let mut left = TcpStream::connect(listener.local_addr().unwrap()).unwrap();
    let (mut right, _) = listener.accept().unwrap();
    let parts = [IoSlice::new(b"on"), IoSlice::new(b"e")];
    assert_eq!(left.write_vectored(&parts).unwrap(), 3);
    let (mut first, mut second) = ([0; 3], [0; 3]);
    let mut parts = [IoSliceMut::new(&mut first), IoSliceMut::new(&mut second)];
    assert_eq!(right.read_vectored(&mut parts).unwrap(), 3);
    assert_eq!(&first, b"one");

    let server = UdpSocket::bind("127.0.0.1:0").unwrap();
    let client = UdpSocket::bind("127.0.0.1:0").unwrap();
    client.connect(server.local_addr().unwrap()).unwrap();
    client.send(b"ping").unwrap();
    let mut buffer = [0; 16];
    let (length, peer) = server.recv_from(&mut buffer).unwrap();
    assert_eq!(&buffer[..length], b"ping");
    assert_eq!(peer, client.local_addr().unwrap());
    server.send_to(b"pong", peer).unwrap();
    assert_eq!(client.recv(&mut buffer).unwrap(), 4);
    client
        .set_read_timeout(Some(Duration::from_millis(50)))
        .unwrap();
    assert_eq!(
        client.recv(&mut buffer).unwrap_err().kind(),
        ErrorKind::WouldBlock
    );
}

/// QEMU answers on this address with `cat`.
fn tcp() {
    let mut stream = TcpStream::connect("10.0.2.100:7").unwrap();
    assert_eq!(stream.peer_addr().unwrap().to_string(), "10.0.2.100:7");
    stream.set_nodelay(true).unwrap();
    let sent: Vec<u8> = (0..200_000_u32)
        .map(|number| (number * 7 + number / 256) as u8)
        .collect();
    let mut writer = stream.try_clone().unwrap();
    let copy = sent.clone();
    let worker = thread::spawn(move || {
        writer.write_all(&copy).unwrap();
        writer.shutdown(Shutdown::Write).unwrap();
    });
    let mut received = Vec::new();
    stream.read_to_end(&mut received).unwrap();
    worker.join().unwrap();
    assert!(sent == received, "{} bytes came back", received.len());
}

/// Runs the tests of Rust itself, which suite.sh put into the image. Every line
/// of the list is a program and the tests that it has to leave out.
fn suite() -> ExitCode {
    // One test sends 2 GiB through 127.0.0.1, which takes minutes.
    const LIMIT: Duration = Duration::from_secs(900);
    fs::create_dir_all("/tmp").unwrap();
    let mut failed = 0;
    for line in fs::read_to_string("/test/suite/list").unwrap().lines() {
        let mut words = line.split(' ');
        let name = words.next().unwrap();
        println!("suite: {name}: start");
        let mut child = Command::new(Path::new("/test/suite").join(name))
            .arg("--exact")
            .args(words.flat_map(|test| ["--skip", test]))
            .env("PATH", "/bin")
            .env("HOME", "/tmp")
            .current_dir("/tmp")
            .stdin(Stdio::null())
            .spawn()
            .unwrap();
        let start = Instant::now();
        let status = loop {
            if let Some(status) = child.try_wait().unwrap() {
                break status.to_string();
            }
            if start.elapsed() > LIMIT {
                child.kill().unwrap();
                child.wait().unwrap();
                break "timeout".into();
            }
            thread::sleep(Duration::from_millis(20));
        };
        failed += usize::from(status != "exit status: 0");
        println!(
            "suite: {name}: {status} ({} ms)",
            start.elapsed().as_millis()
        );
    }
    println!("suite: {failed} programs FAILED");
    ExitCode::from((failed != 0) as u8)
}

/// What this program does as a child of itself.
fn child(mode: &str) -> ExitCode {
    match mode {
        "copy" => {
            io::copy(&mut io::stdin(), &mut io::stdout()).unwrap();
            let variables: Vec<_> = std::env::vars().map(|(k, v)| format!("{k}={v}")).collect();
            eprint!(
                "{} {} {}",
                std::env::current_dir().unwrap().display(),
                std::env::args().nth(2).unwrap(),
                variables.join(",")
            );
            return ExitCode::from(7);
        }
        "echo" => println!("echo"),
        "panic" => {
            a_function_that_panics(3);
        }
        "parent" => assert_eq!(std::os::unix::process::parent_id(), 1),
        "suite" => return suite(),
        "sleep" => thread::sleep(Duration::from_secs(1000)),
        _ => panic!("{mode}?"),
    }
    ExitCode::SUCCESS
}

fn main() -> ExitCode {
    if let Some(mode) = std::env::args().nth(1) {
        return child(&mode);
    }
    let _ = fs::create_dir("/tmp");
    let tests: [(&str, fn()); 11] = [
        ("environment", environment),
        ("files", files),
        ("directories", directories),
        ("threads and locks", threads),
        ("thread locals", thread_locals),
        #[cfg(panic = "abort")]
        ("panic abort", panics),
        #[cfg(panic = "unwind")]
        ("panics and backtraces", panics),
        ("child processes", children),
        ("signals with the libc crate", signals),
        ("local sockets", local_sockets),
        ("loopback", loopback),
        ("TCP", tcp),
    ];
    let mut failed = 0;
    for (name, test) in tests {
        let start = Instant::now();
        let ok = panic::catch_unwind(test).is_ok();
        failed += usize::from(!ok);
        let verdict = if ok { "ok" } else { "FAIL" };
        println!(
            "rust-test: {name}: {verdict} ({} ms)",
            start.elapsed().as_millis()
        );
    }
    match failed {
        0 => println!("rust-test: all PASS"),
        _ => println!("rust-test: {failed} FAILED"),
    }
    ExitCode::from(failed as u8)
}
