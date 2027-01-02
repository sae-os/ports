// The part of the SaeOS module that the C library does not declare in Rust:
// what the headers write by hand, and a few shapes that programs expect from
// every Unix. layout.py compares all of it with the headers.

pub type tcflag_t = u32;
pub type speed_t = u32;
pub type rlim_t = c_ulong;
pub type eventfd_t = u64;
pub type fsblkcnt_t = c_ulong;
pub type fsfilcnt_t = c_ulong;
pub type id_t = c_uint;
pub type useconds_t = c_uint;
pub type nl_item = c_int;
pub type wchar_t = i32;
pub type wint_t = c_uint;
pub type wctype_t = c_uint;
pub type Lmid_t = c_long;
pub type ACTION = c_int;
pub type Elf64_Addr = u64;
pub type Elf64_Half = u16;
pub type Elf64_Off = u64;
pub type Elf64_Word = u32;
pub type Elf64_Xword = u64;

// The crate declares functions with these for every Unix. SaeOS has neither.
pub type pthread_rwlockattr_t = c_int;
pub type sem_t = c_long;

s! {
    pub struct stat {
        pub st_dev: dev_t,
        pub st_ino: ino_t,
        pub st_nlink: nlink_t,
        pub st_mode: mode_t,
        pub st_uid: uid_t,
        pub st_gid: gid_t,
        __pad: c_uint,
        pub st_rdev: dev_t,
        pub st_size: off_t,
        pub st_blksize: blksize_t,
        pub st_blocks: blkcnt_t,
        pub st_atime: time_t,
        pub st_atime_nsec: c_long,
        pub st_mtime: time_t,
        pub st_mtime_nsec: c_long,
        pub st_ctime: time_t,
        pub st_ctime_nsec: c_long,
        __reserved: [c_long; 3],
    }

    // Linux has one field for both kinds of handler, here there are two. The
    // function below sorts them out. Use sa_sigaction, as everywhere.
    pub struct sigaction {
        __sa_handler: sighandler_t,
        pub sa_sigaction: sighandler_t,
        pub sa_mask: sigset_t,
        pub sa_flags: c_int,
    }

    pub struct sockaddr_un {
        pub sun_family: sa_family_t,
        pub sun_path: [c_char; 108],
    }

    pub struct sockaddr_in6 {
        pub sin6_family: sa_family_t,
        pub sin6_port: in_port_t,
        pub sin6_flowinfo: u32,
        pub sin6_addr: in6_addr,
        pub sin6_scope_id: u32,
    }

    pub struct msghdr {
        pub msg_name: *mut c_void,
        pub msg_namelen: socklen_t,
        pub msg_iov: *mut iovec,
        pub msg_iovlen: size_t,
        pub msg_control: *mut c_void,
        pub msg_controllen: size_t,
        pub msg_flags: c_int,
    }

    pub struct cmsghdr {
        pub cmsg_len: size_t,
        pub cmsg_level: c_int,
        pub cmsg_type: c_int,
    }

    pub struct ucred {
        pub pid: pid_t,
        pub uid: uid_t,
        pub gid: gid_t,
    }

    pub struct flock {
        pub l_type: c_short,
        pub l_whence: c_short,
        pub l_start: off_t,
        pub l_len: off_t,
        pub l_pid: pid_t,
    }

    pub struct utsname {
        pub sysname: [c_char; 65],
        pub nodename: [c_char; 65],
        pub release: [c_char; 65],
        pub version: [c_char; 65],
        pub machine: [c_char; 65],
    }

    pub struct statvfs {
        pub f_bsize: c_ulong,
        pub f_frsize: c_ulong,
        pub f_blocks: fsblkcnt_t,
        pub f_bfree: fsblkcnt_t,
        pub f_bavail: fsblkcnt_t,
        pub f_files: fsfilcnt_t,
        pub f_ffree: fsfilcnt_t,
        pub f_favail: fsfilcnt_t,
        pub f_fsid: c_ulong,
        pub f_flag: c_ulong,
        pub f_namemax: c_ulong,
    }

    pub struct itimerspec {
        pub it_interval: timespec,
        pub it_value: timespec,
    }

    #[repr(packed)]
    pub struct epoll_event {
        pub events: u32,
        pub data: u64,
    }

    pub struct signalfd_siginfo {
        pub ssi_signo: u32,
        pub ssi_errno: i32,
        pub ssi_code: i32,
        pub ssi_pid: u32,
        pub ssi_uid: u32,
        pub ssi_fd: i32,
        pub ssi_tid: u32,
        pub ssi_band: u32,
        pub ssi_overrun: u32,
        pub ssi_trapno: u32,
        pub ssi_status: i32,
        pub ssi_int: i32,
        pub ssi_ptr: u64,
        pub ssi_utime: u64,
        pub ssi_stime: u64,
        pub ssi_addr: u64,
        pub ssi_addr_lsb: u16,
        __pad2: u16,
        pub ssi_syscall: i32,
        pub ssi_call_addr: u64,
        pub ssi_arch: u32,
        __pad: [u8; 28],
    }

    pub struct Elf64_Phdr {
        pub p_type: Elf64_Word,
        pub p_flags: Elf64_Word,
        pub p_offset: Elf64_Off,
        pub p_vaddr: Elf64_Addr,
        pub p_paddr: Elf64_Addr,
        pub p_filesz: Elf64_Xword,
        pub p_memsz: Elf64_Xword,
        pub p_align: Elf64_Xword,
    }

    pub struct dl_phdr_info {
        pub dlpi_addr: Elf64_Addr,
        pub dlpi_name: *const c_char,
        pub dlpi_phdr: *const Elf64_Phdr,
        pub dlpi_phnum: Elf64_Half,
        pub dlpi_adds: c_ulonglong,
        pub dlpi_subs: c_ulonglong,
        pub dlpi_tls_modid: size_t,
        pub dlpi_tls_data: *mut c_void,
    }

    pub struct Dl_info {
        pub dli_fname: *const c_char,
        pub dli_fbase: *mut c_void,
        pub dli_sname: *const c_char,
        pub dli_saddr: *mut c_void,
    }
}

