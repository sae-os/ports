//! Match the base system's hello program for the size comparison.
fn main() {
    let name = std::env::args().next().unwrap_or_else(|| "hello".into());
    println!("hello from userspace ({name}, pid {})", std::process::id());
}
