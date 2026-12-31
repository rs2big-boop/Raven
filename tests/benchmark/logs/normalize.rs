use std::{fs, io};

fn main() -> io::Result<()> {
    let mut raw = fs::read_to_string("events.log")?;
    raw.make_ascii_lowercase();
    let lines = raw.replace("\r\n", "\n");
    fs::write("normalized.log", lines.replace("service=api-gateway", "service=edge"))
}