pub const PTHREAD_MUTEX_INITIALIZER: pthread_mutex_t = 0;
pub const PTHREAD_COND_INITIALIZER: pthread_cond_t = 0;
pub const PTHREAD_RWLOCK_INITIALIZER: pthread_rwlock_t = 0;
pub const PTHREAD_ONCE_INIT: pthread_once_t = 0;
pub const AT_FDCWD: c_int = -100;
pub const RUSAGE_CHILDREN: c_int = -1;
pub const RLIM_INFINITY: rlim_t = !0;
pub const AF_LOCAL: c_int = AF_UNIX;
pub const PF_UNIX: c_int = AF_UNIX;
pub const PF_LOCAL: c_int = AF_UNIX;
pub const TIOCINQ: c_ulong = FIONREAD;
pub const EWOULDBLOCK: c_int = EAGAIN;
pub const UTIME_NOW: c_long = 0x3fff_ffff;
pub const UTIME_OMIT: c_long = 0x3fff_fffe;
pub const MAP_FAILED: *mut c_void = !0 as *mut c_void;
pub const RTLD_DEFAULT: *mut c_void = 0 as *mut c_void;
pub const RTLD_NEXT: *mut c_void = !0 as *mut c_void;

// Names from here to the end of the list exist only here. They have the values
// of Linux, and SaeOS answers them with an error, or never returns them.
pub const ENETDOWN: c_int = 100;
pub const ECONNABORTED: c_int = 103;
pub const EHOSTUNREACH: c_int = 113;
pub const ESTALE: c_int = 116;
pub const SO_LINGER: c_int = 13;
pub const IP_TTL: c_int = 2;
pub const IP_MULTICAST_TTL: c_int = 33;
pub const IP_MULTICAST_LOOP: c_int = 34;
pub const IP_ADD_MEMBERSHIP: c_int = 35;
pub const IP_DROP_MEMBERSHIP: c_int = 36;
pub const IPV6_MULTICAST_LOOP: c_int = 19;
pub const IPV6_ADD_MEMBERSHIP: c_int = 20;
pub const IPV6_DROP_MEMBERSHIP: c_int = 21;
pub const _SC_HOST_NAME_MAX: c_int = 180;

s! {
    pub struct ip_mreq {
        pub imr_multiaddr: in_addr,
        pub imr_interface: in_addr,
    }
}
// End of the list.

extern "C" {
    pub fn ioctl(fd: c_int, request: c_ulong, ...) -> c_int;
    pub fn dlopen(filename: *const c_char, flag: c_int) -> *mut c_void;
    pub fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
    pub fn dlclose(handle: *mut c_void) -> c_int;
    pub fn dlerror() -> *mut c_char;
    pub fn dl_iterate_phdr(
        callback: Option<
            unsafe extern "C" fn(info: *mut dl_phdr_info, size: size_t, data: *mut c_void) -> c_int,
        >,
        data: *mut c_void,
    ) -> c_int;
    pub fn dladdr(addr: *const c_void, info: *mut Dl_info) -> c_int;

    #[link_name = "sigaction"]
    fn c_sigaction(signum: c_int, act: *const sigaction, oldact: *mut sigaction) -> c_int;
}

