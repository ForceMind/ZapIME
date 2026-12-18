// SPDX-License-Identifier: GPL-3.0-only
//! A single private stdio exchange with the Windows account worker. Key
//! material and recovery codes travel in binary frames, never command lines,
//! JSON, diagnostic streams, or the clipboard.
use serde_json::{json, Value};
use std::io::{self, Read, Write};
use uuid::Uuid;
use zapime_sync::{windows, workspace};
use zeroize::Zeroizing;

type Secret = Zeroizing<Vec<u8>>;

fn frame(input: &mut impl Read, max: usize) -> io::Result<Secret> {
    let mut size = [0; 4];
    input.read_exact(&mut size)?;
    bounded(input, size, max)
}

fn bounded(input: &mut impl Read, size: [u8; 4], max: usize) -> io::Result<Secret> {
    let len = u32::from_le_bytes(size) as usize;
    if len > max {
        return Err(io::ErrorKind::InvalidData.into());
    }
    let mut bytes = Zeroizing::new(vec![0; len]);
    input.read_exact(&mut bytes)?;
    Ok(bytes)
}

fn exchange(input: &mut impl Read) -> Result<(Value, Secret), String> {
    // .NET Framework creates a StreamWriter before exposing StandardInput's
    // BaseStream. On code page 65001 that writer emits a UTF-8 preamble.
    // This prefix cannot be a valid request length. Accept it only once,
    // before the initial header, never in the binary key or body frames.
    let mut header = [0; 4];
    input.read_exact(&mut header).map_err(|_| "frame")?;
    if header.starts_with(&[0xef, 0xbb, 0xbf]) {
        header[0] = header[3];
        input.read_exact(&mut header[1..]).map_err(|_| "frame")?;
    }
    let raw = bounded(input, header, 64 * 1024).map_err(|_| "frame")?;
    let request: Value = serde_json::from_slice(&raw).map_err(|_| "request")?;
    let id = request["account"].as_str().ok_or("account")?;
    let profile = Uuid::parse_str(id).map_err(|_| "account")?;
    let secret = frame(input, workspace::MATERIAL_BYTES).map_err(|_| "secret")?;
    let empty = Zeroizing::new(Vec::new());
    if request["op"] == "recover" {
        let package = frame(input, workspace::MAX_RECOVERY_PACKAGE).map_err(|_| "package")?;
        let recovered =
            workspace::restore_recovery(profile, &secret, &package).map_err(|_| "recovery")?;
        return Ok((json!({"verified":true}), recovered.encode()));
    }
    let body = frame(input, 8 * 1024 * 1024).map_err(|_| "response")?;
    let root = std::env::current_dir().map_err(|_| "storage")?;
    if request["op"] == "preflight" || request["op"] == "pending_count" {
        return Ok((
            windows::preflight(&root, profile, &request).map_err(|e| e.to_string())?,
            empty,
        ));
    }
    let material = workspace::Material::decode(profile, &secret).map_err(|_| "material")?;
    let value =
        windows::handle(&root, profile, &material, &request, &body).map_err(|e| e.to_string())?;
    Ok((value, empty))
}

fn main() -> io::Result<()> {
    let (reply, key) = exchange(&mut io::stdin().lock())
        .unwrap_or_else(|code| (json!({"error":code}), Zeroizing::new(Vec::new())));
    let mut out = io::stdout().lock();
    for bytes in [serde_json::to_vec(&reply)?.as_slice(), key.as_slice()] {
        out.write_all(&(bytes.len() as u32).to_le_bytes())?;
        out.write_all(bytes)?;
    }
    out.flush()
}

#[test]
fn binary_recovery_returns_only_the_verified_original_material() {
    let account = Uuid::new_v4();
    let key = workspace::Material::generate(account).unwrap();
    let (code, package) = workspace::create_recovery(&key).unwrap();
    let mut input = Zeroizing::new(Vec::new());
    let request = serde_json::to_vec(&json!({"op":"recover","account":account})).unwrap();
    for data in [&request[..], code.expose().as_bytes(), &package[..]] {
        input.extend_from_slice(&(data.len() as u32).to_le_bytes());
        input.extend_from_slice(data);
    }
    let (reply, recovered) = exchange(&mut &input[..]).unwrap();
    assert_eq!(reply, json!({"verified":true}));
    assert!(recovered == key.encode());
    let mut prefixed = (&[0xef, 0xbb, 0xbf][..]).chain(&input[..]);
    assert!(exchange(&mut prefixed).unwrap().1 == key.encode());
    *input.last_mut().unwrap() ^= 1;
    assert!(exchange(&mut &input[..]).is_err());
}