/// Hands the handler to the C library in the field that `sa_flags` asks for.
pub unsafe extern "C" fn sigaction(
    signum: c_int,
    act: *const sigaction,
    oldact: *mut sigaction,
) -> c_int {
    let mut wanted = core::mem::MaybeUninit::<sigaction>::uninit();
    let mut pointer = act;
    if !act.is_null() {
        let mut action = *act;
        if action.sa_flags & SA_SIGINFO == 0 {
            action.__sa_handler = action.sa_sigaction;
            action.sa_sigaction = 0;
        }
        pointer = wanted.write(action);
    }
    let result = c_sigaction(signum, pointer, oldact);
    if result == 0 && !oldact.is_null() && (*oldact).sa_flags & SA_SIGINFO == 0 {
        (*oldact).sa_sigaction = (*oldact).__sa_handler;
    }
    result
}

const fn cmsg_align(len: usize) -> usize {
    (len + size_of::<usize>() - 1) & !(size_of::<usize>() - 1)
}

f! {
    pub unsafe fn CMSG_FIRSTHDR(mhdr: *const msghdr) -> *mut cmsghdr {
        if (*mhdr).msg_controllen >= size_of::<cmsghdr>() {
            (*mhdr).msg_control.cast()
        } else {
            core::ptr::null_mut()
        }
    }

    pub unsafe fn CMSG_DATA(cmsg: *const cmsghdr) -> *mut c_uchar {
        cmsg.cast_mut().cast::<c_uchar>().add(cmsg_align(size_of::<cmsghdr>()))
    }

    pub const unsafe fn CMSG_SPACE(length: c_uint) -> c_uint {
        (cmsg_align(length as usize) + cmsg_align(size_of::<cmsghdr>())) as c_uint
    }

    pub const unsafe fn CMSG_LEN(length: c_uint) -> c_uint {
        (cmsg_align(size_of::<cmsghdr>()) + length as usize) as c_uint
    }

    pub unsafe fn CMSG_NXTHDR(mhdr: *const msghdr, cmsg: *const cmsghdr) -> *mut cmsghdr {
        if cmsg.is_null() {
            return CMSG_FIRSTHDR(mhdr);
        }
        let next = cmsg as usize + cmsg_align((*cmsg).cmsg_len);
        let end = (*mhdr).msg_control as usize + (*mhdr).msg_controllen;
        if next + size_of::<cmsghdr>() <= end {
            next as *mut cmsghdr
        } else {
            core::ptr::null_mut()
        }
    }

    pub unsafe fn FD_ZERO(set: *mut fd_set) -> () {
        set.write_bytes(0, 1);
    }

    pub unsafe fn FD_SET(fd: c_int, set: *mut fd_set) -> () {
        (*set).__words[fd as usize / 64] |= 1 << (fd % 64);
    }

    pub unsafe fn FD_CLR(fd: c_int, set: *mut fd_set) -> () {
        (*set).__words[fd as usize / 64] &= !(1 << (fd % 64));
    }

    pub unsafe fn FD_ISSET(fd: c_int, set: *const fd_set) -> bool {
        (*set).__words[fd as usize / 64] & (1 << (fd % 64)) != 0
    }
}

safe_f! {
    pub const safe fn major(dev: dev_t) -> c_uint {
        ((dev >> 8) & 0xfff) as c_uint
    }

    pub const safe fn minor(dev: dev_t) -> c_uint {
        ((dev & 0xff) | ((dev >> 12) & 0xfff00)) as c_uint
    }

    pub const safe fn makedev(major: c_uint, minor: c_uint) -> dev_t {
        let (major, minor) = (major as dev_t, minor as dev_t);
        (minor & 0xff) | ((major & 0xfff) << 8) | ((minor & !0xff) << 12)
    }

    pub const safe fn WEXITSTATUS(status: c_int) -> c_int {
        (status >> 8) & 255
    }

    pub const safe fn WTERMSIG(status: c_int) -> c_int {
        status & 127
    }

    pub const safe fn WIFEXITED(status: c_int) -> bool {
        status & 127 == 0
    }

    pub const safe fn WIFSIGNALED(status: c_int) -> bool {
        status & 127 != 0 && status & 127 != 127
    }

    pub const safe fn WIFCONTINUED(status: c_int) -> bool {
        status == 0xffff
    }

    pub const safe fn WIFSTOPPED(status: c_int) -> bool {
        status & 255 == 127
    }

    pub const safe fn WSTOPSIG(status: c_int) -> c_int {
        (status >> 8) & 255
    }

    pub const safe fn WCOREDUMP(status: c_int) -> bool {
        status & 128 != 0
    }
}
